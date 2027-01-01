//! Start the distribution's launcher or game. No rewriting of OpenMW settings.
use crate::extension::Extension;
use std::{
    env,
    ffi::OsString,
    fs::{self, File, OpenOptions},
    io::{self, Write},
    path::{Path, PathBuf},
    process::Command,
    sync::atomic::{AtomicBool, Ordering},
    thread,
    time::{Duration, Instant},
};

static STOP: AtomicBool = AtomicBool::new(false);
const TICK: Duration = Duration::from_millis(100);
const LAUNCHER: &str = "openmw-launcher.exe";
const GAME: &str = "openmw.exe";

fn regular(path: &Path, directory: bool) -> io::Result<()> {
    let m = path.symlink_metadata()?;
    #[cfg(windows)]
    {
        use std::os::windows::fs::MetadataExt;
        if m.file_attributes() & 0x400 != 0 {
            return Err(io::ErrorKind::InvalidInput.into());
        }
    }
    if if directory { m.is_dir() } else { m.is_file() } {
        Ok(())
    } else {
        Err(io::ErrorKind::InvalidInput.into())
    }
}

// Wine may still have the directory open during MyGUI shutdown. Try
// again after stopping the adapter, before releasing the process lock.
// Never enumerate or delete files, another session, or a directory link.
struct EmptyMailbox(PathBuf);
impl Drop for EmptyMailbox {
    fn drop(&mut self) {
        if regular(&self.0, true).is_ok() {
            let _ = fs::remove_dir(&self.0);
        }
    }
}

struct Session {
    marker: PathBuf,
    lease: PathBuf,
    ready: PathBuf,
    token: String,
    // Fields are dropped in declaration order.
    extension: Extension,
    _mailbox: EmptyMailbox,
    _lock: File,
}

impl Session {
    fn open(dir: &Path, live: bool) -> io::Result<Self> {
        regular(dir, true)?;
        let enabled = dir.join("dialogue.enabled");
        regular(&enabled, false)?;
        if fs::read(&enabled)? != b"v1\n" {
            return Err(io::Error::other("unsupported extension contract"));
        }
        let lockfile = dir.join("host.lock");
        if lockfile.try_exists()? {
            regular(&lockfile, false)?;
        }
        let lock = OpenOptions::new()
            .write(true)
            .create(true)
            .truncate(false)
            .open(lockfile)?;
        lock.try_lock()
            .map_err(|_| io::Error::other("another session is running"))?;
        let mut bytes = [0; 16];
        getrandom::fill(&mut bytes).map_err(|_| io::Error::other("session ID unavailable"))?;
        let token = format!("{:032x}", u128::from_le_bytes(bytes));
        let marker = dir.join("session.active");
        if marker.try_exists()? {
            return Err(io::Error::other("check for a stale session.active"));
        }
        let extension = Extension::start(dir, live)?;
        let session = Self {
            marker,
            lease: dir.join(format!("{token}.game")),
            ready: dir.join(format!("{token}.ready")),
            _mailbox: EmptyMailbox(dir.join(format!("transactions-{token}"))),
            token,
            extension,
            _lock: lock,
        };
        File::create_new(&session.marker)?.write_all(session.token.as_bytes())?;
        Ok(session)
    }

    fn keep_running(&self) -> io::Result<bool> {
        if !self.extension.running() {
            return Err(io::Error::other("extension stopped"));
        }
        Ok(!STOP.load(Ordering::Relaxed))
    }

    fn game_running(&self) -> io::Result<Option<bool>> {
        if !self.ready.try_exists()? {
            return Ok(None);
        }
        let lease = File::open(&self.lease)?;
        match lease.try_lock_shared() {
            Ok(()) => Ok(Some(false)),
            Err(std::fs::TryLockError::WouldBlock) => Ok(Some(true)),
            Err(std::fs::TryLockError::Error(e)) => Err(e),
        }
    }
}

impl Drop for Session {
    fn drop(&mut self) {
        if fs::read(&self.marker).is_ok_and(|v| v == self.token.as_bytes()) {
            let _ = fs::remove_file(&self.marker);
        }
        for file in [&self.ready, &self.lease] {
            let _ = fs::remove_file(file);
        }
    }
}

fn program(args: &[OsString]) -> io::Result<(&'static str, &[OsString])> {
    match args {
        [] => Ok((LAUNCHER, &[])),
        [one] if one == "launcher" => Ok((LAUNCHER, &[])),
        [one] if one == "play" => Ok((GAME, &[])),
        [one, separator, flags @ ..] if one == "play" && separator == "--" && !flags.is_empty() => {
            Ok((GAME, flags))
        }
        _ => Err(io::Error::other(
            "usage: OMWSE [launcher | play [-- game-options]]",
        )),
    }
}

fn launch(root: &Path, args: &[OsString]) -> io::Result<()> {
    let (binary, flags) = program(args)?;
    regular(&root.join(GAME), false)?;
    regular(&root.join(binary), false)?;
    let dir = root.join("OMWSE");
    let mut command = Command::new(root.join(binary));
    command
        .args(flags)
        .current_dir(root)
        .env_remove("OMWSE_SESSION")
        .env_remove("OMWSE_PROFILE");
    if !dir.join("dialogue.enabled").try_exists()? {
        return if command.status()?.success() {
            Ok(())
        } else {
            Err(io::Error::other("OpenMW failed"))
        };
    }
    regular(&root.join("MyGUIEngine.dll"), false)?;
    let session = Session::open(&dir, false)?;
    let mut child = command.env("OMWSE_SESSION", &session.token).spawn()?;
    while session.keep_running()? {
        if let Some(status) = child.try_wait()? {
            if !status.success() {
                return Err(io::Error::other("OpenMW process failed"));
            }
            break;
        }
        thread::sleep(TICK);
    }
    // The launcher writes the profile and detaches the game on Play. The
    // session-specific file lock survives the launcher but not a game crash.
    if binary == LAUNCHER {
        let start = Instant::now();
        while session.keep_running()? {
            match session.game_running()? {
                Some(false) => break,
                None if start.elapsed() > Duration::from_secs(30) => break,
                _ => thread::sleep(TICK),
            }
        }
    }
    Ok(())
}

pub(crate) fn run(args: &[OsString]) -> io::Result<()> {
    ctrlc::set_handler(|| STOP.store(true, Ordering::Relaxed)).map_err(io::Error::other)?;
    #[cfg(target_os = "macos")]
    if let [mode, dir, flag] = args
        && mode == "host"
        && flag == "--live"
        && Path::new(dir).is_absolute()
    {
        let session = Session::open(Path::new(dir), true)?;
        println!("OMWSE ready {}", session.token);
        while session.keep_running()? {
            thread::sleep(TICK);
        }
        return Ok(());
    }
    let exe = env::current_exe()?;
    launch(exe.parent().ok_or(io::ErrorKind::InvalidInput)?, args)
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn original_launcher_owns_configuration() {
        assert_eq!(program(&[]).unwrap().0, LAUNCHER);
        assert!(program(&["launcher".into(), "--config".into()]).is_err());
        assert!(program(&["other.exe".into()]).is_err());
        let args = [
            "play".into(),
            "--".into(),
            "--start".into(),
            "Seyda Neen".into(),
        ];
        assert_eq!(program(&args).unwrap(), (GAME, &args[2..]));
    }
}
