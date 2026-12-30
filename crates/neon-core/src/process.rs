//! Process launching shared by the IDE console and the MCP server.
//!
//! Two shapes are needed:
//!
//! * [`run`] — run a command to completion with a timeout and collect its
//!   output. This is what MCP tools use; they must never hang an agent.
//! * [`Job`] — start a command and stream its output line by line while the IDE
//!   stays responsive. Builds and test runs use this.

use std::io::{BufRead, BufReader, Read};
use std::path::{Path, PathBuf};
use std::process::{Child, Command, Stdio};
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::thread;
use std::time::{Duration, Instant};

/// Which stream a line came from.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Stream {
    /// Standard output.
    Stdout,
    /// Standard error.
    Stderr,
}

/// One line of captured output.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct LogLine {
    /// Originating stream.
    pub stream: Stream,
    /// Line text without the trailing newline.
    pub text: String,
}

impl LogLine {
    /// Creates a stdout line.
    pub fn stdout(text: impl Into<String>) -> Self {
        Self {
            stream: Stream::Stdout,
            text: text.into(),
        }
    }

    /// Creates a stderr line.
    pub fn stderr(text: impl Into<String>) -> Self {
        Self {
            stream: Stream::Stderr,
            text: text.into(),
        }
    }
}

/// The complete result of a finished command.
#[derive(Clone, Debug)]
pub struct Output {
    /// Exit code, `None` when the process was terminated by a signal.
    pub code: Option<i32>,
    /// Captured standard output.
    pub stdout: String,
    /// Captured standard error.
    pub stderr: String,
    /// Whether the timeout elapsed and the process was killed.
    pub timed_out: bool,
    /// Wall clock duration.
    pub duration: Duration,
    /// The command line as it was spawned, for logs and error messages.
    pub command_line: String,
}

impl Output {
    /// `true` when the process exited successfully.
    pub fn success(&self) -> bool {
        self.code == Some(0) && !self.timed_out
    }

    /// Parses `stdout` as JSON when the command prints a JSON document.
    pub fn json(&self) -> Option<crate::json::Json> {
        let trimmed = self.stdout.trim();
        if !(trimmed.starts_with('{') || trimmed.starts_with('[')) {
            return None;
        }
        crate::json::Json::parse(trimmed).ok()
    }

    /// A short description of the failure, used in tool results.
    pub fn failure_reason(&self) -> String {
        if self.timed_out {
            return "timed out".to_string();
        }
        let detail = if !self.stderr.trim().is_empty() {
            self.stderr.trim()
        } else {
            self.stdout.trim()
        };
        let first_line = detail.lines().next().unwrap_or("").trim();
        match self.code {
            Some(code) if first_line.is_empty() => format!("exited with code {code}"),
            Some(code) => format!("exited with code {code}: {first_line}"),
            None => format!("terminated: {first_line}"),
        }
    }
}

/// Renders a command line for display without invoking a shell.
pub fn command_line(program: &Path, args: &[String]) -> String {
    let mut text = program.display().to_string();
    for argument in args {
        text.push(' ');
        if argument.contains(' ') || argument.contains('"') {
            text.push('"');
            text.push_str(&argument.replace('"', "\\\""));
            text.push('"');
        } else {
            text.push_str(argument);
        }
    }
    text
}

fn build_command(program: &Path, args: &[String], cwd: &Path) -> Command {
    let mut command = Command::new(program);
    command
        .args(args)
        .current_dir(cwd)
        .stdin(Stdio::null())
        .stdout(Stdio::piped())
        .stderr(Stdio::piped());
    command
}

/// Runs a command to completion, killing it when `timeout` elapses.
pub fn run(
    program: &Path,
    args: &[String],
    cwd: &Path,
    timeout: Option<Duration>,
) -> std::io::Result<Output> {
    let started = Instant::now();
    let mut command = build_command(program, args, cwd);
    let mut child = command.spawn()?;

    // Readers report through channels so that a killed child which left a
    // grandchild holding the pipe open can never stall the caller.
    let stdout_rx = read_async(child.stdout.take());
    let stderr_rx = read_async(child.stderr.take());

    let mut timed_out = false;
    let mut code = None;
    loop {
        match child.try_wait() {
            Ok(Some(status)) => {
                code = status.code();
                break;
            }
            Ok(None) => {}
            Err(error) => {
                let _ = child.kill();
                return Err(error);
            }
        }
        if let Some(limit) = timeout {
            if started.elapsed() > limit {
                let _ = child.kill();
                let _ = child.wait();
                timed_out = true;
                break;
            }
        }
        thread::sleep(Duration::from_millis(4));
    }

    let grace = if timed_out {
        Duration::from_millis(250)
    } else {
        Duration::from_secs(120)
    };
    let collect = |receiver: Option<std::sync::mpsc::Receiver<Vec<u8>>>| {
        receiver
            .and_then(|receiver| receiver.recv_timeout(grace).ok())
            .map(|bytes| String::from_utf8_lossy(&bytes).into_owned())
            .unwrap_or_default()
    };
    let stdout = collect(stdout_rx);
    let stderr = collect(stderr_rx);

    Ok(Output {
        code,
        stdout,
        stderr,
        timed_out,
        duration: started.elapsed(),
        command_line: command_line(program, args),
    })
}

/// Drains a pipe on a background thread and reports the bytes when it closes.
fn read_async(
    stream: Option<impl Read + Send + 'static>,
) -> Option<std::sync::mpsc::Receiver<Vec<u8>>> {
    let mut stream = stream?;
    let (sender, receiver) = std::sync::mpsc::channel();
    thread::spawn(move || {
        let mut buffer = Vec::new();
        let _ = stream.read_to_end(&mut buffer);
        let _ = sender.send(buffer);
    });
    Some(receiver)
}

/// A long-running child process whose output is streamed line by line.
pub struct Job {
    program: PathBuf,
    args: Vec<String>,
    child: Arc<Mutex<Option<Child>>>,
    lines: Arc<Mutex<Vec<LogLine>>>,
    finished: Arc<AtomicBool>,
    exit_code: Arc<Mutex<Option<i32>>>,
    started: Instant,
    command_line: String,
}

impl Job {
    /// Starts a command with piped output.
    pub fn spawn(program: &Path, args: &[String], cwd: &Path) -> std::io::Result<Self> {
        let mut command = build_command(program, args, cwd);
        let mut child = command.spawn()?;

        let lines = Arc::new(Mutex::new(Vec::new()));
        let finished = Arc::new(AtomicBool::new(false));
        let exit_code = Arc::new(Mutex::new(None));

        let mut readers: Vec<(Stream, Box<dyn Read + Send>)> = Vec::new();
        if let Some(stdout) = child.stdout.take() {
            readers.push((Stream::Stdout, Box::new(stdout)));
        }
        if let Some(stderr) = child.stderr.take() {
            readers.push((Stream::Stderr, Box::new(stderr)));
        }
        for (stream, pipe) in readers {
            let lines = Arc::clone(&lines);
            thread::spawn(move || {
                let reader = BufReader::new(pipe);
                for line in reader.lines() {
                    match line {
                        Ok(text) => {
                            if let Ok(mut guard) = lines.lock() {
                                if guard.len() >= 20_000 {
                                    let drain = guard.len() - 10_000;
                                    guard.drain(..drain);
                                }
                                guard.push(LogLine { stream, text });
                            }
                        }
                        Err(_) => break,
                    }
                }
            });
        }

        let handle = Arc::new(Mutex::new(Some(child)));
        let watcher_handle = Arc::clone(&handle);
        let watcher_finished = Arc::clone(&finished);
        let watcher_code = Arc::clone(&exit_code);
        thread::spawn(move || loop {
            {
                let mut guard = match watcher_handle.lock() {
                    Ok(guard) => guard,
                    Err(_) => break,
                };
                match guard.as_mut() {
                    Some(child) => match child.try_wait() {
                        Ok(Some(status)) => {
                            if let Ok(mut code) = watcher_code.lock() {
                                *code = status.code();
                            }
                            watcher_finished.store(true, Ordering::SeqCst);
                            break;
                        }
                        Ok(None) => {}
                        Err(_) => {
                            watcher_finished.store(true, Ordering::SeqCst);
                            break;
                        }
                    },
                    None => break,
                }
            }
            thread::sleep(Duration::from_millis(60));
        });

        Ok(Self {
            program: program.to_path_buf(),
            args: args.to_vec(),
            child: handle,
            lines,
            finished,
            exit_code,
            started: Instant::now(),
            command_line: command_line(program, args),
        })
    }

    /// The command line being run.
    pub fn command_line(&self) -> &str {
        &self.command_line
    }

    /// The program being run.
    pub fn program(&self) -> &Path {
        &self.program
    }

    /// The arguments being passed.
    pub fn args(&self) -> &[String] {
        &self.args
    }

    /// Takes the lines captured since the previous call.
    pub fn drain(&self) -> Vec<LogLine> {
        match self.lines.lock() {
            Ok(mut guard) => std::mem::take(&mut *guard),
            Err(_) => Vec::new(),
        }
    }

    /// `true` while the child is still running.
    pub fn is_running(&self) -> bool {
        !self.finished.load(Ordering::SeqCst)
    }

    /// The exit code once the child finished.
    pub fn exit_code(&self) -> Option<i32> {
        self.exit_code.lock().ok().and_then(|guard| *guard)
    }

    /// How long the job has been running.
    pub fn elapsed(&self) -> Duration {
        self.started.elapsed()
    }

    /// Terminates the child process.
    pub fn kill(&self) {
        if let Ok(mut guard) = self.child.lock() {
            if let Some(child) = guard.as_mut() {
                let _ = child.kill();
            }
        }
    }
}

impl Drop for Job {
    fn drop(&mut self) {
        if let Ok(mut guard) = self.child.lock() {
            if let Some(mut child) = guard.take() {
                let _ = child.kill();
                let _ = child.wait();
            }
        }
        self.finished.store(true, Ordering::SeqCst);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[cfg(unix)]
    fn sh(script: &str) -> (PathBuf, Vec<String>) {
        (
            PathBuf::from("/bin/sh"),
            vec!["-c".to_string(), script.to_string()],
        )
    }

    #[cfg(unix)]
    #[test]
    fn captures_output_and_exit_code() {
        let (program, args) = sh("echo hello; echo bad 1>&2; exit 3");
        let cwd = std::env::temp_dir();
        let output = run(&program, &args, &cwd, Some(Duration::from_secs(10))).unwrap();
        assert_eq!(output.code, Some(3));
        assert!(output.stdout.contains("hello"));
        assert!(output.stderr.contains("bad"));
        assert!(!output.success());
        assert!(output.failure_reason().contains("code 3"));
    }

    #[cfg(unix)]
    #[test]
    fn enforces_timeouts() {
        let (program, args) = sh("sleep 5");
        let cwd = std::env::temp_dir();
        let output = run(&program, &args, &cwd, Some(Duration::from_millis(120))).unwrap();
        assert!(output.timed_out);
        assert!(output.duration < Duration::from_secs(4));
    }

    #[cfg(unix)]
    #[test]
    fn streams_lines_from_jobs() {
        let (program, args) = sh("echo one; echo two; echo three");
        let cwd = std::env::temp_dir();
        let job = Job::spawn(&program, &args, &cwd).unwrap();
        let deadline = Instant::now() + Duration::from_secs(10);
        let mut collected = Vec::new();
        while Instant::now() < deadline {
            collected.extend(job.drain().into_iter().map(|line| line.text));
            if !job.is_running() {
                break;
            }
            thread::sleep(Duration::from_millis(10));
        }
        collected.extend(job.drain().into_iter().map(|line| line.text));
        assert!(
            collected.iter().any(|line| line == "three"),
            "collected: {collected:?}"
        );
        assert_eq!(job.exit_code(), Some(0));
    }

    #[test]
    fn dropping_running_job_terminates_quickly() {
        #[cfg(unix)]
        let (program, args) = sh("sleep 5");
        #[cfg(windows)]
        let (program, args) = (
            PathBuf::from("cmd"),
            vec!["/C".to_string(), "ping -n 10 127.0.0.1 > nul".to_string()],
        );
        let cwd = std::env::temp_dir();
        let job = Job::spawn(&program, &args, &cwd).unwrap();
        let started = Instant::now();
        drop(job);
        assert!(
            started.elapsed() < Duration::from_secs(3),
            "dropping a running Job should kill and reap it promptly"
        );
    }

    #[test]
    fn formats_command_lines() {
        let text = command_line(
            Path::new("/usr/bin/neon"),
            &["scene".to_string(), "my level".to_string()],
        );
        assert_eq!(text, "/usr/bin/neon scene \"my level\"");
    }
}
