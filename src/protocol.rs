use serde::{Deserialize, Serialize};

const MARKER: &[u8] = b"[OMWSE1] ";

pub fn valid_service(name: &str) -> bool {
    let Some((namespace, method)) = name.split_once('.') else {
        return false;
    };
    name.len() <= 64
        && [namespace, method].into_iter().all(|part| {
            part.as_bytes().first().is_some_and(u8::is_ascii_lowercase)
                && part
                    .bytes()
                    .all(|b| b.is_ascii_lowercase() || b.is_ascii_digit() || b == b'_')
        })
}

pub fn hex(bytes: &[u8]) -> String {
    const DIGITS: &[u8] = b"0123456789abcdef";
    let mut result = String::with_capacity(bytes.len() * 2);
    for &byte in bytes {
        result.push(DIGITS[usize::from(byte >> 4)] as char);
        result.push(DIGITS[usize::from(byte & 15)] as char);
    }
    result
}

fn valid(value: &str, limit: usize) -> bool {
    value.len() <= limit && !value.trim().is_empty() && !value.chars().any(char::is_control)
}

fn decode(field: &str, limit: usize) -> Option<String> {
    if field.len() > limit * 2
        || !field.len().is_multiple_of(2)
        || !field.bytes().all(|b| b.is_ascii_hexdigit())
    {
        return None;
    }
    let bytes = (0..field.len())
        .step_by(2)
        .map(|i| u8::from_str_radix(&field[i..i + 2], 16))
        .collect::<Result<Vec<_>, _>>()
        .ok()?;
    let value = String::from_utf8(bytes).ok()?;
    valid(&value, limit).then_some(value)
}

#[derive(Serialize)]
pub struct Request<'a> {
    version: u8,
    pub id: u32,
    service: &'a str,
    record: String,
    instance: String,
    name: String,
    text: String,
}

pub struct Session {
    pub nonce: String,
    pub service: String,
    last: u32,
}

impl Session {
    pub fn new(nonce: String, service: String) -> Self {
        Self {
            nonce,
            service,
            last: 0,
        }
    }

    // Ignore foreign traffic and replays. Reserve the ID even for a bad payload
    // addressed to this service, so an invalid request cannot be retried silently.
    pub fn accept(&mut self, line: &[u8]) -> Option<Result<Request<'_>, u32>> {
        let start = line.windows(MARKER.len()).position(|s| s == MARKER)? + MARKER.len();
        let body = std::str::from_utf8(&line[start..]).ok()?;
        let mut fields = body.split(' ');
        if fields.next()? != self.nonce {
            return None;
        }
        let number = fields.next()?;
        let id = number.parse::<u32>().ok()?;
        if number != id.to_string() || id <= self.last || fields.next()? != self.service {
            return None;
        }
        self.last = id;
        let mut parse = || {
            let request = Request {
                version: 1,
                id,
                service: &self.service,
                record: decode(fields.next()?, 128)?,
                instance: decode(fields.next()?, 128)?,
                name: decode(fields.next()?, 256)?,
                text: decode(fields.next()?, 1024)?,
            };
            fields.next().is_none().then_some(request)
        };
        Some(parse().ok_or(id))
    }
}

#[derive(Deserialize)]
#[serde(deny_unknown_fields)]
struct Reply {
    version: u8,
    id: u32,
    text: String,
}

pub fn response(line: &[u8], id: u32) -> Option<String> {
    let reply: Reply = serde_json::from_slice(line).ok()?;
    (reply.version == 1 && reply.id == id && valid(&reply.text, 2048) && !reply.text.contains('#'))
        .then(|| hex(reply.text.as_bytes()))
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn only_a_current_service_can_reserve_an_id() {
        let mut session = Session::new("abc".into(), "demo.echo".into());
        for body in [
            "old 1 demo.echo",
            "abc 1 demo.other",
            "abc 0 demo.echo",
            "abc -1 demo.echo",
            "abc 01 demo.echo",
            "abc 4294967296 demo.echo",
        ] {
            assert!(
                session
                    .accept(format!("[OMWSE1] {body} 61 62 63 64").as_bytes())
                    .is_none()
            );
        }
        let line = b"prefix [OMWSE1] abc 1 demo.echo 61 62 63 d09f";
        let request = session.accept(line).unwrap().unwrap();
        assert_eq!(
            serde_json::to_value(request).unwrap(),
            json!({
                "version":1,"id":1,"service":"demo.echo","record":"a","instance":"b","name":"c","text":"П"
            })
        );
        assert!(session.accept(line).is_none());
        assert!(matches!(
            session.accept(b"[OMWSE1] abc 3 demo.echo 61 62 63 0a"),
            Some(Err(3))
        ));
        assert!(
            session
                .accept(b"[OMWSE1] abc 2 demo.echo 61 62 63 64")
                .is_none()
        );
    }

    #[test]
    fn input_limits_and_service_syntax() {
        assert!(valid_service("demo2.say_it"));
        for bad in [
            "echo",
            "foo.",
            "a.b.c",
            "a.echo /arg",
            ".echo",
            "a.$",
            "a.1",
        ] {
            assert!(!valid_service(bad));
        }
        for bad in ["", "20", "00", "7f", "ff", "e2", "a", "+a", "ddxx"] {
            assert!(decode(bad, 128).is_none());
        }
        for max in [128, 256, 1024] {
            assert!(decode(&"61".repeat(max), max).is_some());
            assert!(decode(&"61".repeat(max + 1), max).is_none());
        }
    }

    #[test]
    fn only_single_strict_correlated_replies() {
        let valid = json!({"version":1,"id":42,"text":"ok"});
        assert_eq!(
            response(&serde_json::to_vec(&valid).unwrap(), 42).unwrap(),
            "6f6b"
        );
        for bad in [
            json!({"version":1,"id":42,"text":"ok","extra":0}),
            json!({"version":2,"id":42,"text":"ok"}),
            json!({"version":1,"id":41,"text":"ok"}),
        ] {
            assert!(response(&serde_json::to_vec(&bad).unwrap(), 42).is_none());
        }
        for value in [
            "".into(),
            "#123".into(),
            "bad\nline".into(),
            "я".repeat(1025),
        ] {
            let bad = json!({"version":1,"id":42,"text":value});
            assert!(response(&serde_json::to_vec(&bad).unwrap(), 42).is_none());
        }
    }
}
