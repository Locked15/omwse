use std::{
    fs::{File, Metadata, OpenOptions},
    io::{self, Read, Seek, SeekFrom},
    path::Path,
};

const MAX_LINE: usize = 8192;
const ANCHOR: usize = 128;

fn same_file(a: &Metadata, b: &Metadata) -> bool {
    #[cfg(unix)]
    {
        use std::os::unix::fs::MetadataExt;
        (a.dev(), a.ino()) == (b.dev(), b.ino())
    }
    #[cfg(not(unix))]
    {
        a.created().ok() == b.created().ok()
    }
}

fn open(path: &Path) -> io::Result<Option<File>> {
    let mut options = OpenOptions::new();
    options.read(true);
    #[cfg(unix)]
    {
        use std::os::unix::fs::OpenOptionsExt;
        options.custom_flags(libc::O_NONBLOCK);
    }
    match options.open(path) {
        Ok(f) if f.metadata()?.is_file() => Ok(Some(f)),
        Ok(_) => Err(io::ErrorKind::InvalidInput.into()),
        Err(e) if e.kind() == io::ErrorKind::NotFound => Ok(None),
        Err(e) => Err(e),
    }
}

#[derive(Default)]
pub struct Tail {
    previous: Option<Metadata>,
    position: u64,
    anchor: Vec<u8>,
    partial: Vec<u8>,
    discard: bool,
}

impl Tail {
    // At startup consume no history, even if the old log ends mid-line.
    pub fn start(path: &Path) -> io::Result<Self> {
        let mut tail = Self::default();
        if let Some(mut f) = open(path)? {
            let len = f.seek(SeekFrom::End(0))?;
            tail.position = f.seek(SeekFrom::Start(len.saturating_sub(ANCHOR as u64)))?;
            f.by_ref()
                .take(len - tail.position)
                .read_to_end(&mut tail.anchor)?;
            tail.position += tail.anchor.len() as u64;
            tail.discard = tail.anchor.last().is_some_and(|b| *b != b'\n');
            tail.previous = Some(f.metadata()?);
        }
        Ok(tail)
    }

    pub fn poll(
        &mut self,
        path: &Path,
        mut on_line: impl FnMut(&[u8]) -> io::Result<()>,
    ) -> io::Result<bool> {
        let Some(mut file) = open(path)? else {
            return Ok(false);
        };
        let current = file.metadata()?;
        // A copy-truncate can regrow beyond the old offset between polls.
        let mut probe = [0; ANCHOR];
        file.seek(SeekFrom::Start(self.position - self.anchor.len() as u64))?;
        if self
            .previous
            .as_ref()
            .is_some_and(|p| !same_file(p, &current))
            || current.len() < self.position
            || file.read_exact(&mut probe[..self.anchor.len()]).is_err()
            || self.anchor != probe[..self.anchor.len()]
        {
            *self = Self::default();
            file.rewind()?;
        }
        self.previous = Some(current);
        let mut chunk = [0u8; 16384];
        let n = file.read(&mut chunk)?;
        self.position += n as u64;
        self.anchor.extend_from_slice(&chunk[..n]);
        self.anchor
            .drain(..self.anchor.len().saturating_sub(ANCHOR));
        for &b in &chunk[..n] {
            if b == b'\n' {
                if !self.discard {
                    on_line(self.partial.strip_suffix(b"\r").unwrap_or(&self.partial))?;
                }
                self.partial.clear();
                self.discard = false;
            } else if self.partial.len() >= MAX_LINE {
                self.discard = true;
            } else if !self.discard {
                self.partial.push(b);
            }
        }
        Ok(n == chunk.len())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{fs, io::Write};

    fn append(path: &Path, line: &str) {
        OpenOptions::new()
            .append(true)
            .open(path)
            .unwrap()
            .write_all(line.as_bytes())
            .unwrap();
    }

    fn collect(reader: &mut Tail, path: &Path) -> Vec<Vec<u8>> {
        let mut rows = vec![];
        while reader
            .poll(path, |line| {
                rows.push(line.to_vec());
                Ok(())
            })
            .unwrap()
        {}
        rows
    }

    #[test]
    fn ignores_old_and_oversized_records_and_carries_only_complete_new_lines() {
        let dir = tempfile::tempdir().unwrap();
        let log = dir.path().join("log");
        fs::write(&log, "old\nstale").unwrap();
        let mut tail = Tail::start(&log).unwrap();
        append(&log, " suffix\npart");
        assert!(collect(&mut tail, &log).is_empty());
        append(&log, &format!("ial\r\n{}\nend\n", "z".repeat(MAX_LINE * 4)));
        assert_eq!(
            collect(&mut tail, &log),
            [b"partial".to_vec(), b"end".to_vec()]
        );
    }

    #[test]
    fn missing_file_and_rotation_and_copy_truncate() {
        let dir = tempfile::tempdir().unwrap();
        let log = dir.path().join("log");
        let mut tail = Tail::start(&log).unwrap();
        fs::write(&log, "first\npending").unwrap();
        assert_eq!(collect(&mut tail, &log), [b"first"]);
        fs::rename(&log, dir.path().join("old")).unwrap();
        fs::write(&log, "second\n").unwrap();
        assert_eq!(collect(&mut tail, &log), [b"second"]);
        fs::write(&log, "regrown after truncation\n").unwrap();
        assert_eq!(collect(&mut tail, &log), [b"regrown after truncation"]);
        fs::write(&log, "x\n").unwrap();
        assert_eq!(collect(&mut tail, &log), [b"x"]);
    }
}
