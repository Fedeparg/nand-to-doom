//! External events stamped with the `mtime` at which the guest can first see them, and the text
//! format they are scripted in (the one of `n2d-emu --events`, plus `net`).

/// Kinds of the chip's event port (`EV_*` in rtl/machine.nhdl).
pub const INPUT: u8 = 0;
pub const UART: u8 = 1;
pub const NET_LEN: u8 = 2;
pub const NET_DATA: u8 = 3;

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub struct Event {
    pub time: u64,
    pub kind: u8,
    pub data: u32,
}

/// The events that deliver one Ethernet frame (without FCS). Frames of an illegal length are refused.
pub fn frame(time: u64, bytes: &[u8]) -> Option<Vec<Event>> {
    if !(14..=1514).contains(&bytes.len()) {
        return None;
    }
    let mut v = vec![Event { time, kind: NET_LEN, data: bytes.len() as u32 }];
    v.extend(bytes.chunks(4).map(|c| {
        let mut w = [0; 4];
        w[..c.len()].copy_from_slice(c);
        Event { time, kind: NET_DATA, data: u32::from_le_bytes(w) }
    }));
    Some(v)
}

fn number(s: &str) -> Option<i64> {
    let (neg, s) = s.strip_prefix('-').map_or((false, s), |r| (true, r));
    let v = match s.strip_prefix("0x") {
        Some(h) => i64::from_str_radix(h, 16).ok()?,
        None => s.parse().ok()?,
    };
    Some(if neg { -v } else { v })
}

fn unescape(s: &str) -> Option<Vec<u8>> {
    let mut out = Vec::new();
    let mut it = s.bytes();
    while let Some(b) = it.next() {
        out.push(match b {
            b'\\' => match it.next()? {
                b'n' => b'\n',
                b'r' => b'\r',
                b't' => b'\t',
                b'\\' => b'\\',
                b'x' => {
                    let digits = [it.next()?, it.next()?];
                    u8::from_str_radix(std::str::from_utf8(&digits).ok()?, 16).ok()?
                }
                _ => return None,
            },
            b => b,
        });
    }
    Some(out)
}

/// Parses a script; the error starts with the line number.
///
/// ```text
/// TIME down|up USAGE | move DX DY | button N 0|1 | wheel DELTA | input WORD | text STRING | net HEX
/// ```
pub fn parse(script: &str) -> Result<Vec<Event>, String> {
    let mut out: Vec<Event> = Vec::new();
    let mut now = 0u64;
    for (i, line) in script.lines().enumerate() {
        let line = line.trim_start();
        if line.is_empty() || line.starts_with('#') {
            continue;
        }
        let evs = parse_line(line, now).ok_or_else(|| format!("{}: bad event `{line}`", i + 1))?;
        now = evs.0;
        out.extend(evs.1);
    }
    out.sort_by_key(|e| e.time); // stable: script order within one instant
    Ok(out)
}

fn parse_line(line: &str, last: u64) -> Option<(u64, Vec<Event>)> {
    let (time, rest) = line.split_once(' ')?;
    let time = match time.strip_prefix('+') {
        Some(d) => last + number(d)? as u64,
        None => number(time)? as u64,
    };
    let (verb, arg) = rest.trim_start().split_once(' ')?;
    if verb == "text" {
        let evs = unescape(arg)?.into_iter().map(|b| Event { time, kind: UART, data: b as u32 });
        return Some((time, evs.collect()));
    }
    if verb == "net" {
        let hex: String = arg.split_whitespace().collect();
        if hex.len() % 2 != 0 || !hex.is_ascii() {
            return None;
        }
        let bytes: Option<Vec<u8>> =
            (0..hex.len()).step_by(2).map(|i| u8::from_str_radix(&hex[i..i + 2], 16).ok()).collect();
        return Some((time, frame(time, &bytes?)?));
    }
    let n: Vec<i64> = arg.split_whitespace().map(number).collect::<Option<_>>()?;
    let word = match (verb, n.as_slice()) {
        ("down", &[u]) => 1 << 24 | u as u32 & 0xffff,
        ("up", &[u]) => 2 << 24 | u as u32 & 0xffff,
        ("move", &[dx, dy]) => 3 << 24 | (dx as u32 & 0xfff) << 12 | dy as u32 & 0xfff,
        ("button", &[b, on]) => 4 << 24 | ((on != 0) as u32) << 8 | b as u32 & 0xff,
        ("wheel", &[d]) => 5 << 24 | d as u32 & 0xff,
        ("input", &[w]) => w as u32,
        _ => return None,
    };
    Some((time, vec![Event { time, kind: INPUT, data: word }]))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn scripts() {
        let e = parse("# c\n100 down 0x04\n+5 up 4\n+0 move -1 2\n\n0x200 text a\\n\\x41 b\n600 button 1 1\n600 wheel -1\n").unwrap();
        let got: Vec<_> = e.iter().map(|e| (e.time, e.kind, e.data)).collect();
        assert_eq!(
            got,
            [
                (100, 0, 0x0100_0004), (105, 0, 0x0200_0004), (105, 0, 0x03ff_f002),
                (512, 1, 97), (512, 1, 10), (512, 1, 65), (512, 1, 32), (512, 1, 98),
                (600, 0, 0x0400_0101), (600, 0, 0x0500_00ff),
            ]
        );
        assert!(parse("1 down").is_err());
        assert!(parse("\n1 jump 3").unwrap_err().starts_with("2:"));
        let n = parse("7 net 000102030405060708090a0b0c0d0e").unwrap();
        assert_eq!((n.len(), n[0].data, n[4].data), (5, 15, 0x000e_0d0c));
        assert!(parse("7 net 0001").is_err());
    }
}
