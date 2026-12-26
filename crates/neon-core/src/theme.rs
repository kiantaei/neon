//! Design tokens for the NEON IDE.
//!
//! Colours are `0xRRGGBB` integers so they can be handed straight to the editor's
//! `rgb()` without conversion. Keeping the palette in `neon-core` means the MCP
//! server and the packager can describe the theme without depending on a UI framework.

use crate::highlight::TokenKind;

/// A complete IDE palette plus layout metrics.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Theme {
    /// Window background behind all panels.
    pub bg_root: u32,
    /// Sidebar / inspector background.
    pub bg_panel: u32,
    /// Slightly lighter panel (tab strip, headers).
    pub bg_panel_alt: u32,
    /// Code editor background.
    pub bg_editor: u32,
    /// Hover state for interactive rows.
    pub bg_hover: u32,
    /// Selected row / active tab background.
    pub bg_selected: u32,
    /// Text input background.
    pub bg_input: u32,
    /// Console background.
    pub bg_console: u32,

    /// Strong panel border.
    pub border: u32,
    /// Subtle divider inside panels.
    pub border_soft: u32,

    /// Primary text.
    pub text: u32,
    /// Secondary text.
    pub text_muted: u32,
    /// Tertiary text (hints, disabled).
    pub text_faint: u32,

    /// Neon cyan accent used for the brand and selections.
    pub accent: u32,
    /// Secondary magenta accent.
    pub accent_alt: u32,
    /// Translucent-looking accent for glows (used with low alpha).
    pub accent_glow: u32,
    /// Success colour.
    pub success: u32,
    /// Warning colour.
    pub warning: u32,
    /// Error colour.
    pub danger: u32,

    /// Keyword colour.
    pub syntax_keyword: u32,
    /// Type colour.
    pub syntax_type: u32,
    /// String literal colour.
    pub syntax_string: u32,
    /// Number colour.
    pub syntax_number: u32,
    /// Comment colour.
    pub syntax_comment: u32,
    /// Preprocessor colour.
    pub syntax_preprocessor: u32,
    /// Function name colour.
    pub syntax_function: u32,
    /// Macro / constant colour.
    pub syntax_macro: u32,
    /// Object key colour.
    pub syntax_field: u32,
    /// Punctuation colour.
    pub syntax_punct: u32,

    /// Gutter line numbers.
    pub line_number: u32,
    /// Gutter line number for the cursor line.
    pub line_number_active: u32,
    /// Highlight behind the cursor line.
    pub current_line: u32,
    /// Text caret colour.
    pub caret: u32,
    /// Selection colour.
    pub selection: u32,

    /// Sky gradient top colour in the viewport.
    pub viewport_sky_top: u32,
    /// Sky gradient bottom colour in the viewport.
    pub viewport_sky_bottom: u32,
    /// Ground grid colour.
    pub viewport_grid: u32,
    /// Ground plane colour.
    pub viewport_ground: u32,
    /// Axis X colour.
    pub viewport_axis_x: u32,
    /// Axis Z colour.
    pub viewport_axis_z: u32,
}

impl Theme {
    /// The default "neon dark" palette: deep blue-black surfaces with cyan and
    /// magenta accents, tuned for long sessions.
    pub fn neon_dark() -> Self {
        Self {
            bg_root: 0x080b12,
            bg_panel: 0x0d121c,
            bg_panel_alt: 0x121a26,
            bg_editor: 0x0a0f17,
            bg_hover: 0x16202e,
            bg_selected: 0x18293c,
            bg_input: 0x0b1119,
            bg_console: 0x070b11,

            border: 0x1d2b3d,
            border_soft: 0x141d29,

            text: 0xd7e2f2,
            text_muted: 0x8fa1bb,
            text_faint: 0x55657d,

            accent: 0x3fe0ff,
            accent_alt: 0xff5ec8,
            accent_glow: 0x1b6f8c,
            success: 0x4ade80,
            warning: 0xfacc15,
            danger: 0xff5f6d,

            syntax_keyword: 0xff7ac6,
            syntax_type: 0x5fd7ff,
            syntax_string: 0xb4f09b,
            syntax_number: 0xffc46b,
            syntax_comment: 0x54687f,
            syntax_preprocessor: 0xc792ea,
            syntax_function: 0x8ad4ff,
            syntax_macro: 0xffd479,
            syntax_field: 0x9fd6ff,
            syntax_punct: 0x7e8ea6,

            line_number: 0x3c4b60,
            line_number_active: 0x3fe0ff,
            current_line: 0x101a26,
            caret: 0x3fe0ff,
            selection: 0x1f4a63,

            viewport_sky_top: 0x101a33,
            viewport_sky_bottom: 0x2a1a3d,
            viewport_grid: 0x21405a,
            viewport_ground: 0x0b1220,
            viewport_axis_x: 0xff5f6d,
            viewport_axis_z: 0x3fe0ff,
        }
    }

    /// A brighter palette for projectors and daylight rooms.
    pub fn neon_light() -> Self {
        Self {
            bg_root: 0xf4f6fb,
            bg_panel: 0xffffff,
            bg_panel_alt: 0xeef2f8,
            bg_editor: 0xffffff,
            bg_hover: 0xe6edf7,
            bg_selected: 0xd9e6f7,
            bg_input: 0xf7f9fc,
            bg_console: 0xf2f5fa,

            border: 0xcbd6e6,
            border_soft: 0xe2e9f2,

            text: 0x1b2433,
            text_muted: 0x51637d,
            text_faint: 0x8595ab,

            accent: 0x0a84c2,
            accent_alt: 0xc2308f,
            accent_glow: 0x9ed6f0,
            success: 0x11844b,
            warning: 0xa86a00,
            danger: 0xc02b3a,

            syntax_keyword: 0xb4279a,
            syntax_type: 0x0a6f9c,
            syntax_string: 0x1c7a1c,
            syntax_number: 0xa85700,
            syntax_comment: 0x8494a8,
            syntax_preprocessor: 0x6f42c1,
            syntax_function: 0x0a5fa8,
            syntax_macro: 0x9a6a00,
            syntax_field: 0x0a5fa8,
            syntax_punct: 0x59677c,

            line_number: 0xa2b1c6,
            line_number_active: 0x0a84c2,
            current_line: 0xf0f5fd,
            caret: 0x0a84c2,
            selection: 0xbcdcf5,

            viewport_sky_top: 0xcfe3f7,
            viewport_sky_bottom: 0xf5e6f5,
            viewport_grid: 0xb9cbdd,
            viewport_ground: 0xe8eef6,
            viewport_axis_x: 0xc02b3a,
            viewport_axis_z: 0x0a84c2,
        }
    }

    /// Colour for a syntax token kind.
    pub fn syntax(&self, kind: TokenKind) -> u32 {
        match kind {
            TokenKind::Plain => self.text,
            TokenKind::Keyword => self.syntax_keyword,
            TokenKind::Type => self.syntax_type,
            TokenKind::String => self.syntax_string,
            TokenKind::Character => self.syntax_string,
            TokenKind::Number => self.syntax_number,
            TokenKind::Comment => self.syntax_comment,
            TokenKind::Preprocessor => self.syntax_preprocessor,
            TokenKind::Function => self.syntax_function,
            TokenKind::Macro => self.syntax_macro,
            TokenKind::Field => self.syntax_field,
            TokenKind::Punct => self.syntax_punct,
        }
    }
}

impl Default for Theme {
    fn default() -> Self {
        Self::neon_dark()
    }
}

/// Layout metrics, in logical pixels.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Metrics {
    /// Code font size.
    pub code_font_size: f32,
    /// Height of one code line.
    pub line_height: f32,
    /// UI font size for panels.
    pub ui_font_size: f32,
    /// Small label font size.
    pub small_font_size: f32,
    /// Title font size.
    pub title_font_size: f32,
    /// Padding inside panels.
    pub panel_padding: f32,
    /// Height of the top title bar.
    pub title_bar_height: f32,
    /// Height of the tab strip.
    pub tab_height: f32,
    /// Height of the status bar.
    pub status_bar_height: f32,
    /// Sidebar width.
    pub sidebar_width: f32,
    /// Inspector width.
    pub inspector_width: f32,
    /// Console height.
    pub console_height: f32,
    /// Corner radius used across the UI.
    pub radius: f32,
    /// Corner radius for small chips.
    pub radius_small: f32,
}

impl Default for Metrics {
    fn default() -> Self {
        Self {
            code_font_size: 13.5,
            line_height: 20.0,
            ui_font_size: 12.5,
            small_font_size: 11.0,
            title_font_size: 13.0,
            panel_padding: 10.0,
            title_bar_height: 38.0,
            tab_height: 34.0,
            status_bar_height: 24.0,
            sidebar_width: 252.0,
            inspector_width: 300.0,
            console_height: 172.0,
            radius: 8.0,
            radius_small: 4.0,
        }
    }
}

/// Monospace family used for code and chrome.
pub const MONO_FAMILY: &str = "JetBrains Mono";
/// Family used for headings.
pub const UI_FAMILY: &str = "JetBrains Mono";

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn every_syntax_kind_has_an_identity_colour() {
        let theme = Theme::neon_dark();
        let kinds = [
            TokenKind::Plain,
            TokenKind::Keyword,
            TokenKind::Type,
            TokenKind::String,
            TokenKind::Character,
            TokenKind::Number,
            TokenKind::Comment,
            TokenKind::Preprocessor,
            TokenKind::Function,
            TokenKind::Macro,
            TokenKind::Field,
            TokenKind::Punct,
        ];
        for kind in kinds {
            let colour = theme.syntax(kind);
            assert_ne!(colour, 0, "missing colour for {kind:?}");
        }
    }

    #[test]
    fn palettes_are_distinct() {
        assert_ne!(Theme::neon_dark(), Theme::neon_light());
        assert_eq!(Theme::default(), Theme::neon_dark());
    }

    #[test]
    fn metrics_are_positive() {
        let metrics = Metrics::default();
        assert!(metrics.code_font_size > 0.0);
        assert!(metrics.line_height > metrics.code_font_size * 0.9);
        assert!(metrics.sidebar_width > 100.0);
    }
}
