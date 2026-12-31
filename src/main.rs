mod extension;
mod launcher;
mod protocol;
mod tail;

use protocol::{Session, hex, response, valid_service};
use std::{
    env,
    ffi::OsString,
    io::{self, BufRead, BufReader, Read, Write},
    path::Path,
    process::{Child, Command, ExitCode, Stdio},
    sync::{
        Arc,
        atomic::{AtomicBool, Ordering},
        mpsc,
    },
    thread,
    time::{Duration, Instant},
};

const TICK: Duration = Duration::from_millis(20);
const TIMEOUT: Duration = Duration::from_secs(30);
const MAX_REPLY: u64 = 16384;
const USAGE: &str = "Usage: omwse serve LOG MAILBOX SERVICE -- /absolute/plugin [args...]";

fn publish(path: &Path, nonce: &str, id: u32, result: Option<&str>) -> io::Result<()> {
    let dir = path.parent().ok_or(io::ErrorKind::InvalidInput)?;
    let mut tmp = tempfile::NamedTempFile::new_in(dir)?;
    let status = match (id, result) {
        (0, _) => "ready",
        (_, Some(_)) => "ok",
        _ => "error",
    };
    writeln!(
        tmp,
        "OMWSE1 {nonce} {id} {status} {}",
        result.unwrap_or("-")
    )?;
    tmp.persist(path)?;
    Ok(())
}

struct Plugin {
    child: Child,
    input: mpsc::SyncSender<Vec<u8>>,
    output: mpsc::Receiver<Vec<u8>>,
}

impl Drop for Plugin {
    fn drop(&mut self) {
        let _ = self.child.kill();
        let _ = self.child.wait();
    }
}

impl Plugin {
    fn start(exe: &Path, args: &[OsString]) -> io::Result<Self> {
        let mut child = Command::new(exe)
            .args(args)
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .stderr(Stdio::null())
            .spawn()?;
        let mut stdin = child.stdin.take().unwrap();
        let mut stdout = BufReader::new(child.stdout.take().unwrap());
        let (input, requests) = mpsc::sync_channel::<Vec<u8>>(1);
        let (responses, output) = mpsc::sync_channel(1);
        let plugin = Self {
            child,
            input,
            output,
        };
        // Keep both blocking pipe operations off the control thread. A child
        // that never reads stdin must not disable cancellation or the deadline.
        thread::Builder::new().spawn(move || {
            for request in requests {
                if stdin
                    .write_all(&request)
                    .and_then(|_| stdin.flush())
                    .is_err()
                {
                    break;
                }
                let mut line = Vec::new();
                if stdout
                    .by_ref()
                    .take(MAX_REPLY)
                    .read_until(b'\n', &mut line)
                    .is_err()
                    || !line.ends_with(b"\n")
                    || responses.send(line).is_err()
                {
                    break;
                }
            }
        })?;
        Ok(plugin)
    }

    fn call(&self, req: &protocol::Request<'_>, stop: &AtomicBool) -> io::Result<Option<String>> {
        let mut line = serde_json::to_vec(req)?;
        line.push(b'\n');
        self.input
            .try_send(line)
            .map_err(|_| io::ErrorKind::BrokenPipe)?;
        let reply = wait_reply(&self.output, stop, TIMEOUT)?;
        Ok(response(&reply, req.id))
    }
}

fn wait_reply(
    out: &mpsc::Receiver<Vec<u8>>,
    stop: &AtomicBool,
    timeout: Duration,
) -> io::Result<Vec<u8>> {
    let started = Instant::now();
    loop {
        if stop.load(Ordering::Relaxed) {
            return Err(io::ErrorKind::Interrupted.into());
        }
        let left = timeout
            .checked_sub(started.elapsed())
            .ok_or(io::ErrorKind::TimedOut)?;
        match out.recv_timeout(left.min(TICK)) {
            Ok(line) => return Ok(line),
            Err(mpsc::RecvTimeoutError::Timeout) => (),
            Err(_) => return Err(io::ErrorKind::BrokenPipe.into()),
        }
    }
}

fn serve(
    log: &Path,
    mailbox: &Path,
    service: &str,
    exe: &Path,
    args: &[OsString],
    stop: &AtomicBool,
) -> io::Result<()> {
    if mailbox.exists() {
        let dest = mailbox.canonicalize()?;
        if log.canonicalize().ok().as_ref() == Some(&dest) || dest == exe.canonicalize()? {
            return Err(io::ErrorKind::InvalidInput.into());
        }
    } else if log == mailbox {
        return Err(io::ErrorKind::InvalidInput.into());
    }
    let mut random = [0; 16];
    getrandom::fill(&mut random).map_err(|_| io::ErrorKind::Other)?;
    let nonce = hex(&random);
    let mut session = Session::new(nonce.clone(), service.into());
    let mut tail = tail::Tail::start(log)?;
    let mut plugin = Plugin::start(exe, args)?;
    publish(mailbox, &nonce, 0, None)?;
    while !stop.load(Ordering::Relaxed) {
        let full = tail.poll(log, |line| {
            if stop.load(Ordering::Relaxed) {
                return Ok(());
            }
            match session.accept(line) {
                None => Ok(()),
                Some(Err(id)) => publish(mailbox, &nonce, id, None),
                Some(Ok(request)) => {
                    let result = plugin.call(&request, stop);
                    let text = result.as_ref().ok().and_then(Option::as_deref);
                    publish(mailbox, &nonce, request.id, text)?;
                    result.map(|_| ())
                }
            }
        })?;
        if let Some(status) = plugin.child.try_wait()? {
            return if status.success() {
                Ok(())
            } else {
                Err(io::ErrorKind::BrokenPipe.into())
            };
        }
        if !full {
            thread::sleep(TICK)
        }
    }
    Ok(())
}

fn main() -> ExitCode {
    let args: Vec<_> = env::args_os().skip(1).collect();
    if args.first().is_none_or(|cmd| cmd != "serve") {
        return match launcher::run(&args) {
            Ok(()) => ExitCode::SUCCESS,
            Err(error) => {
                eprintln!("OMWSE: {error}");
                ExitCode::FAILURE
            }
        };
    }
    let [cmd, log, mailbox, service, separator, plugin, rest @ ..] = args.as_slice() else {
        eprintln!("{USAGE}");
        return ExitCode::from(2);
    };
    let service = service.to_str().unwrap_or_default();
    let exe = Path::new(plugin);
    if cmd != "serve"
        || separator != "--"
        || !valid_service(service)
        || !exe.is_absolute()
        || log.is_empty()
        || mailbox.is_empty()
    {
        eprintln!("{USAGE}");
        return ExitCode::from(2);
    }
    let stop = Arc::new(AtomicBool::new(false));
    let flag = Arc::clone(&stop);
    if ctrlc::set_handler(move || flag.store(true, Ordering::Relaxed)).is_err() {
        eprintln!("OMWSE: cannot install interrupt handler");
        return ExitCode::FAILURE;
    }
    if serve(
        Path::new(log),
        Path::new(mailbox),
        service,
        exe,
        rest,
        &stop,
    )
    .is_err()
        && !stop.load(Ordering::Relaxed)
    {
        eprintln!("OMWSE: service or transport failure");
        return ExitCode::FAILURE;
    }
    ExitCode::SUCCESS
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn stalled_service_respects_timeout_and_stop() {
        let (_tx, rx) = mpsc::sync_channel(1);
        let stop = AtomicBool::new(false);
        assert_eq!(
            wait_reply(&rx, &stop, Duration::from_millis(10))
                .unwrap_err()
                .kind(),
            io::ErrorKind::TimedOut
        );
        stop.store(true, Ordering::Relaxed);
        assert_eq!(
            wait_reply(&rx, &stop, TIMEOUT).unwrap_err().kind(),
            io::ErrorKind::Interrupted
        );
    }
}
