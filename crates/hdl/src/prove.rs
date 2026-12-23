//! Proves that the fast simulator computes the same clock cycle as the NAND netlist, for every state and input.
//!
//! Both sides become one and-inverter graph over shared variables: the inputs, all register and flip-flop bits,
//! and the data of macro reads. The netlist is translated gate by gate. The instruction tape of `FastSim` is
//! executed symbolically, in the order and with the slots the simulator uses. Then every bit that leaves the
//! cycle is compared: next register values, writes to memories, outputs, named signals, assertions.
//! If all agree and both sides start equal (also checked), they stay equal for ever, whatever the inputs.
//!
//! - Macro reads: two reads of one memory return the same data if their addresses are proven equal; otherwise
//!   the data are unrelated variables. That can lose a proof but not invent one.
//! - Blocks of the tape are skipped when nothing they read has changed. `check_wakes` verifies that everything a
//!   block reads is announced to it, which is what makes skipping harmless.
//! - A difference is only reported after both simulators, set to the state found, have shown it.
//!
//! - Whatever is read before it has been computed makes the result unknown.
//!
//! What has to be trusted: `Aig` and `sat` (they merge and compare), `Machine::ins` below (meaning of a tape
//! instruction, tested against the interpreter), and that `FastSim::step` and `GateSim::step` do with registers,
//! memories and wake flags what `prove_netlist` assumes. That includes the contents of macros: the proof shows
//! that both sides send them the same addresses, enables and data. The machine code that `jit` makes of the tape
//! is not covered either; `FastSim::check_code` tests it block by block.

use crate::aig::{Aig, Lit, Verdict, FALSE, TRUE};
use crate::bits::Bits;
use crate::design::{Design, SigKind, Target};
use crate::fast::{FastSim, Ins, Tape, K};
use crate::gates::{MemImpl, Netlist, Step};
use crate::gatesim::GateSim;
use crate::sim::Sim;
use std::collections::HashMap;
use std::sync::Arc;

pub struct Proof {
    /// Bits compared, and how many of them are proven equal.
    pub points: usize,
    pub proved: usize,
    /// Names of the others: neither proven nor refuted.
    pub unknown: Vec<String>,
    /// Size of the graph, SAT problems solved, internal equivalences used.
    pub effort: (usize, u64, u64),
}

/// A 64-bit slot, bit 0 first.
type Word = [Lit; 64];
const NIL: Word = [FALSE; 64];
/// A net or slot that has not been computed yet.
const UNSET: Lit = Lit::MAX;

/// Where a variable of the graph comes from.
#[derive(Clone, Copy)]
enum Source {
    Input(usize, u32),
    Reg(usize, u32),
    /// Memory, word, bit.
    Flop(usize, u64, u32),
}

struct Read {
    addr: Word,
    data: Vec<Lit>,
}

struct Machine {
    g: Aig,
    /// Macro reads so far, by memory.
    reads: Vec<Vec<Read>>,
    /// Flip-flop bits of memories that are no macros.
    flops: Vec<Vec<Lit>>,
}

fn word(bits: &[Lit]) -> Word {
    let mut w = NIL;
    w[..bits.len()].copy_from_slice(bits);
    w
}
fn konst(x: u64) -> Word {
    std::array::from_fn(|i| (x >> i & 1) as Lit)
}
/// Keeps the low `q` bits; 0 means all, as in the simulator's mask.
fn keep(mut x: Word, q: u8) -> Word {
    if q > 0 {
        x[(q as usize).min(64)..].fill(FALSE);
    }
    x
}
/// Bits from `p` upwards.
fn down(x: &Word, p: u32, fill: Lit) -> Word {
    std::array::from_fn(|i| x.get(i + p as usize).copied().unwrap_or(fill))
}
fn up(x: &Word, p: u32) -> Word {
    std::array::from_fn(|i| if i >= p as usize { x[i - p as usize] } else { FALSE })
}

impl Machine {
    fn tree(&mut self, v: &[Lit], f: fn(&mut Aig, Lit, Lit) -> Lit) -> Lit {
        let mut v = v.to_vec();
        while v.len() > 1 {
            v = v.chunks(2).map(|c| if c.len() == 2 { f(&mut self.g, c[0], c[1]) } else { c[0] }).collect();
        }
        v[0]
    }
    fn any(&mut self, x: &[Lit]) -> Lit {
        self.tree(x, Aig::or)
    }
    fn each(&mut self, a: &Word, b: &Word, f: impl Fn(&mut Aig, Lit, Lit) -> Lit) -> Word {
        std::array::from_fn(|i| f(&mut self.g, a[i], b[i]))
    }
    fn pick(&mut self, c: Lit, t: &Word, f: &Word) -> Word {
        self.each(t, f, |g, t, f| g.mux(c, t, f))
    }
    fn equal(&mut self, a: &Word, b: &Word) -> Lit {
        let x = self.each(a, b, |g, a, b| g.xor(a, b) ^ 1);
        self.tree(&x, Aig::and)
    }
    fn full_add(&mut self, a: Lit, b: Lit, c: Lit) -> (Lit, Lit) {
        let g = &mut self.g;
        let x = g.xor(a, b);
        let s = g.xor(x, c);
        let (p, q) = (g.and(a, b), g.and(x, c));
        (s, g.or(p, q))
    }
    fn add(&mut self, a: &Word, b: &Word, mut c: Lit, q: u8) -> Word {
        let mut r = NIL;
        for i in 0..if q == 0 { 64 } else { q as usize } {
            (r[i], c) = self.full_add(a[i], b[i], c);
        }
        r
    }
    fn less(&mut self, a: &Word, b: &Word) -> Lit {
        let mut lt = FALSE;
        for (&x, &y) in a.iter().zip(b) {
            let g = &mut self.g;
            let (below, above) = (g.and(x ^ 1, y), g.and(x, y ^ 1));
            let still = g.and(lt, above ^ 1);
            lt = g.or(below, still);
        }
        lt
    }
    fn not(a: &Word) -> Word {
        a.map(|x| x ^ 1)
    }
    /// Bits `lo..lo+64` of a product. Operands are unsigned, or signed 64-bit numbers.
    fn product(&mut self, a: &Word, b: &Word, signed: bool, lo: usize) -> Word {
        // The part of an operand that matters: without leading zeros, or copies of the sign.
        let len = |x: &Word| {
            let fill = if signed { x[63] } else { FALSE };
            let n = x.iter().rposition(|&l| l != fill).map_or(0, |i| i + 1);
            if signed { (n + 1).min(64) } else { n }
        };
        let (m, n) = (len(a), len(b));
        let mut cols: Vec<Vec<Lit>> = vec![vec![]; lo + 64];
        let mut put = |i: usize, l: Lit| if i < cols.len() && l != FALSE { cols[i].push(l) };
        for (i, &x) in a[..m].iter().enumerate() {
            for (j, &y) in b[..n].iter().enumerate() {
                // -2^k * p = 2^k * !p - 2^k: the corrections add up to the constants below.
                let minus = signed && (i == m - 1) != (j == n - 1);
                put(i + j, self.g.and(x, y) ^ minus as Lit);
            }
        }
        if signed {
            // -2^(m+n-1) modulo 2^(lo + 64) takes every higher column.
            (m + n - 1..lo + 64).chain([m - 1, n - 1]).for_each(|i| put(i, TRUE));
        }
        let mut r = NIL;
        for i in 0..cols.len() {
            let mut q: std::collections::VecDeque<Lit> = std::mem::take(&mut cols[i]).into();
            while q.len() > 1 {
                let mut take = || q.pop_front().unwrap_or(FALSE);
                let (x, y, z) = (take(), take(), take());
                let (s, c) = self.full_add(x, y, z);
                if s != FALSE {
                    q.push_back(s);
                }
                if c != FALSE && i + 1 < cols.len() {
                    cols[i + 1].push(c);
                }
            }
            if i >= lo {
                r[i - lo] = q.pop_front().unwrap_or(FALSE);
            }
        }
        r
    }
    /// Shifts by `n`; amounts of 64 or more leave only `fill`.
    fn shift(&mut self, a: &Word, n: &Word, left: bool, fill: Lit) -> Word {
        let mut x = *a;
        for (k, &s) in n[..6].iter().enumerate() {
            let moved = if left { up(&x, 1 << k) } else { down(&x, 1 << k, fill) };
            x = self.pick(s, &moved, &x);
        }
        let far = self.any(&n[6..]);
        self.pick(far, &[fill; 64], &x)
    }
    /// `v[i]`, 0 beyond the end.
    fn select(&mut self, i: &Word, mut v: Vec<Word>) -> Word {
        let mut k = 0;
        while v.len() > 1 {
            v = v.chunks(2).map(|c| self.pick(i[k], c.get(1).unwrap_or(&NIL), &c[0])).collect();
            k += 1;
        }
        let far = self.any(&i[k..]);
        self.pick(far, &NIL, &v[0])
    }
    /// Data of a macro read.
    fn read(&mut self, mem: usize, addr: Word, width: u32) -> Vec<Lit> {
        for k in 0..self.reads[mem].len() {
            let old = self.reads[mem][k].addr;
            if (0..64).all(|i| self.g.compare(addr[i], old[i], 2000) == Verdict::Equal) {
                return self.reads[mem][k].data.clone();
            }
        }
        let data: Vec<Lit> = (0..width).map(|_| self.g.var()).collect();
        self.reads[mem].push(Read { addr, data: data.clone() });
        data
    }

    /// One tape instruction.
    fn ins(&mut self, i: &Ins, at: &dyn Fn(u32) -> Word, tables: &[u32], d: &Design) -> Word {
        let (p, q) = (i.p as u32, i.q);
        let a = at(i.a);
        let b = || at(i.b);
        match i.k {
            K::Not => keep(Self::not(&a), q),
            K::And => self.each(&a, &b(), Aig::and),
            K::Or => self.each(&a, &b(), Aig::or),
            K::Xor => self.each(&a, &b(), Aig::xor),
            K::AndNot => self.each(&a, &Self::not(&b()), Aig::and),
            K::OrNot => self.each(&a, &keep(Self::not(&b()), q), Aig::or),
            K::Add => self.add(&a, &b(), FALSE, q),
            K::Sub => self.add(&a, &Self::not(&b()), TRUE, q),
            K::Mul => keep(self.product(&a, &b(), false, 0), q),
            K::MulHi => self.product(&a, &b(), false, 64),
            K::SMul => keep(self.product(&a, &b(), true, i.c as usize), q),
            K::Eq => word(&[self.equal(&a, &b())]),
            K::EqImm => word(&[self.equal(&keep(down(&a, p, FALSE), q), &konst(i.c as u64))]),
            K::Ult => word(&[self.less(&a, &b())]),
            K::Slt => {
                let (mut a, mut b) = (up(&a, p), up(&b(), p));
                (a[63], b[63]) = (a[63] ^ 1, b[63] ^ 1);
                word(&[self.less(&a, &b)])
            }
            K::Shl => keep(self.shift(&a, &b(), true, FALSE), q),
            K::Shr => keep(self.shift(&a, &b(), false, FALSE), q),
            K::Sra => {
                let sign = a[63 - p as usize];
                let x = down(&up(&a, p), p, sign);
                keep(self.shift(&x, &b(), false, sign), q)
            }
            K::Mux => {
                let c = self.any(&a);
                self.pick(c, &b(), &at(i.c))
            }
            K::Ext => keep(down(&a, p, FALSE), q),
            K::Ins => {
                let x = up(&keep(down(&b(), p, FALSE), q), i.r as u32);
                self.each(&a, &x, Aig::or)
            }
            K::Put => up(&keep(down(&a, p, FALSE), q), i.r as u32),
            K::Sext => {
                let sign = a[p as usize - 1];
                keep(std::array::from_fn(|k| if k < p as usize { a[k] } else { sign }), q)
            }
            K::Parity => word(&[self.tree(&a, Aig::xor)]),
            K::Sel => {
                let v = tables[i.b as usize..(i.b + i.c) as usize].iter().map(|&s| at(s)).collect();
                self.select(&a, v)
            }
            K::SelSeq => {
                let v = (i.b..i.b + i.c).map(at).collect();
                self.select(&a, v)
            }
            K::Mem => {
                let w = d.mems[i.b as usize].width as usize;
                let limb = p as usize * 64..(p as usize * 64 + 64).min(w);
                if self.flops[i.b as usize].is_empty() {
                    word(&self.read(i.b as usize, a, w as u32)[limb])
                } else {
                    let v = self.flops[i.b as usize].chunks(w).map(|c| word(&c[limb.clone()])).collect();
                    self.select(&a, v)
                }
            }
        }
    }
}

/// Everything a block, a register or an instruction reads must have been computed before, and its changes announced.
fn check_wakes(t: &Tape, d: &Design) -> Result<(), String> {
    let list = |s: u32, exported: &HashMap<u32, (usize, &[u32], &[u32])>| -> Option<(usize, Vec<u32>, Vec<u32>)> {
        if s < t.scratch && s >= t.input0 && ((s - t.input0) as usize) < t.source_wakes.len() {
            let w = t.source_wakes[(s - t.input0) as usize];
            let l = |a: u32, b: u32| t.wakes[a as usize..b as usize].to_vec();
            return Some((0, l(w.a, w.b), l(w.b, w.c)));
        }
        exported.get(&s).map(|x| (x.0 + 1, x.1.to_vec(), x.2.to_vec()))
    };
    let mut exported: HashMap<u32, (usize, &[u32], &[u32])> = HashMap::new();
    for (k, b) in t.blocks.iter().enumerate() {
        for (j, i) in t.ins[b.i0 as usize..b.i1 as usize].iter().enumerate() {
            let mut bad = None;
            i.args(&t.tables, |s| {
                let ok = if s >= t.scratch {
                    ((s - t.scratch) as usize) < j
                } else {
                    s < t.input0 || list(s, &exported).is_some_and(|(from, w, _)| from <= k && w.contains(&(k as u32)))
                };
                if !ok {
                    bad = Some(s);
                }
            });
            if i.k == K::Mem && !t.mem_wakes[i.b as usize].contains(&(k as u32)) {
                return Err(format!("block {k} is not told about writes to `{}`", d.mems[i.b as usize].name));
            }
            if let Some(s) = bad {
                return Err(format!("block {k} reads slot {s}, but is not told when it changes"));
            }
        }
        for e in &t.exports[b.e0 as usize..b.e1 as usize] {
            let w = |a: u32, b: u32| &t.wakes[a as usize..b as usize];
            if exported.insert(e.to, (k, w(e.wake.a, e.wake.b), w(e.wake.b, e.wake.c))).is_some() {
                return Err(format!("slot {} has two sources", e.to));
            }
        }
    }
    for (i, &s) in t.next.iter().enumerate() {
        if s >= t.input0 && !list(s, &exported).is_some_and(|(_, _, r)| r.contains(&(t.reg_flags * 64 + i as u32))) {
            return Err(format!("register {i} is not told about its next value"));
        }
    }
    // Slots read outside the blocks. Scratch slots hold whatever block ran last, and the last instructions
    // (probes) run only on request, so neither may take part in a clock edge.
    let settled = |s: u32| s < t.input0 || list(s, &exported).is_some();
    let edge = t.next.iter().chain([&t.any_fail]);
    let ports = t.writes.iter().flat_map(|p| p.parts.iter().flat_map(|b| [&b.en, &b.data]).chain([&p.addr]));
    if let Some(s) = edge.chain(ports).find(|s| !settled(**s)) {
        return Err(format!("the clock edge reads slot {s}, which no block provides"));
    }
    let mut bad = None;
    for (j, i) in t.probes.iter().enumerate() {
        i.args(&t.probe_tables, |s| {
            if !settled(s) && !(t.probe0..t.probe0 + j as u32).contains(&s) {
                bad = Some(s);
            }
        });
    }
    let probe = |s: u32| (t.probe0..t.probe0 + t.probes.len() as u32).contains(&s);
    let shown = t.signals.iter().flatten().chain(&t.fails).find(|s| !settled(**s) && !probe(**s));
    if let Some(s) = bad.or(shown.copied()) {
        return Err(format!("slot {s} is shown, but no block provides it"));
    }
    Ok(())
}

struct Point {
    name: String,
    gate: Lit,
    fast: Lit,
}

/// Compares the two simulators of a design. `Err` describes a difference that both simulators have shown.
pub fn prove(d: &Arc<Design>, max_conflicts: u64) -> Result<Proof, String> {
    prove_netlist(d, &crate::gates::lower(d), max_conflicts)
}

/// Like `prove`, for a netlist that need not be the right one.
pub fn prove_netlist(d: &Arc<Design>, net: &Netlist, max_conflicts: u64) -> Result<Proof, String> {
    let sim = FastSim::new(d.clone());
    let t = sim.tape();
    check_wakes(t, d).map_err(|e| format!("`{}`: fast simulator: {e}", d.top))?;
    let mut m = Machine { g: Aig::new(), reads: d.mems.iter().map(|_| vec![]).collect(), flops: vec![vec![]; d.mems.len()] };
    let mut sources: Vec<(u32, Source)> = vec![];
    let mut unknown: Vec<String> = vec![];

    // Shared variables.
    let sig = &d.signals[d.inputs[0].sig as usize];
    assert!(sig.name == "rst" && d.inputs[0].w == 1, "the first input must be rst");
    let mut nets = vec![UNSET; net.nets as usize];
    (nets[0], nets[1]) = (FALSE, TRUE);
    let mut inputs = vec![];
    for (i, l) in d.inputs.iter().enumerate() {
        let v: Vec<Lit> = (0..l.w).map(|_| m.g.var()).collect();
        v.iter().zip(&net.inputs[i]).enumerate().for_each(|(k, (&x, &n))| {
            nets[n as usize] = x;
            sources.push((x >> 1, Source::Input(i, k as u32)));
        });
        inputs.push(v);
    }
    let mut regs = vec![];
    for (i, r) in d.regs.iter().enumerate() {
        let v: Vec<Lit> = (0..r.at.w).map(|_| m.g.var()).collect();
        for (k, &x) in v.iter().enumerate() {
            let f = net.dffs[net.reg_dffs[i] as usize + k];
            nets[f.q as usize] = x;
            sources.push((x >> 1, Source::Reg(i, k as u32)));
            if f.init != (sim.reg(i) >> k & 1 != 0) {
                return Err(format!("`{}`: power-up values of register {i} differ", d.top));
            }
        }
        regs.push(v);
    }
    for (i, x) in d.mems.iter().enumerate() {
        let MemImpl::Flops(first) = net.mems[i] else { continue };
        for a in 0..x.depth {
            let init = sim.mem(i as u32).read(a);
            for b in 0..x.width {
                let f = net.dffs[first as usize + a as usize * x.width as usize + b as usize];
                let v = m.g.var();
                nets[f.q as usize] = v;
                m.flops[i].push(v);
                sources.push((v >> 1, Source::Flop(i, a, b)));
                if f.init != init.bit(b) {
                    return Err(format!("`{}`: initial contents of `{}`[{a}] differ", d.top, x.name));
                }
            }
        }
    }

    // The netlist, in its evaluation order.
    let not_computed = |n: u32| {
        Ok(Proof { points: 1, proved: 0, unknown: vec![format!("netlist: net {n} is read before it is computed")], effort: (0, 0, 0) })
    };
    for (at, s) in net.steps.iter().chain(&net.probe_steps).chain([&Step::Gates(0, 0)]).enumerate() {
        if at == net.steps.len() {
            // The clock edge takes place before the probes are evaluated.
            let ports = net.writes.iter().flat_map(|p| p.addr.iter().chain(p.parts.iter().flat_map(|q| q.data.iter().chain([&q.en]))));
            if let Some(n) = net.dffs.iter().map(|f| f.d).chain(ports.copied()).find(|&n| nets[n as usize] == UNSET) {
                return not_computed(n);
            }
        }
        match *s {
            Step::Gates(a, b) => {
                for i in a..b {
                    let (x, y) = net.gates[i as usize];
                    let (p, q) = (nets[x as usize], nets[y as usize]);
                    if p == UNSET || q == UNSET {
                        return not_computed(if p == UNSET { x } else { y });
                    }
                    nets[(net.first_gate + i) as usize] = m.g.and(p, q) ^ 1;
                }
            }
            Step::Read(r) => {
                let p = &net.reads[r as usize];
                if let Some(&n) = p.addr.iter().find(|&&n| nets[n as usize] == UNSET) {
                    return not_computed(n);
                }
                let addr: Vec<Lit> = p.addr.iter().map(|&n| nets[n as usize]).collect();
                let w = d.mems[p.mem as usize].width;
                let data = m.read(p.mem as usize, word(&addr), w);
                nets[p.data as usize..(p.data + w) as usize].copy_from_slice(&data);
            }
        }
    }

    if let Some(n) = net.fails.iter().chain(net.signals.iter().flatten()).copied().find(|&n| nets[n as usize] == UNSET) {
        return not_computed(n);
    }

    // The tape. `check_wakes` has made sure that nothing is read before it is computed.
    m.g.merging = true;
    let end = t.probe0 as usize + t.probes.len();
    let mut slots: Vec<Word> = vec![NIL; end];
    for (s, x) in slots[..t.input0 as usize].iter_mut().enumerate() {
        *x = konst(sim.slot(s));
    }
    for (i, v) in inputs.iter().chain(&regs).enumerate() {
        slots[t.input0 as usize + i] = word(v);
    }
    for b in &t.blocks {
        for (j, i) in t.ins[b.i0 as usize..b.i1 as usize].iter().enumerate() {
            slots[t.scratch as usize + j] = m.ins(i, &|s| slots[s as usize], &t.tables, d);
        }
        for e in &t.exports[b.e0 as usize..b.e1 as usize] {
            slots[e.to as usize] = slots[e.from as usize];
        }
    }
    for (j, i) in t.probes.iter().enumerate() {
        slots[t.probe0 as usize + j] = m.ins(i, &|s| slots[s as usize], &t.probe_tables, d);
    }

    // What leaves the cycle.
    let mut points: Vec<Point> = vec![];
    let mut point = |name: String, gate: Lit, fast: Lit| points.push(Point { name, gate, fast });
    let rst = inputs[0][0];
    for (i, r) in d.regs.iter().enumerate() {
        let s = &d.signals[r.at.sig as usize];
        for k in 0..64 {
            let next = slots[t.next[i] as usize][k];
            let next = match &r.reset {
                Some(v) => m.g.mux(rst, v.bit(k as u32) as Lit, next),
                None => next,
            };
            let gate = if k < r.at.w as usize { nets[net.dffs[net.reg_dffs[i] as usize + k].d as usize] } else { FALSE };
            point(format!("next {}{}", s.name, s.ty.describe(r.at.lo + (k as u32).min(r.at.w - 1), 1)), gate, next);
        }
    }
    for (i, s) in d.signals.iter().enumerate() {
        for (l, &x) in t.signals[i].iter().enumerate() {
            for k in 0..64 {
                let b = l * 64 + k;
                let gate = net.signals[i].get(b).map_or(FALSE, |&n| nets[n as usize]);
                point(format!("{}{}", s.name, s.ty.describe((b as u32).min(s.ty.width() - 1), 1)), gate, slots[x as usize][k]);
            }
        }
    }
    let mut fails = FALSE;
    for (i, a) in d.asserts.iter().enumerate() {
        let gate = nets[net.fails[i] as usize];
        fails = m.g.or(fails, gate);
        let fast = m.any(&slots[t.fails[i] as usize]);
        point(format!("assertion \"{}\"", a.msg), gate, fast);
    }
    let fast = m.any(&slots[t.any_fail as usize]);
    point("some assertion".into(), fails, fast);
    for (i, x) in d.mems.iter().enumerate() {
        let w = x.width as usize;
        let ports: Vec<_> = t.writes.iter().filter(|p| p.mem == i as u32).collect();
        if let MemImpl::Flops(first) = net.mems[i] {
            for a in 0..x.depth as usize {
                let mut now = m.flops[i][a * w..(a + 1) * w].to_vec();
                for p in &ports {
                    let here = m.equal(&slots[p.addr as usize], &konst(a as u64));
                    for b in &p.parts {
                        let en = m.any(&slots[b.en as usize]);
                        let en = m.g.and(en, rst ^ 1);
                        let en = m.g.and(en, here);
                        for k in 0..b.w as usize {
                            let at = b.limb as usize * 64 + b.to as usize + k;
                            now[at] = m.g.mux(en, slots[b.data as usize][b.from as usize + k], now[at]);
                        }
                    }
                }
                for (b, &fast) in now.iter().enumerate() {
                    point(format!("next {}[{a}] bit {b}", x.name), nets[net.dffs[first as usize + a * w + b].d as usize], fast);
                }
            }
            continue;
        }
        // Ports pair up in order: same address, and the same bits written under the same conditions in the same order.
        let gates: Vec<_> = net.writes.iter().filter(|p| p.mem == i as u32).collect();
        if gates.len() != ports.len() {
            unknown.push(format!("{}: {} write ports against {}", x.name, gates.len(), ports.len()));
            continue;
        }
        for (k, (p, f)) in gates.iter().zip(&ports).enumerate() {
            // Address and data only matter while something is written.
            let en: Vec<Lit> = p.parts.iter().map(|q| nets[q.en as usize]).collect();
            let en = if en.is_empty() { FALSE } else { m.any(&en) };
            for b in 0..64 {
                let gate = p.addr.get(b).map_or(FALSE, |&n| nets[n as usize]);
                let (gate, fast) = (m.g.and(en, gate), m.g.and(en, slots[f.addr as usize][b]));
                point(format!("{} write port {k} address bit {b}", x.name), gate, fast);
            }
            let a: Vec<(usize, Lit, Lit)> = p
                .parts
                .iter()
                .flat_map(|q| q.data.iter().enumerate().map(|(b, &n)| (q.lo as usize + b, nets[q.en as usize], nets[n as usize])))
                .collect();
            let mut b: Vec<(usize, Lit, Lit)> = vec![];
            for q in &f.parts {
                let en = m.any(&slots[q.en as usize]);
                let en = m.g.and(en, rst ^ 1);
                b.extend((0..q.w as usize).map(|k| (q.limb as usize * 64 + q.to as usize + k, en, slots[q.data as usize][q.from as usize + k])));
            }
            if a.len() != b.len() || a.iter().zip(&b).any(|(x, y)| x.0 != y.0) {
                unknown.push(format!("{} write port {k}: different parts", x.name));
                continue;
            }
            for (a, b) in a.into_iter().zip(b) {
                point(format!("{} write port {k} enable of bit {}", x.name, a.0), a.1, b.1);
                let (gate, fast) = (m.g.and(a.1, a.2), m.g.and(b.1, b.2));
                point(format!("{} write port {k} bit {}", x.name, a.0), gate, fast);
            }
        }
    }

    m.g.merging = false;
    // Bits that are 0 on both sides by construction are not worth counting.
    points.retain(|p| (p.gate, p.fast) != (FALSE, FALSE));
    let total = points.len() + unknown.len();
    let mut proved = 0;
    for p in &points {
        match m.g.compare(p.gate, p.fast, max_conflicts) {
            Verdict::Equal => proved += 1,
            Verdict::Unknown => unknown.push(p.name.clone()),
            Verdict::Differ(model) => match replay(d, net, &m, &sources, model) {
                Some(e) => return Err(format!("`{}` differs in `{}`: {e}", d.top, p.name)),
                None => unknown.push(format!("{} (difference not confirmed by simulation)", p.name)),
            },
        }
    }
    Ok(Proof { points: total, proved, unknown, effort: (m.g.len(), m.g.effort.0, m.g.effort.1) })
}

/// Puts both simulators in the state found and looks for a difference during one cycle.
fn replay(d: &Arc<Design>, net: &Netlist, m: &Machine, sources: &[(u32, Source)], model: Vec<(u32, bool)>) -> Option<String> {
    let model: HashMap<u32, bool> = model.into_iter().collect();
    let mut gate = GateSim::with_netlist(d.clone(), net.clone(), 1);
    let mut fast = FastSim::new(d.clone());
    let mut writes: Vec<(Target, Bits)> = vec![];
    for &(n, s) in sources {
        let v = Bits::new(1, model.get(&n).copied().unwrap_or(false) as u64);
        let t = match s {
            Source::Input(i, k) => Target::Sig { sig: d.inputs[i].sig, lo: d.inputs[i].lo + k, w: 1 },
            Source::Reg(i, k) => Target::Sig { sig: d.regs[i].at.sig, lo: d.regs[i].at.lo + k, w: 1 },
            Source::Flop(i, a, b) => Target::MemWord { mem: i as u32, addr: a, lo: b, w: 1 },
        };
        writes.push((t, v));
    }
    for (i, reads) in m.reads.iter().enumerate() {
        for r in reads {
            let addr = r.addr.iter().enumerate().fold(0, |a, (k, &l)| a | (m.g.eval(l, &model) as u64) << k);
            if addr >= d.mems[i].depth {
                continue;
            }
            for (k, l) in r.data.iter().enumerate() {
                if let Some(&v) = model.get(&(l >> 1)) {
                    writes.push((Target::MemWord { mem: i as u32, addr, lo: k as u32, w: 1 }, Bits::new(1, v as u64)));
                }
            }
        }
    }
    for (t, v) in &writes {
        gate.write(*t, v);
        fast.write(*t, v);
    }
    let show = |what: String, a: String, b: String| Some(format!("{what}: gate {a}, fast {b}"));
    for (i, s) in d.signals.iter().enumerate() {
        let t = Target::Sig { sig: i as u32, lo: 0, w: s.ty.width() };
        let (a, b) = (gate.read(t), fast.read(t));
        if a != b {
            let kind = if s.kind == SigKind::Output { "output" } else { "signal" };
            return show(format!("{kind} {}", s.name), s.ty.show(&a), s.ty.show(&b));
        }
    }
    let mut touched: Vec<(u32, u64)> = gate.write_addresses(0).collect();
    touched.extend(fast.write_addresses());
    gate.step();
    fast.step();
    if gate.failures() != fast.failures() {
        return show("assertions".into(), format!("{:?}", gate.failures()), format!("{:?}", fast.failures()));
    }
    for (i, r) in d.regs.iter().enumerate() {
        let (a, b) = (gate.reg_lane(i, 0), fast.reg(i));
        if a != b {
            return show(format!("register {} after the clock edge", d.signals[r.at.sig as usize].name), format!("{a:#x}"), format!("{b:#x}"));
        }
    }
    for (i, x) in d.mems.iter().enumerate() {
        let small = matches!(net.mems[i], MemImpl::Flops(_));
        let all = (0..if small { x.depth } else { 0 }).chain(touched.iter().filter(|t| t.0 == i as u32 && t.1 < x.depth).map(|t| t.1));
        for addr in all {
            let t = Target::MemWord { mem: i as u32, addr, lo: 0, w: x.width };
            let (a, b) = (gate.read(t), fast.read(t));
            if a != b {
                return show(format!("memory {}[{addr}] after the clock edge", x.name), a.to_string(), b.to_string());
            }
        }
    }
    None
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::rng::Rng;

    /// The meaning of every instruction, on constants, against the interpreter.
    #[test]
    fn instructions_mean_what_the_interpreter_does() {
        use K::*;
        let d = Design::default();
        let mut r = Rng::new(3);
        let ks = [Not, And, Or, Xor, AndNot, OrNot, Add, Sub, Mul, MulHi, SMul, Eq, EqImm, Ult, Slt, Shl, Shr, Sra, Mux, Ext, Ins, Put, Sext, Parity, Sel, SelSeq];
        let mut m = Machine { g: Aig::new(), reads: vec![], flops: vec![] };
        for n in 0..ks.len() * 600 {
            let k = ks[n % ks.len()];
            // Slot 0 is zero, the rest random; the result goes to the last one.
            let mut v: Vec<u64> = (0..12).map(|i| if i == 0 { 0 } else { r.bits(64).low() }).collect();
            let w = 1 + r.below(64) as u8;
            let mut i = crate::fast::Ins { k, p: 0, q: w, r: 0, a: 1 + r.below(10) as u32, b: 1 + r.below(10) as u32, c: 0 };
            match k {
                SMul => i.c = 64 * r.below(2) as u32,
                Slt | Sra => i.p = 64 - w,
                Mux => i.c = 1 + r.below(10) as u32,
                Ext | EqImm | Ins | Put => {
                    i.p = r.below(64) as u8;
                    i.r = if matches!(k, Ins | Put) { r.below(64) as u8 } else { 0 };
                    if k == EqImm {
                        i.c = if r.chance(2) { (v[i.a as usize] >> i.p & crate::bits::mask(w as u32)) as u32 } else { r.bits(32).low() as u32 };
                    }
                }
                Sext => i.p = 1 + r.below(w as u64) as u8,
                Sel | SelSeq => {
                    i.b = r.below(4) as u32;
                    i.c = 1 + r.below(7) as u32;
                    v[i.a as usize] = r.below(9);
                }
                _ => {}
            }
            if matches!(k, Eq | Shl | Shr | Sra) && r.chance(2) {
                v[i.b as usize] = if k == Eq { v[i.a as usize] } else { r.below(70) };
            }
            let tables: Vec<u32> = (0..12).map(|_| r.below(11) as u32).collect();
            let got = m.ins(&i, &|s| konst(v[s as usize]), &tables, &d);
            assert!(got.iter().all(|&l| l <= 1), "{i:?} on constants is not a constant");
            crate::fast::run_one(&i, &tables, &mut v);
            assert_eq!(got.iter().enumerate().fold(0, |a, (i, &l)| a | (l as u64) << i), v[11], "{i:?} {v:x?}");
        }
    }
}
