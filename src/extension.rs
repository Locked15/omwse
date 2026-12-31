//! Single trusted in-process service. The library stays loaded until process exit.
use std::{
    fs, io,
    path::Path,
    sync::atomic::{AtomicBool, Ordering::SeqCst},
    thread::{self, JoinHandle},
    time::{Duration, Instant},
};

type Entry =
    unsafe extern "C" fn(*const u8, usize, i32, extern "C" fn() -> i32, extern "C" fn()) -> i32;

static STARTED: AtomicBool = AtomicBool::new(false);
static RUN: AtomicBool = AtomicBool::new(false);
static READY: AtomicBool = AtomicBool::new(false);

extern "C" fn is_running() -> i32 {
    RUN.load(SeqCst).into()
}

extern "C" fn ready() {
    READY.store(true, SeqCst);
}

#[cfg(windows)]
const FILE: &str = "dialogue.dll";
#[cfg(target_os = "macos")]
const FILE: &str = "libdialogue.dylib";
#[cfg(all(unix, not(target_os = "macos")))]
const FILE: &str = "libdialogue.so";

fn check(path: &Path, directory: bool) -> io::Result<()> {
    let meta = fs::symlink_metadata(path)?;
    #[cfg(windows)]
    {
        use std::os::windows::fs::MetadataExt;
        if meta.file_attributes() & 0x400 != 0 {
            return Err(io::Error::other("extension reparse point"));
        }
    }
    if !(if directory {
        meta.is_dir()
    } else {
        meta.is_file()
    }) {
        return Err(io::Error::other("invalid extension path or symbolic link"));
    }
    Ok(())
}

#[cfg(unix)]
fn load(path: &Path) -> io::Result<Entry> {
    use std::{ffi::CString, os::unix::ffi::OsStrExt};
    let name = CString::new(path.as_os_str().as_bytes())?;
    // SAFETY: NUL-terminated absolute path in the owner's trusted directory.
    let handle = unsafe { libc::dlopen(name.as_ptr(), libc::RTLD_NOW | libc::RTLD_LOCAL) };
    if handle.is_null() {
        return Err(io::Error::other("cannot load dialogue library"));
    }
    // SAFETY: The handle is never closed. The trusted v1 export must match Entry.
    let symbol = unsafe { libc::dlsym(handle, c"omwse_dialogue_v1".as_ptr()) };
    if symbol.is_null() {
        return Err(io::Error::other("missing dialogue v1 export"));
    }
    Ok(unsafe { std::mem::transmute::<*mut libc::c_void, Entry>(symbol) })
}

#[cfg(windows)]
fn load(path: &Path) -> io::Result<Entry> {
    use std::{
        ffi::{c_char, c_void},
        os::windows::ffi::OsStrExt,
        ptr::null_mut,
    };
    #[link(name = "kernel32")]
    unsafe extern "system" {
        fn LoadLibraryExW(name: *const u16, file: *mut c_void, flags: u32) -> *mut c_void;
        fn GetProcAddress(module: *mut c_void, name: *const c_char) -> *mut c_void;
    }
    const LOAD_LIBRARY_SEARCH_SYSTEM32: u32 = 0x800;
    let name: Vec<_> = path.as_os_str().encode_wide().chain([0]).collect();
    // SAFETY: Metadata checks reject embedded NUL. Only search System32 for dependencies.
    let handle = unsafe { LoadLibraryExW(name.as_ptr(), null_mut(), LOAD_LIBRARY_SEARCH_SYSTEM32) };
    if handle.is_null() {
        return Err(io::Error::last_os_error());
    }
    // SAFETY: As above, the module stays loaded and v1 defines the Entry ABI.
    let symbol = unsafe { GetProcAddress(handle, c"omwse_dialogue_v1".as_ptr()) };
    if symbol.is_null() {
        return Err(io::Error::last_os_error());
    }
    Ok(unsafe { std::mem::transmute::<*mut c_void, Entry>(symbol) })
}

pub(crate) struct Extension(JoinHandle<io::Result<i32>>);

impl Extension {
    /// The caller must supply a verified directory protected against replacement.
    pub(crate) fn start(dir: &Path, live: bool) -> io::Result<Self> {
        if live && !cfg!(target_os = "macos") {
            return Err(io::Error::other("live service requires macOS"));
        }
        let directory = dir
            .to_str()
            .filter(|_| dir.is_absolute())
            .ok_or_else(|| io::Error::other("expected an absolute UTF-8 directory"))?
            .to_owned();
        check(dir, true)?;
        let file = dir.join(FILE);
        check(&file, false)?;
        if STARTED.swap(true, SeqCst) {
            return Err(io::Error::other("extension already started"));
        }
        RUN.store(true, SeqCst);
        let thread = thread::Builder::new()
            .name("dialogue".into())
            .spawn(move || {
                let entry = load(&file)?;
                // SAFETY: directory is valid UTF-8 owned for the entire blocking call.
                // Callbacks have static lifetimes and use only atomic operations.
                Ok(unsafe {
                    entry(
                        directory.as_ptr(),
                        directory.len(),
                        live.into(),
                        is_running,
                        ready,
                    )
                })
            })?;
        let deadline = Instant::now() + Duration::from_secs(15);
        loop {
            if thread.is_finished() {
                RUN.store(false, SeqCst);
                let code = thread
                    .join()
                    .map_err(|_| io::Error::other("extension panicked"))??;
                return Err(io::Error::other(format!(
                    "extension exited during startup ({code})"
                )));
            }
            if READY.load(SeqCst) {
                return Ok(Self(thread));
            }
            if Instant::now() >= deadline {
                RUN.store(false, SeqCst);
                return Err(io::ErrorKind::TimedOut.into());
            }
            thread::sleep(Duration::from_millis(10));
        }
    }

    pub(crate) fn running(&self) -> bool {
        !self.0.is_finished()
    }
}

impl Drop for Extension {
    fn drop(&mut self) {
        RUN.store(false, SeqCst);
        let deadline = Instant::now() + Duration::from_secs(3);
        while self.running() && Instant::now() < deadline {
            thread::sleep(Duration::from_millis(10));
        }
        // Detach rather than block shutdown if the service ignores cancellation.
    }
}
