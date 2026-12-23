//! Execution trace records (MACHINE.md §6): in-memory layout, canonical text form, comparison.
//!
//! Text form, one record per line, lower-case hex, fixed width:
//!
//! ```text
//! 3 80000000 00000297 x05=80000000
//! 1 80001234 00a12423 m4[80002008]=0000002a
//! ! 80000009 80001238 00000000 3
//! ```
//!
//! Store addresses are effective (virtual) addresses. Store values always have eight digits;
//! narrow stores are zero-extended. An AMO prints both the register and the memory part, in
//! that order.
use std::fmt;
use std::io::{self, BufRead};
use std::str::FromStr;

pub const KIND_RETIRE: u8 = 0;
pub const KIND_TRAP: u8 = 1;

/// One trace record. `repr(C)`, 32 bytes, no padding: this is what `n2d_trace_read` returns.
#[repr(C)]
#[derive(Clone, Copy, PartialEq, Eq, Default, Debug)]
pub struct TraceRecord {
    /// `KIND_RETIRE` or `KIND_TRAP`.
    pub kind: u8,
    /// Retire: privilege the instruction executed in. Trap: privilege entered.
    pub prv: u8,
    /// Destination register, 0 = no register write.
    pub rd: u8,
    /// Store size in bytes (1, 2, 4), 0 = no store.
    pub st_size: u8,
    /// Retire: address of the instruction. Trap: epc.
    pub pc: u32,
    pub insn: u32,
    pub rd_val: u32,
    pub st_addr: u32,
    pub st_val: u32,
    /// Trap only: cause, interrupt flag in bit 31.
    pub cause: u32,
    pub tval: u32,
}

const _: () = assert!(std::mem::size_of::<TraceRecord>() == 32);

impl TraceRecord {
    pub fn retire(prv: u8, pc: u32, insn: u32) -> Self {
        TraceRecord { kind: KIND_RETIRE, prv, pc, insn, ..Default::default() }
    }
    pub fn trap(cause: u32, epc: u32, tval: u32, new_prv: u8) -> Self {
        TraceRecord { kind: KIND_TRAP, prv: new_prv, pc: epc, cause, tval, ..Default::default() }
    }
    /// Record a register write; writes to x0 are dropped.
    pub fn with_rd(mut self, rd: u8, val: u32) -> Self {
        if rd != 0 {
            self.rd = rd;
            self.rd_val = val;
        }
        self
    }
    pub fn with_store(mut self, addr: u32, size: u8, val: u32) -> Self {
        self.st_addr = addr;
        self.st_size = size;
        self.st_val = match size {
            1 => val & 0xff,
            2 => val & 0xffff,
            _ => val,
        };
        self
    }
}

impl fmt::Display for TraceRecord {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        if self.kind == KIND_TRAP {
            return write!(f, "! {:08x} {:08x} {:08x} {}", self.cause, self.pc, self.tval, self.prv);
        }
        write!(f, "{} {:08x} {:08x}", self.prv, self.pc, self.insn)?;
        if self.rd != 0 {
            write!(f, " x{:02}={:08x}", self.rd, self.rd_val)?;
        }
        if self.st_size != 0 {
            write!(f, " m{}[{:08x}]={:08x}", self.st_size, self.st_addr, self.st_val)?;
        }
        Ok(())
    }
}

#[derive(Debug, PartialEq, Eq)]
pub struct ParseError(pub String);

impl fmt::Display for ParseError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "bad trace record: {}", self.0)
    }
}
impl std::error::Error for ParseError {}

impl FromStr for TraceRecord {
    type Err = ParseError;
    fn from_str(s: &str) -> Result<Self, ParseError> {
        parse(s).ok_or_else(|| ParseError(s.to_string()))
    }
}

fn hex8(s: &str) -> Option<u32> {
    if s.len() != 8 || !s.bytes().all(|b| matches!(b, b'0'..=b'9' | b'a'..=b'f')) {
        return None;
    }
    u32::from_str_radix(s, 16).ok()
}

fn prv(s: &str) -> Option<u8> {
    match s {
        "0" => Some(0),
        "1" => Some(1),
        "3" => Some(3),
        _ => None,
    }
}

fn parse(s: &str) -> Option<TraceRecord> {
    let mut it = s.trim_end().split(' ');
    let first = it.next()?;
    if first == "!" {
        let (cause, epc, tval) = (hex8(it.next()?)?, hex8(it.next()?)?, hex8(it.next()?)?);
        let r = TraceRecord::trap(cause, epc, tval, prv(it.next()?)?);
        return it.next().is_none().then_some(r);
    }
    let mut r = TraceRecord::retire(prv(first)?, hex8(it.next()?)?, hex8(it.next()?)?);
    let mut next = it.next();
    if let Some(t) = next.and_then(|t| t.strip_prefix('x')) {
        let (reg, val) = t.split_once('=')?;
        let n: u8 = if reg.len() == 2 { reg.parse().ok()? } else { return None };
        if !(1..32).contains(&n) {
            return None;
        }
        r = r.with_rd(n, hex8(val)?);
        next = it.next();
    }
    if let Some(t) = next.and_then(|t| t.strip_prefix('m')) {
        let (size, rest) = t.split_once('[')?;
        let (addr, val) = rest.split_once("]=")?;
        let size = match size {
            "1" => 1,
            "2" => 2,
            "4" => 4,
            _ => return None,
        };
        r = r.with_store(hex8(addr)?, size, hex8(val)?);
        next = it.next();
    }
    next.is_none().then_some(r)
}

/// Outcome of comparing two traces.
#[derive(Debug, PartialEq, Eq)]
pub enum Diff {
    /// Same records; the count.
    Same(u64),
    /// First difference: 1-based record number and both sides (`None` = that trace ended).
    At { record: u64, left: Option<TraceRecord>, right: Option<TraceRecord>, context: Vec<TraceRecord> },
}

/// Compare two record streams and stop at the first difference, keeping `context` records before it.
pub fn diff<A, B, E>(mut a: A, mut b: B, context: usize) -> Result<Diff, E>
where
    A: Iterator<Item = Result<TraceRecord, E>>,
    B: Iterator<Item = Result<TraceRecord, E>>,
{
    let mut n = 0;
    let mut ctx = std::collections::VecDeque::new();
    loop {
        let (l, r) = (a.next().transpose()?, b.next().transpose()?);
        match (l, r) {
            (None, None) => return Ok(Diff::Same(n)),
            (Some(x), Some(y)) if x == y => {
                n += 1;
                if context > 0 {
                    if ctx.len() == context {
                        ctx.pop_front();
                    }
                    ctx.push_back(x);
                }
            }
            (left, right) => return Ok(Diff::At { record: n + 1, left, right, context: ctx.into() }),
        }
    }
}

/// Read records from text; blank lines and lines starting with `#` are skipped.
pub fn read_text<R: BufRead>(r: R) -> impl Iterator<Item = io::Result<TraceRecord>> {
    r.lines().filter_map(|l| match l {
        Err(e) => Some(Err(e)),
        Ok(l) if l.trim().is_empty() || l.starts_with('#') => None,
        Ok(l) => Some(l.parse().map_err(|e| io::Error::new(io::ErrorKind::InvalidData, e))),
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn contract_examples_round_trip() {
        for l in [
            "3 80000000 00000297 x05=80000000",
            "1 80001234 00a12423 m4[80002008]=0000002a",
            "! 80000009 80001238 00000000 3",
            "0 00010000 0ab6a52f x10=00000001 m4[00020000]=00000003",
            "3 80000000 00000013",
        ] {
            assert_eq!(l.parse::<TraceRecord>().unwrap().to_string(), l);
        }
    }

    #[test]
    fn rejects_malformed() {
        for l in ["", "2 80000000 00000013", "3 8000000 00000013", "3 80000000 00000013 x00=00000000",
                  "3 80000000 00000013 x05=0000000A", "3 80000000 00000013 m3[00000000]=00000000",
                  "! 80000009 80001238 00000000", "3 80000000 00000013 junk"] {
            assert!(l.parse::<TraceRecord>().is_err(), "{l}");
        }
    }

    #[test]
    fn x0_and_narrow_stores() {
        let r = TraceRecord::retire(3, 0, 0x13).with_rd(0, 5);
        assert_eq!(r.to_string(), "3 00000000 00000013");
        let r = TraceRecord::retire(3, 0, 0x23).with_store(4, 1, 0x1234_5678);
        assert_eq!(r.to_string(), "3 00000000 00000023 m1[00000004]=00000078");
    }

    #[test]
    fn diff_finds_first_difference() {
        let a = "3 80000000 00000013\n3 80000004 00000013\n";
        let b = "3 80000000 00000013\n3 80000008 00000013\n";
        let d = |x: &'static str, y: &'static str| diff(read_text(x.as_bytes()), read_text(y.as_bytes()), 4).unwrap();
        assert_eq!(d(a, a), Diff::Same(2));
        assert!(matches!(d(a, b), Diff::At { record: 2, left: Some(_), right: Some(_), ref context } if context.len() == 1));
        assert!(matches!(d(a, "3 80000000 00000013\n"), Diff::At { record: 2, right: None, .. }));
    }
}
