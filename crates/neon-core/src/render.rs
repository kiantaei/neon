//! The NEON hybrid renderer: a deterministic software rasteriser that the IDE
//! (and the MCP server) drive from the CPU, presented through the GPU canvas.
//!
//! The pipeline is deliberately explicit so that it is testable without a GPU,
//! a display or a driver:
//!
//! 1. every instance is baked into world-space triangles,
//! 2. triangles are clipped against the near plane and projected,
//! 3. screen tiles are rasterised by parallel worker bands into their own
//!    depth-sorted colour band (no locks, no shared mutable state),
//! 4. once a band's depth is resolved, each visible sample is shaded exactly
//!    once with a physically based model (GGX distribution, Smith-Slick
//!    geometry, Schlick Fresnel) lit by a directional light and an analytic sky
//!    environment, with ray-traced soft shadows and ambient occlusion from the
//!    bounding volume hierarchies in [`crate::raytrace`], so hidden surfaces
//!    cost no lighting work,
//! 5. bands are concatenated into a linear HDR image, supersample-resolved with
//!    a tent filter, given a thresholded bloom glare pass, then tone mapped
//!    (ACES) and gamma encoded into RGBA8 for the GPU canvas or a PNG capture.
//!
//! "GPU and CPU together" in practice: the CPU does geometry, shading and
//! shadows (this module), the GPU does what it is good at — pixel compositing,
//! window presentation and the UI — so the engine gets high sample quality
//! without a render-thread round trip per frame.

use std::io::{self, Write as _};
use std::path::Path;

use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::Arc;

use crate::mesh::Mesh;
use crate::raytrace::Occluders;
use crate::texture::Texture;
use crate::viewport::{Camera, Vec3};

/// Near clip distance in view space.
pub const NEAR_PLANE: f32 = 0.05;

/// Highest supersampling factor the renderer resolves (`2` = 4 samples/pixel).
pub const MAX_SAMPLING: u32 = 3;

/// An opaque surface description.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Material {
    /// Base colour in linear space.
    pub color: [f32; 3],
    /// Micro-roughness in `0..=1`; low values give sharp highlights.
    pub roughness: f32,
    /// Metallic hint in `0..=1`; boosts specular and tinting.
    pub metallic: f32,
    /// Self illumination. Values above `1` are HDR emitters: they stay above
    /// the bloom threshold and glare onto their neighbours.
    pub emissive: f32,
    /// Index into [`Scene::textures`] of an image that multiplies `color`.
    pub texture: Option<u32>,
}

impl Default for Material {
    fn default() -> Self {
        Self {
            color: [0.72, 0.76, 0.82],
            roughness: 0.42,
            metallic: 0.0,
            emissive: 0.0,
            texture: None,
        }
    }
}

impl Material {
    /// A diffuse material with the given linear-sRGB colour.
    pub fn new(color: [f32; 3]) -> Self {
        Self {
            color,
            ..Self::default()
        }
    }

    /// Builder: sets the roughness.
    pub fn with_roughness(mut self, roughness: f32) -> Self {
        self.roughness = roughness.clamp(0.02, 1.0);
        self
    }

    /// Builder: sets the metallic hint.
    pub fn with_metallic(mut self, metallic: f32) -> Self {
        self.metallic = metallic.clamp(0.0, 1.0);
        self
    }

    /// Builder: sets the emissive strength.
    pub fn with_emissive(mut self, emissive: f32) -> Self {
        // Not clamped to 1: emissive strength is an HDR quantity, and clipping it
        // here would silently disable the bloom pass for neon materials.
        self.emissive = emissive.clamp(0.0, 64.0);
        self
    }
}

/// One placed mesh.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Instance {
    /// Index into [`Scene::meshes`].
    pub mesh: usize,
    /// World-space translation.
    pub position: Vec3,
    /// Orientation quaternion `[x, y, z, w]`.
    pub rotation: [f32; 4],
    /// Per-axis scale.
    pub scale: Vec3,
    /// Surface description.
    pub material: Material,
}

impl Instance {
    /// A unit-scaled, unrotated instance of `mesh`.
    pub fn new(mesh: usize, position: Vec3) -> Self {
        Self {
            mesh,
            position,
            rotation: [0.0, 0.0, 0.0, 1.0],
            scale: Vec3::new(1.0, 1.0, 1.0),
            material: Material::default(),
        }
    }

    /// Builder: sets the material.
    pub fn with_material(mut self, material: Material) -> Self {
        self.material = material;
        self
    }

    /// Builder: sets the scale.
    pub fn with_scale(mut self, scale: Vec3) -> Self {
        self.scale = scale;
        self
    }

    /// Builder: sets the rotation.
    pub fn with_rotation(mut self, rotation: [f32; 4]) -> Self {
        self.rotation = rotation;
        self
    }
}

/// The single directional light plus the ambient sky that lights the scene.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Light {
    /// Direction **towards** the light (normalised on use).
    pub direction: Vec3,
    /// Light colour in linear space.
    pub color: [f32; 3],
    /// Direct light intensity.
    pub intensity: f32,
    /// Ambient floor colour.
    pub ambient: [f32; 3],
    /// Sky colour above the horizon.
    pub sky_top: [f32; 3],
    /// Sky colour at the horizon.
    pub sky_bottom: [f32; 3],
    /// Fog colour.
    pub fog: [f32; 3],
    /// Fog falloff per squared world unit.
    pub fog_density: f32,
    /// Number of shadow rays per shaded sample (`1..=8`).
    pub shadow_samples: u32,
}

impl Default for Light {
    fn default() -> Self {
        Self {
            direction: Vec3::new(-0.42, 0.86, 0.34).normalized(),
            color: [1.0, 0.96, 0.90],
            intensity: 1.85,
            ambient: [0.13, 0.17, 0.24],
            sky_top: [0.08, 0.15, 0.33],
            sky_bottom: [0.34, 0.43, 0.55],
            fog: [0.30, 0.37, 0.47],
            fog_density: 0.0012,
            shadow_samples: 4,
        }
    }
}

/// A renderable scene: a mesh pool, the instances placed in it and one light.
#[derive(Clone, Debug, Default)]
pub struct Scene {
    /// Mesh pool.
    pub meshes: Vec<Mesh>,
    /// Images that materials refer to by index.
    pub textures: Vec<Arc<Texture>>,
    /// Placed instances.
    pub instances: Vec<Instance>,
    /// The scene light.
    pub light: Light,
}

impl Scene {
    /// Adds an image, reusing the entry when it is already here.
    pub fn add_texture(&mut self, texture: Arc<Texture>) -> u32 {
        let found = self.textures.iter().position(|t| Arc::ptr_eq(t, &texture));
        found.unwrap_or_else(|| {
            self.textures.push(texture);
            self.textures.len() - 1
        }) as u32
    }

    /// An empty scene with the default light.
    pub fn new() -> Self {
        Self {
            meshes: Vec::new(),
            textures: Vec::new(),
            instances: Vec::new(),
            light: Light::default(),
        }
    }

    /// Adds a mesh to the pool and returns its index.
    pub fn add_mesh(&mut self, mesh: Mesh) -> usize {
        self.meshes.push(mesh);
        self.meshes.len() - 1
    }

    /// Adds an instance and returns its index.
    pub fn add_instance(&mut self, instance: Instance) -> usize {
        self.instances.push(instance);
        self.instances.len() - 1
    }

    /// Total triangle count of every instance.
    pub fn triangle_count(&self) -> usize {
        self.instances
            .iter()
            .filter_map(|instance| self.meshes.get(instance.mesh))
            .map(|mesh| mesh.triangles())
            .sum()
    }
}

/// Quality and threading knobs for one frame.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Settings {
    /// Output width in pixels.
    pub width: usize,
    /// Output height in pixels.
    pub height: usize,
    /// Supersampling factor (`1..=3`).
    pub sampling: u32,
    /// Worker bands; `0` picks the machine's parallelism.
    pub threads: usize,
    /// Whether shadow rays are cast.
    pub shadows: bool,
    /// Exposure multiplier applied before tone mapping.
    pub exposure: f32,
    /// Ambient-occlusion rays per shaded sample; `0` turns it off.
    pub ambient_occlusion: u32,
    /// Strength of the bloom glare pass over the HDR image; `0` turns it off.
    pub bloom: f32,
}

impl Default for Settings {
    fn default() -> Self {
        Self {
            width: 480,
            height: 270,
            sampling: 2,
            threads: 0,
            shadows: true,
            exposure: 0.7,
            ambient_occlusion: 4,
            bloom: 0.6,
        }
    }
}

impl Settings {
    /// High sample counts, used for captures and thumbnails.
    pub fn high_quality(width: usize, height: usize) -> Self {
        Self {
            width,
            height,
            sampling: 3,
            threads: 0,
            shadows: true,
            exposure: 0.7,
            ambient_occlusion: 3,
            bloom: 0.7,
        }
    }

    /// Playable frame rates: one sample per pixel, no supersampling and no
    /// ambient occlusion — shadow rays alone carry the contact shading.
    pub fn realtime(width: usize, height: usize) -> Self {
        Self {
            width,
            height,
            sampling: 1,
            threads: 0,
            shadows: true,
            exposure: 0.7,
            ambient_occlusion: 0,
            bloom: 0.45,
        }
    }
}

/// A resolved RGBA8 image.
#[derive(Clone, Debug, PartialEq)]
pub struct Frame {
    /// Width in pixels.
    pub width: usize,
    /// Height in pixels.
    pub height: usize,
    /// RGBA bytes, row major, top row first.
    pub pixels: Vec<u8>,
    /// Triangles that survived near-plane clipping.
    pub triangles: usize,
}

impl Frame {
    /// One pixel as RGBA.
    pub fn pixel(&self, x: usize, y: usize) -> [u8; 4] {
        let index = (y * self.width + x) * 4;
        [
            self.pixels[index],
            self.pixels[index + 1],
            self.pixels[index + 2],
            self.pixels[index + 3],
        ]
    }

    /// Perceptual luminance of one pixel in `0..=1`.
    pub fn luminance(&self, x: usize, y: usize) -> f32 {
        let pixel = self.pixel(x, y);
        (0.2126 * pixel[0] as f32 + 0.7152 * pixel[1] as f32 + 0.0722 * pixel[2] as f32) / 255.0
    }

    /// Share of pixels that differ from the sky gradient of their own row.
    pub fn coverage(&self, light: &Light, exposure: f32) -> f32 {
        let mut covered = 0usize;
        for y in 0..self.height {
            let vertical = y as f32 / (self.height.max(2) - 1) as f32;
            let sky = sky_color(light, exposure, vertical);
            for x in 0..self.width {
                let pixel = self.pixel(x, y);
                if (pixel[0] as i32 - sky[0] as i32).abs() > 8
                    || (pixel[1] as i32 - sky[1] as i32).abs() > 8
                    || (pixel[2] as i32 - sky[2] as i32).abs() > 8
                {
                    covered += 1;
                }
            }
        }
        covered as f32 / (self.width * self.height).max(1) as f32
    }

    /// Writes the frame as a PNG file (stored deflate blocks, no dependencies).
    pub fn save_png(&self, path: impl AsRef<Path>) -> io::Result<()> {
        let mut file = std::fs::File::create(path)?;
        file.write_all(&self.to_png()?)
    }

    /// Encodes the frame as an in-memory PNG.
    pub fn to_png(&self) -> io::Result<Vec<u8>> {
        let mut raw = Vec::with_capacity(self.height * (self.width * 4 + 1));
        for y in 0..self.height {
            raw.push(0); // filter: none
            let row = y * self.width * 4;
            raw.extend_from_slice(&self.pixels[row..row + self.width * 4]);
        }

        let mut png = Vec::new();
        png.extend_from_slice(&[0x89, b'P', b'N', b'G', 0x0d, 0x0a, 0x1a, 0x0a]);

        let mut header = Vec::with_capacity(13);
        header.extend_from_slice(&(self.width as u32).to_be_bytes());
        header.extend_from_slice(&(self.height as u32).to_be_bytes());
        header.extend_from_slice(&[8, 6, 0, 0, 0]); // 8-bit RGBA, deflate, no interlace
        push_chunk(&mut png, b"IHDR", &header);

        let mut zlib = Vec::with_capacity(raw.len() + 16);
        zlib.extend_from_slice(&[0x78, 0x01]);
        for (index, block) in raw.chunks(65_535).enumerate() {
            let last = index == raw.len().div_ceil(65_535).saturating_sub(1);
            zlib.push(if last { 1 } else { 0 });
            let length = block.len() as u16;
            zlib.extend_from_slice(&length.to_le_bytes());
            zlib.extend_from_slice(&(!length).to_le_bytes());
            zlib.extend_from_slice(block);
        }
        if raw.is_empty() {
            zlib.extend_from_slice(&[1, 0, 0, 0xff, 0xff]);
        }
        zlib.extend_from_slice(&adler32(&raw).to_be_bytes());
        push_chunk(&mut png, b"IDAT", &zlib);
        push_chunk(&mut png, b"IEND", &[]);
        Ok(png)
    }
}

/// Renders `scene` through `camera`.
pub fn render(scene: &Scene, camera: &Camera, settings: Settings) -> Frame {
    let width = settings.width.max(1);
    let height = settings.height.max(1);
    let sampling = settings.sampling.clamp(1, MAX_SAMPLING) as usize;
    let render_width = width * sampling;
    let render_height = height * sampling;

    let eye = camera.eye();
    let (right, up, forward) = camera.basis();
    let prepared = prepare_triangles(scene, camera, render_width, render_height);

    let threads = resolve_threads(settings.threads, render_height);
    let light = scene.light;
    let shadows = settings.shadows && light.shadow_samples > 0;
    // Built once per frame: the hierarchies walk every triangle, far too slow to
    // do per ray. Both shadows and ambient occlusion read from them.
    let occluders = (shadows || settings.ambient_occlusion > 0)
        .then(|| Occluders::new(&scene.instances, &scene.meshes));
    // Sky rows are cheap and ground rows are not, so equal slices leave cores
    // idle. Threads instead take the next short band as they finish.
    let bands = split_rows(render_height, threads * 6);
    let next = AtomicUsize::new(0);
    let draw = || {
        let mut done = Vec::new();
        while let Some(&(row_start, row_end)) = bands.get(next.fetch_add(1, Ordering::Relaxed)) {
            let pixels = render_band(
                    Band {
                        width: render_width,
                        height: render_height,
                        row_start,
                        row_end,
                        eye,
                        right,
                        up,
                        forward,
                        light,
                        shadows,
                        sampling,
                        ambient_occlusion: settings.ambient_occlusion.min(16),
                    },
                    &prepared,
                    &scene.textures,
                    occluders.as_ref(),
            );
            done.push((row_start, pixels));
        }
        done
    };
    let mut band_pixels: Vec<(usize, Vec<f32>)> = std::thread::scope(|scope| {
        let workers: Vec<_> = (1..threads).map(|_| scope.spawn(&draw)).collect();
        let mut all = draw();
        for worker in workers {
            all.extend(worker.join().unwrap_or_default());
        }
        all
    });
    band_pixels.sort_unstable_by_key(|band| band.0);

    let mut resolved = Vec::with_capacity(render_width * render_height * 3);
    for (_, band) in &band_pixels {
        resolved.extend_from_slice(band);
    }
    if resolved.len() < render_width * render_height * 3 {
        resolved.resize(render_width * render_height * 3, 0.0);
    }

    let linear = if sampling == 1 {
        resolved
    } else {
        resolve_tent(&resolved, render_width, render_height, sampling, width, height)
    };
    let linear = if settings.bloom > 0.0 {
        bloom(&linear, width, height, settings.bloom)
    } else {
        linear
    };
    let pixels = tonemap_frame(&linear, width, height, settings.exposure);

    Frame {
        width,
        height,
        pixels,
        triangles: prepared.len(),
    }
}

/// Shades one sample. `visibility` is the shadow term in `0..=1`.
pub fn shade(
    point: Vec3,
    normal: Vec3,
    material: Material,
    light: &Light,
    eye: Vec3,
    visibility: f32,
) -> [f32; 3] {
    shade_occluded(point, normal, material, light, eye, visibility, 1.0)
}

/// Cook-Torrance shading — GGX distribution, Smith-Slick geometry and Schlick
/// Fresnel — plus an analytic sky environment. `occlusion` dims only the
/// indirect light, which is what makes contact areas read as contact.
fn shade_occluded(
    point: Vec3,
    normal: Vec3,
    material: Material,
    light: &Light,
    eye: Vec3,
    visibility: f32,
    occlusion: f32,
) -> [f32; 3] {
    let n = normal.normalized();
    let l = light.direction.normalized();
    let to_eye = eye.sub(point);
    let v = to_eye.normalized();
    let h = l.add(v).normalized();

    let n_l = n.dot(l).max(0.0);
    let n_v = n.dot(v).max(1e-4);
    let n_h = n.dot(h).max(0.0);
    let v_h = v.dot(h).max(0.0);

    let roughness = material.roughness.clamp(0.05, 1.0);
    let metallic = material.metallic.clamp(0.0, 1.0);
    // GGX/Trowbridge-Reitz; alpha is roughness squared, so alpha^2 is r^4.
    let alpha2 = roughness.powi(4);
    let d = n_h * n_h * (alpha2 - 1.0) + 1.0;
    let distribution = alpha2 / (std::f32::consts::PI * d * d).max(1e-7);
    // Smith-Schlick visibility, already divided by 4 n.l n.v.
    let k = (roughness + 1.0).powi(2) / 8.0;
    let geometry = (n_v / (n_v * (1.0 - k) + k)) * (n_l / (n_l * (1.0 - k) + k));
    let lobe = std::f32::consts::PI * distribution * geometry / (4.0 * n_v * n_l + 1e-4);

    // Environment: ground bounce below, bright horizon, deeper sky overhead.
    let reflected = n.scale(2.0 * n.dot(v)).sub(v);
    let up = reflected.y.clamp(-1.0, 1.0);
    let sharp = 1.0 - roughness;
    let hemisphere = 0.5 * n.y + 0.5;

    let distance = to_eye.length();
    let mut color = [0.0f32; 3];
    for channel in 0..3 {
        let albedo = material.color[channel];
        let f0 = 0.04 + (albedo - 0.04) * metallic;
        let fresnel = f0 + (1.0 - f0) * (1.0 - v_h).powi(5);
        let diffuse_weight = (1.0 - fresnel) * (1.0 - metallic);
        let radiance = light.color[channel] * light.intensity * n_l * visibility.clamp(0.0, 1.0);
        let direct = (diffuse_weight * albedo + fresnel * lobe) * radiance;

        let ambient = light.ambient[channel];
        let sky = ambient * (1.4 + 1.6 * hemisphere);
        let indirect_diffuse = albedo * sky * (1.0 - metallic);

        // The ground bounces sunlight back up, which keeps metals warm.
        let ground = ambient + light.color[channel] * light.intensity * 0.12;
        let horizon = light.sky_bottom[channel] + light.color[channel] * 0.55;
        let zenith = light.sky_top[channel] * 1.8;
        let mirror = if up >= 0.0 {
            horizon + (zenith - horizon) * up.sqrt()
        } else {
            horizon + (ground - horizon) * (-up).sqrt()
        };
        // A broad warm streak where the reflection points at the sun. Without it
        // a smooth metal only mirrors the blue sky and reads as dull plastic.
        let streak = reflected.dot(l).max(0.0).powi(3)
            * light.color[channel]
            * light.intensity
            * 0.30;
        let mirror = mirror + streak;
        let environment = mirror * sharp + sky * (1.0 - sharp);
        let grazing = f0.max(sharp);
        let env_fresnel = f0 + (grazing - f0) * (1.0 - n_v).powi(5);
        let indirect_specular = environment * env_fresnel;

        color[channel] =
            direct + (indirect_diffuse + indirect_specular) * occlusion + albedo * material.emissive;
    }

    if light.fog_density > 0.0 {
        let fog = 1.0 - (-light.fog_density * distance * distance).exp();
        let fog = fog.clamp(0.0, 1.0);
        for channel in 0..3 {
            color[channel] = color[channel] * (1.0 - fog) + light.fog[channel] * fog;
        }
    }
    color
}

/// ACES-style tone map followed by an sRGB transfer function.
pub fn tonemap(color: [f32; 3], exposure: f32) -> [u8; 4] {
    let mut out = [0u8, 0, 0, 255];
    for channel in 0..3 {
        let x = (color[channel] * exposure).max(0.0);
        let a = 2.51;
        let b = 0.03;
        let c = 2.43;
        let d = 0.59;
        let e = 0.14;
        let mapped = (x * (a * x + b) / (x * (c * x + d) + e)).clamp(0.0, 1.0);
        out[channel] = encode_srgb(mapped);
    }
    out
}

/// Linear HDR sky for a vertical position in `0..=1` (0 = top row).
pub fn sky_linear(light: &Light, vertical: f32) -> [f32; 3] {
    let t = vertical.clamp(0.0, 1.0);
    [
        light.sky_top[0] * (1.0 - t) + light.sky_bottom[0] * t,
        light.sky_top[1] * (1.0 - t) + light.sky_bottom[1] * t,
        light.sky_top[2] * (1.0 - t) + light.sky_bottom[2] * t,
    ]
}

/// Linear values at which the rounded sRGB byte steps up by one.
fn srgb_steps() -> &'static [f32; 255] {
    static STEPS: std::sync::OnceLock<[f32; 255]> = std::sync::OnceLock::new();
    STEPS.get_or_init(|| {
        std::array::from_fn(|byte| {
            let encoded = (byte as f64 + 0.5) / 255.0;
            (if encoded <= 0.040_449_936 {
                encoded / 12.92
            } else {
                ((encoded + 0.055) / 1.055).powf(2.4)
            }) as f32
        })
    })
}

/// sRGB transfer function and rounding in one search, far cheaper than `powf`.
fn encode_srgb(linear: f32) -> u8 {
    srgb_steps().partition_point(|&step| step <= linear) as u8
}

/// The sky colour for a vertical position in `0..=1`, tone mapped and encoded.
pub fn sky_color(light: &Light, exposure: f32, vertical: f32) -> [u8; 4] {
    tonemap(sky_linear(light, vertical), exposure)
}

/// Tone maps a whole linear image and encodes it to RGBA8.
fn tonemap_frame(linear: &[f32], width: usize, height: usize, exposure: f32) -> Vec<u8> {
    let mut pixels = vec![0u8; width * height * 4];
    let threads = resolve_threads(0, height);
    let rows = height.div_ceil(threads).max(1);
    std::thread::scope(|scope| {
        for (out, input) in pixels
            .chunks_mut(rows * width * 4)
            .zip(linear.chunks(rows * width * 3))
        {
            let mut encode = move || {
                for (pixel, color) in out.chunks_exact_mut(4).zip(input.chunks_exact(3)) {
                    pixel.copy_from_slice(&tonemap([color[0], color[1], color[2]], exposure));
                }
            };
            if threads == 1 {
                encode();
            } else {
                scope.spawn(encode);
            }
        }
    });
    pixels
}

/// Resolves supersampled samples with a separable tent filter.
///
/// A box filter (the obvious `average the block`) aliases on high-contrast
/// edges; the tent weights neighbouring samples by distance, which is what
/// keeps a lit cube's silhouette smooth instead of stepped.
fn resolve_tent(
    source: &[f32],
    render_width: usize,
    render_height: usize,
    sampling: usize,
    width: usize,
    height: usize,
) -> Vec<f32> {
    // The tent spans two output pixels, not one: a filter confined to its own
    // pixel can only soften a silhouette, it cannot remove the step. Weights are
    // (1 - |t| / sampling) over the 2 * sampling + 1 supersamples around the
    // centre, applied separably: rows first, then columns.
    let radius = sampling as isize;
    let mut weights = Vec::with_capacity((2 * radius + 1) as usize);
    for tap in -radius..=radius {
        let distance = (tap as f32 / sampling as f32).abs();
        weights.push((1.0 - distance).max(0.0));
    }

    // Vertical collapse: `render_width` columns stay supersampled, rows become
    // output rows.
    let mut columns = vec![0.0f32; render_width * height * 3];
    for y in 0..height {
        let centre = (y * sampling) as isize;
        for x in 0..render_width {
            let mut sum = [0.0f32; 3];
            let mut total = 0.0f32;
            for (index, weight) in weights.iter().enumerate() {
                if *weight <= 0.0 {
                    continue;
                }
                let row = (centre + index as isize - radius)
                    .clamp(0, render_height as isize - 1) as usize;
                let offset = (row * render_width + x) * 3;
                sum[0] += source[offset] * weight;
                sum[1] += source[offset + 1] * weight;
                sum[2] += source[offset + 2] * weight;
                total += weight;
            }
            let offset = (y * render_width + x) * 3;
            if total > 0.0 {
                for channel in 0..3 {
                    columns[offset + channel] = sum[channel] / total;
                }
            }
        }
    }

    // Horizontal collapse onto the output grid.
    let mut out = vec![0.0f32; width * height * 3];
    for y in 0..height {
        for x in 0..width {
            let centre = (x * sampling) as isize;
            let mut sum = [0.0f32; 3];
            let mut total = 0.0f32;
            for (index, weight) in weights.iter().enumerate() {
                if *weight <= 0.0 {
                    continue;
                }
                let column = (centre + index as isize - radius)
                    .clamp(0, render_width as isize - 1) as usize;
                let offset = (y * render_width + column) * 3;
                sum[0] += columns[offset] * weight;
                sum[1] += columns[offset + 1] * weight;
                sum[2] += columns[offset + 2] * weight;
                total += weight;
            }
            let offset = (y * width + x) * 3;
            if total > 0.0 {
                for channel in 0..3 {
                    out[offset + channel] = sum[channel] / total;
                }
            }
        }
    }
    out
}

fn bloom(linear: &[f32], width: usize, height: usize, strength: f32) -> Vec<f32> {
    const SCALE: usize = 4;
    const THRESHOLD: f32 = 0.9;
    let small_width = (width / SCALE).max(1);
    let small_height = (height / SCALE).max(1);
    let mut small = vec![0.0f32; small_width * small_height * 3];
    for by in 0..small_height {
        for bx in 0..small_width {
            let mut sum = [0.0f32; 3];
            let mut luma = 0.0f32;
            let mut count = 0.0f32;
            for sy in 0..SCALE {
                let y = by * SCALE + sy;
                if y >= height {
                    continue;
                }
                for sx in 0..SCALE {
                    let x = bx * SCALE + sx;
                    if x >= width {
                        continue;
                    }
                    let offset = (y * width + x) * 3;
                    luma += 0.2126 * linear[offset]
                        + 0.7152 * linear[offset + 1]
                        + 0.0722 * linear[offset + 2];
                    count += 1.0;
                }
            }
            if count <= 0.0 {
                continue;
            }
            let luma = luma / count;
            // Soft knee: dim pixels contribute nothing, bright ones contribute all
            // of their energy, and the transition is smooth so no band appears.
            let weight = 1.0 - (THRESHOLD / luma.max(THRESHOLD)).powi(3);
            for sy in 0..SCALE {
                let y = by * SCALE + sy;
                if y >= height {
                    continue;
                }
                for sx in 0..SCALE {
                    let x = bx * SCALE + sx;
                    if x >= width {
                        continue;
                    }
                    let offset = (y * width + x) * 3;
                    for channel in 0..3 {
                        sum[channel] += linear[offset + channel] * weight;
                    }
                }
            }
            let offset = (by * small_width + bx) * 3;
            for channel in 0..3 {
                small[offset + channel] = sum[channel] / count;
            }
        }
    }

    // Tight octave: the hot core of a light.
    let tight = blur_band(
        &blur_band(&small, small_width, small_height, true),
        small_width,
        small_height,
        false,
    );
    // Wide octave: half resolution again, which is what turns a bright pixel into
    // a halo instead of a square. Scaling is done on the way back up, bilinearly,
    // so no quarter-resolution blocks survive into the final image.
    let half_width = (small_width / 2).max(1);
    let half_height = (small_height / 2).max(1);
    let mut half = vec![0.0f32; half_width * half_height * 3];
    for y in 0..half_height {
        for x in 0..half_width {
            let mut sum = [0.0f32; 3];
            let mut count = 0.0f32;
            for sy in 0..2 {
                for sx in 0..2 {
                    let source_x = (x * 2 + sx).min(small_width - 1);
                    let source_y = (y * 2 + sy).min(small_height - 1);
                    let offset = (source_y * small_width + source_x) * 3;
                    for channel in 0..3 {
                        sum[channel] += tight[offset + channel];
                    }
                    count += 1.0;
                }
            }
            let offset = (y * half_width + x) * 3;
            for channel in 0..3 {
                half[offset + channel] = sum[channel] / count.max(1.0);
            }
        }
    }
    let wide = blur_band(
        &blur_band(&half, half_width, half_height, true),
        half_width,
        half_height,
        false,
    );

    let mut out = linear.to_vec();
    for y in 0..height {
        // Sample both octaves in quarter-resolution space, then interpolate.
        let qy = (y as f32 + 0.5) / SCALE as f32 - 0.5;
        for x in 0..width {
            let qx = (x as f32 + 0.5) / SCALE as f32 - 0.5;
            let core = bilinear(&tight, small_width, small_height, qx, qy);
            let halo = bilinear(&wide, half_width, half_height, qx * 0.5, qy * 0.5);
            let target = (y * width + x) * 3;
            for channel in 0..3 {
                out[target + channel] += (core[channel] + halo[channel] * 1.6) * strength;
            }
        }
    }
    out
}

/// Bilinear sample of a three-channel buffer, clamped at the edges.
fn bilinear(source: &[f32], width: usize, height: usize, x: f32, y: f32) -> [f32; 3] {
    let x = x.clamp(0.0, (width - 1) as f32);
    let y = y.clamp(0.0, (height - 1) as f32);
    let x0 = x.floor() as usize;
    let y0 = y.floor() as usize;
    let x1 = (x0 + 1).min(width - 1);
    let y1 = (y0 + 1).min(height - 1);
    let fx = x - x0 as f32;
    let fy = y - y0 as f32;
    let mut out = [0.0f32; 3];
    for channel in 0..3 {
        let top = source[(y0 * width + x0) * 3 + channel] * (1.0 - fx)
            + source[(y0 * width + x1) * 3 + channel] * fx;
        let bottom = source[(y1 * width + x0) * 3 + channel] * (1.0 - fx)
            + source[(y1 * width + x1) * 3 + channel] * fx;
        out[channel] = top * (1.0 - fy) + bottom * fy;
    }
    out
}

fn blur_band(source: &[f32], width: usize, height: usize, horizontal: bool) -> Vec<f32> {
    const TAPS: [f32; 5] = [0.0625, 0.25, 0.375, 0.25, 0.0625];
    let mut out = vec![0.0f32; width * height * 3];
    for y in 0..height {
        for x in 0..width {
            let mut sum = [0.0f32; 3];
            for (index, weight) in TAPS.iter().enumerate() {
                let step = index as isize - 2;
                let (sx, sy) = if horizontal {
                    (
                        (x as isize + step).clamp(0, width as isize - 1) as usize,
                        y,
                    )
                } else {
                    (
                        x,
                        (y as isize + step).clamp(0, height as isize - 1) as usize,
                    )
                };
                let offset = (sy * width + sx) * 3;
                for channel in 0..3 {
                    sum[channel] += source[offset + channel] * weight;
                }
            }
            let target = (y * width + x) * 3;
            out[target..target + 3].copy_from_slice(&sum);
        }
    }
    out
}

/// A world-space triangle ready for the rasteriser.
#[derive(Clone, Copy, Debug)]
struct Triangle {
    // view-space positions
    va: Vec3,
    vb: Vec3,
    vc: Vec3,
    // view-space normals
    na: Vec3,
    nb: Vec3,
    nc: Vec3,
    // screen-space positions in render resolution
    sa: [f32; 2],
    sb: [f32; 2],
    sc: [f32; 2],
    material: Material,
    uv: [[f32; 2]; 3],
    /// Mip level matching how much of the image one pixel covers.
    lod: f32,
}

/// Everything a worker band needs.
#[derive(Clone, Copy)]
struct Band {
    width: usize,
    height: usize,
    row_start: usize,
    row_end: usize,
    eye: Vec3,
    right: Vec3,
    up: Vec3,
    forward: Vec3,
    light: Light,
    shadows: bool,
    sampling: usize,
    ambient_occlusion: u32,
}


fn mul(a: Vec3, b: Vec3) -> Vec3 {
    Vec3::new(a.x * b.x, a.y * b.y, a.z * b.z)
}


fn resolve_threads(requested: usize, rows: usize) -> usize {
    let threads = if requested == 0 {
        std::thread::available_parallelism()
            .map(|value| value.get())
            .unwrap_or(1)
            .min(8)
    } else {
        requested
    };
    threads.clamp(1, rows.max(1))
}

fn split_rows(rows: usize, threads: usize) -> Vec<(usize, usize)> {
    let threads = threads.max(1).min(rows.max(1));
    let mut bands = Vec::with_capacity(threads);
    let chunk = rows.div_ceil(threads);
    let mut start = 0;
    while start < rows {
        let end = (start + chunk).min(rows);
        bands.push((start, end));
        start = end;
    }
    if bands.is_empty() {
        bands.push((0, 0));
    }
    bands
}

/// World → view for one point.
fn to_view(point: Vec3, eye: Vec3, right: Vec3, up: Vec3, forward: Vec3) -> Vec3 {
    let relative = point.sub(eye);
    Vec3::new(
        relative.dot(right),
        relative.dot(up),
        relative.dot(forward),
    )
}

/// View → screen for one point; `None` when it is behind the near plane.
fn to_screen(
    view: Vec3,
    width: usize,
    height: usize,
    focal: f32,
) -> Option<[f32; 2]> {
    if view.z < NEAR_PLANE {
        return None;
    }
    let aspect = width as f32 / height.max(1) as f32;
    let x = view.x / (view.z * focal * aspect);
    let y = view.y / (view.z * focal);
    Some([
        (x * 0.5 + 0.5) * width as f32,
        (0.5 - y * 0.5) * height as f32,
    ])
}

fn prepare_triangles(
    scene: &Scene,
    camera: &Camera,
    width: usize,
    height: usize,
) -> Vec<Triangle> {
    let eye = camera.eye();
    let (right, up, forward) = camera.basis();
    let focal = (camera.fov_y * 0.5).tan();
    let mut triangles = Vec::new();

    for instance in &scene.instances {
        let Some(mesh) = scene.meshes.get(instance.mesh) else {
            continue;
        };
        for face in mesh.indices.chunks(3) {
            if face.len() < 3 {
                continue;
            }
            let mut polygon: Vec<ClipVertex> = Vec::with_capacity(4);
            for &index in face {
                let Some(vertex) = mesh.vertices.get(index as usize) else {
                    continue;
                };
                let scaled = mul(vertex.position, instance.scale);
                let rotated = scaled.rotate(instance.rotation);
                let world = rotated.add(instance.position);
                let normal = vertex.normal.rotate(instance.rotation).normalized();
                let uv = mesh.uvs.get(index as usize).copied().unwrap_or_default();
                polygon.push((to_view(world, eye, right, up, forward), normal, uv));
            }
            if polygon.len() < 3 {
                continue;
            }
            let clipped = clip_near(&polygon);
            if clipped.len() < 3 {
                continue;
            }
            let anchor = clipped[0];
            for index in 1..clipped.len() - 1 {
                let a = anchor;
                let b = clipped[index];
                let c = clipped[index + 1];
                let (Some(sa), Some(sb), Some(sc)) = (
                    to_screen(a.0, width, height, focal),
                    to_screen(b.0, width, height, focal),
                    to_screen(c.0, width, height, focal),
                ) else {
                    continue;
                };
                let uv = [a.2, b.2, c.2];
                let lod = instance
                    .material
                    .texture
                    .and_then(|id| scene.textures.get(id as usize))
                    .map_or(0.0, |texture| {
                        let (w, h) = texture.size();
                        let cover = |p: [f32; 2], q: [f32; 2], r: [f32; 2]| edge(p, q, r).abs();
                        let texels = cover(uv[0], uv[1], uv[2]) * (w * h) as f32;
                        0.5 * (texels / cover(sa, sb, sc).max(1e-6)).max(1.0).log2()
                    });
                triangles.push(Triangle {
                    uv,
                    lod,
                    va: a.0,
                    vb: b.0,
                    vc: c.0,
                    na: a.1,
                    nb: b.1,
                    nc: c.1,
                    sa,
                    sb,
                    sc,
                    material: instance.material,
                });
            }
        }
    }
    triangles
}

/// View-space position, view-space normal and texture coordinate.
type ClipVertex = (Vec3, Vec3, [f32; 2]);

/// Clips a view-space polygon against the near plane.
fn clip_near(polygon: &[ClipVertex]) -> Vec<ClipVertex> {
    let mut output: Vec<ClipVertex> = Vec::with_capacity(polygon.len() + 1);
    for index in 0..polygon.len() {
        let current = polygon[index];
        let next = polygon[(index + 1) % polygon.len()];
        let current_inside = current.0.z >= NEAR_PLANE;
        let next_inside = next.0.z >= NEAR_PLANE;
        if current_inside {
            output.push(current);
        }
        if current_inside != next_inside {
            let t = (NEAR_PLANE - current.0.z) / (next.0.z - current.0.z);
            let mut position = lerp(current.0, next.0, t);
            position.z = NEAR_PLANE;
            let normal = lerp(current.1, next.1, t).normalized();
            let uv = [0, 1].map(|k| current.2[k] + (next.2[k] - current.2[k]) * t);
            output.push((position, normal, uv));
        }
    }
    output
}

fn lerp(a: Vec3, b: Vec3, t: f32) -> Vec3 {
    Vec3::new(
        a.x + (b.x - a.x) * t,
        a.y + (b.y - a.y) * t,
        a.z + (b.z - a.z) * t,
    )
}

fn edge(a: [f32; 2], b: [f32; 2], c: [f32; 2]) -> f32 {
    (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])
}

/// Marks a sample that no triangle covers.
const NO_TRIANGLE: usize = usize::MAX;

/// Screen-space barycentric weights of `sample` inside `triangle`.
fn barycentric(triangle: &Triangle, inv_area: f32, sample: [f32; 2]) -> [f32; 3] {
    [
        edge(triangle.sb, triangle.sc, sample) * inv_area,
        edge(triangle.sc, triangle.sa, sample) * inv_area,
        edge(triangle.sa, triangle.sb, sample) * inv_area,
    ]
}

fn render_band(
    band: Band,
    triangles: &[Triangle],
    textures: &[Arc<Texture>],
    occluders: Option<&Occluders>,
) -> Vec<f32> {
    let width = band.width;
    let rows = band.row_end.saturating_sub(band.row_start);
    // Linear HDR: tone mapping and gamma wait until the whole image exists, so
    // bloom can see highlight energy instead of clipped bytes.
    let mut pixels = vec![0.0f32; rows * width * 3];
    let mut depth = vec![f32::INFINITY; rows * width];
    let mut visible = vec![NO_TRIANGLE; rows * width];

    for y in band.row_start..band.row_end {
        let vertical = y as f32 / (band.height.max(2) - 1) as f32;
        let index = y - band.row_start;
        let sky = sky_linear(&band.light, vertical.min(1.0));
        for x in 0..width {
            let offset = (index * width + x) * 3;
            pixels[offset..offset + 3].copy_from_slice(&sky);
        }
    }

    // Pass 1: find the nearest triangle for every sample. No lighting here.
    for (id, triangle) in triangles.iter().enumerate() {
        let area = edge(triangle.sa, triangle.sb, triangle.sc);
        if area.abs() < 1e-6 {
            continue;
        }
        let min_x = triangle
            .sa[0]
            .min(triangle.sb[0])
            .min(triangle.sc[0])
            .floor()
            .clamp(0.0, width as f32 - 1.0) as usize;
        let max_x = triangle
            .sa[0]
            .max(triangle.sb[0])
            .max(triangle.sc[0])
            .ceil()
            .clamp(0.0, width as f32 - 1.0) as usize;
        let min_y = triangle
            .sa[1]
            .min(triangle.sb[1])
            .min(triangle.sc[1])
            .floor()
            .max(band.row_start as f32)
            .min(band.row_end as f32 - 1.0);
        let max_y = triangle
            .sa[1]
            .max(triangle.sb[1])
            .max(triangle.sc[1])
            .ceil()
            .min(band.row_end as f32 - 1.0);
        if max_y < 0.0 || min_y > max_y {
            continue;
        }
        let min_y = min_y as usize;
        let max_y = max_y as usize;

        let inv_area = 1.0 / area;
        for y in min_y..=max_y {
            let row = y - band.row_start;
            for x in min_x..=max_x {
                let sample = [x as f32 + 0.5, y as f32 + 0.5];
                let [w0, w1, w2] = barycentric(triangle, inv_area, sample);
                if w0 < 0.0 || w1 < 0.0 || w2 < 0.0 {
                    continue;
                }
                if !(w0.is_finite() && w1.is_finite() && w2.is_finite()) {
                    continue;
                }
                let iz = w0 / triangle.va.z + w1 / triangle.vb.z + w2 / triangle.vc.z;
                if iz <= 0.0 {
                    continue;
                }
                let z = 1.0 / iz;
                let slot = row * width + x;
                if z >= depth[slot] {
                    continue;
                }
                depth[slot] = z;
                visible[slot] = id;
            }
        }
    }

    // Pass 2: light each covered sample exactly once.
    for (slot, &id) in visible.iter().enumerate() {
        if id == NO_TRIANGLE {
            continue;
        }
        let triangle = &triangles[id];
        let x = slot % width;
        let y = band.row_start + slot / width;
        let sample = [x as f32 + 0.5, y as f32 + 0.5];
        let inv_area = 1.0 / edge(triangle.sa, triangle.sb, triangle.sc);
        let [w0, w1, w2] = barycentric(triangle, inv_area, sample);
        let z = depth[slot];

        let x_view = (w0 * triangle.va.x / triangle.va.z
            + w1 * triangle.vb.x / triangle.vb.z
            + w2 * triangle.vc.x / triangle.vc.z)
            * z;
        let y_view = (w0 * triangle.va.y / triangle.va.z
            + w1 * triangle.vb.y / triangle.vb.z
            + w2 * triangle.vc.y / triangle.vc.z)
            * z;
        let normal = Vec3::new(
            (w0 * triangle.na.x / triangle.va.z
                + w1 * triangle.nb.x / triangle.vb.z
                + w2 * triangle.nc.x / triangle.vc.z)
                * z,
            (w0 * triangle.na.y / triangle.va.z
                + w1 * triangle.nb.y / triangle.vb.z
                + w2 * triangle.nc.y / triangle.vc.z)
                * z,
            (w0 * triangle.na.z / triangle.va.z
                + w1 * triangle.nb.z / triangle.vb.z
                + w2 * triangle.nc.z / triangle.vc.z)
                * z,
        )
        .normalized();

        let view_point = Vec3::new(x_view, y_view, z);
        let world = band
            .eye
            .add(band.right.scale(view_point.x))
            .add(band.up.scale(view_point.y))
            .add(band.forward.scale(view_point.z));

        // Each supersample turns the ray pattern by a different amount, so one
        // resolved pixel averages far more directions than it casts itself.
        let turn = ((x % band.sampling) + band.sampling * (y % band.sampling)) as f32
            / (band.sampling * band.sampling) as f32;
        let visibility = match occluders {
            Some(occluders) if band.shadows => {
                // Supersamples share the work: each casts part of the rays.
                let rays = band
                    .light
                    .shadow_samples
                    .clamp(1, 8)
                    .div_ceil(band.sampling as u32);
                shadow_visibility(world, normal, occluders, &band.light, rays, turn)
            }
            _ => 1.0,
        };
        let occlusion = match occluders {
            Some(occluders) if band.ambient_occlusion > 0 => {
                ambient_visibility(world, normal, occluders, band.ambient_occlusion, turn)
            }
            _ => 1.0,
        };
        let mut material = triangle.material;
        if let Some(texture) = material.texture.and_then(|id| textures.get(id as usize)) {
            // Perspective-correct interpolation, as for position and normal.
            let corner = [triangle.va.z, triangle.vb.z, triangle.vc.z];
            let uv = [0, 1].map(|k| {
                let weighted = w0 * triangle.uv[0][k] / corner[0]
                    + w1 * triangle.uv[1][k] / corner[1]
                    + w2 * triangle.uv[2][k] / corner[2];
                weighted * z
            });
            let texel = texture.sample(uv, triangle.lod);
            for (channel, value) in material.color.iter_mut().zip(texel) {
                *channel *= value;
            }
        }
        let linear = shade_occluded(
            world,
            normal,
            material,
            &band.light,
            band.eye,
            visibility,
            occlusion,
        );
        let offset = slot * 3;
        pixels[offset..offset + 3].copy_from_slice(&linear);
    }
    pixels
}

/// The golden angle: successive turns by it never line up.
const GOLDEN_ANGLE: f32 = 2.399_963;

/// Two unit vectors perpendicular to `n` and to each other.
fn tangent_frame(n: Vec3) -> (Vec3, Vec3) {
    let helper = if n.x.abs() < 0.7 {
        Vec3::new(1.0, 0.0, 0.0)
    } else {
        Vec3::new(0.0, 1.0, 0.0)
    };
    let t = helper.cross(n).normalized();
    (t, n.cross(t))
}

/// Fraction of shadow rays that reach the light from `point`.
///
/// The rays fan out over a small disc standing in for the sun, so penumbrae
/// widen with distance from the occluder instead of being a fixed blur.
fn shadow_visibility(
    point: Vec3,
    normal: Vec3,
    occluders: &Occluders,
    light: &Light,
    samples: u32,
    turn: f32,
) -> f32 {
    let direction = light.direction.normalized();
    // A surface facing away gets no direct light whatever the rays say.
    if normal.dot(direction) <= 0.0 {
        return 0.0;
    }
    let samples = samples.clamp(1, 8);
    let origin = point.add(normal.scale(0.02));
    let (side, side_up) = tangent_frame(direction);
    let mut lit = 0;
    for i in 0..samples {
        let radius = 0.05 * ((i as f32 + 0.5) / samples as f32).sqrt();
        let angle = i as f32 * GOLDEN_ANGLE + turn * std::f32::consts::TAU;
        let ray = direction
            .add(side.scale(radius * angle.cos()))
            .add(side_up.scale(radius * angle.sin()))
            .normalized();
        if !occluders.occluded(origin, ray, f32::INFINITY) {
            lit += 1;
        }
    }
    lit as f32 / samples as f32
}

/// How open the hemisphere above `point` is, from short cosine-weighted rays.
fn ambient_visibility(
    point: Vec3,
    normal: Vec3,
    occluders: &Occluders,
    rays: u32,
    turn: f32,
) -> f32 {
    const RADIUS: f32 = 1.2;
    const STRENGTH: f32 = 0.85;
    let origin = point.add(normal.scale(0.02));
    let (t, b) = tangent_frame(normal);
    let mut hits = 0;
    for i in 0..rays {
        let u = (i as f32 + 0.5) / rays as f32;
        let angle = i as f32 * GOLDEN_ANGLE + turn * std::f32::consts::TAU;
        let r = u.sqrt();
        let ray = t
            .scale(r * angle.cos())
            .add(b.scale(r * angle.sin()))
            .add(normal.scale((1.0 - u).sqrt()))
            .normalized();
        if occluders.occluded(origin, ray, RADIUS) {
            hits += 1;
        }
    }
    1.0 - STRENGTH * hits as f32 / rays as f32
}

fn push_chunk(png: &mut Vec<u8>, kind: &[u8; 4], data: &[u8]) {
    png.extend_from_slice(&(data.len() as u32).to_be_bytes());
    let start = png.len();
    png.extend_from_slice(kind);
    png.extend_from_slice(data);
    let crc = crc32(&png[start..]);
    png.extend_from_slice(&crc.to_be_bytes());
}

fn crc32(data: &[u8]) -> u32 {
    let mut crc = 0xffff_ffffu32;
    for byte in data {
        crc ^= *byte as u32;
        for _ in 0..8 {
            let mask = (crc & 1).wrapping_neg();
            crc = (crc >> 1) ^ (0xedb8_8320 & mask);
        }
    }
    !crc
}

fn adler32(data: &[u8]) -> u32 {
    let mut a: u32 = 1;
    let mut b: u32 = 0;
    for byte in data {
        a = (a + *byte as u32) % 65_521;
        b = (b + a) % 65_521;
    }
    (b << 16) | a
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::mesh;

    fn ground_and_box() -> Scene {
        let mut scene = Scene::new();
        let plane = scene.add_mesh(mesh::plane(12.0));
        let cube = scene.add_mesh(mesh::box_mesh());
        scene.add_instance(
            Instance::new(plane, Vec3::new(0.0, 0.0, 0.0))
                .with_material(Material::new([0.55, 0.58, 0.62]).with_roughness(0.85)),
        );
        scene.add_instance(
            Instance::new(cube, Vec3::new(0.0, 1.0, 0.0))
                .with_material(Material::new([0.90, 0.42, 0.20]).with_roughness(0.25)),
        );
        scene
    }

    fn camera() -> Camera {
        let mut camera = Camera::default();
        camera.yaw = 0.6;
        camera.pitch = 0.45;
        camera.distance = 7.0;
        camera.target = Vec3::new(0.0, 0.6, 0.0);
        camera
    }

    #[test]
    fn renders_a_lit_scene() {
        let scene = ground_and_box();
        let frame = render(&scene, &camera(), Settings {
            width: 96,
            height: 54,
            sampling: 1,
            threads: 1,
            shadows: true,
            exposure: 1.15,
            ambient_occlusion: 0,
            bloom: 0.0,
        });
        assert_eq!(frame.width, 96);
        assert_eq!(frame.height, 54);
        assert_eq!(frame.pixels.len(), 96 * 54 * 4);
        assert!(frame.triangles >= 14, "expected ground and box triangles");
        let coverage = frame.coverage(&scene.light, 1.15);
        assert!(coverage > 0.15, "coverage {coverage} too low");
    }

    #[test]
    fn near_geometry_wins_the_depth_test() {
        // Two upright quads, one at z = 3 and one at z = -3, seen from z = +6.
        let upright = [std::f32::consts::FRAC_1_SQRT_2, 0.0, 0.0, std::f32::consts::FRAC_1_SQRT_2];
        let mut scene = Scene::new();
        let quad = scene.add_mesh(mesh::plane(40.0));
        scene.add_instance(
            Instance::new(quad, Vec3::new(0.0, 1.0, -3.0))
                .with_rotation(upright)
                .with_material(Material::new([4.0, 0.02, 0.02])),
        );
        scene.add_instance(
            Instance::new(quad, Vec3::new(0.0, 1.0, 3.0))
                .with_rotation(upright)
                .with_material(Material::new([0.02, 4.0, 0.02])),
        );
        let mut camera = Camera::default();
        camera.yaw = 0.0;
        camera.pitch = 0.0;
        camera.distance = 6.0;
        camera.target = Vec3::new(0.0, 1.0, 0.0);
        let frame = render(&scene, &camera, Settings {
            width: 32,
            height: 32,
            sampling: 1,
            threads: 1,
            shadows: false,
            exposure: 1.0,
            ambient_occlusion: 0,
            bloom: 0.0,
        });
        let centre = frame.pixel(16, 16);
        assert!(
            centre[1] > centre[0],
            "nearer green quad must win the depth test: {centre:?}"
        );
    }

    #[test]
    fn shadows_darken_the_ground_under_the_box() {
        let scene = ground_and_box();
        let mut camera = Camera::default();
        camera.yaw = 0.35;
        camera.pitch = 0.75;
        camera.distance = 9.0;
        camera.target = Vec3::new(0.0, 0.5, 0.0);
        let settings = Settings {
            width: 96,
            height: 96,
            sampling: 1,
            threads: 1,
            shadows: true,
            exposure: 1.0,
            ambient_occlusion: 0,
            bloom: 0.0,
        };
        let shaded = render(&scene, &camera, settings);
        let lit = render(&scene, &camera, Settings {
            shadows: false,
            ..settings
        });

        let total = |frame: &Frame| {
            let mut sum = 0.0_f32;
            for y in 0..frame.height {
                for x in 0..frame.width {
                    sum += frame.luminance(x, y);
                }
            }
            sum
        };
        let shaded_total = total(&shaded);
        let lit_total = total(&lit);
        assert!(
            shaded_total < lit_total,
            "shadow rays must remove light: {shaded_total} vs {lit_total}"
        );

        let mut darkest = 1.0_f32;
        let mut brightest = 0.0_f32;
        for y in 0..shaded.height {
            for x in 0..shaded.width {
                let luminance = shaded.luminance(x, y);
                darkest = darkest.min(luminance);
                brightest = brightest.max(luminance);
            }
        }
        assert!(brightest > darkest + 0.05, "expected contrast in the frame");
    }

    #[test]
    fn worker_bands_are_deterministic() {
        let scene = ground_and_box();
        let settings = Settings {
            width: 64,
            height: 40,
            sampling: 2,
            threads: 1,
            shadows: true,
            exposure: 1.15,
            ambient_occlusion: 4,
            bloom: 0.0,
        };
        let single = render(&scene, &camera(), settings);
        let parallel = render(&scene, &camera(), Settings {
            threads: 4,
            ..settings
        });
        assert_eq!(single.pixels, parallel.pixels);
    }

    #[test]
    fn supersampling_resolves_to_the_requested_size() {
        let scene = ground_and_box();
        let frame = render(&scene, &camera(), Settings {
            width: 40,
            height: 24,
            sampling: 3,
            threads: 2,
            shadows: false,
            exposure: 1.0,
            ambient_occlusion: 0,
            bloom: 0.0,
        });
        assert_eq!(frame.pixels.len(), 40 * 24 * 4);
    }

    #[test]
    fn shadows_follow_the_silhouette_not_the_bounding_box() {
        let mut scene = Scene::new();
        let ball = scene.add_mesh(mesh::sphere(1.0, 32, 24));
        scene.add_instance(Instance::new(ball, Vec3::new(0.0, 3.0, 0.0)));
        let occluders = Occluders::new(&scene.instances, &scene.meshes);
        let up = Vec3::new(0.0, 1.0, 0.0);
        assert!(occluders.occluded(Vec3::new(0.0, 0.0, 0.0), up, f32::INFINITY));
        // Inside the sphere's bounding box but outside the sphere itself.
        assert!(!occluders.occluded(Vec3::new(0.9, 0.0, 0.9), up, f32::INFINITY));
        // Nothing within reach.
        assert!(!occluders.occluded(Vec3::new(0.0, 0.0, 0.0), up, 1.5));
    }

    #[test]
    fn occluders_respect_scale_and_rotation() {
        let mut scene = Scene::new();
        let cube = scene.add_mesh(mesh::box_mesh());
        let quarter = std::f32::consts::FRAC_1_SQRT_2;
        // A long bar along X, turned a quarter turn to lie along Z.
        scene.add_instance(
            Instance::new(cube, Vec3::new(0.0, 2.0, 0.0))
                .with_scale(Vec3::new(6.0, 0.5, 0.5))
                .with_rotation([0.0, quarter, 0.0, quarter]),
        );
        let occluders = Occluders::new(&scene.instances, &scene.meshes);
        let up = Vec3::new(0.0, 1.0, 0.0);
        assert!(occluders.occluded(Vec3::new(0.0, 0.0, 2.5), up, f32::INFINITY));
        assert!(!occluders.occluded(Vec3::new(2.5, 0.0, 0.0), up, f32::INFINITY));
    }

    #[test]
    fn ambient_occlusion_darkens_contact_areas() {
        let scene = ground_and_box();
        let occluders = Occluders::new(&scene.instances, &scene.meshes);
        let up = Vec3::new(0.0, 1.0, 0.0);
        let near = ambient_visibility(Vec3::new(0.6, 0.0, 0.0), up, &occluders, 16, 0.0);
        let open = ambient_visibility(Vec3::new(5.0, 0.0, 0.0), up, &occluders, 16, 0.0);
        assert!(near < open, "{near} should be darker than {open}");
        assert_eq!(open, 1.0);
    }

    #[test]
    fn metals_tint_highlights_and_stay_lit_by_the_sky() {
        let light = Light::default();
        let up = Vec3::new(0.0, 1.0, 0.0);
        let eye = light.direction.scale(4.0);
        let gold = Material::new([1.0, 0.7, 0.3]).with_metallic(1.0);
        let lit = shade(Vec3::new(0.0, 0.0, 0.0), up, gold, &light, eye, 1.0);
        assert!(lit[0] > lit[2], "a metal reflects in its own colour: {lit:?}");
        let shadowed = shade(Vec3::new(0.0, 0.0, 0.0), up, gold, &light, eye, 0.0);
        assert!(shadowed[0] > 0.05, "a shadowed metal must not be black");
    }

    #[test]
    fn presets_spend_their_ray_budget_where_it_shows() {
        // Captures can afford occlusion; play mode cannot, and says so.
        assert!(Settings::high_quality(64, 36).ambient_occlusion > 0);
        assert_eq!(Settings::realtime(64, 36).ambient_occlusion, 0);
        assert!(Settings::default().ambient_occlusion > 0);
        assert!(Settings::default().shadows);
        assert!(Settings::high_quality(64, 36).bloom > Settings::realtime(64, 36).bloom);
    }

    #[test]
    fn tent_resolve_keeps_a_constant_field_constant() {
        // Every supersample holds the same value, so filtering must not change it.
        let width = 8;
        let height = 4;
        let sampling = 3;
        let source = vec![0.4f32; width * sampling * height * sampling * 3];
        let resolved = resolve_tent(&source, width * sampling, height * sampling, sampling, width, height);
        assert_eq!(resolved.len(), width * height * 3);
        assert!(resolved.iter().all(|value| (*value - 0.4).abs() < 1e-6));
    }

    #[test]
    fn tent_resolve_smooths_a_hard_edge() {
        // Left half black, right half white: the resolved seam must be a ramp,
        // not a step, which is exactly what stops a lit edge from stair-stepping.
        let width = 4;
        let height = 1;
        let sampling = 2;
        let mut source = vec![0.0f32; width * sampling * height * sampling * 3];
        for y in 0..sampling {
            for x in 0..width * sampling {
                if x >= width * sampling / 2 {
                    let offset = (y * width * sampling + x) * 3;
                    source[offset..offset + 3].fill(1.0);
                }
            }
        }
        let resolved = resolve_tent(&source, width * sampling, height * sampling, sampling, width, height);
        assert!(resolved[0] < resolved[(width - 1) * 3]);
        assert!(resolved.iter().all(|value| (0.0..=1.0).contains(value)));
    }

    #[test]
    fn bloom_adds_glare_around_bright_surfaces_only() {
        // One bright pixel region in a dark field.
        let width = 32;
        let height = 16;
        let mut linear = vec![0.02f32; width * height * 3];
        for y in 0..height {
            for x in 14..18 {
                let offset = (y * width + x) * 3;
                linear[offset..offset + 3].fill(8.0);
            }
        }
        let glow = bloom(&linear, width, height, 0.6);
        // Next to the highlight, real energy arrives.
        let beside = (8 * width + 8) * 3;
        assert!(glow[beside] > linear[beside] * 1.05, "{:?} vs {:?}", glow[beside], linear[beside]);
        // The glow concentrates: a far corner gets far less than a near pixel, even
        // though the widest octave does reach it.
        let corner = 0;
        assert!(glow[corner] > 0.0);
        assert!(glow[corner] < glow[beside] * 0.5, "{:?} vs {:?}", glow[corner], glow[beside]);
        // And the highlight itself only grows.
        let centre = (8 * width + 16) * 3;
        assert!(glow[centre] >= linear[centre]);
    }

    #[test]
    fn tone_mapping_is_monotonic() {
        let mut previous = 0u8;
        for step in 0..40 {
            let value = step as f32 * 0.2;
            let mapped = tonemap([value, value, value], 1.0)[0];
            assert!(mapped >= previous, "tonemap must not go backwards");
            previous = mapped;
        }
        assert_eq!(tonemap([0.0, 0.0, 0.0], 1.0)[0], 0);
        assert_eq!(tonemap([100.0, 100.0, 100.0], 1.0)[0], 255);
    }

    #[test]
    fn shaded_surfaces_respond_to_light_direction() {
        let light = Light::default();
        let eye = Vec3::new(0.0, 2.0, 4.0);
        let material = Material::new([0.8, 0.8, 0.8]);
        let facing = shade(
            Vec3::new(0.0, 0.0, 0.0),
            Vec3::new(0.0, 1.0, 0.0),
            material,
            &light,
            eye,
            1.0,
        );
        let away = shade(
            Vec3::new(0.0, 0.0, 0.0),
            Vec3::new(0.0, -1.0, 0.0),
            material,
            &light,
            eye,
            1.0,
        );
        assert!(facing[1] > away[1], "lit side must be brighter");
        let shadowed = shade(
            Vec3::new(0.0, 0.0, 0.0),
            Vec3::new(0.0, 1.0, 0.0),
            material,
            &light,
            eye,
            0.0,
        );
        assert!(shadowed[1] < facing[1], "shadow term must darken");
    }

    #[test]
    fn png_capture_is_well_formed() {
        let frame = Frame {
            width: 2,
            height: 2,
            pixels: vec![255; 2 * 2 * 4],
            triangles: 0,
        };
        let png = frame.to_png().unwrap();
        assert_eq!(&png[..8], &[0x89, b'P', b'N', b'G', 0x0d, 0x0a, 0x1a, 0x0a]);
        assert_eq!(&png[12..16], b"IHDR");
        assert_eq!(u32::from_be_bytes([png[16], png[17], png[18], png[19]]), 2);
        assert_eq!(u32::from_be_bytes([png[20], png[21], png[22], png[23]]), 2);
        let tail = &png[png.len() - 8..];
        assert_eq!(&tail[..4], b"IEND");
        // The IEND chunk is empty, so its CRC is the well-known constant.
        assert_eq!(
            u32::from_be_bytes([tail[4], tail[5], tail[6], tail[7]]),
            0xae42_6082
        );

        let path = std::env::temp_dir().join(format!("neon-render-{}.png", std::process::id()));
        frame.save_png(&path).unwrap();
        let written = std::fs::metadata(&path).unwrap().len();
        assert!(written > 8);
        let _ = std::fs::remove_file(&path);
    }

    #[test]
    fn near_plane_clipping_keeps_the_visible_part() {
        let behind = (
            Vec3::new(0.0, 0.0, -1.0),
            Vec3::new(0.0, 1.0, 0.0),
            [0.0, 0.0],
        );
        let ahead = (
            Vec3::new(0.0, 1.0, 2.0),
            Vec3::new(0.0, 1.0, 0.0),
            [0.0, 0.0],
        );
        let third = (
            Vec3::new(1.0, 1.0, 2.0),
            Vec3::new(0.0, 1.0, 0.0),
            [0.0, 0.0],
        );
        let clipped = clip_near(&[behind, ahead, third]);
        assert!(clipped.len() >= 3);
        assert!(clipped.iter().all(|(position, _, _)| position.z >= NEAR_PLANE - 1e-6));
    }
}
