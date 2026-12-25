//! The text buffer behind the IDE's code editor.
//!
//! Deliberately simple and allocation-light: a `Vec<String>` of lines plus a
//! character-indexed cursor. Every mutation records an undo snapshot, which is
//! plenty for a game-development IDE and keeps the implementation auditable.
//!
//! Columns are counted in **characters** (not bytes) so that UTF-8 source files
//! and comments behave correctly.

use std::path::{Path, PathBuf};

/// Cursor position inside a [`TextBuffer`].
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Cursor {
    /// Zero-based line index.
    pub row: usize,
    /// Zero-based character index inside the line.
    pub col: usize,
}

impl Cursor {
    /// Creates a cursor at `row`/`col`.
    pub fn new(row: usize, col: usize) -> Self {
        Self { row, col }
    }
}

#[derive(Clone, Debug, PartialEq, Eq)]
struct Snapshot {
    lines: Vec<String>,
    cursor: Cursor,
}

/// Maximum number of undo steps kept per buffer.
pub const UNDO_LIMIT: usize = 256;

/// A mutable text document.
#[derive(Clone, Debug)]
pub struct TextBuffer {
    lines: Vec<String>,
    cursor: Cursor,
    scroll: usize,
    undo: Vec<Snapshot>,
    redo: Vec<Snapshot>,
    dirty: bool,
    path: Option<PathBuf>,
    /// Column remembered across vertical movement, so travelling through short
    /// lines does not destroy the horizontal position.
    preferred_col: Option<usize>,
}

impl Default for TextBuffer {
    fn default() -> Self {
        Self::new()
    }
}

impl TextBuffer {
    /// An empty buffer.
    pub fn new() -> Self {
        Self {
            lines: vec![String::new()],
            cursor: Cursor::default(),
            scroll: 0,
            undo: Vec::new(),
            redo: Vec::new(),
            dirty: false,
            path: None,
            preferred_col: None,
        }
    }

    /// A buffer holding `text`, with all trailing newlines normalised.
    pub fn from_text(text: &str) -> Self {
        let normalised = text.replace("\r\n", "\n").replace('\r', "\n");
        let mut lines: Vec<String> = normalised.split('\n').map(|line| line.to_string()).collect();
        if lines.is_empty() {
            lines.push(String::new());
        }
        // A trailing newline produces a final empty line, which is what editors do.
        if lines.len() > 1 && lines.last().map(|line| line.is_empty()).unwrap_or(false) {
            lines.pop();
        }
        Self {
            lines,
            ..Self::new()
        }
    }

    /// Loads a file, remembering its path.
    pub fn load(path: impl AsRef<Path>) -> std::io::Result<Self> {
        let path = path.as_ref();
        let text = std::fs::read_to_string(path)?;
        let mut buffer = Self::from_text(&text);
        buffer.path = Some(path.to_path_buf());
        Ok(buffer)
    }

    /// Writes the buffer back to its path (or to `path`).
    pub fn save(&mut self, path: Option<&Path>) -> std::io::Result<()> {
        let target = path
            .map(|path| path.to_path_buf())
            .or_else(|| self.path.clone())
            .ok_or_else(|| {
                std::io::Error::new(std::io::ErrorKind::InvalidInput, "buffer has no file path")
            })?;
        if let Some(parent) = target.parent() {
            if !parent.as_os_str().is_empty() {
                std::fs::create_dir_all(parent)?;
            }
        }
        std::fs::write(&target, self.text())?;
        self.path = Some(target);
        self.dirty = false;
        Ok(())
    }

    /// The document as a single string with `\n` line endings.
    pub fn text(&self) -> String {
        self.lines.join("\n")
    }

    /// All lines.
    pub fn lines(&self) -> &[String] {
        &self.lines
    }

    /// The number of lines.
    pub fn len(&self) -> usize {
        self.lines.len()
    }

    /// `true` when the document is empty.
    pub fn is_empty(&self) -> bool {
        self.lines.len() == 1 && self.lines[0].is_empty()
    }

    /// One line by index (empty string when out of range).
    pub fn line(&self, index: usize) -> &str {
        self.lines.get(index).map(String::as_str).unwrap_or("")
    }

    /// The current cursor.
    pub fn cursor(&self) -> Cursor {
        self.cursor
    }

    /// Moves the cursor, clamping it into the document.
    pub fn set_cursor(&mut self, cursor: Cursor) {
        self.place(cursor);
    }

    /// The file path, when the buffer came from or was saved to disk.
    pub fn path(&self) -> Option<&Path> {
        self.path.as_deref()
    }

    /// Sets the file path (used by "Save As").
    pub fn set_path(&mut self, path: Option<PathBuf>) {
        self.path = path;
    }

    /// The file name for tab labels.
    pub fn file_name(&self) -> String {
        self.path
            .as_ref()
            .and_then(|path| path.file_name())
            .map(|name| name.to_string_lossy().into_owned())
            .unwrap_or_else(|| "untitled".to_string())
    }

    /// Whether the buffer has unsaved changes.
    pub fn is_dirty(&self) -> bool {
        self.dirty
    }

    /// Clears the dirty flag.
    pub fn mark_saved(&mut self) {
        self.dirty = false;
    }

    /// First visible line index.
    pub fn scroll(&self) -> usize {
        self.scroll
    }

    /// Sets the first visible line, clamped to the document.
    pub fn set_scroll(&mut self, scroll: usize) {
        self.scroll = scroll.min(self.lines.len().saturating_sub(1));
    }

    /// Scrolls so that the cursor stays inside a `height`-line viewport.
    pub fn ensure_cursor_visible(&mut self, height: usize) {
        let height = height.max(1);
        if self.cursor.row < self.scroll {
            self.scroll = self.cursor.row;
        } else if self.cursor.row >= self.scroll + height {
            self.scroll = self.cursor.row + 1 - height;
        }
        self.set_scroll(self.scroll);
    }

    /// Moves the cursor, forgetting the sticky column.
    fn place(&mut self, cursor: Cursor) {
        self.cursor = self.clamp(cursor);
        self.preferred_col = None;
    }

    /// Vertically moves the cursor while preserving the preferred column.
    fn move_vertical(&mut self, delta: isize) {
        let desired = self.preferred_col.unwrap_or(self.cursor.col);
        let row = self.cursor.row as isize + delta;
        if row < 0 || row as usize >= self.lines.len() {
            return;
        }
        let row = row as usize;
        let col = desired.min(self.lines[row].chars().count());
        self.cursor = Cursor::new(row, col);
        self.preferred_col = Some(desired);
    }

    fn clamp(&self, cursor: Cursor) -> Cursor {
        let row = cursor.row.min(self.lines.len().saturating_sub(1));
        let col = cursor
            .col
            .min(self.lines.get(row).map(|line| line.chars().count()).unwrap_or(0));
        Cursor { row, col }
    }

    fn checkpoint(&mut self) {
        self.preferred_col = None;
        self.undo.push(Snapshot {
            lines: self.lines.clone(),
            cursor: self.cursor,
        });
        if self.undo.len() > UNDO_LIMIT {
            self.undo.remove(0);
        }
        self.redo.clear();
        self.dirty = true;
    }

    /// Restores the previous edit.
    pub fn undo(&mut self) -> bool {
        match self.undo.pop() {
            Some(snapshot) => {
                self.redo.push(Snapshot {
                    lines: self.lines.clone(),
                    cursor: self.cursor,
                });
                self.lines = snapshot.lines;
                self.cursor = self.clamp(snapshot.cursor);
                self.preferred_col = None;
                self.dirty = true;
                true
            }
            None => false,
        }
    }

    /// Re-applies the last undone edit.
    pub fn redo(&mut self) -> bool {
        match self.redo.pop() {
            Some(snapshot) => {
                self.undo.push(Snapshot {
                    lines: self.lines.clone(),
                    cursor: self.cursor,
                });
                self.lines = snapshot.lines;
                self.cursor = self.clamp(snapshot.cursor);
                self.preferred_col = None;
                self.dirty = true;
                true
            }
            None => false,
        }
    }

    /// Whether an undo step is available.
    pub fn can_undo(&self) -> bool {
        !self.undo.is_empty()
    }

    /// Whether a redo step is available.
    pub fn can_redo(&self) -> bool {
        !self.redo.is_empty()
    }

    /// Inserts a character at the cursor.
    pub fn insert_char(&mut self, ch: char) {
        if ch == '\n' {
            self.newline();
            return;
        }
        if ch == '\t' {
            self.insert_text("    ");
            return;
        }
        self.checkpoint();
        let row = self.cursor.row;
        let col = self.cursor.col;
        let line = &mut self.lines[row];
        let byte_index = byte_index_for(line, col);
        line.insert(byte_index, ch);
        self.cursor.col += 1;
    }

    /// Inserts a string, expanding embedded newlines.
    pub fn insert_text(&mut self, text: &str) {
        if text.is_empty() {
            return;
        }
        self.checkpoint();
        let normalised = text.replace("\r\n", "\n");
        let mut parts = normalised.split('\n');
        if let Some(first) = parts.next() {
            let row = self.cursor.row;
            let col = self.cursor.col;
            let line = &mut self.lines[row];
            let byte_index = byte_index_for(line, col);
            line.insert_str(byte_index, first);
            self.cursor.col += first.chars().count();
        }
        for part in parts {
            self.split_line_at_cursor();
            let row = self.cursor.row;
            self.lines[row].push_str(part);
            self.cursor.col += part.chars().count();
        }
    }

    /// Splits the current line at the cursor, pushing the tail to a new line.
    fn split_line_at_cursor(&mut self) {
        let row = self.cursor.row;
        let col = self.cursor.col;
        let line = self.lines[row].clone();
        let byte_index = byte_index_for(&line, col);
        let head = line[..byte_index].to_string();
        let tail = line[byte_index..].to_string();
        self.lines[row] = head;
        self.lines.insert(row + 1, tail);
        self.cursor = Cursor::new(row + 1, 0);
    }

    /// Inserts a newline at the cursor, keeping indentation.
    pub fn newline(&mut self) {
        self.checkpoint();
        let row = self.cursor.row;
        let col = self.cursor.col;
        let line = self.lines[row].clone();
        let indent: String = line
            .chars()
            .take(col)
            .take_while(|ch| *ch == ' ' || *ch == '\t')
            .collect();
        let byte_index = byte_index_for(&line, col);
        let head = line[..byte_index].to_string();
        let tail = line[byte_index..].to_string();
        self.lines[row] = head;
        let mut new_line = indent.clone();
        new_line.push_str(&tail);
        self.lines.insert(row + 1, new_line);
        let indent_len = indent.chars().count();
        self.cursor = Cursor::new(row + 1, indent_len);
    }

    /// Deletes the character before the cursor, joining lines as needed.
    pub fn backspace(&mut self) {
        if self.cursor.col == 0 {
            if self.cursor.row == 0 {
                return;
            }
            self.checkpoint();
            let row = self.cursor.row;
            let previous = self.lines.remove(row);
            let previous_length = self.lines[row - 1].chars().count();
            self.lines[row - 1].push_str(&previous);
            self.cursor = Cursor::new(row - 1, previous_length);
            return;
        }
        self.checkpoint();
        let row = self.cursor.row;
        let col = self.cursor.col;
        let line = &mut self.lines[row];
        let byte_index = byte_index_for(line, col);
        let previous_boundary = previous_char_boundary(line, byte_index);
        line.replace_range(previous_boundary..byte_index, "");
        self.cursor.col -= 1;
    }

    /// Deletes the character after the cursor, joining lines as needed.
    pub fn delete_forward(&mut self) {
        let row = self.cursor.row;
        let col = self.cursor.col;
        let line_length = self.lines[row].chars().count();
        if col >= line_length {
            if row + 1 >= self.lines.len() {
                return;
            }
            self.checkpoint();
            let next = self.lines.remove(row + 1);
            self.lines[row].push_str(&next);
            return;
        }
        self.checkpoint();
        let line = &mut self.lines[row];
        let byte_index = byte_index_for(line, col);
        let next_boundary = next_char_boundary(line, byte_index);
        line.replace_range(byte_index..next_boundary, "");
    }

    /// Moves the cursor left, wrapping to the end of the previous line.
    pub fn move_left(&mut self) {
        self.preferred_col = None;
        if self.cursor.col > 0 {
            self.cursor.col -= 1;
        } else if self.cursor.row > 0 {
            let row = self.cursor.row - 1;
            let col = self.lines[row].chars().count();
            self.cursor = Cursor::new(row, col);
        }
    }

    /// Moves the cursor right, wrapping to the start of the next line.
    pub fn move_right(&mut self) {
        self.preferred_col = None;
        let length = self.lines[self.cursor.row].chars().count();
        if self.cursor.col < length {
            self.cursor.col += 1;
        } else if self.cursor.row + 1 < self.lines.len() {
            self.cursor = Cursor::new(self.cursor.row + 1, 0);
        }
    }

    /// Moves the cursor up one line, keeping the column when possible.
    pub fn move_up(&mut self) {
        self.move_vertical(-1);
    }

    /// Moves the cursor down one line, keeping the column when possible.
    pub fn move_down(&mut self) {
        self.move_vertical(1);
    }

    /// Moves the cursor to the first non-space character, or column 0.
    pub fn move_home(&mut self) {
        let line = &self.lines[self.cursor.row];
        let indent = line.chars().take_while(|ch| *ch == ' ').count();
        self.cursor.col = if self.cursor.col == indent { 0 } else { indent };
        self.preferred_col = None;
    }

    /// Moves the cursor to the end of the line.
    pub fn move_end(&mut self) {
        self.cursor.col = self.lines[self.cursor.row].chars().count();
        self.preferred_col = None;
    }

    /// Moves the cursor up by a page.
    pub fn page_up(&mut self, rows: usize) {
        let step = rows.max(1) as isize;
        self.move_vertical(-step);
    }

    /// Moves the cursor down by a page.
    pub fn page_down(&mut self, rows: usize) {
        let step = rows.max(1) as isize;
        self.move_vertical(step);
    }

    /// The 1-based line and column for the status bar.
    pub fn position_label(&self) -> String {
        format!("Ln {}, Col {}", self.cursor.row + 1, self.cursor.col + 1)
    }
}

fn byte_index_for(line: &str, char_col: usize) -> usize {
    line.char_indices()
        .nth(char_col)
        .map(|(index, _)| index)
        .unwrap_or(line.len())
}

fn previous_char_boundary(line: &str, byte_index: usize) -> usize {
    if byte_index == 0 {
        return 0;
    }
    let mut index = byte_index - 1;
    while index > 0 && !line.is_char_boundary(index) {
        index -= 1;
    }
    index
}

fn next_char_boundary(line: &str, byte_index: usize) -> usize {
    if byte_index >= line.len() {
        return line.len();
    }
    let mut index = byte_index + 1;
    while index < line.len() && !line.is_char_boundary(index) {
        index += 1;
    }
    index.min(line.len())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn inserts_and_deletes() {
        let mut buffer = TextBuffer::from_text("hello");
        buffer.set_cursor(Cursor::new(0, 5));
        buffer.insert_char('!');
        assert_eq!(buffer.text(), "hello!");
        buffer.backspace();
        assert_eq!(buffer.text(), "hello");
        buffer.set_cursor(Cursor::new(0, 0));
        buffer.delete_forward();
        assert_eq!(buffer.text(), "ello");
    }

    #[test]
    fn keeps_indentation_on_newline() {
        let mut buffer = TextBuffer::from_text("    if (ready) {");
        buffer.set_cursor(Cursor::new(0, 16));
        buffer.newline();
        buffer.insert_text("run();");
        assert_eq!(buffer.text(), "    if (ready) {\n    run();");
        assert_eq!(buffer.cursor(), Cursor::new(1, 10));
    }

    #[test]
    fn joins_lines_when_deleting() {
        let mut buffer = TextBuffer::from_text("one\ntwo\nthree");
        buffer.set_cursor(Cursor::new(1, 0));
        buffer.backspace();
        assert_eq!(buffer.text(), "onetwo\nthree");
        assert_eq!(buffer.cursor(), Cursor::new(0, 3));

        let mut buffer = TextBuffer::from_text("one\ntwo");
        buffer.set_cursor(Cursor::new(0, 3));
        buffer.delete_forward();
        assert_eq!(buffer.text(), "onetwo");
    }

    #[test]
    fn handles_unicode_columns() {
        let mut buffer = TextBuffer::from_text("héllo wörld");
        buffer.set_cursor(Cursor::new(0, 6));
        buffer.backspace();
        assert_eq!(buffer.text(), "héllowörld");
        assert_eq!(buffer.cursor(), Cursor::new(0, 5));
    }

    #[test]
    fn undo_and_redo_restore_state() {
        let mut buffer = TextBuffer::from_text("abc");
        assert!(!buffer.can_undo());
        buffer.set_cursor(Cursor::new(0, 3));
        buffer.insert_text("def");
        assert_eq!(buffer.text(), "abcdef");
        assert!(buffer.can_undo());
        assert!(buffer.undo());
        assert_eq!(buffer.text(), "abc");
        assert!(buffer.redo());
        assert_eq!(buffer.text(), "abcdef");
    }

    #[test]
    fn vertical_movement_clamps_columns() {
        let mut buffer = TextBuffer::from_text("longer line\nx");
        buffer.set_cursor(Cursor::new(0, 10));
        buffer.move_down();
        assert_eq!(buffer.cursor(), Cursor::new(1, 1));
        buffer.move_up();
        assert_eq!(buffer.cursor(), Cursor::new(0, 10));
    }

    #[test]
    fn home_toggles_between_indent_and_start() {
        let mut buffer = TextBuffer::from_text("    value");
        buffer.set_cursor(Cursor::new(0, 7));
        buffer.move_home();
        assert_eq!(buffer.cursor().col, 4);
        buffer.move_home();
        assert_eq!(buffer.cursor().col, 0);
        buffer.move_end();
        assert_eq!(buffer.cursor().col, 9);
    }

    #[test]
    fn tracks_dirty_state_and_saves() {
        let mut buffer = TextBuffer::from_text("scene");
        assert!(!buffer.is_dirty());
        buffer.set_cursor(Cursor::new(0, 5));
        buffer.insert_char('!');
        assert!(buffer.is_dirty());
        let directory = std::env::temp_dir().join(format!(
            "neon-buffer-{}-{:?}",
            std::process::id(),
            std::thread::current().id()
        ));
        std::fs::create_dir_all(&directory).unwrap();
        let path = directory.join("file.txt");
        buffer.save(Some(&path)).unwrap();
        assert!(!buffer.is_dirty());
        assert_eq!(std::fs::read_to_string(&path).unwrap(), "scene!");
        std::fs::remove_dir_all(&directory).unwrap();
    }

    #[test]
    fn scrolling_follows_the_cursor() {
        let mut buffer = TextBuffer::from_text("1\n2\n3\n4\n5\n6\n7\n8\n9\n10");
        buffer.set_cursor(Cursor::new(9, 0));
        buffer.ensure_cursor_visible(4);
        assert_eq!(buffer.scroll(), 6);
        buffer.set_cursor(Cursor::new(0, 0));
        buffer.ensure_cursor_visible(4);
        assert_eq!(buffer.scroll(), 0);
    }

    #[test]
    fn tab_inserts_spaces() {
        let mut buffer = TextBuffer::new();
        buffer.insert_char('\t');
        assert_eq!(buffer.text(), "    ");
        assert_eq!(buffer.cursor().col, 4);
    }
}
