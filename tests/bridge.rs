// The same test executable plays the trusted service. No shell, game or network.
use serde_json::{Value, json};
use std::{
    env,
    fs::{self, OpenOptions},
    io::{self, BufRead, Write},
    path::Path,
    process::{Child, Command, Stdio},
    thread,
    time::{Duration, Instant},
};

fn fixture() {
    assert_eq!(env::args().nth(2).unwrap(), "one literal ; $ arg");
    for (i, line) in io::stdin().lock().lines().enumerate() {
        let id = i + 1;
        let request: Value = serde_json::from_str(&line.unwrap()).unwrap();
        assert_eq!(
            request,
            json!({"version":1,"id":id,"service":"demo.echo",
            "record":"a","instance":"b","name":"c","text":"d"})
        );
        match id {
            1 => println!("{}", json!({"version":1,"id":id,"text":"OK"})),
            2 => println!("{}", json!({"version":1,"id":id,"text":"#bad"})),
            3 => {
                if let Some(marker) = env::args_os().nth(3) {
                    fs::write(marker, "waiting").unwrap();
                    thread::sleep(Duration::from_secs(10));
                }
                return;
            }
            _ => panic!("unexpected extra request"),
        }
    }
}

struct Guard(Child);
impl Drop for Guard {
    fn drop(&mut self) {
        let _ = self.0.kill();
        let _ = self.0.wait();
    }
}

fn wait(mut ready: impl FnMut() -> bool) {
    let start = Instant::now();
    while !ready() {
        assert!(
            start.elapsed() < Duration::from_secs(5),
            "timed out waiting for bridge"
        );
        thread::sleep(Duration::from_millis(10));
    }
}

fn mailbox(path: &Path) -> String {
    fs::read_to_string(path).unwrap_or_default()
}

fn main() {
    if env::args().nth(1).as_deref() == Some("fixture") {
        return fixture();
    }
    exercise(false);
    #[cfg(unix)]
    exercise(true);
}

fn exercise(interrupt: bool) {
    let dir = tempfile::tempdir().unwrap();
    let marker = dir.path().join("waiting");
    let log = dir.path().join("log");
    let path = dir.path().join("mailbox");
    fs::write(&log, "").unwrap();
    let mut child = Guard(
        Command::new(env!("CARGO_BIN_EXE_omwse"))
            .arg("serve")
            .arg(&log)
            .arg(&path)
            .args(["demo.echo", "--"])
            .arg(env::current_exe().unwrap())
            .args(["fixture", "one literal ; $ arg"])
            .args(interrupt.then_some(&marker))
            .stdout(Stdio::piped())
            .stderr(Stdio::piped())
            .spawn()
            .unwrap(),
    );
    wait(|| mailbox(&path).ends_with(" 0 ready -\n"));
    let ready = mailbox(&path);
    let nonce = ready.split_whitespace().nth(1).unwrap();
    assert_eq!(nonce.len(), 32);
    assert!(
        nonce
            .bytes()
            .all(|b| b.is_ascii_hexdigit() && !b.is_ascii_uppercase())
    );
    let mut file = OpenOptions::new().append(true).open(log).unwrap();
    let request = |id| format!("[Engine] [OMWSE1] {nonce} {id} demo.echo 61 62 63 64");
    write!(file, "{}", request(1)).unwrap();
    thread::sleep(Duration::from_millis(60));
    assert_eq!(mailbox(&path), ready);
    writeln!(file).unwrap();
    wait(|| mailbox(&path) == format!("OMWSE1 {nonce} 1 ok 4f4b\n"));
    writeln!(file, "{}\n{}", request(1), request(2)).unwrap();
    wait(|| mailbox(&path) == format!("OMWSE1 {nonce} 2 error -\n"));
    writeln!(file, "{}", request(3)).unwrap();
    #[cfg(unix)]
    if interrupt {
        wait(|| marker.is_file());
        // SAFETY: this PID belongs to our test bridge and has not been reaped.
        assert_eq!(
            unsafe { libc::kill(child.0.id() as libc::pid_t, libc::SIGINT) },
            0
        );
    }
    wait(|| child.0.try_wait().unwrap().is_some());
    assert_eq!(child.0.wait().unwrap().success(), interrupt);
    assert_eq!(mailbox(&path), format!("OMWSE1 {nonce} 3 error -\n"));
}
