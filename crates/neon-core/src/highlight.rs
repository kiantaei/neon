//! A fast, incremental-friendly syntax highlighter.
//!
//! The IDE renders code inside a `canvas`, so it needs tokens as byte ranges
//! rather than styled widgets. Highlights are computed per line and keep a tiny
//! state machine so multi-line block comments and strings stay correct.
//!
//! Supported languages: C, C++, Rust, GLSL, JSON, TOML, Python, Shell, CMake
//! and Markdown. Everything else renders as plain text.

use std::path::Path;

/// A language the highlighter understands.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Language {
    /// C++20 source used by the engine and games.
    Cpp,
    /// Plain C.
    C,
    /// Rust (the tooling itself).
    Rust,
    /// OpenGL/GLSL shaders.
    Glsl,
    /// `neon.scene` and other JSON documents.
    Json,
    /// TOML configuration.
    Toml,
    /// Python scripts.
    Python,
    /// Shell / batch scripts.
    Shell,
    /// CMake build files.
    CMake,
    /// Markdown documents.
    Markdown,
    /// Anything else.
    Plain,
}

impl Language {
    /// Detects the language from a file path.
    pub fn from_path(path: impl AsRef<Path>) -> Self {
        let path = path.as_ref();
        let name = path
            .file_name()
            .map(|name| name.to_string_lossy().to_ascii_lowercase())
            .unwrap_or_default();
        if name.ends_with(".scene.json") {
            return Language::Json;
        }
        if name == "cmakelists.txt" || name.ends_with(".cmake") {
            return Language::CMake;
        }
        let extension = path
            .extension()
            .map(|value| value.to_string_lossy().to_ascii_lowercase())
            .unwrap_or_default();
        match extension.as_str() {
            "cpp" | "cc" | "cxx" | "hpp" | "hxx" | "inl" | "ipp" => Language::Cpp,
            "c" | "h" => Language::C,
            "rs" => Language::Rust,
            "glsl" | "vert" | "frag" | "comp" | "geom" | "tesc" | "tese" | "hlsl" => Language::Glsl,
            "json" => Language::Json,
            "toml" => Language::Toml,
            "py" => Language::Python,
            "sh" | "bash" | "zsh" | "bat" | "cmd" | "ps1" => Language::Shell,
            "md" | "markdown" => Language::Markdown,
            _ => Language::Plain,
        }
    }

    /// Short label shown in the status bar.
    pub fn label(self) -> &'static str {
        match self {
            Language::Cpp => "C++",
            Language::C => "C",
            Language::Rust => "Rust",
            Language::Glsl => "GLSL",
            Language::Json => "JSON",
            Language::Toml => "TOML",
            Language::Python => "Python",
            Language::Shell => "Shell",
            Language::CMake => "CMake",
            Language::Markdown => "Markdown",
            Language::Plain => "Plain",
        }
    }
}

/// A category of token, mapped to a colour by the IDE theme.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum TokenKind {
    /// Identifiers and whitespace.
    Plain,
    /// Language keywords (`if`, `return`, `struct`, ...).
    Keyword,
    /// Built-in types and engine types.
    Type,
    /// String literals.
    String,
    /// Character literals.
    Character,
    /// Numeric literals.
    Number,
    /// Line and block comments.
    Comment,
    /// Preprocessor directives and attributes.
    Preprocessor,
    /// A call target: identifier followed by `(`.
    Function,
    /// SCREAMING_CASE macros and `#define` names.
    Macro,
    /// JSON/TOML object keys.
    Field,
    /// Operators and punctuation.
    Punct,
}

/// A highlighted byte range inside one line.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Token {
    /// Byte offset of the first byte.
    pub start: usize,
    /// Byte offset one past the last byte.
    pub end: usize,
    /// Token category.
    pub kind: TokenKind,
}

impl Token {
    fn new(start: usize, end: usize, kind: TokenKind) -> Self {
        Self { start, end, kind }
    }
}

/// Persistent lexer state between lines.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct LexState {
    /// Depth of nested `/* */` comments.
    pub block_comment_depth: u32,
}

/// A highlighter bound to one language and one document's lexical state.
#[derive(Clone, Debug)]
pub struct Highlighter {
    language: Language,
    state: LexState,
}

impl Highlighter {
    /// Creates a highlighter for `language`.
    pub fn new(language: Language) -> Self {
        Self {
            language,
            state: LexState::default(),
        }
    }

    /// The language being highlighted.
    pub fn language(&self) -> Language {
        self.language
    }

    /// Forgets all cross-line state; call before highlighting a new document.
    pub fn reset(&mut self) {
        self.state = LexState::default();
    }

    /// Highlights a whole document, returning tokens per line.
    pub fn document(&mut self, lines: &[String]) -> Vec<Vec<Token>> {
        self.reset();
        lines.iter().map(|line| self.line(line)).collect()
    }

    /// Highlights a single line, updating the cross-line state.
    pub fn line(&mut self, text: &str) -> Vec<Token> {
        match self.language {
            Language::Cpp | Language::C | Language::Rust | Language::Glsl => {
                self.highlight_c_like(text)
            }
            Language::Json => highlight_json(text),
            Language::Toml => highlight_toml(text),
            Language::Python | Language::Shell | Language::CMake => self.highlight_hash(text),
            Language::Markdown => highlight_markdown(text),
            Language::Plain => Vec::new(),
        }
    }

    fn highlight_c_like(&mut self, text: &str) -> Vec<Token> {
        let bytes = text.as_bytes();
        let mut tokens = Vec::new();
        let mut index = 0;
        let mut seen_code = false;

        while index < bytes.len() {
            if self.state.block_comment_depth > 0 {
                let start = index;
                let mut closed = false;
                while index + 1 < bytes.len() {
                    if bytes[index] == b'*' && bytes[index + 1] == b'/' {
                        index += 2;
                        self.state.block_comment_depth -= 1;
                        if self.state.block_comment_depth == 0 {
                            closed = true;
                            break;
                        }
                    } else {
                        index += 1;
                    }
                }
                if !closed {
                    index = bytes.len();
                }
                tokens.push(Token::new(start, index, TokenKind::Comment));
                if self.state.block_comment_depth > 0 {
                    return merge(tokens);
                }
                continue;
            }

            let byte = bytes[index];
            match byte {
                b' ' | b'\t' => {
                    index += 1;
                }
                b'/' if index + 1 < bytes.len() && bytes[index + 1] == b'/' => {
                    tokens.push(Token::new(index, bytes.len(), TokenKind::Comment));
                    index = bytes.len();
                }
                b'/' if index + 1 < bytes.len() && bytes[index + 1] == b'*' => {
                    let start = index;
                    index += 2;
                    self.state.block_comment_depth = 1;
                    let mut closed = false;
                    while index + 1 < bytes.len() {
                        if bytes[index] == b'*' && bytes[index + 1] == b'/' {
                            index += 2;
                            self.state.block_comment_depth = 0;
                            closed = true;
                            break;
                        }
                        index += 1;
                    }
                    if !closed {
                        index = bytes.len();
                    }
                    tokens.push(Token::new(start, index, TokenKind::Comment));
                }
                b'#' if !seen_code => {
                    tokens.push(Token::new(index, bytes.len(), TokenKind::Preprocessor));
                    index = bytes.len();
                }
                b'"' | b'\'' => {
                    let quote = byte;
                    let start = index;
                    index += 1;
                    while index < bytes.len() {
                        if bytes[index] == b'\\' {
                            index += 2;
                            continue;
                        }
                        if bytes[index] == quote {
                            index += 1;
                            break;
                        }
                        index += 1;
                    }
                    let kind = if quote == b'"' {
                        TokenKind::String
                    } else {
                        TokenKind::Character
                    };
                    tokens.push(Token::new(start, index.min(bytes.len()), kind));
                    seen_code = true;
                }
                b'0'..=b'9' => {
                    let start = index;
                    index += 1;
                    while index < bytes.len() {
                        let next = bytes[index];
                        if next.is_ascii_alphanumeric() || next == b'.' || next == b'\'' {
                            index += 1;
                        } else {
                            break;
                        }
                    }
                    tokens.push(Token::new(start, index, TokenKind::Number));
                    seen_code = true;
                }
                byte if is_ident_start(byte) => {
                    let start = index;
                    index += 1;
                    while index < bytes.len() && is_ident_continue(bytes[index]) {
                        index += 1;
                    }
                    let word = &text[start..index];
                    let mut look = index;
                    while look < bytes.len() && (bytes[look] == b' ' || bytes[look] == b'\t') {
                        look += 1;
                    }
                    let kind = classify_identifier(self.language, word, look < bytes.len() && bytes[look] == b'(');
                    if kind != TokenKind::Plain {
                        tokens.push(Token::new(start, index, kind));
                    }
                    seen_code = true;
                }
                _ => {
                    let start = index;
                    index += 1;
                    while index < bytes.len()
                        && matches!(
                            bytes[index],
                            b'+' | b'-' | b'*' | b'/' | b'%' | b'=' | b'<' | b'>' | b'!' | b'&'
                                | b'|' | b'^' | b'~' | b'?' | b':' | b';' | b',' | b'.' | b'('
                                | b')' | b'[' | b']' | b'{' | b'}'
                        )
                        && !(bytes[index - 1] == b'/' && (bytes[index] == b'/' || bytes[index] == b'*'))
                    {
                        index += 1;
                    }
                    tokens.push(Token::new(start, index, TokenKind::Punct));
                    seen_code = true;
                }
            }
        }
        merge(tokens)
    }

    fn highlight_hash(&mut self, text: &str) -> Vec<Token> {
        let mut tokens = Vec::new();
        let trimmed = text.trim_start();
        let offset = text.len() - trimmed.len();
        if trimmed.starts_with('#') {
            tokens.push(Token::new(offset, text.len(), TokenKind::Comment));
            return tokens;
        }
        if self.language == Language::CMake && trimmed.starts_with("//") {
            tokens.push(Token::new(offset, text.len(), TokenKind::Comment));
            return tokens;
        }
        let mut index = 0;
        let bytes = text.as_bytes();
        while index < bytes.len() {
            match bytes[index] {
                b'#' => {
                    tokens.push(Token::new(index, text.len(), TokenKind::Comment));
                    break;
                }
                b'"' | b'\'' => {
                    let quote = bytes[index];
                    let start = index;
                    index += 1;
                    while index < bytes.len() {
                        if bytes[index] == b'\\' {
                            index += 2;
                            continue;
                        }
                        if bytes[index] == quote {
                            index += 1;
                            break;
                        }
                        index += 1;
                    }
                    tokens.push(Token::new(start, index.min(text.len()), TokenKind::String));
                }
                byte if byte.is_ascii_digit() => {
                    let start = index;
                    while index < bytes.len()
                        && (bytes[index].is_ascii_alphanumeric() || bytes[index] == b'.')
                    {
                        index += 1;
                    }
                    tokens.push(Token::new(start, index, TokenKind::Number));
                }
                byte if is_ident_start(byte) => {
                    let start = index;
                    while index < bytes.len() && is_ident_continue(bytes[index]) {
                        index += 1;
                    }
                    let word = &text[start..index];
                    let kind = if is_hash_keyword(self.language, word) {
                        TokenKind::Keyword
                    } else if word.chars().all(|ch| ch.is_uppercase() || ch == '_') && word.len() > 1 {
                        TokenKind::Macro
                    } else {
                        TokenKind::Plain
                    };
                    if kind != TokenKind::Plain {
                        tokens.push(Token::new(start, index, kind));
                    }
                }
                _ => index += 1,
            }
        }
        merge(tokens)
    }
}

fn is_ident_start(byte: u8) -> bool {
    byte.is_ascii_alphabetic() || byte == b'_' || byte == b'@' || byte == b'$'
}

fn is_ident_continue(byte: u8) -> bool {
    byte.is_ascii_alphanumeric() || byte == b'_'
}

fn classify_identifier(language: Language, word: &str, followed_by_paren: bool) -> TokenKind {
    if is_keyword(language, word) {
        return TokenKind::Keyword;
    }
    if is_type(language, word) {
        return TokenKind::Type;
    }
    if matches!(word, "true" | "false" | "nullptr" | "NULL" | "null") {
        return TokenKind::Macro;
    }
    if word.chars().all(|ch| ch.is_uppercase() || ch.is_ascii_digit() || ch == '_')
        && word.chars().any(|ch| ch.is_alphabetic())
        && word.len() > 1
    {
        return TokenKind::Macro;
    }
    if followed_by_paren && word.chars().next().map(|ch| ch.is_alphabetic()).unwrap_or(false) {
        return TokenKind::Function;
    }
    TokenKind::Plain
}

fn is_keyword(language: Language, word: &str) -> bool {
    let common = matches!(
        word,
        "if" | "else"
            | "for"
            | "while"
            | "do"
            | "return"
            | "break"
            | "continue"
            | "switch"
            | "case"
            | "default"
            | "goto"
            | "struct"
            | "union"
            | "enum"
            | "class"
            | "const"
            | "static"
            | "inline"
            | "typedef"
            | "sizeof"
            | "volatile"
            | "extern"
    );
    if common {
        return true;
    }
    match language {
        Language::Cpp => matches!(
            word,
            "namespace"
                | "template"
                | "typename"
                | "concept"
                | "requires"
                | "constexpr"
                | "consteval"
                | "co_await"
                | "co_return"
                | "co_yield"
                | "public"
                | "private"
                | "protected"
                | "virtual"
                | "override"
                | "final"
                | "new"
                | "delete"
                | "this"
                | "using"
                | "try"
                | "catch"
                | "throw"
                | "noexcept"
                | "static_cast"
                | "reinterpret_cast"
                | "const_cast"
                | "decltype"
                | "alignas"
                | "alignof"
                | "operator"
                | "friend"
                | "mutable"
                | "explicit"
                | "export"
                | "import"
                | "module"
                | "auto"
        ),
        Language::C => matches!(word, "restrict" | "register" | "auto" | "_Bool"),
        Language::Rust => matches!(
            word,
            "as" | "async"
                | "await"
                | "crate"
                | "dyn"
                | "fn"
                | "impl"
                | "in"
                | "let"
                | "loop"
                | "match"
                | "mod"
                | "move"
                | "mut"
                | "pub"
                | "ref"
                | "self"
                | "Self"
                | "super"
                | "trait"
                | "type"
                | "unsafe"
                | "use"
                | "where"
                | "yield"
        ),
        Language::Glsl => matches!(
            word,
            "layout"
                | "in"
                | "out"
                | "uniform"
                | "varying"
                | "attribute"
                | "discard"
                | "precision"
                | "highp"
                | "mediump"
                | "lowp"
                | "sampler2D"
                | "samplerCube"
                | "invariant"
        ),
        _ => false,
    }
}

fn is_type(language: Language, word: &str) -> bool {
    let common = matches!(
        word,
        "void"
            | "bool"
            | "char"
            | "short"
            | "int"
            | "long"
            | "float"
            | "double"
            | "signed"
            | "unsigned"
            | "wchar_t"
            | "size_t"
            | "uint8_t"
            | "uint16_t"
            | "uint32_t"
            | "uint64_t"
            | "int8_t"
            | "int16_t"
            | "int32_t"
            | "int64_t"
    );
    if common {
        return true;
    }
    match language {
        Language::Rust => matches!(
            word,
            "u8" | "u16"
                | "u32"
                | "u64"
                | "u128"
                | "usize"
                | "i8"
                | "i16"
                | "i32"
                | "i64"
                | "i128"
                | "isize"
                | "f32"
                | "f64"
                | "bool"
                | "char"
                | "str"
                | "String"
                | "Vec"
                | "Option"
                | "Result"
                | "Box"
                | "Arc"
                | "Rc"
        ),
        Language::Glsl => matches!(word, "vec2" | "vec3" | "vec4" | "mat3" | "mat4" | "ivec2" | "ivec3"),
        Language::Cpp | Language::C => matches!(
            word,
            "std" | "string" | "vector" | "array" | "span" | "optional" | "unordered_map" | "unique_ptr" | "shared_ptr"
                | "NeonFrame" | "string_view" | "size_t" | "ptrdiff_t" | "variant" | "tuple"
                | "int8_t" | "int16_t" | "int32_t" | "int64_t"
                | "uint8_t" | "uint16_t" | "uint32_t" | "uint64_t"
        ),
        _ => false,
    }
}

fn is_hash_keyword(language: Language, word: &str) -> bool {
    matches!(language, Language::Python)
        && matches!(
            word,
            "def" | "class" | "import" | "from" | "as" | "if" | "elif" | "else" | "for" | "while"
                | "return" | "with" | "try" | "except" | "finally" | "raise" | "lambda" | "None"
                | "True" | "False" | "and" | "or" | "not" | "in" | "is" | "pass" | "yield"
        )
}

fn highlight_json(text: &str) -> Vec<Token> {
    let bytes = text.as_bytes();
    let mut tokens = Vec::new();
    let mut index = 0;
    while index < bytes.len() {
        match bytes[index] {
            b'"' => {
                let start = index;
                index += 1;
                while index < bytes.len() {
                    if bytes[index] == b'\\' {
                        index += 2;
                        continue;
                    }
                    if bytes[index] == b'"' {
                        index += 1;
                        break;
                    }
                    index += 1;
                }
                let end = index.min(bytes.len());
                let mut look = end;
                while look < bytes.len() && bytes[look] == b' ' {
                    look += 1;
                }
                let kind = if look < bytes.len() && bytes[look] == b':' {
                    TokenKind::Field
                } else {
                    TokenKind::String
                };
                tokens.push(Token::new(start, end, kind));
            }
            b'-' | b'0'..=b'9' => {
                let start = index;
                index += 1;
                while index < bytes.len()
                    && (bytes[index].is_ascii_digit()
                        || matches!(bytes[index], b'.' | b'e' | b'E' | b'+' | b'-'))
                {
                    index += 1;
                }
                tokens.push(Token::new(start, index, TokenKind::Number));
            }
            b't' if text[index..].starts_with("true") => {
                tokens.push(Token::new(index, index + 4, TokenKind::Keyword));
                index += 4;
            }
            b'f' if text[index..].starts_with("false") => {
                tokens.push(Token::new(index, index + 5, TokenKind::Keyword));
                index += 5;
            }
            b'n' if text[index..].starts_with("null") => {
                tokens.push(Token::new(index, index + 4, TokenKind::Keyword));
                index += 4;
            }
            // The colon is structural: keys and values already carry their own
            // colour, so leaving it plain keeps `"name": "Cube"` readable.
            b'{' | b'}' | b'[' | b']' | b',' => {
                tokens.push(Token::new(index, index + 1, TokenKind::Punct));
                index += 1;
            }
            _ => index += 1,
        }
    }
    merge(tokens)
}

fn highlight_toml(text: &str) -> Vec<Token> {
    let trimmed = text.trim_start();
    if trimmed.starts_with('#') {
        let offset = text.len() - trimmed.len();
        return vec![Token::new(offset, text.len(), TokenKind::Comment)];
    }
    if trimmed.starts_with('[') {
        let offset = text.len() - trimmed.len();
        return vec![Token::new(offset, text.len(), TokenKind::Type)];
    }
    let mut tokens = Vec::new();
    let bytes = text.as_bytes();
    let mut index = 0;
    while index < bytes.len() {
        match bytes[index] {
            b'#' => {
                tokens.push(Token::new(index, text.len(), TokenKind::Comment));
                break;
            }
            b'"' | b'\'' => {
                let quote = bytes[index];
                let start = index;
                index += 1;
                while index < bytes.len() && bytes[index] != quote {
                    index += 1;
                }
                index = (index + 1).min(text.len());
                tokens.push(Token::new(start, index, TokenKind::String));
            }
            byte if is_ident_start(byte) => {
                let start = index;
                while index < bytes.len() && (is_ident_continue(bytes[index]) || bytes[index] == b'-')
                {
                    index += 1;
                }
                let mut look = index;
                while look < bytes.len() && bytes[look] == b' ' {
                    look += 1;
                }
                if look < bytes.len() && bytes[look] == b'=' {
                    tokens.push(Token::new(start, index, TokenKind::Field));
                }
            }
            byte if byte.is_ascii_digit() => {
                let start = index;
                while index < bytes.len()
                    && (bytes[index].is_ascii_alphanumeric() || bytes[index] == b'.')
                {
                    index += 1;
                }
                tokens.push(Token::new(start, index, TokenKind::Number));
            }
            _ => index += 1,
        }
    }
    merge(tokens)
}

fn highlight_markdown(text: &str) -> Vec<Token> {
    let trimmed = text.trim_start();
    if trimmed.starts_with('#') {
        return vec![Token::new(0, text.len(), TokenKind::Keyword)];
    }
    if trimmed.starts_with("```") {
        return vec![Token::new(0, text.len(), TokenKind::Preprocessor)];
    }
    let mut tokens = Vec::new();
    let bytes = text.as_bytes();
    let mut index = 0;
    while index < bytes.len() {
        match bytes[index] {
            b'`' => {
                let start = index;
                index += 1;
                while index < bytes.len() && bytes[index] != b'`' {
                    index += 1;
                }
                index = (index + 1).min(text.len());
                tokens.push(Token::new(start, index, TokenKind::String));
            }
            b'[' => {
                let start = index;
                while index < bytes.len() && bytes[index] != b']' {
                    index += 1;
                }
                index = (index + 1).min(text.len());
                tokens.push(Token::new(start, index, TokenKind::Function));
            }
            b'*' if index + 1 < bytes.len() && bytes[index + 1] == b'*' => {
                let start = index;
                index += 2;
                while index + 1 < bytes.len()
                    && !(bytes[index] == b'*' && bytes[index + 1] == b'*')
                {
                    index += 1;
                }
                index = (index + 2).min(text.len());
                tokens.push(Token::new(start, index, TokenKind::Type));
            }
            _ => index += 1,
        }
    }
    merge(tokens)
}

/// Joins adjacent tokens of the same kind so the renderer emits fewer runs.
fn merge(tokens: Vec<Token>) -> Vec<Token> {
    let mut merged: Vec<Token> = Vec::with_capacity(tokens.len());
    for token in tokens {
        if token.end <= token.start {
            continue;
        }
        match merged.last_mut() {
            Some(previous) if previous.kind == token.kind && previous.end == token.start => {
                previous.end = token.end;
            }
            _ => merged.push(token),
        }
    }
    merged
}

#[cfg(test)]
mod tests {
    use super::*;

    fn kinds(language: Language, text: &str) -> Vec<(String, TokenKind)> {
        let mut highlighter = Highlighter::new(language);
        highlighter
            .line(text)
            .into_iter()
            .map(|token| (text[token.start..token.end].to_string(), token.kind))
            .collect()
    }

    #[test]
    fn detects_languages() {
        assert_eq!(Language::from_path("game/main.cpp"), Language::Cpp);
        assert_eq!(Language::from_path("engine/core.h"), Language::C);
        assert_eq!(Language::from_path("crates/neon-core/src/lib.rs"), Language::Rust);
        assert_eq!(Language::from_path("assets/level.scene.json"), Language::Json);
        assert_eq!(Language::from_path("CMakeLists.txt"), Language::CMake);
        assert_eq!(Language::from_path("shader.frag"), Language::Glsl);
        assert_eq!(Language::from_path("README.md"), Language::Markdown);
        assert_eq!(Language::from_path("data.bin"), Language::Plain);
    }

    #[test]
    fn highlights_cpp() {
        let tokens = kinds(Language::Cpp, "int main() { return 0; } // done");
        assert!(tokens.contains(&("int".to_string(), TokenKind::Type)));
        assert!(tokens.contains(&("main".to_string(), TokenKind::Function)));
        assert!(tokens.contains(&("return".to_string(), TokenKind::Keyword)));
        assert!(tokens.contains(&("// done".to_string(), TokenKind::Comment)));
    }

    #[test]
    fn tracks_block_comments_across_lines() {
        let mut highlighter = Highlighter::new(Language::Cpp);
        let first = highlighter.line("/* start");
        assert_eq!(first[0].kind, TokenKind::Comment);
        let second = highlighter.line("still inside");
        assert_eq!(second[0].kind, TokenKind::Comment);
        let third = highlighter.line("end */ int x = 1;");
        assert!(third.iter().any(|token| token.kind == TokenKind::Comment));
        assert!(third.iter().any(|token| token.kind == TokenKind::Type));
        assert_eq!(highlighter.state.block_comment_depth, 0);
    }

    #[test]
    fn highlights_preprocessor_and_strings() {
        let tokens = kinds(Language::Cpp, "#include <vector>");
        assert_eq!(tokens[0].1, TokenKind::Preprocessor);
        let tokens = kinds(Language::Cpp, "auto name = \"player\";");
        assert!(tokens.contains(&("\"player\"".to_string(), TokenKind::String)));
        let tokens = kinds(Language::Cpp, "#define MAX_ENTITIES 4096");
        assert_eq!(tokens[0].1, TokenKind::Preprocessor);
    }

    #[test]
    fn highlights_json() {
        let tokens = kinds(Language::Json, "  \"name\": \"Cube\",");
        assert_eq!(tokens[0], ("\"name\"".to_string(), TokenKind::Field));
        assert_eq!(tokens[1], ("\"Cube\"".to_string(), TokenKind::String));
        let tokens = kinds(Language::Json, "\"handle\": \"7\"");
        assert_eq!(tokens[0].1, TokenKind::Field);
    }

    #[test]
    fn highlights_python_comments() {
        let tokens = kinds(Language::Python, "def build():  # compile");
        assert!(tokens.contains(&("def".to_string(), TokenKind::Keyword)));
        assert!(tokens.contains(&("# compile".to_string(), TokenKind::Comment)));
    }

    #[test]
    fn merges_adjacent_tokens() {
        let mut highlighter = Highlighter::new(Language::Cpp);
        let tokens = highlighter.line("a + b");
        assert_eq!(tokens.len(), 1);
        assert_eq!(tokens[0].kind, TokenKind::Punct);
    }

    #[test]
    fn full_documents_are_consistent() {
        let mut highlighter = Highlighter::new(Language::Cpp);
        let lines = vec![
            "/*".to_string(),
            " * header".to_string(),
            " */".to_string(),
            "int value = 3;".to_string(),
        ];
        let tokens = highlighter.document(&lines);
        assert_eq!(tokens.len(), 4);
        assert_eq!(tokens[3][0].kind, TokenKind::Type);
    }
}
