//! No game assets or UI. A launcher exits before its independent child.
use std::{
    env, fs,
    path::Path,
    process::{Command, Stdio},
    thread,
    time::Duration,
};

#[unsafe(no_mangle)]
pub extern "C" fn omwse_dialogue_v1(
    _: *const u8,
    _: usize,
    live: i32,
    running: extern "C" fn() -> i32,
    ready: extern "C" fn(),
) -> i32 {
    assert_eq!(live, 0);
    ready();
    while running() != 0 {
        thread::sleep(Duration::from_millis(10));
    }
    0
}

#[allow(dead_code)]
fn main() {
    let exe = env::current_exe().unwrap();
    let dir = Path::new("OMWSE");
    let id = env::var("OMWSE_SESSION").unwrap();
    if exe.ends_with("openmw-launcher.exe") {
        assert_eq!(env::args_os().count(), 1);
        fs::write("launcher.cfg", "selected").unwrap();
        Command::new(exe.with_file_name("openmw.exe"))
            .stdin(Stdio::null())
            .stdout(Stdio::null())
            .stderr(Stdio::null())
            .spawn()
            .unwrap();
        return;
    }
    thread::sleep(Duration::from_millis(240));
    assert_eq!(fs::read_to_string("launcher.cfg").unwrap(), "selected");
    assert_eq!(fs::read_to_string(dir.join("session.active")).unwrap(), id);
    let lock = fs::File::create_new(dir.join(format!("{id}.game"))).unwrap();
    lock.try_lock().unwrap();
    let mailbox = dir.join(format!("transactions-{id}"));
    fs::create_dir(&mailbox).unwrap();
    if dir.join("nonempty").exists() {
        fs::write(mailbox.join("keep"), "retained").unwrap();
    }
    fs::File::create_new(dir.join(format!("{id}.ready"))).unwrap();
    thread::sleep(Duration::from_millis(400));
    assert_eq!(fs::read_to_string(dir.join("session.active")).unwrap(), id);
    fs::write("finished", "ok").unwrap();
    // Exit without a shutdown callback, as in an unexpected game exit.
}
