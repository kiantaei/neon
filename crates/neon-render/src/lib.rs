//! The NEON showcase renderer — a sample scene, a CLI and a shared library.
//!
//! Everything in here is drawn by `neon-core`'s own renderer: the same code the
//! IDE viewport, the modeler preview and the MCP `game_preview` tool use. There
//! is no pre-rendered asset, no downloaded image and no external tool in the
//! path — [`render_showcase`] builds a scene from the procedural meshes in
//! `neon_core::mesh`, shades it with the GGX/ray-traced pipeline in
//! `neon_core::render` and writes a PNG.
//!
//! The crate is also a shared library on purpose (`crate-type = ["rlib",
//! "cdylib"]`): the C ABI at the bottom of this file lets the C++ engine, tools
//! and plugins load one `libneon_render.so` / `neon_render.dll` instead of each
//! linking a private copy of the renderer. Splitting a renderer into a shared
//! library does not make a frame faster by itself — the frame costs what the
//! shading costs — it makes the *build* cheaper, the binaries smaller and the
//! engine able to share one instance of the renderer with the IDE.

use std::ffi::{CStr, CString};
use std::os::raw::c_char;
use std::path::Path;
use std::time::Instant;

use neon_core::mesh;
use neon_core::render::{self, Frame, Instance, Light, Material, Scene, Settings};
use neon_core::viewport::{Camera, Vec3};

/// The scene the showcase image is made of.
///
/// A studio corner: a matte floor, a stepped plinth, a roughness ladder of
/// painted spheres next to gold metal ones, a torus, a chrome cylinder, two
/// neon emissive bars (which is what the bloom pass is for) and three floating
/// glow orbs.
pub fn showcase_scene() -> Scene {
    let mut scene = Scene::new();
    // Late-afternoon studio light: a warm low sun, a deep blue sky and a floor
    // dark enough that the lit spheres carry the frame.
    scene.light = Light {
        direction: Vec3::new(-0.48, 0.60, 0.40).normalized(),
        color: [1.0, 0.90, 0.76],
        intensity: 3.2,
        ambient: [0.05, 0.07, 0.11],
        sky_top: [0.03, 0.07, 0.16],
        sky_bottom: [0.13, 0.19, 0.29],
        fog: [0.06, 0.08, 0.12],
        fog_density: 0.0065,
        shadow_samples: 6,
    };

    let floor = scene.add_mesh(mesh::plane(40.0));
    let sphere = scene.add_mesh(mesh::sphere(0.6, 40, 28));
    let small_sphere = scene.add_mesh(mesh::sphere(0.22, 28, 20));
    let torus = scene.add_mesh(mesh::torus(0.85, 0.26, 44, 22));
    let cube = scene.add_mesh(mesh::box_mesh());
    let cylinder = scene.add_mesh(mesh::cylinder(0.42, 1.6, 32));
    let plinth = scene.add_mesh(mesh::box_mesh());

    // Floor: dark, faintly glossy, so the spheres sit in a pool of light.
    scene.add_instance(
        Instance::new(floor, Vec3::new(0.0, 0.0, 0.0))
            .with_material(Material::new([0.075, 0.085, 0.105]).with_roughness(0.28)),
    );

    // Back wall: a dark canvas for the neon backdrop.
    scene.add_instance(
        Instance::new(plinth, Vec3::new(0.0, 6.0, -9.0))
            .with_scale(Vec3::new(64.0, 26.0, 0.4))
            .with_material(Material::new([0.035, 0.040, 0.055]).with_roughness(0.8)),
    );

    // Stepped stage: a wide lower slab and a narrower upper one.
    scene.add_instance(
        Instance::new(plinth, Vec3::new(0.0, 0.14, -0.4))
            .with_scale(Vec3::new(9.4, 0.28, 5.6))
            .with_material(Material::new([0.17, 0.18, 0.21]).with_roughness(0.42)),
    );
    scene.add_instance(
        Instance::new(plinth, Vec3::new(0.0, 0.42, -2.8))
            .with_scale(Vec3::new(7.6, 0.28, 2.6))
            .with_material(Material::new([0.13, 0.14, 0.17]).with_roughness(0.38)),
    );

    // Two vertical neon tubes on the wall, and a thin strip along the stage edge.
    for (x, color) in [(-4.6, [0.15, 0.95, 1.0]), (4.6, [1.0, 0.25, 0.75])] {
        scene.add_instance(
            Instance::new(cube, Vec3::new(x, 2.6, -8.6))
                .with_scale(Vec3::new(0.12, 4.2, 0.12))
                .with_material(Material::new(color).with_roughness(0.25).with_emissive(16.0)),
        );
    }
    scene.add_instance(
        Instance::new(cube, Vec3::new(0.0, 0.28, 2.34))
            .with_scale(Vec3::new(9.4, 0.05, 0.05))
            .with_material(
                Material::new([0.35, 0.85, 1.0])
                    .with_roughness(0.3)
                    .with_emissive(6.5),
            ),
    );

    // A roughness ladder of painted spheres: the highlight narrows to a point.
    let palette = [
        [0.86, 0.16, 0.14],
        [0.94, 0.42, 0.12],
        [0.92, 0.80, 0.22],
        [0.34, 0.72, 0.36],
        [0.20, 0.58, 0.90],
    ];
    for (index, color) in palette.iter().enumerate() {
        let roughness = 0.08 + index as f32 * 0.16;
        scene.add_instance(
            Instance::new(sphere, Vec3::new(-3.4 + index as f32 * 1.45, 0.88, 0.7))
                .with_material(Material::new(*color).with_roughness(roughness)),
        );
    }

    // Gold and copper metals: F0 comes from the base colour, so they tint.
    for (index, roughness) in [0.10, 0.22, 0.34].iter().enumerate() {
        let color = if index < 2 { [1.0, 0.76, 0.30] } else { [0.95, 0.52, 0.34] };
        scene.add_instance(
            Instance::new(sphere, Vec3::new(-2.4 + index as f32 * 1.9, 0.88, -1.7))
                .with_material(
                    Material::new(color)
                        .with_roughness(*roughness)
                        .with_metallic(1.0),
                ),
        );
    }

    // Chrome cylinder on the left, teal metal torus standing on the right.
    scene.add_instance(
        Instance::new(cylinder, Vec3::new(-4.0, 1.05, -0.6))
            .with_scale(Vec3::new(1.5, 1.15, 1.5))
            .with_material(
                Material::new([0.92, 0.94, 0.97])
                    .with_roughness(0.08)
                    .with_metallic(1.0),
            ),
    );
    scene.add_instance(
        Instance::new(torus, Vec3::new(3.5, 1.45, -2.1))
            .with_rotation([0.7071, 0.0, 0.0, 0.7071])
            .with_material(
                Material::new([0.10, 0.82, 0.78])
                    .with_roughness(0.16)
                    .with_metallic(0.95),
            ),
    );

    // Floating glow orbs: emissive HDR, so they bloom into the haze.
    for (index, (x, y, z)) in [
        (-2.4, 2.5, -0.6),
        (0.6, 2.9, -1.4),
        (2.2, 2.2, -0.2),
    ]
    .iter()
    .enumerate()
    {
        let color = if index == 1 { [1.0, 0.62, 0.22] } else { [0.25, 0.9, 1.0] };
        scene.add_instance(
            Instance::new(small_sphere, Vec3::new(*x, *y, *z))
                .with_material(Material::new(color).with_roughness(0.2).with_emissive(12.0)),
        );
    }

    scene
}

/// The camera the showcase image is taken from.
pub fn showcase_camera() -> Camera {
    let mut camera = Camera::default();
    camera.target = Vec3::new(0.0, 0.95, -1.4);
    camera.yaw = 0.36;
    camera.pitch = 0.26;
    camera.distance = 11.0;
    camera
}

/// Settings used for the sample image: maximum quality, not a playable frame.
pub fn showcase_settings(width: usize, height: usize) -> Settings {
    let mut settings = Settings::high_quality(width, height);
    settings.ambient_occlusion = 6;
    settings.bloom = 0.85;
    settings.exposure = 0.85;
    settings
}

/// Renders the showcase and returns the frame, without touching the disk.
pub fn render_showcase_frame(width: usize, height: usize) -> Frame {
    render::render(
        &showcase_scene(),
        &showcase_camera(),
        showcase_settings(width, height),
    )
}

/// Renders the showcase to a PNG and returns a one-line report.
pub fn render_showcase(path: &Path, width: usize, height: usize) -> Result<String, String> {
    let started = Instant::now();
    let scene = showcase_scene();
    let settings = showcase_settings(width, height);
    let frame = render::render(&scene, &showcase_camera(), settings);
    if let Some(parent) = path.parent() {
        std::fs::create_dir_all(parent)
            .map_err(|error| format!("cannot create {}: {error}", parent.display()))?;
    }
    frame
        .save_png(path)
        .map_err(|error| format!("cannot write {}: {error}", path.display()))?;
    Ok(format!(
        "rendered {} ({}x{}, {} triangles, {} AO rays, bloom {}) in {} ms",
        path.display(),
        frame.width,
        frame.height,
        frame.triangles,
        settings.ambient_occlusion,
        settings.bloom,
        started.elapsed().as_millis()
    ))
}

// -- shared library (C ABI) -------------------------------------------------

/// ABI version of the exported functions; bump it when a signature changes.
pub const ABI_VERSION: u32 = 1;

/// Result codes returned by the C ABI.
pub const OK: i32 = 0;
/// The path pointer was null.
pub const ERR_NULL_PATH: i32 = -1;
/// The path was not valid UTF-8.
pub const ERR_PATH: i32 = -2;
/// Rendering or writing the PNG failed.
pub const ERR_RENDER: i32 = -3;

/// ABI version, so a loader can refuse a library it does not understand.
#[no_mangle]
pub extern "C" fn neon_render_abi_version() -> u32 {
    ABI_VERSION
}

/// Renders the showcase scene to `path` as a PNG.
///
/// Returns [`OK`] or one of the `ERR_*` codes. `width` and `height` are clamped
/// to `64..=4096` so a bad caller cannot ask for an unbounded allocation.
///
/// # Safety
///
/// `path` must be a null-terminated C string that stays valid for the call.
#[no_mangle]
pub unsafe extern "C" fn neon_render_showcase(path: *const c_char, width: u32, height: u32) -> i32 {
    if path.is_null() {
        return ERR_NULL_PATH;
    }
    let Ok(text) = CStr::from_ptr(path).to_str() else {
        return ERR_PATH;
    };
    let width = (width as usize).clamp(64, 4096);
    let height = (height as usize).clamp(36, 4096);
    match render_showcase(Path::new(text), width, height) {
        Ok(_) => OK,
        Err(_) => ERR_RENDER,
    }
}

/// A static message for a result code, for logging from C or C++.
#[no_mangle]
pub extern "C" fn neon_render_message(code: i32) -> *const c_char {
    let text: &'static [u8] = match code {
        OK => b"ok\0",
        ERR_NULL_PATH => b"null path\0",
        ERR_PATH => b"path is not valid UTF-8\0",
        ERR_RENDER => b"render or write failed\0",
        _ => b"unknown code\0",
    };
    text.as_ptr() as *const c_char
}

/// Renders the showcase through a caller-supplied path, for the Rust side.
pub fn render_showcase_c(path: &str, width: usize, height: usize) -> i32 {
    // A small convenience wrapper so the tests exercise the same code path the
    // C ABI uses (including the CString conversion), not a parallel one.
    let Ok(text) = CString::new(path) else {
        return ERR_PATH;
    };
    let width = (width as u32).clamp(64, 4096);
    let height = (height as u32).clamp(36, 4096);
    // SAFETY: `text` is a valid NUL-terminated string alive for the call.
    unsafe { neon_render_showcase(text.as_ptr(), width, height) }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn scratch(label: &str) -> std::path::PathBuf {
        let root = std::env::temp_dir().join(format!(
            "neon-showcase-{label}-{}-{:?}",
            std::process::id(),
            std::thread::current().id()
        ));
        let _ = std::fs::remove_dir_all(&root);
        root
    }

    #[test]
    fn the_showcase_scene_is_substantial() {
        let scene = showcase_scene();
        assert!(scene.meshes.len() >= 7);
        assert!(scene.instances.len() >= 15);
        assert!(scene.triangle_count() > 5000, "{}", scene.triangle_count());
        // Both metals and emissives must be present, or the sample is not
        // showing off what the renderer can do.
        assert!(scene.instances.iter().any(|instance| instance.material.metallic > 0.9));
        assert!(scene.instances.iter().any(|instance| instance.material.emissive > 1.0));
    }

    #[test]
    fn the_camera_frames_the_whole_scene() {
        let camera = showcase_camera();
        assert!(camera.distance > 6.0);
        let eye = camera.eye();
        assert!(eye.y > 0.0, "the camera must look down at the studio");
        assert!(camera.eye().sub(camera.target).length() > 8.0);
    }

    #[test]
    fn rendering_writes_a_real_png() {
        let root = scratch("png");
        let path = root.join("showcase.png");
        let report = render_showcase(&path, 160, 90).expect("render");
        assert!(report.contains("160x90"), "{report}");
        let bytes = std::fs::read(&path).expect("png written");
        assert_eq!(&bytes[..8], &[0x89, b'P', b'N', b'G', 0x0d, 0x0a, 0x1a, 0x0a]);
        assert_eq!(&bytes[12..16], b"IHDR");
        assert!(bytes.len() > 4096, "a real render is not this small");
        let _ = std::fs::remove_dir_all(&root);
    }

    #[test]
    fn the_c_abi_reports_codes_instead_of_panicking() {
        assert_eq!(ABI_VERSION, 1);
        assert_eq!(unsafe { neon_render_showcase(std::ptr::null(), 64, 36) }, ERR_NULL_PATH);
        let root = scratch("abi");
        let path = root.join("abi.png");
        assert_eq!(
            render_showcase_c(&path.display().to_string(), 96, 54),
            OK
        );
        assert!(path.is_file());
        // Writing a PNG onto a directory path fails on every platform, unlike a
        // made-up absolute path, which Windows will happily create.
        let directory = scratch("abi-directory");
        std::fs::create_dir_all(&directory).expect("scratch directory");
        assert_eq!(
            render_showcase_c(&directory.display().to_string(), 96, 54),
            ERR_RENDER
        );
        let _ = std::fs::remove_dir_all(&directory);
        let message = neon_render_message(ERR_NULL_PATH);
        assert!(!message.is_null());
        // SAFETY: the message is a static, NUL-terminated string.
        let text = unsafe { CStr::from_ptr(message) }.to_str().unwrap();
        assert!(text.contains("null"));
        let _ = std::fs::remove_dir_all(&root);
    }

    #[test]
    fn the_quality_presets_are_the_showcase_ones() {
        let settings = showcase_settings(320, 180);
        assert_eq!(settings.sampling, 3);
        assert_eq!(settings.ambient_occlusion, 6);
        assert!(settings.bloom > 0.5);
        assert_eq!(settings.width, 320);
    }
}
