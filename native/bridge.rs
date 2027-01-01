//! Transaction-scoped dialogue transport. Only the current UI ticket can complete.
use std::{
    ffi::c_char,
    fs::{self, File, OpenOptions},
    io::{self, Read, Write},
    path::{Path, PathBuf},
    ptr, slice, str,
    sync::Mutex,
    time::{SystemTime, UNIX_EPOCH},
};

// Only the opt-in game launched by this host may claim its UI session.
// A crash releases the OS lock without depending on MyGUI shutdown.
static LEASE: Mutex<Option<(File, String)>> = Mutex::new(None);

fn matches_session(dir: &Path, token: &str) -> bool {
    if token.len() != 32 || !token.bytes().all(|b| b.is_ascii_hexdigit()) {
        return false;
    }
    let mut marker = [0u8; 33];
    File::open(dir.join("session.active"))
        .and_then(|f| f.take(33).read(&mut marker))
        .is_ok_and(|n| n == 32 && &marker[..32] == token.as_bytes())
}

fn claim(dir: &Path, token: &str) -> io::Result<File> {
    if !matches_session(dir, token) {
        return Err(io::ErrorKind::PermissionDenied.into());
    }
    let file = File::create_new(dir.join(format!("{token}.game")))?;
    file.try_lock().map_err(|_| io::ErrorKind::WouldBlock)?;
    File::create_new(dir.join(format!("{token}.ready")))?;
    Ok(file)
}

#[unsafe(no_mangle)]
pub extern "C" fn omw_active() -> i32 {
    let dir = Path::new("OMWSE");
    let Ok(mut guard) = LEASE.lock() else {
        return 0;
    };
    if let Some((_, token)) = guard.as_ref() {
        return i32::from(matches_session(dir, token));
    }
    let Ok(token) = std::env::var("OMWSE_SESSION") else {
        return 0;
    };
    let Ok(file) = claim(dir, &token) else {
        return 0;
    };
    let Ok(mut state) = BRIDGE.lock() else {
        return 0;
    };
    let Ok(root) = transaction_root(dir, &token) else {
        return 0;
    };
    state.root = root;
    *guard = Some((file, token));
    1
}

#[unsafe(no_mangle)]
pub extern "C" fn omw_release() {
    if let Ok(mut lease) = LEASE.lock() {
        if let Ok(mut state) = BRIDGE.lock() {
            state.pending = None;
            state.receipt = None;
            if let Some(root) = state.root.take() {
                let _ = fs::remove_dir(root);
            }
        }
        lease.take();
    }
}

// Do not fork another test between claiming and dropping the last handle.
// On Unix the child can hold a copy of the lock until exec closes its FDs.
#[cfg(test)]
static TEST_PROCESS: Mutex<()> = Mutex::new(());

#[cfg(test)]
#[test]
fn game_lock_ends_with_the_last_handle() {
    let _isolation = TEST_PROCESS.lock().unwrap();
    let dir = std::env::temp_dir().join(format!("omwse-test-session-{}", std::process::id()));
    fs::create_dir(&dir).unwrap();
    let token = "0123456789abcdef0123456789abcdef";
    assert!(claim(&dir, token).is_err());
    fs::write(dir.join("session.active"), token).unwrap();
    assert!(claim(&dir, "../escape").is_err());
    assert!(claim(&dir, "ffffffffffffffffffffffffffffffff").is_err());
    let owner = claim(&dir, token).unwrap();
    assert!(claim(&dir, token).is_err());
    let check = File::open(dir.join(format!("{token}.game"))).unwrap();
    assert!(matches!(
        check.try_lock_shared(),
        Err(std::fs::TryLockError::WouldBlock)
    ));
    drop(owner);
    check.try_lock_shared().unwrap();
    drop(check);
    fs::remove_dir_all(dir).unwrap();
}

const MAX_REQUEST: usize = 1024 * 1024;
const MAX_RESPONSE: u64 = 4300;
const OPTIONS: &[&str] = &[
    "topic",
    "travel",
    "barter",
    "spells",
    "training",
    "repair",
    "enchanting",
    "persuasion",
    "spellmaking",
    "companion",
];

fn transaction_root(dir: &Path, token: &str) -> io::Result<Option<PathBuf>> {
    let feature = dir.join("features.v2");
    match fs::symlink_metadata(&feature) {
        Err(err) if err.kind() == io::ErrorKind::NotFound => return Ok(None),
        Ok(m)
            if regular(&m)
                && m.is_file()
                && m.len() == b"transactions-v2\n".len() as u64
                && fs::read(feature)? == b"transactions-v2\n" =>
        {
            ()
        }
        _ => return Err(io::ErrorKind::InvalidData.into()),
    }
    if !matches_session(dir, token) {
        return Err(io::ErrorKind::PermissionDenied.into());
    }
    let root = fs::canonicalize(dir)?.join(format!("transactions-{token}"));
    fs::create_dir(&root)?;
    Ok(Some(root))
}

struct Pending {
    isolated: bool,
    id: u64,
    dir: PathBuf,
    selectable: usize,
    field: bool,
}

impl Drop for Pending {
    fn drop(&mut self) {
        if !self.isolated || !directory(&self.dir) || !self.dir.parent().is_some_and(directory) {
            return;
        }
        for name in ["request.txt", "response.txt"] {
            let _ = fs::remove_file(self.dir.join(name));
        }
        let _ = fs::remove_dir(&self.dir);
    }
}

struct Bridge {
    root: Option<PathBuf>,
    last: u64,
    pending: Option<Pending>,
    receipt: Option<u64>,
}

static BRIDGE: Mutex<Bridge> = Mutex::new(Bridge {
    root: None,
    last: 0,
    pending: None,
    receipt: None,
});

// Opaque per-request options from an explicitly registered Lua menu. Never a command.
static OPTIONS_HEX: Mutex<String> = Mutex::new(String::new());

/// # Safety
/// Caller supplies a readable byte slice of the supplied length.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn omw_options(data: *const u8, len: usize) -> i32 {
    if data.is_null() || len > 32000 || !len.is_multiple_of(2) {
        return 0;
    }
    let bytes = unsafe { slice::from_raw_parts(data, len) };
    if !bytes.iter().all(u8::is_ascii_hexdigit) {
        return 0;
    }
    let Ok(mut value) = OPTIONS_HEX.lock() else {
        return 0;
    };
    *value = String::from_utf8_lossy(bytes).into_owned();
    1
}

fn append_hex(out: &mut String, value: &str) {
    const HEX: &[u8] = b"0123456789abcdef";
    for b in value.bytes() {
        out.push(char::from(HEX[usize::from(b >> 4)]));
        out.push(char::from(HEX[usize::from(b & 15)]));
    }
    out.push('\n');
}

// Scan only to the maximum accepted length, including the terminator.
unsafe fn field(p: *const c_char, max: usize) -> Option<String> {
    if p.is_null() {
        return None;
    }
    // SAFETY: the C caller supplies a readable NUL-terminated string.
    let len = (0..=max).find(|&n| unsafe { *p.add(n) == 0 })?;
    let bytes = unsafe { slice::from_raw_parts(p.cast::<u8>(), len) };
    let text = str::from_utf8(bytes).ok()?;
    (!text.trim().is_empty() && !text.chars().any(char::is_control)).then(|| text.to_owned())
}

fn regular(meta: &fs::Metadata) -> bool {
    #[cfg(windows)]
    {
        use std::os::windows::fs::MetadataExt;
        // Reject reparse points, including directory junctions.
        if meta.file_attributes() & 0x400 != 0 {
            return false;
        }
    }
    !meta.is_symlink()
}

fn directory(dir: &Path) -> bool {
    fs::symlink_metadata(dir).is_ok_and(|m| m.is_dir() && regular(&m))
}

fn publish_isolated(root: &Path, id: u64, body: &[u8]) -> io::Result<PathBuf> {
    if !directory(root) {
        return Err(io::ErrorKind::InvalidInput.into());
    }
    let dir = root.join(id.to_string());
    let stage = root.join(format!(".{id}.part"));
    if dir.try_exists()? {
        return Err(io::ErrorKind::AlreadyExists.into());
    }
    fs::create_dir(&stage)?;
    let input = stage.join("request.txt");
    let result = (|| {
        let mut file = File::create_new(&input)?;
        file.write_all(body)?;
        file.flush()?;
        drop(file);
        fs::rename(&stage, &dir)
    })();
    if let Err(e) = result {
        let _ = fs::remove_file(&input);
        let _ = fs::remove_dir(stage);
        return Err(e);
    }
    Ok(dir)
}

#[unsafe(no_mangle)]
pub extern "C" fn omw_cancel(id: u64) {
    if let Ok(mut state) = BRIDGE.lock()
        && state.pending.as_ref().is_some_and(|p| p.id == id)
    {
        state.pending = None;
    }
}

fn publish(dir: &Path, id: u64, body: &[u8]) -> io::Result<()> {
    let tmp = dir.join(format!("request-{id}.tmp"));
    let mut options = OpenOptions::new();
    options.create_new(true).write(true);
    #[cfg(unix)]
    {
        use std::os::unix::fs::OpenOptionsExt;
        options.mode(0o600);
    }
    let mut file = options.open(&tmp)?;
    let written = file.write_all(body).and_then(|_| file.flush());
    drop(file);
    let result = written.and_then(|_| fs::rename(&tmp, dir.join("request.txt")));
    if result.is_err() {
        let _ = fs::remove_file(tmp);
    }
    result
}

// A receipt is sent only after the UI has successfully presented a line.
// An immutable follow-up carries it exactly once, even after a publish retry.
#[unsafe(no_mangle)]
pub extern "C" fn omw_presented(ticket: u64) {
    if let Ok(mut state) = BRIDGE.lock()
        && state.root.is_some()
        && state.last == ticket
        && ticket != 0
        && state.pending.is_none()
    {
        state.receipt = Some(ticket);
    }
}

/// Publish a single request. A new request supersedes any previous ticket.
///
/// # Safety
/// All strings must be readable through their terminating NUL. For a nonzero
/// count, both arrays must be readable for that many string pointers.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn omw_request(
    kind: *const c_char,
    npc: *const c_char,
    query: *const c_char,
    count: usize,
    kinds: *const *const c_char,
    labels: *const *const c_char,
) -> u64 {
    // SAFETY: same bounded strings and option arrays as this entry point.
    unsafe { request(kind, npc, query, count, kinds, labels, None) }
}

/// Carry the edited question separately from the already selected engine line.
/// No selectable actions are accepted for a rewrite.
///
/// # Safety
/// All three arguments must be readable NUL-terminated strings.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn omw_rewrite(
    npc: *const c_char,
    question: *const c_char,
    line_hex: *const c_char,
) -> u64 {
    // SAFETY: the caller keeps the three strings alive for this call.
    let Some(question) = (unsafe { field(question, 4096) }) else {
        return 0;
    };
    unsafe {
        request(
            c"rewrite".as_ptr(),
            npc,
            line_hex,
            0,
            ptr::null(),
            ptr::null(),
            Some(question),
        )
    }
}

unsafe fn request(
    kind: *const c_char,
    npc: *const c_char,
    query: *const c_char,
    count: usize,
    kinds: *const *const c_char,
    labels: *const *const c_char,
    question: Option<String>,
) -> u64 {
    let Ok(mut state) = BRIDGE.lock() else {
        return 0;
    };
    state.pending = None;
    if count > 512
        || (count != 0
            && (kinds.is_null() || labels.is_null() || !kinds.is_aligned() || !labels.is_aligned()))
    {
        return 0;
    }
    // SAFETY: string and array lifetimes are bounded by this call.
    let (Some(kind), Some(npc), Some(query)) =
        (unsafe { (field(kind, 7), field(npc, 512), field(query, 4096)) })
    else {
        return 0;
    };
    if !matches!(
        kind.as_str(),
        "ask" | "click" | "preview" | "rewrite" | "field"
    ) || (matches!(kind.as_str(), "rewrite" | "field") && (count != 0 || state.root.is_none()))
    {
        return 0;
    }
    let Ok(cwd) = std::env::current_dir() else {
        return 0;
    };
    let dir = cwd.join("OMWSE");
    if !directory(&dir) {
        return 0;
    }
    let Ok(now) = SystemTime::now().duration_since(UNIX_EPOCH) else {
        return 0;
    };
    let (Ok(tick), Some(next)) = (u64::try_from(now.as_nanos()), state.last.checked_add(1)) else {
        return 0;
    };
    let id = tick.max(next);
    let mut out = format!("{id}\n{kind}\n");
    append_hex(&mut out, &npc);
    if kind == "rewrite" {
        let Some(line) = decode(&query).filter(|s| !s.trim().is_empty()) else {
            return 0;
        };
        append_hex(&mut out, question.as_deref().unwrap_or(""));
        append_hex(&mut out, &line);
        out.push('\n');
    } else {
        append_hex(&mut out, &query);
        out.push_str("\n\n");
    }
    for i in 0..count {
        let (Some(option), Some(label)) =
            (unsafe { (field(*kinds.add(i), 16), field(*labels.add(i), 2048)) })
        else {
            return 0;
        };
        if !OPTIONS.contains(&option.as_str()) {
            return 0;
        }
        out.push_str(&option);
        out.push(' ');
        append_hex(&mut out, &label);
        if out.len() > MAX_REQUEST {
            return 0;
        }
    }
    let Ok(options) = OPTIONS_HEX.lock() else {
        return 0;
    };
    if kind == "field" && options.is_empty() {
        return 0;
    }
    if !options.is_empty() {
        if let Some(id) = state.receipt
            && kind != "field"
        {
            out.push_str(&format!("receipt.v1 {id}\n"));
        }
        out.push_str("options.v1 ");
        out.push_str(&options);
        out.push('\n');
    }
    drop(options);
    if out.len() > MAX_REQUEST {
        return 0;
    }
    let isolated = state.root.is_some();
    let dir = if let Some(root) = state.root.as_ref() {
        let Ok(path) = publish_isolated(root, id, out.as_bytes()) else {
            return 0;
        };
        path
    } else {
        if publish(&dir, id, out.as_bytes()).is_err() {
            return 0;
        }
        dir
    };
    state.receipt = None;
    state.last = id;
    state.pending = Some(Pending {
        isolated,
        id,
        dir,
        selectable: if kind == "ask" { count } else { 0 },
        field: kind == "field",
    });
    id
}

fn decode(encoded: &str) -> Option<String> {
    if encoded.len() > 4096
        || !encoded.len().is_multiple_of(2)
        || !encoded.bytes().all(|b| b.is_ascii_hexdigit())
    {
        return None;
    }
    let bytes = (0..encoded.len())
        .step_by(2)
        .map(|i| u8::from_str_radix(&encoded[i..i + 2], 16).ok())
        .collect::<Option<Vec<_>>>()?;
    let text = String::from_utf8(bytes).ok()?;
    (!text.contains('#') && !text.chars().any(char::is_control)).then_some(text)
}

// Only the three LF-terminated fields are accepted. Never parse optional
// control messages, even after a valid index or an empty text field.
fn parse(p: &Pending, body: &str) -> Result<Option<(i32, String)>, ()> {
    let (id, rest) = body.split_once('\n').ok_or(())?;
    if id.len() > 96
        || !id.bytes().any(|b| b.is_ascii_digit())
        || !id.bytes().all(|b| b.is_ascii_digit() || b == b'-')
    {
        return Err(());
    }
    if id != p.id.to_string() {
        return Ok(None);
    }
    let (number, line) = rest.split_once('\n').ok_or(())?;
    let index = number.parse::<i32>().map_err(|_| ())?;
    if index.to_string() != number || (index != -1 && (index < 0 || index as usize >= p.selectable))
    {
        return Err(());
    }
    let text = decode(line.strip_suffix('\n').ok_or(())?).ok_or(())?;
    Ok(Some((index, text)))
}

fn busy(err: &io::Error) -> bool {
    matches!(
        err.kind(),
        io::ErrorKind::NotFound
            | io::ErrorKind::WouldBlock
            | io::ErrorKind::Interrupted
            | io::ErrorKind::PermissionDenied
    ) || (cfg!(windows) && matches!(err.raw_os_error(), Some(32 | 33)))
}

type Reply = (i32, String, String);

// Only the adapter's isolated answer to an explicit submission may include a
// bounded result event. The mod must independently verify game preconditions.
fn result_frame(p: &Pending, body: &str) -> Result<Option<Reply>, ()> {
    if let Some((base, tail)) = body.split_once("\nresult.v1 ") {
        if !p.isolated || (p.selectable == 0 && !p.field) {
            return Err(());
        }
        let payload = tail.strip_suffix('\n').ok_or(())?;
        if payload.is_empty()
            || payload.len() > 136
            || !payload
                .bytes()
                .all(|c| c.is_ascii_alphanumeric() || matches!(c, b' ' | b'_' | b'-'))
        {
            return Err(());
        }
        let Some((index, text)) = parse(p, &format!("{base}\n"))? else {
            return Ok(None);
        };
        if index != -1 || text.is_empty() {
            return Err(());
        }
        return Ok(Some((index, text, format!("{} {payload}", p.id))));
    }
    Ok(parse(p, body)?.map(|(i, t)| (i, t, String::new())))
}

fn read(p: &Pending) -> Result<Option<Reply>, ()> {
    if !directory(&p.dir) || (p.isolated && !p.dir.parent().is_some_and(directory)) {
        return Err(());
    }
    let path = p.dir.join("response.txt");
    match fs::symlink_metadata(&path) {
        Err(err) if busy(&err) => return Ok(None),
        Ok(m) if m.is_file() && regular(&m) && m.len() <= MAX_RESPONSE => (),
        _ => return Err(()),
    }
    let mut data = String::new();
    match File::open(path).and_then(|f| f.take(MAX_RESPONSE + 1).read_to_string(&mut data)) {
        Err(err) if busy(&err) => Ok(None),
        Ok(n) if n as u64 <= MAX_RESPONSE => result_frame(p, &data),
        _ => Err(()),
    }
}

/// Return 1 once for a completed ticket, 0 while waiting, -1 on rejection.
///
/// # Safety
/// The caller supplies distinct writable buffers for the integer and for
/// `capacity` bytes of text, including room for the terminating NUL.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn omw_poll(
    ticket: u64,
    index: *mut i32,
    text: *mut c_char,
    capacity: usize,
) -> i32 {
    // SAFETY: v1 callers never receive or apply result events.
    unsafe { omw_poll_v2(ticket, index, text, capacity, std::ptr::null_mut(), 0) }
}

/// # Safety
/// As for omw_poll, plus a disjoint buffer of result_capacity bytes for the
/// event including its terminator. A null result refuses any event.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn omw_poll_v2(
    ticket: u64,
    index: *mut i32,
    text: *mut c_char,
    capacity: usize,
    event: *mut c_char,
    result_capacity: usize,
) -> i32 {
    let Ok(mut state) = BRIDGE.lock() else {
        return -1;
    };
    let Some(p) = &state.pending else { return -1 };
    if ticket != p.id {
        return -1;
    }
    if index.is_null() || !index.is_aligned() || text.is_null() || capacity == 0 {
        return -1;
    }
    let result = read(p);
    if matches!(result, Ok(None)) {
        return 0;
    }
    state.pending = None;
    let Ok(Some((selected, value, payload))) = result else {
        return -1;
    };
    if value.len() >= capacity
        || (!payload.is_empty() && (event.is_null() || payload.len() >= result_capacity))
    {
        return -1;
    }
    // SAFETY: destination lengths are checked above. The source is owned here.
    unsafe {
        ptr::copy_nonoverlapping(value.as_ptr(), text.cast::<u8>(), value.len());
        *text.add(value.len()) = 0;
        if !event.is_null() && result_capacity > 0 {
            ptr::copy_nonoverlapping(payload.as_ptr(), event.cast::<u8>(), payload.len());
            *event.add(payload.len()) = 0;
        }
        *index = selected;
    }
    1
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{ffi::CStr, process::Command};

    #[test]
    fn only_plain_three_field_responses() {
        let mut p = Pending {
            isolated: false,
            id: 42,
            dir: PathBuf::new(),
            selectable: 2,
            field: false,
        };
        assert_eq!(parse(&p, "40\n-1\n41\n"), Ok(None));
        assert_eq!(parse(&p, "40-1\n-1\n41\n"), Ok(None));
        assert!(parse(&p, "42\r\n-1\r\n41\r\n").is_err());
        assert_eq!(parse(&p, "42\n1\n\n"), Ok(Some((1, String::new()))));
        assert_eq!(parse(&p, "42\n-1\nd09f\n"), Ok(Some((-1, "П".to_owned()))));
        for rest in [
            "0\n41\ncontrol\n",
            "0\n41\n\n",
            "0\n41",
            "0\r\n41\r\n",
            "0\n00\n",
            "0\n23\n",
            "0\n0a\n",
            "0\nc280\n",
            "0\nff\n",
            "0\na\n",
            "0\nzz\n",
            "-2\n41\n",
            "2\n41\n",
            "01\n41\n",
            "+1\n41\n",
            "-0\n41\n",
            "0\n",
        ] {
            assert!(parse(&p, &format!("42\n{rest}")).is_err());
        }
        assert!(decode(&"61".repeat(2048)).is_some());
        assert!(decode(&"61".repeat(2049)).is_none());
        p.selectable = 0;
        assert!(parse(&p, "42\n0\n41\n").is_err());
    }

    #[test]
    fn only_a_current_isolated_ask_can_emit_a_result() {
        let mut p = Pending {
            dir: PathBuf::new(),
            id: 77,
            isolated: true,
            selectable: 1,
            field: false,
        };
        let good = "77\n-1\n41\nresult.v1 example 4 90 40\n";
        assert_eq!(
            result_frame(&p, good),
            Ok(Some((-1, "A".to_owned(), "77 example 4 90 40".to_owned())))
        );
        for bad in [
            good.replace("-1", "0"),
            good.replace("41", ""),
            good.replace("4 90", "4\n90"),
            good.replace("example", "#text"),
            format!("{good}more\n"),
        ] {
            assert!(result_frame(&p, &bad).is_err());
        }
        p.id = 78;
        assert_eq!(result_frame(&p, good), Ok(None));
        p.id = 77;
        p.selectable = 0;
        assert!(result_frame(&p, good).is_err());
        p.field = true;
        assert!(result_frame(&p, good).is_ok());
        assert!(result_frame(&p, &good.replace("-1", "0")).is_err());
        p.isolated = false;
        assert!(result_frame(&p, good).is_err());
        p.field = false;
        p.selectable = 1;
        p.isolated = false;
        assert!(result_frame(&p, good).is_err());
    }

    #[test]
    fn c_fields_are_bounded_and_utf8() {
        unsafe {
            assert!(field(ptr::null(), 5).is_none());
            assert!(field(c"abc".as_ptr(), 2).is_none());
            assert_eq!(field(c"abc".as_ptr(), 3).as_deref(), Some("abc"));
            assert!(field(c"\xff".as_ptr(), 4).is_none());
            assert!(field(c"x\ny".as_ptr(), 5).is_none());
            assert!(field(c" ".as_ptr(), 1).is_none());
        }
    }

    fn send(kind: &CStr, option: &CStr) -> u64 {
        unsafe {
            omw_request(
                kind.as_ptr(),
                c"N".as_ptr(),
                c"Q".as_ptr(),
                1,
                [option.as_ptr()].as_ptr(),
                [c"A".as_ptr()].as_ptr(),
            )
        }
    }

    #[test]
    fn abi_roundtrip() {
        // Isolate cwd in a subprocess so parallel tests cannot see this mailbox.
        if std::env::var_os("OMWSE_BRIDGE_FIXTURE").is_none() {
            let tmp = std::env::temp_dir().join(format!("omwse-test-{}", std::process::id()));
            fs::create_dir(&tmp).unwrap();
            let _isolation = TEST_PROCESS.lock().unwrap();
            let status = Command::new(std::env::current_exe().unwrap())
                .args(["--exact", "tests::abi_roundtrip"])
                .current_dir(&tmp)
                .env("OMWSE_BRIDGE_FIXTURE", "1")
                .status()
                .unwrap();
            fs::remove_dir_all(&tmp).unwrap();
            assert!(status.success());
            return;
        }
        let dir = Path::new("OMWSE");
        assert!(!dir.exists());
        let response = dir.join("response.txt");
        assert_eq!(send(c"ask", c"topic"), 0);
        fs::create_dir(dir).unwrap();
        assert_eq!(send(c"rewrite", c"topic"), 0);
        assert_eq!(send(c"ask", c"choice"), 0);
        assert_eq!(send(c"ask", c"system.v1"), 0);
        for count in [1, 513] {
            assert_eq!(
                unsafe {
                    omw_request(
                        c"ask".as_ptr(),
                        c"N".as_ptr(),
                        c"Q".as_ptr(),
                        count,
                        ptr::null(),
                        ptr::null(),
                    )
                },
                0
            );
        }
        let old = send(c"preview", c"topic");
        let current = send(c"ask", c"barter");
        assert!(current > old && old > 0);
        assert_eq!(
            fs::read_to_string(dir.join("request.txt")).unwrap(),
            format!("{current}\nask\n4e\n51\n\n\nbarter 41\n")
        );
        let mut index = -9;
        let mut text = [-1i8; 4];
        let mut poll = |id, cap| unsafe { omw_poll(id, &mut index, text.as_mut_ptr().cast(), cap) };
        assert_eq!(poll(old, 4), -1);
        assert_eq!(poll(current, 4), 0);
        fs::write(&response, format!("{old}\n-1\n41\n")).unwrap();
        assert_eq!(poll(current, 4), 0);
        fs::write(&response, format!("{current}\n0\n414243\n")).unwrap();
        assert_eq!(poll(current, 4), 1);
        assert_eq!(poll(current, 4), -1);
        let id = send(c"click", c"travel");
        fs::write(&response, format!("{id}\n0\n41\n")).unwrap();
        assert_eq!(poll(id, 4), -1);
        let id = send(c"ask", c"topic");
        fs::write(&response, format!("{id}\n0\n414243\n")).unwrap();
        assert_eq!(poll(id, 3), -1);
        let id = send(c"ask", c"topic");
        fs::write(&response, vec![b'a'; 4301]).unwrap();
        assert_eq!(poll(id, 4), -1);
        assert_eq!(text, [65, 66, 67, 0]);
        assert_eq!(index, 0);
        let token = "0123456789abcdef0123456789abcdef";
        assert!(transaction_root(dir, token).unwrap().is_none());
        fs::write(dir.join("features.v2"), "transactions-v2\n").unwrap();
        fs::write(dir.join("session.active"), token).unwrap();
        assert!(transaction_root(dir, "ffffffffffffffffffffffffffffffff").is_err());
        let root = transaction_root(dir, token).unwrap().unwrap();
        assert!(transaction_root(dir, token).is_err());
        BRIDGE.lock().unwrap().root = Some(root.clone());
        let old = send(c"preview", c"topic");
        let retired = root.join(old.to_string());
        assert!(retired.join("request.txt").exists());
        let current = send(c"ask", c"travel");
        let active = root.join(current.to_string());
        assert!(!retired.exists());
        assert!(publish_isolated(&root, current, b"replace").is_err());
        // A delayed writer in the previous slot cannot affect the live slot.
        fs::create_dir(&retired).unwrap();
        fs::write(retired.join("response.txt"), format!("{old}\n0\n42\n")).unwrap();
        omw_cancel(old);
        let mut poll = |id| unsafe { omw_poll(id, &mut index, text.as_mut_ptr().cast(), 4) };
        assert_eq!(poll(old), -1);
        assert_eq!(poll(current), 0);
        fs::write(active.join("response.txt"), format!("{current}\n0\n43\n")).unwrap();
        assert_eq!(poll(current), 1);
        assert_eq!(poll(current), -1);
        assert!(!active.exists());
        let next = send(c"click", c"travel");
        omw_cancel(next);
        assert_eq!(poll(next), -1);
        assert!(!root.join(next.to_string()).exists());
        assert_eq!(text[0], 67);
        unsafe {
            let context = vec![b'a'; 32002];
            assert_eq!(omw_options(context.as_ptr(), 32000), 1);
            assert_eq!(omw_options(context.as_ptr(), 32002), 0);
            assert_eq!(omw_options(context.as_ptr(), 31999), 0);
            assert_eq!(omw_options(b"41".as_ptr(), 2), 1);
        }
        let ask = send(c"ask", c"topic");
        fs::write(
            root.join(ask.to_string()).join("response.txt"),
            format!("{ask}\n-1\n41\n"),
        )
        .unwrap();
        assert_eq!(
            unsafe { omw_poll(ask, &mut index, text.as_mut_ptr().cast(), 4) },
            1
        );
        omw_presented(ask);
        let rewrite = |msg: &CStr| unsafe {
            omw_request(
                c"rewrite".as_ptr(),
                c"N".as_ptr(),
                msg.as_ptr(),
                0,
                ptr::null(),
                ptr::null(),
            )
        };
        assert_eq!(rewrite(c"0a"), 0);
        let id = rewrite(c"4142");
        assert!(id > ask);
        let path = root.join(id.to_string());
        assert_eq!(
            fs::read_to_string(path.join("request.txt")).unwrap(),
            format!("{id}\nrewrite\n4e\n\n4142\n\nreceipt.v1 {ask}\noptions.v1 41\n")
        );
        fs::write(path.join("response.txt"), format!("{id}\n0\n41\n")).unwrap();
        assert_eq!(
            unsafe { omw_poll(id, &mut index, text.as_mut_ptr().cast(), 4) },
            -1
        );
        omw_presented(ask);
        let new_id = send(c"ask", c"topic");
        assert!(
            !fs::read_to_string(root.join(new_id.to_string()).join("request.txt"))
                .unwrap()
                .contains("receipt.v1")
        );
        omw_cancel(new_id);
        let rewrite =
            |q: &CStr| unsafe { omw_rewrite(c"N".as_ptr(), q.as_ptr(), c"4142".as_ptr()) };
        assert_eq!(rewrite(c""), 0);
        let asked = rewrite(c"Q?");
        let dir = root.join(asked.to_string());
        assert_eq!(
            fs::read_to_string(dir.join("request.txt")).unwrap(),
            format!("{asked}\nrewrite\n4e\n513f\n4142\n\noptions.v1 41\n")
        );
        omw_cancel(asked);
        assert_eq!(send(c"field", c"barter"), 0);
        let id = unsafe {
            omw_request(
                c"field".as_ptr(),
                c"N".as_ptr(),
                c"Question".as_ptr(),
                0,
                ptr::null(),
                ptr::null(),
            )
        };
        assert!(id > new_id);
        let path = root.join(id.to_string());
        assert_eq!(
            fs::read_to_string(path.join("request.txt")).unwrap(),
            format!("{id}\nfield\n4e\n5175657374696f6e\n\n\noptions.v1 41\n")
        );
        fs::write(
            path.join("response.txt"),
            format!("{id}\n-1\n41\nresult.v1 offer travel\n"),
        )
        .unwrap();
        let mut result = [0u8; 161];
        assert_eq!(
            unsafe {
                omw_poll_v2(
                    id,
                    &mut index,
                    text.as_mut_ptr().cast(),
                    4,
                    result.as_mut_ptr().cast(),
                    161,
                )
            },
            1
        );
        assert_eq!(index, -1);
        assert_eq!(
            CStr::from_bytes_until_nul(&result)
                .unwrap()
                .to_str()
                .unwrap(),
            format!("{id} offer travel")
        );
        assert_eq!(
            unsafe { omw_poll(id, &mut index, text.as_mut_ptr().cast(), 4) },
            -1
        );
        assert!(!path.exists());
    }
}
