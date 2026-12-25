//! In-IDE debugging: run something, capture everything, explain what broke.
//!
//! The IDE pipes every process it starts through a [`DebugLog`]. The log keeps
//! the last N lines in memory, classifies them, filters them for the panel and
//! turns a failed run into a [`CrashReport`] the user can act on — all without
//! leaving the IDE and without a debugger attach protocol.

use crate::json::Json;

/// Severity of one captured line.
#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord)]
pub enum Level {
    /// Ordinary chatter.
    Trace,
    /// Informational output.
    Info,
    /// Something suspicious but not fatal.
    Warning,
    /// A failure.
    Error,
}

impl Level {
    /// Short label used by the panel.
    pub fn as_str(self) -> &'static str {
        match self {
            Level::Trace => "trace",
            Level::Info => "info",
            Level::Warning => "warn",
            Level::Error => "error",
        }
    }

    /// `true` for [`Level::Warning`] and above.
    pub fn is_problem(self) -> bool {
        self >= Level::Warning
    }
}

/// Which pipe a line came from.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Stream {
    /// Standard output.
    Stdout,
    /// Standard error.
    Stderr,
    /// Produced by the IDE itself (commands, notices).
    Ide,
}

impl Stream {
    /// Short label used by the panel.
    pub fn as_str(self) -> &'static str {
        match self {
            Stream::Stdout => "out",
            Stream::Stderr => "err",
            Stream::Ide => "ide",
        }
    }
}

/// One captured line.
#[derive(Clone, Debug, PartialEq)]
pub struct Entry {
    /// Where it came from.
    pub stream: Stream,
    /// How bad it is.
    pub level: Level,
    /// The text, without a trailing newline.
    pub text: String,
    /// How many times this exact line repeated in a row.
    pub repeat: u32,
}

impl Entry {
    /// One formatted line, including the `×N` repeat marker.
    pub fn render(&self) -> String {
        if self.repeat > 1 {
            format!(
                "[{}] {} ×{}",
                self.stream.as_str(),
                self.text,
                self.repeat
            )
        } else {
            format!("[{}] {}", self.stream.as_str(), self.text)
        }
    }
}

/// Classifies one line of process output.
pub fn classify(text: &str) -> Level {
    let lower = text.to_ascii_lowercase();
    const ERRORS: [&str; 12] = [
        "error",
        "panic",
        "fatal",
        "failed",
        "failure",
        "assertion",
        "exception",
        "segmentation fault",
        "abort",
        "undefined reference",
        "cannot find",
        "timed out",
    ];
    const WARNINGS: [&str; 5] = ["warning", "warn", "deprecated", "retry", "skipped"];
    if ERRORS.iter().any(|needle| lower.contains(needle)) {
        return Level::Error;
    }
    if WARNINGS.iter().any(|needle| lower.contains(needle)) {
        return Level::Warning;
    }
    if text.trim().is_empty() {
        return Level::Trace;
    }
    Level::Info
}

/// A bounded, classified log of everything a session produced.
#[derive(Clone, Debug)]
pub struct DebugLog {
    entries: Vec<Entry>,
    limit: usize,
    dropped: usize,
}

impl Default for DebugLog {
    fn default() -> Self {
        Self::new(2000)
    }
}

impl DebugLog {
    /// A log that keeps at most `limit` lines.
    pub fn new(limit: usize) -> Self {
        Self {
            entries: Vec::new(),
            limit: limit.max(16),
            dropped: 0,
        }
    }

    /// Number of lines kept.
    pub fn len(&self) -> usize {
        self.entries.len()
    }

    /// `true` when nothing was captured.
    pub fn is_empty(&self) -> bool {
        self.entries.is_empty()
    }

    /// Lines dropped because the log was full.
    pub fn dropped(&self) -> usize {
        self.dropped
    }

    /// The kept entries.
    pub fn entries(&self) -> &[Entry] {
        &self.entries
    }

    /// Captures one line, collapsing immediately repeated lines.
    pub fn push(&mut self, stream: Stream, text: impl Into<String>) {
        let text = text.into();
        let text = text.trim_end_matches(['\r', '\n']).to_string();
        let level = classify(&text);
        if let Some(last) = self.entries.last_mut() {
            if last.text == text && last.stream == stream {
                last.repeat += 1;
                return;
            }
        }
        self.entries.push(Entry {
            stream,
            level,
            text,
            repeat: 1,
        });
        while self.entries.len() > self.limit {
            self.entries.remove(0);
            self.dropped += 1;
        }
    }

    /// Splits a whole captured buffer into lines and stores them.
    pub fn push_block(&mut self, stream: Stream, text: &str) {
        for line in text.lines() {
            self.push(stream, line);
        }
    }

    /// Entries at or above `minimum`.
    pub fn filtered(&self, minimum: Level) -> Vec<&Entry> {
        self.entries
            .iter()
            .filter(|entry| entry.level >= minimum)
            .collect()
    }

    /// Entries whose text contains `needle` (case insensitive).
    pub fn search(&self, needle: &str) -> Vec<&Entry> {
        let needle = needle.to_ascii_lowercase();
        if needle.is_empty() {
            return self.entries.iter().collect();
        }
        self.entries
            .iter()
            .filter(|entry| entry.text.to_ascii_lowercase().contains(&needle))
            .collect()
    }

    /// The last `count` entries.
    pub fn tail(&self, count: usize) -> Vec<&Entry> {
        let start = self.entries.len().saturating_sub(count);
        self.entries[start..].iter().collect()
    }

    /// Number of error lines.
    pub fn error_count(&self) -> usize {
        self.entries
            .iter()
            .filter(|entry| entry.level == Level::Error)
            .count()
    }

    /// Number of warning lines.
    pub fn warning_count(&self) -> usize {
        self.entries
            .iter()
            .filter(|entry| entry.level == Level::Warning)
            .count()
    }

    /// One-line summary for the status bar.
    pub fn summary(&self) -> String {
        format!(
            "{} lines · {} errors · {} warnings{}",
            self.entries.len(),
            self.error_count(),
            self.warning_count(),
            if self.dropped > 0 {
                format!(" · {} dropped", self.dropped)
            } else {
                String::new()
            }
        )
    }

    /// Clears the log.
    pub fn clear(&mut self) {
        self.entries.clear();
        self.dropped = 0;
    }

    /// The full log as text, for saving or copying into a bug report.
    pub fn to_text(&self) -> String {
        self.entries
            .iter()
            .map(Entry::render)
            .collect::<Vec<_>>()
            .join("\n")
    }

    /// The full log as tooling JSON.
    pub fn to_json(&self) -> Json {
        Json::obj([
            ("lines", Json::number(self.entries.len() as f64)),
            ("errors", Json::number(self.error_count() as f64)),
            ("warnings", Json::number(self.warning_count() as f64)),
            ("dropped", Json::number(self.dropped as f64)),
            (
                "entries",
                Json::Array(
                    self.entries
                        .iter()
                        .map(|entry| {
                            Json::obj([
                                ("stream", Json::from(entry.stream.as_str())),
                                ("level", Json::from(entry.level.as_str())),
                                ("text", Json::from(entry.text.as_str())),
                                ("repeat", Json::number(entry.repeat as f64)),
                            ])
                        })
                        .collect(),
                ),
            ),
        ])
    }
}

/// What went wrong in a failed run.
#[derive(Clone, Debug, PartialEq)]
pub struct CrashReport {
    /// One-line explanation.
    pub summary: String,
    /// Up to five most relevant lines, in the order they were captured.
    pub details: Vec<String>,
    /// Process exit code, when there was one.
    pub exit_code: Option<i32>,
}

impl CrashReport {
    /// Renders the report for the console.
    pub fn to_text(&self) -> String {
        let mut text = String::new();
        text.push_str(&format!("debug: {}\n", self.summary));
        if let Some(code) = self.exit_code {
            text.push_str(&format!("  exit code: {code}\n"));
        }
        for detail in &self.details {
            text.push_str(&format!("  {detail}\n"));
        }
        text
    }
}

/// Builds a report from captured output when a run failed.
///
/// `success` should be `false` when the process exited non-zero; a report is
/// still produced for a clean exit that printed errors, because that is usually
/// a swallowed failure.
pub fn diagnose(output: &str, exit_code: Option<i32>, success: bool) -> Option<CrashReport> {
    let mut log = DebugLog::new(4000);
    log.push_block(Stream::Stdout, output);
    let problems = log.filtered(Level::Warning);
    if success && problems.is_empty() {
        return None;
    }
    let summary = problems
        .iter()
        .find(|entry| entry.level == Level::Error)
        .map(|entry| entry.text.clone())
        .or_else(|| problems.first().map(|entry| entry.text.clone()))
        .unwrap_or_else(|| match exit_code {
            Some(code) => format!("process failed with exit code {code}"),
            None => "process failed".to_string(),
        });
    let details = problems
        .iter()
        .take(5)
        .map(|entry| entry.render())
        .collect::<Vec<_>>();
    Some(CrashReport {
        summary,
        details,
        exit_code,
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn classification_matches_the_line() {
        assert_eq!(classify("error[E0308]: mismatched types"), Level::Error);
        assert_eq!(classify("thread 'main' panicked at src/main.rs"), Level::Error);
        assert_eq!(classify("warning: unused variable"), Level::Warning);
        assert_eq!(classify("Warning: deprecated API"), Level::Warning);
        assert_eq!(classify("compiled 12 crates"), Level::Info);
        assert_eq!(classify("   "), Level::Trace);
        assert!(Level::Error.is_problem());
        assert!(!Level::Info.is_problem());
    }

    #[test]
    fn repeated_lines_collapse() {
        let mut log = DebugLog::new(32);
        for _ in 0..5 {
            log.push(Stream::Stdout, "same line");
        }
        assert_eq!(log.len(), 1);
        assert_eq!(log.entries()[0].repeat, 5);
        log.push(Stream::Stderr, "same line");
        assert_eq!(log.len(), 2);
        assert!(log.entries()[0].render().contains("×5"));
    }

    #[test]
    fn the_log_is_bounded() {
        let mut log = DebugLog::new(16);
        for index in 0..40 {
            log.push(Stream::Ide, format!("line {index}"));
        }
        assert_eq!(log.len(), 16);
        assert_eq!(log.dropped(), 24);
        assert!(log.entries()[15].text.contains("39"));
        assert!(log.summary().contains("dropped"));
    }

    #[test]
    fn filtering_and_searching_work() {
        let mut log = DebugLog::new(128);
        log.push_block(
            Stream::Stdout,
            "compiling\nwarning: something\nerror: real problem\nall done\n",
        );
        assert_eq!(log.len(), 4);
        assert_eq!(log.error_count(), 1);
        assert_eq!(log.warning_count(), 1);
        assert_eq!(log.filtered(Level::Error).len(), 1);
        assert_eq!(log.search("REAL").len(), 1);
        assert_eq!(log.tail(2).len(), 2);
        assert!(log.to_text().contains("[err]") || log.to_text().contains("[out]"));
        let json = log.to_json();
        assert_eq!(json.get("errors").and_then(Json::as_usize), Some(1));
    }

    #[test]
    fn clearing_resets_everything() {
        let mut log = DebugLog::new(16);
        log.push(Stream::Stdout, "error: nope");
        log.clear();
        assert!(log.is_empty());
        assert_eq!(log.dropped(), 0);
        assert_eq!(log.error_count(), 0);
    }

    #[test]
    fn a_failed_run_is_explained() {
        let output = "starting\nwarning: low memory\nerror: could not open scene.scene.json\n";
        let report = diagnose(output, Some(2), false).unwrap();
        assert!(report.summary.contains("could not open"));
        assert_eq!(report.exit_code, Some(2));
        assert!(report.details.len() >= 2);
        assert!(report.to_text().contains("exit code: 2"));
    }

    #[test]
    fn a_clean_run_has_no_report() {
        assert!(diagnose("all good\ncompiled\n", Some(0), true).is_none());
        let report = diagnose("all good\n", Some(0), false).unwrap();
        assert!(report.summary.contains("exit code 0"));
    }
}
