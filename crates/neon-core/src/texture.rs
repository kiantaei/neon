//! Colour textures for imported models: PNG or JPEG bytes decoded into a small
//! mip chain and sampled with bilinear filtering.

use std::sync::OnceLock;

/// Images bigger than this on a side are refused before any pixel is decoded.
const MAX_SOURCE_SIDE: usize = 8192;
/// Larger images are reduced to this, which keeps memory in check.
const MAX_SIDE: usize = 1024;

#[derive(Clone, PartialEq)]
struct Level {
    width: usize,
    height: usize,
    pixels: Vec<[u8; 3]>,
}

impl Level {
    /// Averages each 2x2 block.
    fn halved(&self) -> Level {
        let width = (self.width / 2).max(1);
        let height = (self.height / 2).max(1);
        let mut pixels = Vec::with_capacity(width * height);
        for y in 0..height {
            for x in 0..width {
                let mut total = [0u32; 3];
                for (dx, dy) in [(0, 0), (1, 0), (0, 1), (1, 1)] {
                    let sx = (x * 2 + dx).min(self.width - 1);
                    let sy = (y * 2 + dy).min(self.height - 1);
                    for (sum, value) in total.iter_mut().zip(self.pixels[sy * self.width + sx]) {
                        *sum += u32::from(value);
                    }
                }
                pixels.push(total.map(|sum| ((sum + 2) / 4) as u8));
            }
        }
        Level {
            width,
            height,
            pixels,
        }
    }
}

/// A decoded sRGB colour image with its smaller versions.
#[derive(Clone, PartialEq)]
pub struct Texture {
    levels: Vec<Level>,
}

impl std::fmt::Debug for Texture {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        let (width, height) = self.size();
        write!(f, "Texture({width}x{height})")
    }
}

impl Texture {
    /// Builds a texture from `width * height` RGB pixels.
    pub fn new(width: usize, height: usize, pixels: Vec<[u8; 3]>) -> Result<Self, String> {
        if width == 0 || height == 0 || width.checked_mul(height) != Some(pixels.len()) {
            return Err("texture size does not match its pixels".into());
        }
        let mut level = Level {
            width,
            height,
            pixels,
        };
        while level.width.max(level.height) > MAX_SIDE {
            level = level.halved();
        }
        let mut levels = vec![level];
        while let Some(last) = levels.last().filter(|l| l.width.max(l.height) > 1) {
            levels.push(last.halved());
        }
        Ok(Self { levels })
    }

    /// Decodes a PNG or JPEG file held in memory.
    pub fn decode(bytes: &[u8]) -> Result<Self, String> {
        if bytes.starts_with(b"\x89PNG") {
            decode_png(bytes)
        } else if bytes.starts_with(&[0xff, 0xd8]) {
            decode_jpeg(bytes)
        } else {
            Err("texture is neither PNG nor JPEG".into())
        }
    }

    /// Width and height of the largest level.
    pub fn size(&self) -> (usize, usize) {
        (self.levels[0].width, self.levels[0].height)
    }

    /// Linear colour at `uv`, repeating outside `0..1`. `lod` is the mip level:
    /// `0` is full size and each step up halves it.
    pub fn sample(&self, uv: [f32; 2], lod: f32) -> [f32; 3] {
        let level = &self.levels[(lod.max(0.0).round() as usize).min(self.levels.len() - 1)];
        let (w, h) = (level.width as isize, level.height as isize);
        let wrap = |v: f32| if v.is_finite() { v - v.floor() } else { 0.0 };
        let x = wrap(uv[0]) * w as f32 - 0.5;
        let y = wrap(uv[1]) * h as f32 - 0.5;
        let (x0, y0) = (x.floor(), y.floor());
        let (tx, ty) = (x - x0, y - y0);
        let table = linear_table();
        let at = |dx: isize, dy: isize| {
            let px = (x0 as isize + dx).rem_euclid(w) as usize;
            let py = (y0 as isize + dy).rem_euclid(h) as usize;
            level.pixels[py * level.width + px].map(|byte| table[byte as usize])
        };
        let (a, b, c, d) = (at(0, 0), at(1, 0), at(0, 1), at(1, 1));
        std::array::from_fn(|i| {
            let top = a[i] + (b[i] - a[i]) * tx;
            let bottom = c[i] + (d[i] - c[i]) * tx;
            top + (bottom - top) * ty
        })
    }
}

fn linear_table() -> &'static [f32; 256] {
    static TABLE: OnceLock<[f32; 256]> = OnceLock::new();
    TABLE.get_or_init(|| {
        std::array::from_fn(|byte| {
            let c = byte as f32 / 255.0;
            if c <= 0.040_45 {
                c / 12.92
            } else {
                ((c + 0.055) / 1.055).powf(2.4)
            }
        })
    })
}

fn check_size(width: usize, height: usize) -> Result<(), String> {
    if width == 0 || height == 0 || width > MAX_SOURCE_SIDE || height > MAX_SOURCE_SIDE {
        return Err(format!("texture size {width}x{height} is not supported"));
    }
    Ok(())
}

fn target_size(mut width: usize, mut height: usize) -> (usize, usize) {
    while width.max(height) > MAX_SIDE {
        width = (width / 2).max(1);
        height = (height / 2).max(1);
    }
    (width, height)
}

struct Downsampler {
    src_w: usize,
    src_h: usize,
    dst_w: usize,
    dst_h: usize,
    accum: Vec<[u32; 4]>,
}

impl Downsampler {
    fn new(src_w: usize, src_h: usize, dst_w: usize, dst_h: usize) -> Self {
        Self {
            src_w,
            src_h,
            dst_w,
            dst_h,
            accum: vec![[0; 4]; dst_w * dst_h],
        }
    }

    fn push_row(&mut self, y: usize, row: &[u8], step: usize) {
        let dy = ((y * self.dst_h) / self.src_h).min(self.dst_h - 1);
        let out_row = dy * self.dst_w;
        for x in 0..self.src_w {
            let dx = ((x * self.dst_w) / self.src_w).min(self.dst_w - 1);
            let p = &row[x * step..(x + 1) * step];
            let slot = &mut self.accum[out_row + dx];
            if step < 3 {
                let v = u32::from(p[0]);
                slot[0] += v;
                slot[1] += v;
                slot[2] += v;
            } else {
                slot[0] += u32::from(p[0]);
                slot[1] += u32::from(p[1]);
                slot[2] += u32::from(p[2]);
            }
            slot[3] += 1;
        }
    }

    fn finish(self) -> Vec<[u8; 3]> {
        self.accum
            .into_iter()
            .map(|s| {
                if s[3] == 0 {
                    [0; 3]
                } else {
                    let n = s[3];
                    let half = n / 2;
                    [
                        ((s[0] + half) / n) as u8,
                        ((s[1] + half) / n) as u8,
                        ((s[2] + half) / n) as u8,
                    ]
                }
            })
            .collect()
    }
}

fn decode_png(bytes: &[u8]) -> Result<Texture, String> {
    let mut decoder = png::Decoder::new(std::io::Cursor::new(bytes));
    decoder.set_transformations(png::Transformations::normalize_to_color8());
    let mut reader = decoder.read_info().map_err(|e| e.to_string())?;
    let (width, height) = (
        reader.info().width as usize,
        reader.info().height as usize,
    );
    check_size(width, height)?;
    let (dst_w, dst_h) = target_size(width, height);
    let color_type = reader.output_color_type().0;
    let step = match color_type {
        png::ColorType::Grayscale => 1,
        png::ColorType::GrayscaleAlpha => 2,
        png::ColorType::Rgb => 3,
        png::ColorType::Rgba => 4,
        png::ColorType::Indexed => return Err("indexed PNG was not expanded".into()),
    };
    if !reader.info().interlaced {
        if (dst_w, dst_h) == (width, height) {
            let mut pixels = Vec::with_capacity(width * height);
            while let Some(row) = reader.next_row().map_err(|e| e.to_string())? {
                for p in row.data().chunks_exact(step) {
                    pixels.push(if step < 3 {
                        [p[0]; 3]
                    } else {
                        [p[0], p[1], p[2]]
                    });
                }
            }
            if pixels.len() != width * height {
                return Err("PNG ended before all rows were decoded".into());
            }
            return Texture::new(width, height, pixels);
        }
        let mut downsampler = Downsampler::new(width, height, dst_w, dst_h);
        let mut y = 0usize;
        while let Some(row) = reader.next_row().map_err(|e| e.to_string())? {
            if y >= height {
                break;
            }
            downsampler.push_row(y, row.data(), step);
            y += 1;
        }
        if y != height {
            return Err("PNG ended before all rows were decoded".into());
        }
        return Texture::new(dst_w, dst_h, downsampler.finish());
    }
    let mut data = vec![0; reader.output_buffer_size()];
    let frame = reader.next_frame(&mut data).map_err(|e| e.to_string())?;
    let step = match frame.color_type {
        png::ColorType::Grayscale => 1,
        png::ColorType::GrayscaleAlpha => 2,
        png::ColorType::Rgb => 3,
        png::ColorType::Rgba => 4,
        png::ColorType::Indexed => return Err("indexed PNG was not expanded".into()),
    };
    if (dst_w, dst_h) != (width, height) {
        let mut downsampler = Downsampler::new(width, height, dst_w, dst_h);
        let stride = width * step;
        for y in 0..height {
            let start = y * stride;
            downsampler.push_row(y, &data[start..start + stride], step);
        }
        drop(data);
        return Texture::new(dst_w, dst_h, downsampler.finish());
    }
    let pixels = data[..frame.buffer_size()]
        .chunks_exact(step)
        .map(|p| {
            if step < 3 {
                [p[0]; 3]
            } else {
                [p[0], p[1], p[2]]
            }
        })
        .collect();
    Texture::new(width, height, pixels)
}

fn decode_jpeg(bytes: &[u8]) -> Result<Texture, String> {
    use zune_jpeg::zune_core::{colorspace::ColorSpace, options::DecoderOptions};
    let options = DecoderOptions::default().jpeg_set_out_colorspace(ColorSpace::RGB);
    let mut decoder = zune_jpeg::JpegDecoder::new_with_options(bytes, options);
    decoder.decode_headers().map_err(|e| format!("{e:?}"))?;
    let (width, height) = decoder.dimensions().ok_or("JPEG has no size")?;
    let (width, height) = (width as usize, height as usize);
    check_size(width, height)?;
    let data = decoder.decode().map_err(|e| format!("{e:?}"))?;
    let (dst_w, dst_h) = target_size(width, height);
    if (dst_w, dst_h) != (width, height) {
        let mut downsampler = Downsampler::new(width, height, dst_w, dst_h);
        let stride = width * 3;
        for y in 0..height {
            let start = y * stride;
            downsampler.push_row(y, &data[start..start + stride], 3);
        }
        drop(data);
        return Texture::new(dst_w, dst_h, downsampler.finish());
    }
    let pixels = data.chunks_exact(3).map(|p| [p[0], p[1], p[2]]).collect();
    Texture::new(width, height, pixels)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn samples_texels_wraps_and_uses_smaller_levels() {
        let (black, white) = ([0u8; 3], [255u8; 3]);
        let texture = Texture::new(2, 2, vec![white, black, black, white]).unwrap();
        assert_eq!(texture.sample([0.25, 0.25], 0.0), [1.0; 3]);
        assert_eq!(texture.sample([0.75, 0.25], 0.0), [0.0; 3]);
        assert_eq!(texture.sample([-0.75, 1.25], 0.0), [1.0; 3]);
        let grey = texture.sample([0.25, 0.25], 9.0)[0];
        assert!(grey > 0.1 && grey < 0.9);
    }

    #[test]
    fn png_round_trips_and_junk_is_refused() {
        let mut bytes = Vec::new();
        {
            let mut encoder = png::Encoder::new(&mut bytes, 2, 1);
            encoder.set_color(png::ColorType::Rgba);
            encoder.set_depth(png::BitDepth::Eight);
            let mut writer = encoder.write_header().unwrap();
            writer
                .write_image_data(&[255, 0, 0, 255, 0, 0, 255, 255])
                .unwrap();
        }
        let texture = Texture::decode(&bytes).unwrap();
        assert_eq!(texture.size(), (2, 1));
        assert_eq!(texture.sample([0.25, 0.5], 0.0), [1.0, 0.0, 0.0]);
        assert!(Texture::decode(b"not an image").is_err());
        assert!(Texture::decode(&bytes[..20]).is_err());
        assert!(Texture::new(3, 3, vec![[0; 3]]).is_err());
    }

    #[test]
    fn streams_oversized_and_indexed_pngs() {
        // Oversized width (2048x2) must stream directly down to MAX_SIDE (1024x1).
        let mut big = Vec::new();
        {
            let mut encoder = png::Encoder::new(&mut big, 2048, 2);
            encoder.set_color(png::ColorType::Rgb);
            encoder.set_depth(png::BitDepth::Eight);
            let mut writer = encoder.write_header().unwrap();
            writer.write_image_data(&vec![180u8; 2048 * 2 * 3]).unwrap();
        }
        let tex = Texture::decode(&big).unwrap();
        assert_eq!(tex.size(), (1024, 1));
        let s = tex.sample([0.5, 0.5], 0.0);
        assert!(s[0] > 0.4 && s[0] < 0.5 && s[1] > 0.4 && s[1] < 0.5);

        // Indexed PNG must expand using output_color_type(), not header Indexed.
        let mut indexed = Vec::new();
        {
            let mut encoder = png::Encoder::new(&mut indexed, 2, 1);
            encoder.set_color(png::ColorType::Indexed);
            encoder.set_depth(png::BitDepth::Eight);
            encoder.set_palette(vec![255, 0, 0, 0, 255, 0]);
            let mut writer = encoder.write_header().unwrap();
            writer.write_image_data(&[0, 1]).unwrap();
        }
        let itex = Texture::decode(&indexed).unwrap();
        assert_eq!(itex.size(), (2, 1));
        assert_eq!(itex.sample([0.25, 0.5], 0.0), [1.0, 0.0, 0.0]);
        assert_eq!(itex.sample([0.75, 0.5], 0.0), [0.0, 1.0, 0.0]);
    }
}
