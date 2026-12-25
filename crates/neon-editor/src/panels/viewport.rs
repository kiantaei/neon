//! The scene viewport painter.
//!
//! The engine stays untouched: this is a CPU projection (see
//! [`neon_core::viewport`]) painted through GPUI's GPU canvas. Faces are filled
//! paths sorted far-to-near, the grid is stroked, and the sky is a real linear
//! gradient, which is what gives the viewport its "engine editor" look.

use gpui::{
    font, linear_color_stop, linear_gradient, point, px, rgb, size, App, Bounds, Hsla, PathBuilder,
    Pixels, Rgba, SharedString, TextAlign, TextRun, Window,
};
use neon_core::theme::{Theme, MONO_FAMILY};
use neon_core::viewport::{Face, GridLine};

/// Stable per-entity tints so the level stays readable while orbiting.
const TINTS: [u32; 8] = [
    0x3fe0ff, 0xff5ec8, 0xfacc15, 0x4ade80, 0x8b8bff, 0xffb26b, 0x67e8f9, 0xf472b6,
];

/// Everything the viewport painter needs for one frame.
pub struct ViewportPaint {
    /// Shaded, depth-sorted faces.
    pub faces: Vec<Face>,
    /// Ground grid lines.
    pub grid: Vec<GridLine>,
    /// Active palette.
    pub theme: Theme,
    /// Entity index to outline.
    pub selected: Option<usize>,
    /// Title shown in the top-left overlay.
    pub title: SharedString,
    /// Subtitle shown under the title.
    pub subtitle: SharedString,
    /// Keyboard hint shown in the bottom-left overlay.
    pub hint: SharedString,
    /// Whether "play" mode is active.
    pub playing: bool,
}

/// Paints the 3D viewport into `bounds`.
pub fn paint(bounds: Bounds<Pixels>, state: ViewportPaint, window: &mut Window, cx: &mut App) {
    let theme = state.theme;
    let horizon = bounds.top() + bounds.size.height * 0.60;

    // Sky: real gradient from the palette.
    let mut sky = PathBuilder::fill();
    sky.move_to(point(bounds.left(), bounds.top()));
    sky.line_to(point(bounds.right(), bounds.top()));
    sky.line_to(point(bounds.right(), horizon));
    sky.line_to(point(bounds.left(), horizon));
    sky.close();
    if let Ok(path) = sky.build() {
        window.paint_path(
            path,
            linear_gradient(
                90.0,
                linear_color_stop(rgb(theme.viewport_sky_top), 0.0),
                linear_color_stop(rgb(theme.viewport_sky_bottom), 0.62),
            ),
        );
    }

    // Ground plane.
    let mut ground = PathBuilder::fill();
    ground.move_to(point(bounds.left(), horizon));
    ground.line_to(point(bounds.right(), horizon));
    ground.line_to(point(bounds.right(), bounds.bottom()));
    ground.line_to(point(bounds.left(), bounds.bottom()));
    ground.close();
    if let Ok(path) = ground.build() {
        window.paint_path(
            path,
            linear_gradient(
                90.0,
                linear_color_stop(rgb(theme.viewport_sky_bottom).alpha(0.65), 0.0),
                linear_color_stop(rgb(theme.viewport_ground), 0.45),
            ),
        );
    }

    // Ground grid, with coloured world axes.
    for line in &state.grid {
        let width = if line.major { 1.2 } else { 0.7 };
        let mut builder = PathBuilder::stroke(px(width));
        builder.move_to(point(px(line.start[0]), px(line.start[1])));
        builder.line_to(point(px(line.end[0]), px(line.end[1])));
        if let Ok(path) = builder.build() {
            let colour = match line.axis {
                Some(0) => rgb(theme.viewport_axis_z).alpha(0.75),
                Some(1) => rgb(theme.viewport_axis_x).alpha(0.75),
                _ => rgb(theme.viewport_grid).alpha(if line.major { 0.55 } else { 0.22 }),
            };
            window.paint_path(path, colour);
        }
    }

    // Entity boxes, far to near.
    for face in &state.faces {
        let mut builder = PathBuilder::fill();
        builder.move_to(point(px(face.corners[0][0]), px(face.corners[0][1])));
        for corner in &face.corners[1..] {
            builder.line_to(point(px(corner[0]), px(corner[1])));
        }
        builder.close();
        if let Ok(path) = builder.build() {
            let base = TINTS[face.tint % TINTS.len()];
            window.paint_path(path, shade(base, face.shade, 0.94));
        }

        if state.selected == Some(face.entity) {
            let mut outline = PathBuilder::stroke(px(2.0));
            outline.move_to(point(px(face.corners[0][0]), px(face.corners[0][1])));
            for corner in &face.corners[1..] {
                outline.line_to(point(px(corner[0]), px(corner[1])));
            }
            outline.close();
            if let Ok(path) = outline.build() {
                window.paint_path(path, rgb(theme.accent));
            }
        }
    }

    // Overlays.
    let title_run = TextRun {
        len: state.title.len(),
        font: font(MONO_FAMILY),
        color: rgb(theme.text).into(),
        background_color: None,
        underline: None,
        strikethrough: None,
    };
    if !state.title.is_empty() {
        let shaped = window.text_system().shape_line(
            state.title.clone(),
            px(14.0),
            &[title_run],
            None,
        );
        let _ = shaped.paint(
            point(bounds.left() + px(16.0), bounds.top() + px(14.0)),
            px(18.0),
            TextAlign::Left,
            None,
            window,
            cx,
        );
    }

    let subtitle_run = TextRun {
        len: state.subtitle.len(),
        font: font(MONO_FAMILY),
        color: rgb(theme.text_muted).into(),
        background_color: None,
        underline: None,
        strikethrough: None,
    };
    if !state.subtitle.is_empty() {
        let shaped = window.text_system().shape_line(
            state.subtitle.clone(),
            px(11.5),
            &[subtitle_run],
            None,
        );
        let _ = shaped.paint(
            point(bounds.left() + px(16.0), bounds.top() + px(36.0)),
            px(16.0),
            TextAlign::Left,
            None,
            window,
            cx,
        );
    }

    let hint_run = TextRun {
        len: state.hint.len(),
        font: font(MONO_FAMILY),
        color: rgb(if state.playing {
            theme.success
        } else {
            theme.text_faint
        })
        .into(),
        background_color: None,
        underline: None,
        strikethrough: None,
    };
    if !state.hint.is_empty() {
        let shaped =
            window
                .text_system()
                .shape_line(state.hint.clone(), px(11.0), &[hint_run], None);
        let _ = shaped.paint(
            point(bounds.left() + px(16.0), bounds.bottom() - px(26.0)),
            px(16.0),
            TextAlign::Left,
            None,
            window,
            cx,
        );
    }

    // A thin accent strip along the top edge ties the viewport to the brand.
    window.paint_quad(gpui::fill(
        Bounds::new(
            point(bounds.left(), bounds.top()),
            size(bounds.size.width, px(2.0)),
        ),
        rgb(theme.accent).alpha(0.55),
    ));
}

/// Multiplies an `0xRRGGBB` colour by a Lambert term.
fn shade(base: u32, factor: f32, alpha: f32) -> Hsla {
    let factor = factor.clamp(0.0, 1.6);
    let red = (((base >> 16) & 0xff) as f32 * factor).clamp(0.0, 255.0) as u32;
    let green = (((base >> 8) & 0xff) as f32 * factor).clamp(0.0, 255.0) as u32;
    let blue = ((base & 0xff) as f32 * factor).clamp(0.0, 255.0) as u32;
    let colour: Rgba = rgb((red << 16) | (green << 8) | blue);
    colour.alpha(alpha).into()
}
