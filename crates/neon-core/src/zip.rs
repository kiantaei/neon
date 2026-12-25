//! A dependency-free ZIP writer used to build the release archives.
//!
//! The archives are written with *stored* (uncompressed) entries. That keeps
//! the packager free of compression libraries while producing byte-exact,
//! universally readable `.zip` files — the release pipeline cares about
//! determinism and reproducibility far more than about a few megabytes.

use std::fs;
use std::io;
use std::path::{Path, PathBuf};
use std::time::{SystemTime, UNIX_EPOCH};

/// One file inside an archive.
#[derive(Clone, Debug)]
pub struct Entry {
    /// Path inside the archive, always `/` separated.
    pub name: String,
    /// File contents.
    pub data: Vec<u8>,
    /// Unix mode bits used to mark executables.
    pub mode: u32,
    /// Modification timestamp in DOS format.
    pub dos_time: u16,
    /// Modification date in DOS format.
    pub dos_date: u16,
}

/// Builds `.zip` archives.
#[derive(Clone, Debug, Default)]
pub struct ZipWriter {
    entries: Vec<Entry>,
    root: Option<PathBuf>,
}

impl ZipWriter {
    /// A new, empty archive.
    pub fn new() -> Self {
        Self::default()
    }

    /// A new archive whose entries are collected from a directory on disk.
    pub fn with_root(root: impl AsRef<Path>) -> Self {
        Self {
            entries: Vec::new(),
            root: Some(root.as_ref().to_path_buf()),
        }
    }

    /// Number of entries added so far.
    pub fn len(&self) -> usize {
        self.entries.len()
    }

    /// `true` when nothing has been added.
    pub fn is_empty(&self) -> bool {
        self.entries.is_empty()
    }

    /// Adds a file from memory. The name is normalised to `/` separators.
    pub fn add_bytes(&mut self, name: &str, data: Vec<u8>) {
        let name = normalise_name(name);
        let executable = is_executable_name(&name);
        let now = SystemTime::now();
        self.entries.push(Entry {
            name,
            data,
            mode: if executable { 0o755 } else { 0o644 },
            dos_time: dos_time_from(now),
            dos_date: dos_date_from(now),
        });
    }

    /// Adds a UTF-8 text file.
    pub fn add_text(&mut self, name: &str, text: &str) {
        self.add_bytes(name, text.as_bytes().to_vec());
    }

    /// Adds a file from disk under `name_in_zip`, preserving its mode.
    pub fn add_file(&mut self, name_in_zip: &str, path: impl AsRef<Path>) -> io::Result<()> {
        let path = path.as_ref();
        let data = fs::read(path)?;
        let name = normalise_name(name_in_zip);
        let metadata = fs::metadata(path).ok();
        let modified = metadata
            .as_ref()
            .and_then(|meta| meta.modified().ok())
            .unwrap_or_else(SystemTime::now);
        let executable = metadata
            .as_ref()
            .map(permissions_mode)
            .map(|mode| mode & 0o111 != 0)
            .unwrap_or_else(|| is_executable_name(&name));
        self.entries.push(Entry {
            name,
            data,
            mode: if executable { 0o755 } else { 0o644 },
            dos_time: dos_time_from(modified),
            dos_date: dos_date_from(modified),
        });
        Ok(())
    }

    /// Adds `path` under the same name it has inside `root`.
    pub fn add_file_relative(&mut self, root: impl AsRef<Path>, path: impl AsRef<Path>) -> io::Result<()> {
        let root = root.as_ref();
        let path = path.as_ref();
        let relative = path.strip_prefix(root).unwrap_or(path);
        let name = relative
            .components()
            .map(|component| component.as_os_str().to_string_lossy().into_owned())
            .collect::<Vec<_>>()
            .join("/");
        if name.is_empty() {
            return Ok(());
        }
        self.add_file(&name, path)
    }

    /// Recursively adds a directory tree, skipping `.git` and build output.
    pub fn add_directory(&mut self, directory: impl AsRef<Path>, prefix: &str) -> io::Result<()> {
        let directory = directory.as_ref();
        self.add_directory_inner(directory, directory, prefix)
    }

    fn add_directory_inner(&mut self, root: &Path, directory: &Path, prefix: &str) -> io::Result<()> {
        let mut items: Vec<PathBuf> = fs::read_dir(directory)?
            .flatten()
            .map(|item| item.path())
            .collect();
        items.sort();
        for path in items {
            let name = path
                .file_name()
                .map(|name| name.to_string_lossy().into_owned())
                .unwrap_or_default();
            if path.is_dir() {
                if matches!(
                    name.as_str(),
                    ".git" | "build" | "dist" | "target" | "node_modules" | "__pycache__" | "out"
                ) {
                    continue;
                }
                self.add_directory_inner(root, &path, prefix)?;
            } else {
                let relative = path.strip_prefix(root).unwrap_or(&path);
                let entry_name = format!("{prefix}/{}", relative.to_string_lossy().replace('\\', "/"));
                self.add_file(&entry_name, path)?;
            }
        }
        Ok(())
    }

    /// Sorts entries by name so that archives are reproducible.
    pub fn sort(&mut self) {
        self.entries.sort_by(|left, right| left.name.cmp(&right.name));
    }

    /// Writes the archive to `path`.
    pub fn write_to(&self, path: impl AsRef<Path>) -> io::Result<()> {
        let path = path.as_ref();
        if let Some(parent) = path.parent() {
            if !parent.as_os_str().is_empty() {
                fs::create_dir_all(parent)?;
            }
        }
        let bytes = self.to_bytes();
        fs::write(path, bytes)
    }

    /// Serialises the archive into memory.
    pub fn to_bytes(&self) -> Vec<u8> {
        let mut body: Vec<u8> = Vec::new();
        let mut directory: Vec<u8> = Vec::new();
        let mut offset: u32 = 0;

        for entry in &self.entries {
            let name = entry.name.as_bytes();
            let crc = crc32(&entry.data);
            let size = entry.data.len() as u32;

            // Local file header.
            body.extend_from_slice(&0x0403_4b50u32.to_le_bytes());
            body.extend_from_slice(&20u16.to_le_bytes()); // version needed
            body.extend_from_slice(&0u16.to_le_bytes()); // flags
            body.extend_from_slice(&0u16.to_le_bytes()); // method: stored
            body.extend_from_slice(&entry.dos_time.to_le_bytes());
            body.extend_from_slice(&entry.dos_date.to_le_bytes());
            body.extend_from_slice(&crc.to_le_bytes());
            body.extend_from_slice(&size.to_le_bytes());
            body.extend_from_slice(&size.to_le_bytes());
            body.extend_from_slice(&(name.len() as u16).to_le_bytes());
            body.extend_from_slice(&0u16.to_le_bytes()); // extra length
            body.extend_from_slice(name);
            body.extend_from_slice(&entry.data);

            // Central directory record.
            directory.extend_from_slice(&0x0201_4b50u32.to_le_bytes());
            directory.extend_from_slice(&((3u16 << 8) | 20).to_le_bytes()); // made by unix
            directory.extend_from_slice(&20u16.to_le_bytes());
            directory.extend_from_slice(&0u16.to_le_bytes());
            directory.extend_from_slice(&0u16.to_le_bytes());
            directory.extend_from_slice(&entry.dos_time.to_le_bytes());
            directory.extend_from_slice(&entry.dos_date.to_le_bytes());
            directory.extend_from_slice(&crc.to_le_bytes());
            directory.extend_from_slice(&size.to_le_bytes());
            directory.extend_from_slice(&size.to_le_bytes());
            directory.extend_from_slice(&(name.len() as u16).to_le_bytes());
            directory.extend_from_slice(&0u16.to_le_bytes()); // extra
            directory.extend_from_slice(&0u16.to_le_bytes()); // comment
            directory.extend_from_slice(&0u16.to_le_bytes()); // disk
            directory.extend_from_slice(&0u16.to_le_bytes()); // internal attributes
            directory.extend_from_slice(&(entry.mode << 16).to_le_bytes()); // external attributes
            directory.extend_from_slice(&offset.to_le_bytes());
            directory.extend_from_slice(name);

            offset = offset.wrapping_add(
                30 + name.len() as u32 + size,
            );
        }

        let directory_offset = offset;
        let directory_size = directory.len() as u32;
        let mut out = body;
        out.extend_from_slice(&directory);
        out.extend_from_slice(&0x0605_4b50u32.to_le_bytes());
        out.extend_from_slice(&0u16.to_le_bytes()); // this disk
        out.extend_from_slice(&0u16.to_le_bytes()); // disk with directory
        out.extend_from_slice(&(self.entries.len() as u16).to_le_bytes());
        out.extend_from_slice(&(self.entries.len() as u16).to_le_bytes());
        out.extend_from_slice(&directory_size.to_le_bytes());
        out.extend_from_slice(&directory_offset.to_le_bytes());
        out.extend_from_slice(&0u16.to_le_bytes()); // comment length
        out
    }
}

fn normalise_name(name: &str) -> String {
    name.replace('\\', "/").trim_start_matches('/').to_string()
}

fn is_executable_name(name: &str) -> bool {
    let base = name.rsplit('/').next().unwrap_or(name);
    if cfg!(windows) {
        base.ends_with(".exe")
    } else {
        !base.contains('.') || base.ends_with(".sh") || base.ends_with(".bat")
    }
}

fn permissions_mode(metadata: &fs::Metadata) -> u32 {
    #[cfg(unix)]
    {
        use std::os::unix::fs::PermissionsExt;
        metadata.permissions().mode()
    }
    #[cfg(not(unix))]
    {
        let _ = metadata;
        0
    }
}

/// Builds the DOS date word for a timestamp.
pub fn dos_date_from(time: SystemTime) -> u16 {
    let (year, month, day) = civil_from_unix(time);
    let year = (year.clamp(1980, 2107) - 1980) as u16;
    (year << 9) | ((month as u16) << 5) | day as u16
}

/// Builds the DOS time word for a timestamp.
pub fn dos_time_from(time: SystemTime) -> u16 {
    let seconds = seconds_since_midnight(time);
    let hours = (seconds / 3600) as u16;
    let minutes = ((seconds % 3600) / 60) as u16;
    let secs = (seconds % 60) as u16;
    (hours << 11) | (minutes << 5) | (secs / 2)
}

fn seconds_since_midnight(time: SystemTime) -> u64 {
    let total = time
        .duration_since(UNIX_EPOCH)
        .map(|duration| duration.as_secs())
        .unwrap_or(0);
    total % 86_400
}

fn civil_from_unix(time: SystemTime) -> (i32, u32, u32) {
    let days = (time
        .duration_since(UNIX_EPOCH)
        .map(|duration| duration.as_secs() / 86_400)
        .unwrap_or(0)) as i64;
    // Howard Hinnant's civil_from_days algorithm.
    let z = days + 719_468;
    let era = if z >= 0 { z } else { z - 146_096 } / 146_097;
    let doe = (z - era * 146_097) as i64;
    let yoe = (doe - doe / 1460 + doe / 36_524 - doe / 146_096) / 365;
    let y = yoe + era * 400;
    let doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    let mp = (5 * doy + 2) / 153;
    let d = doy - (153 * mp + 2) / 5 + 1;
    let m = if mp < 10 { mp + 3 } else { mp - 9 };
    let year = if m <= 2 { y + 1 } else { y };
    (year as i32, m as u32, d as u32)
}

/// CRC-32 (IEEE 802.3), as required by the ZIP format.
pub fn crc32(data: &[u8]) -> u32 {
    let mut crc = 0xFFFF_FFFFu32;
    for byte in data {
        crc ^= *byte as u32;
        for _ in 0..8 {
            let mask = (crc & 1).wrapping_neg();
            crc = (crc >> 1) ^ (0xEDB8_8320 & mask);
        }
    }
    !crc
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn computes_known_crc32() {
        assert_eq!(crc32(b""), 0);
        assert_eq!(crc32(b"123456789"), 0xCBF4_3926);
        assert_eq!(crc32(b"NEON"), 0xCA5B_8064);
    }

    #[test]
    fn builds_a_readable_archive() {
        let mut zip = ZipWriter::new();
        zip.add_text("README.txt", "hello neon\n");
        zip.add_text("docs/guide.md", "# guide\n");
        zip.sort();
        let bytes = zip.to_bytes();
        assert_eq!(&bytes[0..4], &0x0403_4b50u32.to_le_bytes());
        // End of central directory must be present at the tail.
        let tail = &bytes[bytes.len() - 22..];
        assert_eq!(&tail[0..4], &0x0605_4b50u32.to_le_bytes());
        assert_eq!(u16::from_le_bytes([tail[10], tail[11]]), 2);
        assert!(bytes.windows(10).any(|window| window == b"README.txt"));
    }

    #[test]
    fn writes_an_archive_to_disk() {
        let directory = std::env::temp_dir().join(format!(
            "neon-zip-{}-{:?}",
            std::process::id(),
            std::thread::current().id()
        ));
        let mut zip = ZipWriter::new();
        zip.add_text("a.txt", "a");
        let path = directory.join("out.zip");
        zip.write_to(&path).unwrap();
        assert!(path.is_file());
        let contents = fs::read(&path).unwrap();
        assert_eq!(contents, zip.to_bytes());
        fs::remove_dir_all(&directory).unwrap();
    }

    #[test]
    fn archives_a_directory_tree() {
        let root = std::env::temp_dir().join(format!(
            "neon-zip-tree-{}-{:?}",
            std::process::id(),
            std::thread::current().id()
        ));
        fs::create_dir_all(root.join("sub")).unwrap();
        fs::write(root.join("top.txt"), "top").unwrap();
        fs::write(root.join("sub").join("inner.txt"), "inner").unwrap();
        let mut zip = ZipWriter::new();
        zip.add_directory(&root, "bundle").unwrap();
        let names: Vec<&str> = zip.entries.iter().map(|entry| entry.name.as_str()).collect();
        assert!(names.contains(&"bundle/top.txt"), "{names:?}");
        assert!(names.contains(&"bundle/sub/inner.txt"), "{names:?}");
        fs::remove_dir_all(&root).unwrap();
    }

    #[test]
    fn dos_dates_are_plausible() {
        let time = UNIX_EPOCH + std::time::Duration::from_secs(1_700_000_000);
        let date = dos_date_from(time);
        let year = 1980 + ((date >> 9) & 0x7F);
        let month = (date >> 5) & 0x0F;
        let day = date & 0x1F;
        assert!((2023..=2024).contains(&year));
        assert!((1..=12).contains(&month));
        assert!((1..=31).contains(&day));
        let time_word = dos_time_from(time);
        assert!(time_word >> 11 <= 23);
    }
}
