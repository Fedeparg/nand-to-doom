//! What both simulators share: the `Sim` testbench interface, sparse memories and waveform dumps.

use crate::bits::{limbs, Bits};
use crate::design::{Design, SigKind, Target};
use std::io::{self, Write};

const PAGE_WORDS: u64 = 4096;

/// Memory contents, allocated in pages on first write. Unwritten words are 0.
#[derive(Clone)]
pub struct SparseMem {
    width: u32,
    depth: u64,
    /// Bytes per word: 1, 2, 4 or a multiple of 8.
    stride: usize,
    pages: Vec<Option<Box<[u8]>>>,
}

impl SparseMem {
    pub fn new(width: u32, depth: u64) -> SparseMem {
        let stride = match width {
            0..=8 => 1,
            9..=16 => 2,
            17..=32 => 4,
            _ => limbs(width) * 8,
        };
        SparseMem { width, depth, stride, pages: vec![None; depth.div_ceil(PAGE_WORDS) as usize] }
    }
    pub fn with_contents(width: u32, depth: u64, init: &[Bits]) -> SparseMem {
        let mut m = SparseMem::new(width, depth);
        for (i, b) in init.iter().enumerate() {
            m.write(i as u64, b);
        }
        m
    }
    pub fn depth(&self) -> u64 {
        self.depth
    }
    pub fn width(&self) -> u32 {
        self.width
    }
    /// 64-bit limb `limb` of word `addr`; 0 if out of range.
    #[inline(always)]
    pub fn read_limb(&self, addr: u64, limb: usize) -> u64 {
        if addr >= self.depth {
            return 0;
        }
        let Some(p) = &self.pages[(addr / PAGE_WORDS) as usize] else { return 0 };
        let at = (addr % PAGE_WORDS) as usize * self.stride + limb * 8;
        match self.stride {
            4 => u32::from_le_bytes([p[at], p[at + 1], p[at + 2], p[at + 3]]) as u64,
            1 => p[at] as u64,
            2 => u16::from_le_bytes([p[at], p[at + 1]]) as u64,
            _ => p[at..at + 8].try_into().map_or(0, u64::from_le_bytes),
        }
    }
    /// Replaces the bits of a limb selected by `m`; out-of-range writes do nothing. Returns whether anything changed.
    #[inline(always)]
    pub fn write_limb(&mut self, addr: u64, limb: usize, value: u64, m: u64) -> bool {
        if addr >= self.depth {
            return false;
        }
        let old = self.read_limb(addr, limb);
        let new = old & !m | value & m;
        if new == old {
            return false;
        }
        let bytes = PAGE_WORDS as usize * self.stride;
        let p = self.pages[(addr / PAGE_WORDS) as usize].get_or_insert_with(|| vec![0; bytes].into());
        let at = (addr % PAGE_WORDS) as usize * self.stride + limb * 8;
        let n = self.stride.min(8);
        p[at..at + n].copy_from_slice(&new.to_le_bytes()[..n]);
        true
    }
    pub fn read(&self, addr: u64) -> Bits {
        Bits::from_limbs(self.width, (0..limbs(self.width)).map(|l| self.read_limb(addr, l)).collect())
    }
    pub fn write(&mut self, addr: u64, v: &Bits) {
        assert_eq!(v.width(), self.width);
        for (l, &x) in v.limbs().iter().enumerate() {
            self.write_limb(addr, l, x, !0);
        }
    }
    /// Addresses of pages that were ever written, as (first word, words).
    pub fn touched(&self) -> impl Iterator<Item = (u64, u64)> + '_ {
        let d = self.depth;
        self.pages.iter().enumerate().filter(|(_, p)| p.is_some()).map(move |(i, _)| {
            let a = i as u64 * PAGE_WORDS;
            (a, PAGE_WORDS.min(d - a))
        })
    }
    /// First address whose contents differ.
    pub fn first_difference(&self, o: &SparseMem) -> Option<u64> {
        for (i, (a, b)) in self.pages.iter().zip(&o.pages).enumerate() {
            let same = match (a, b) {
                (None, None) => true,
                (Some(a), Some(b)) => a == b,
                (Some(p), None) | (None, Some(p)) => p.iter().all(|&x| x == 0),
            };
            if !same {
                let base = i as u64 * PAGE_WORDS;
                return (base..(base + PAGE_WORDS).min(self.depth)).find(|&a| self.read(a) != o.read(a));
            }
        }
        None
    }
}

/// A pre-resolved name, for use in tight testbench loops. Only valid for simulators of the same design
/// and of the kind that created it.
#[derive(Clone, Copy, Debug)]
pub struct Handle {
    pub target: Target,
    /// Simulator-specific location; `u32::MAX` if there is no shortcut.
    pub(crate) slot: u32,
    pub(crate) shift: u8,
}

/// A clocked simulation of one design.
///
/// Outside `step`, all combinational signals always read as settled for the current inputs and state.
/// Methods that take names panic with a clear message on unknown names or misuse: they are testbench bugs.
pub trait Sim {
    fn design(&self) -> &Design;
    /// Value of a signal (part) or memory word.
    fn read(&mut self, t: Target) -> Bits;
    /// Sets an input, a register or a memory word (or part of one).
    fn write(&mut self, t: Target, v: &Bits);
    /// One rising clock edge.
    fn step(&mut self);
    /// Clock edges so far.
    fn cycle(&self) -> u64;
    /// Violated assertions, as (cycle, message). At most 100 are kept.
    fn failures(&self) -> &[(u64, String)];

    /// Resolves a hierarchical name.
    fn handle(&self, name: &str) -> Handle {
        Handle { target: resolve(self.design(), name), slot: u32::MAX, shift: 0 }
    }
    /// Low 64 bits of a value.
    fn get(&mut self, h: Handle) -> u64 {
        self.read(h.target).low()
    }
    fn set(&mut self, h: Handle, v: u64) {
        let w = target_width(self.design(), h.target);
        assert!(w >= 64 || v >> w == 0, "value {v:#x} does not fit in {w} bits");
        self.write(h.target, &Bits::new(w, v));
    }

    fn peek(&mut self, name: &str) -> u64 {
        let b = self.peek_bits(name);
        b.to_u64().unwrap_or_else(|| panic!("`{name}` = {b} does not fit in 64 bits; use peek_bits"))
    }
    fn peek_bits(&mut self, name: &str) -> Bits {
        let t = resolve(self.design(), name);
        self.read(t)
    }
    fn poke(&mut self, name: &str, v: u64) {
        let t = resolve(self.design(), name);
        let w = target_width(self.design(), t);
        assert!(w >= 64 || v >> w == 0, "poke `{name}`: value {v:#x} does not fit in {w} bits");
        self.write(t, &Bits::new(w, v));
    }
    fn poke_bits(&mut self, name: &str, v: &Bits) {
        let t = resolve(self.design(), name);
        self.write(t, v);
    }
    /// Holds `rst` for `n` cycles, then releases it.
    fn reset(&mut self, n: u32) {
        self.poke("rst", 1);
        for _ in 0..n {
            self.step();
        }
        self.poke("rst", 0);
    }
    fn run(&mut self, n: u64) {
        for _ in 0..n {
            self.step();
        }
    }
    fn mem_read(&mut self, name: &str, addr: u64) -> u64 {
        let t = mem_word(self.design(), name, addr);
        self.read(t).low()
    }
    fn mem_write(&mut self, name: &str, addr: u64, v: u64) {
        let t = mem_word(self.design(), name, addr);
        let w = target_width(self.design(), t);
        self.write(t, &Bits::new(w, v));
    }
    /// Copies little-endian bytes into a memory whose word width is a multiple of 8, starting at a byte offset.
    fn mem_load(&mut self, name: &str, offset: u64, bytes: &[u8]) {
        let bpw = byte_width(self.design(), name);
        let mut i = 0;
        while i < bytes.len() {
            let at = offset + i as u64;
            let (word, sub) = (at / bpw, (at % bpw) as usize);
            let n = (bpw as usize - sub).min(bytes.len() - i);
            let t = mem_word(self.design(), name, word);
            let mut v = if n < bpw as usize { self.read(t) } else { Bits::zero(bpw as u32 * 8) };
            for (k, b) in bytes[i..i + n].iter().enumerate() {
                v.insert((sub + k) as u32 * 8, &Bits::new(8, *b as u64));
            }
            self.write(t, &v);
            i += n;
        }
    }
    /// Reads bytes back; see `mem_load`.
    fn mem_dump(&mut self, name: &str, offset: u64, len: usize) -> Vec<u8> {
        let bpw = byte_width(self.design(), name);
        let mut cur = (u64::MAX, Bits::zero(1));
        (offset..offset + len as u64)
            .map(|a| {
                if a / bpw != cur.0 {
                    let t = mem_word(self.design(), name, a / bpw);
                    cur = (a / bpw, self.read(t));
                }
                cur.1.slice((a % bpw) as u32 * 8, 8).low() as u8
            })
            .collect()
    }
}

pub(crate) fn resolve(d: &Design, name: &str) -> Target {
    match d.lookup(name) {
        Some(Target::Mem(_)) => panic!("`{name}` is a memory; give a word, e.g. `{name}[0]`"),
        Some(t) => t,
        None => {
            let last = name.rsplit('.').next().unwrap_or(name);
            let near: Vec<_> = d.names.keys().filter(|n| n.rsplit('.').next() == Some(last)).take(5).cloned().collect();
            panic!("no signal named `{name}` in `{}`{}", d.top, if near.is_empty() { String::new() } else { format!("; did you mean {}?", near.join(", ")) })
        }
    }
}

fn mem_word(d: &Design, name: &str, addr: u64) -> Target {
    match d.lookup(name) {
        Some(Target::Mem(mem)) => {
            let m = &d.mems[mem as usize];
            assert!(addr < m.depth, "address {addr:#x} is outside memory `{name}` ({} words)", m.depth);
            Target::MemWord { mem, addr, lo: 0, w: m.width }
        }
        _ => panic!("no memory named `{name}` in `{}`", d.top),
    }
}

fn byte_width(d: &Design, name: &str) -> u64 {
    let Target::MemWord { w, .. } = mem_word(d, name, 0) else { unreachable!() };
    assert!(w % 8 == 0, "memory `{name}` has {w}-bit words, not whole bytes");
    w as u64 / 8
}

pub fn target_width(d: &Design, t: Target) -> u32 {
    match t {
        Target::Sig { w, .. } | Target::MemWord { w, .. } => w,
        Target::Mem(m) => d.mems[m as usize].width,
    }
}

/// Checks that a signal may be written by a testbench.
pub(crate) fn assert_writable(d: &Design, sig: u32) {
    let s = &d.signals[sig as usize];
    assert!(matches!(s.kind, SigKind::Input | SigKind::Reg), "`{}` is combinational and cannot be poked", s.name);
}

/// Combines the `[lo, lo+w)` window of a target with a limb-sized leaf: (offset in leaf, offset in value, width).
pub(crate) fn overlap(lo: u32, w: u32, leaf_lo: u32, leaf_w: u32) -> Option<(u32, u32, u32)> {
    let (a, b) = (lo.max(leaf_lo), (lo + w).min(leaf_lo + leaf_w));
    (a < b).then(|| (a - leaf_lo, a - lo, b - a))
}

/// Value-change dump of all signals, or of those under some prefixes.
pub struct Vcd<W: Write> {
    out: W,
    vars: Vec<(u32, String, Option<Bits>)>,
    time: u64,
}

impl<W: Write> Vcd<W> {
    /// `prefixes` selects signals whose name starts with any of them; empty means everything.
    pub fn new(mut out: W, d: &Design, prefixes: &[String]) -> io::Result<Vcd<W>> {
        let mut sel: Vec<(Vec<&str>, u32)> = d
            .signals
            .iter()
            .enumerate()
            .filter(|(i, s)| d.names.get(&s.name) == Some(&crate::design::NameRef::Sig(*i as u32)))
            .filter(|(_, s)| prefixes.is_empty() || prefixes.iter().any(|p| s.name.starts_with(p.as_str())))
            .map(|(i, s)| (s.name.split('.').collect(), i as u32))
            .collect();
        sel.sort();
        writeln!(out, "$timescale 1ns $end\n$scope module {} $end", d.top)?;
        writeln!(out, "$var wire 1 clk clk $end")?;
        let mut scope: Vec<&str> = vec![];
        let mut vars = vec![];
        for (path, sig) in &sel {
            let (dir, leaf) = path.split_at(path.len() - 1);
            let common = scope.iter().zip(dir).take_while(|(a, b)| a == b).count();
            for _ in common..scope.len() {
                writeln!(out, "$upscope $end")?;
            }
            scope.truncate(common);
            for s in &dir[common..] {
                writeln!(out, "$scope module {s} $end")?;
                scope.push(s);
            }
            let w = d.signals[*sig as usize].ty.width();
            let id = format!("s{:x}", vars.len());
            writeln!(out, "$var wire {w} {id} {} $end", leaf[0].replace(['[', ']'], "_"))?;
            vars.push((*sig, id, None));
        }
        for _ in 0..=scope.len() {
            writeln!(out, "$upscope $end")?;
        }
        writeln!(out, "$enddefinitions $end")?;
        Ok(Vcd { out, vars, time: 0 })
    }
    /// Records the settled values of the current cycle. Call once before each `step`.
    pub fn sample(&mut self, sim: &mut dyn Sim) -> io::Result<()> {
        // Values change just after the rising edge that starts the cycle.
        writeln!(self.out, "#{}\n1clk", self.time * 10)?;
        for (sig, id, last) in &mut self.vars {
            let w = sim.design().signals[*sig as usize].ty.width();
            let v = sim.read(Target::Sig { sig: *sig, lo: 0, w });
            if last.as_ref() == Some(&v) {
                continue;
            }
            if w == 1 {
                writeln!(self.out, "{}{id}", v.low())?;
            } else {
                let bits: String = (0..w).rev().map(|i| if v.bit(i) { '1' } else { '0' }).collect();
                writeln!(self.out, "b{} {id}", Some(bits.trim_start_matches('0')).filter(|s| !s.is_empty()).unwrap_or("0"))?;
            }
            *last = Some(v);
        }
        writeln!(self.out, "#{}\n0clk", self.time * 10 + 5)?;
        self.time += 1;
        Ok(())
    }
    pub fn finish(mut self) -> io::Result<()> {
        self.out.flush()
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn sparse_memory() {
        for w in [1, 8, 13, 32, 40, 64, 100] {
            let mut m = SparseMem::new(w, 1 << 25);
            let v = Bits::ones(w);
            m.write(33_000_000, &v);
            assert_eq!(m.read(33_000_000), v);
            assert!(m.read(33_000_001).is_zero());
            assert!(m.read(1 << 25).is_zero());
            m.write(1 << 25, &v);
            assert_eq!(m.touched().count(), 1);
            let mut n = SparseMem::new(w, 1 << 25);
            assert_eq!(m.first_difference(&n), Some(33_000_000));
            n.write(33_000_000, &v);
            assert_eq!(m.first_difference(&n), None);
        }
    }
}
