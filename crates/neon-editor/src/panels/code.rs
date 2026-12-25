//! The code editor surface.
//!
//! Lines are shaped with GPUI's text system and painted directly into a canvas:
//! one shaped line per row, one `TextRun` per syntax token. That keeps scrolling
//! and typing cheap even for large C++ translation units, and gives exact
//! monospace alignment without a widget per token.

use gpui::{
    fill, font, point, px, rgb, size, App, Bounds, Pixels, SharedString, TextAlign, TextRun,
    Window,
};
use neon_core::theme::{Theme, MONO_FAMILY};

/// One visible line, pre-shaped input for the painter.
pub struct CodeRow {
    /// Line number gutter text.
    pub number: SharedString,
    /// Raw line text (no trailing newline).
    pub text: SharedString,
    /// Syntax runs covering `text` exactly.
    pub runs: Vec<TextRun>,
}

/// Everything the painter needs for one frame.
pub struct CodePaint {
    /// Absolute index of the first visible line.
    pub first_line: usize,
    /// Visible rows, top to bottom.
    pub rows: Vec<CodeRow>,
    /// Absolute index of the cursor line.
    pub cursor_row: usize,
    /// Byte offset of the caret inside the cursor line.
    pub cursor_byte: usize,
    /// Width of the line number gutter in logical pixels.
    pub gutter: f32,
    /// Code font size.
    pub font_size: f32,
    /// Height of one row.
    pub line_height: f32,
    /// Active palette.
    pub theme: Theme,
    /// Whether the editor owns keyboard focus.
    pub focused: bool,
}

/// Paints the code editor into `bounds`.
pub fn paint(bounds: Bounds<Pixels>, state: CodePaint, window: &mut Window, cx: &mut App) {
    let theme = state.theme;
    let line_height = px(state.line_height);
    let mono = font(MONO_FAMILY);
    let gutter_offset = bounds.left() + px(state.gutter);
    let mut y = bounds.top();

    for (offset, row) in state.rows.iter().enumerate() {
        let absolute = state.first_line + offset;
        let focused_line = absolute == state.cursor_row;

        if focused_line {
            window.paint_quad(fill(
                Bounds::new(point(bounds.left(), y), size(bounds.size.width, line_height)),
                rgb(theme.current_line),
            ));
        }

        // Gutter line numbers, right aligned.
        if !row.number.is_empty() {
            let number_color = if focused_line {
                theme.line_number_active
            } else {
                theme.line_number
            };
            let run = TextRun {
                len: row.number.len(),
                font: mono.clone(),
                color: rgb(number_color).into(),
                background_color: None,
                underline: None,
                strikethrough: None,
            };
            let number_size = px((state.font_size - 1.5).max(8.0));
            let shaped =
                window
                    .text_system()
                    .shape_line(row.number.clone(), number_size, &[run], None);
            let x = gutter_offset - shaped.width() - px(12.0);
            let _ = shaped.paint(point(x, y), line_height, TextAlign::Left, None, window, cx);
        }

        if row.text.is_empty() {
            if focused_line && state.focused {
                window.paint_quad(fill(
                    Bounds::new(point(gutter_offset, y), size(px(2.0), line_height)),
                    rgb(theme.caret),
                ));
            }
        } else {
            let shaped = window.text_system().shape_line(
                row.text.clone(),
                px(state.font_size),
                &row.runs,
                None,
            );
            if focused_line && state.focused {
                let caret = state.cursor_byte.min(row.text.len());
                let caret_x = shaped.x_for_index(caret);
                window.paint_quad(fill(
                    Bounds::new(
                        point(gutter_offset + caret_x, y),
                        size(px(2.0), line_height),
                    ),
                    rgb(theme.caret),
                ));
            }
            let _ = shaped.paint(
                point(gutter_offset, y),
                line_height,
                TextAlign::Left,
                None,
                window,
                cx,
            );
        }

        y += line_height;
        if y > bounds.bottom() {
            break;
        }
    }
}
