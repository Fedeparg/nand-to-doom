//! Lowering to a flat netlist of 2-input NAND gates, D flip-flops and memory macros.
//!
//! Nets are numbered: 0 and 1 are the constants, then the "source" nets (inputs, flip-flop outputs,
//! macro read data), then one net per gate in evaluation order.

use crate::design::{Design, SigKind};
use crate::ir::{Node, Op};
use std::collections::HashMap;
use std::fmt::Write;

pub type Net = u32;
pub const ZERO: Net = 0;
pub const ONE: Net = 1;

/// Memories of at least this many bits become macros.
pub const MACRO_BITS: u64 = 4096;

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub struct Dff {
    pub q: Net,
    pub d: Net,
    /// Power-up value: 0, except for the initial contents of small memories.
    pub init: bool,
}

#[derive(Clone, Debug)]
pub struct ReadPort {
    pub mem: u32,
    pub addr: Vec<Net>,
    /// First of `width` consecutive source nets.
    pub data: Net,
}

#[derive(Clone, Debug)]
pub struct MacroPart {
    pub lo: u32,
    pub en: Net,
    pub data: Vec<Net>,
}

#[derive(Clone, Debug)]
pub struct MacroWrite {
    pub mem: u32,
    pub addr: Vec<Net>,
    pub parts: Vec<MacroPart>,
}

/// Evaluation order: a run of gates, then one macro read, and so on.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Step {
    /// Index range into `gates`.
    Gates(u32, u32),
    Read(u32),
}

/// Where the contents of a memory live.
#[derive(Clone, Debug)]
pub enum MemImpl {
    Macro,
    /// First flip-flop index; word `a` bit `b` is at `first + a * width + b`.
    Flops(u32),
}

#[derive(Clone)]
pub struct Netlist {
    pub nets: u32,
    /// Net of gate 0; gate `i` drives net `first_gate + i`.
    pub first_gate: Net,
    pub gates: Vec<(Net, Net)>,
    /// Gates that only serve to observe named signals: not part of the circuit, excluded from counts.
    pub probe_gates: u32,
    pub dffs: Vec<Dff>,
    pub reads: Vec<ReadPort>,
    pub writes: Vec<MacroWrite>,
    /// The circuit proper.
    pub steps: Vec<Step>,
    /// Extra evaluation for probes.
    pub probe_steps: Vec<Step>,
    pub mems: Vec<MemImpl>,
    /// Nets of every input leaf, register leaf and signal, bit 0 first.
    pub inputs: Vec<Vec<Net>>,
    /// First flip-flop of every register leaf.
    pub reg_dffs: Vec<u32>,
    pub signals: Vec<Vec<Net>>,
    pub fails: Vec<Net>,
    /// Longest path in gates.
    pub depth: u32,
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
enum Def {
    Source,
    Gate(Net, Net),
    /// Output bit of macro read port.
    Read(u32),
}

struct Builder<'a> {
    d: &'a Design,
    defs: Vec<Def>,
    map: HashMap<(Net, Net), Net>,
    val: HashMap<Node, Vec<Net>>,
    reads: Vec<ReadPort>,
    mems: Vec<MemImpl>,
    /// Flip-flop outputs of memories built from flops.
    mem_q: Vec<Vec<Net>>,
}

impl Builder<'_> {
    fn source(&mut self) -> Net {
        self.defs.push(Def::Source);
        self.defs.len() as Net - 1
    }
    fn nand(&mut self, a: Net, b: Net) -> Net {
        let (a, b) = (a.min(b), a.max(b));
        match (a, b) {
            (ZERO, _) => return ONE,
            (ONE, ONE) => return ZERO,
            (ONE, b) => return self.not(b),
            _ => {}
        }
        if a == b {
            return self.not(a);
        }
        if self.defs[b as usize] == Def::Gate(a, a) || self.defs[a as usize] == Def::Gate(b, b) {
            return ONE;
        }
        self.gate(a, b)
    }
    fn gate(&mut self, a: Net, b: Net) -> Net {
        if let Some(&n) = self.map.get(&(a, b)) {
            return n;
        }
        self.defs.push(Def::Gate(a, b));
        let n = self.defs.len() as Net - 1;
        self.map.insert((a, b), n);
        n
    }
    fn not(&mut self, a: Net) -> Net {
        match a {
            ZERO => ONE,
            ONE => ZERO,
            _ => match self.defs[a as usize] {
                Def::Gate(x, y) if x == y => x,
                _ => self.gate(a, a),
            },
        }
    }
    fn and(&mut self, a: Net, b: Net) -> Net {
        let n = self.nand(a, b);
        self.not(n)
    }
    fn or(&mut self, a: Net, b: Net) -> Net {
        let (x, y) = (self.not(a), self.not(b));
        self.nand(x, y)
    }
    fn xor(&mut self, a: Net, b: Net) -> Net {
        self.xor_nand(a, b).0
    }
    /// (a ^ b, !(a & b))
    fn xor_nand(&mut self, a: Net, b: Net) -> (Net, Net) {
        if a == b {
            return (ZERO, self.not(a));
        }
        if a <= ONE || b <= ONE {
            let (k, x) = if a <= ONE { (a, b) } else { (b, a) };
            let nx = self.not(x);
            return if k == ZERO { (x, ONE) } else { (nx, nx) };
        }
        let n = self.nand(a, b);
        let (p, q) = (self.nand(a, n), self.nand(b, n));
        (self.nand(p, q), n)
    }
    fn mux(&mut self, c: Net, t: Net, f: Net) -> Net {
        if t == f {
            return t;
        }
        let nc = self.not(c);
        let (p, q) = (self.nand(c, t), self.nand(nc, f));
        self.nand(p, q)
    }
    /// (sum, carry)
    fn full_add(&mut self, a: Net, b: Net, c: Net) -> (Net, Net) {
        let (x, n1) = self.xor_nand(a, b);
        let (s, n2) = self.xor_nand(x, c);
        (s, self.nand(n1, n2))
    }
    fn add(&mut self, a: &[Net], b: &[Net], mut c: Net) -> Vec<Net> {
        let mut out = vec![];
        for (&x, &y) in a.iter().zip(b) {
            let (s, k) = self.full_add(x, y, c);
            out.push(s);
            c = k;
        }
        out
    }
    /// Unsigned `a < b`: the borrow of `a - b`.
    fn less(&mut self, a: &[Net], b: &[Net]) -> Net {
        let mut lt = ZERO;
        for (&x, &y) in a.iter().zip(b) {
            // lt' = !x & y | lt & (!x | y)
            let nx = self.not(x);
            let ny = self.not(y);
            let g = self.nand(nx, y);
            let p = self.nand(x, ny);
            let k = self.nand(lt, p);
            lt = self.nand(g, k);
        }
        lt
    }
    fn reduce(&mut self, mut v: Vec<Net>, f: fn(&mut Self, Net, Net) -> Net, empty: Net) -> Net {
        while v.len() > 1 {
            v = v.chunks(2).map(|c| if c.len() == 2 { f(self, c[0], c[1]) } else { c[0] }).collect();
        }
        v.pop().unwrap_or(empty)
    }
    fn all(&mut self, v: Vec<Net>) -> Net {
        self.reduce(v, Self::and, ONE)
    }
    fn any(&mut self, v: Vec<Net>) -> Net {
        self.reduce(v, Self::or, ZERO)
    }
    fn invert(&mut self, v: &[Net]) -> Vec<Net> {
        v.iter().map(|&x| self.not(x)).collect()
    }
    /// Barrel shifter; `right` shifts towards bit 0, `fill` enters at the vacated end.
    fn shift(&mut self, a: &[Net], n: &[Net], right: bool, fill: Net) -> Vec<Net> {
        let w = a.len();
        let mut v = a.to_vec();
        let mut huge = vec![];
        for (k, &s) in n.iter().enumerate() {
            if k >= 32 || 1usize << k >= w {
                huge.push(s);
                continue;
            }
            let d = 1usize << k;
            v = (0..w)
                .map(|i| {
                    let from = if right { v.get(i + d) } else { i.checked_sub(d).map(|j| &v[j]) };
                    let from = from.copied().unwrap_or(fill);
                    self.mux(s, from, v[i])
                })
                .collect();
        }
        let huge = self.any(huge);
        v.into_iter().map(|x| self.mux(huge, fill, x)).collect()
    }
    /// Adds up columns of bits (column i has weight 2^i), modulo 2^columns.
    fn sum_columns(&mut self, mut cols: Vec<Vec<Net>>) -> Vec<Net> {
        let mut out = vec![];
        for i in 0..cols.len() {
            let mut q: std::collections::VecDeque<Net> = std::mem::take(&mut cols[i]).into_iter().filter(|&x| x != ZERO).collect();
            while q.len() > 1 {
                let a = q.pop_front().unwrap_or(ZERO);
                let b = q.pop_front().unwrap_or(ZERO);
                let c = q.pop_front().unwrap_or(ZERO);
                let (s, k) = self.full_add(a, b, c);
                if s != ZERO {
                    q.push_back(s);
                }
                if k != ZERO && i + 1 < cols.len() {
                    cols[i + 1].push(k);
                }
            }
            out.push(q.pop_front().unwrap_or(ZERO));
        }
        out
    }
    fn mul(&mut self, a: &[Net], b: &[Net], w: usize, signed: bool) -> Vec<Net> {
        let (m, n) = (a.len(), b.len());
        let mut cols = vec![vec![]; w];
        for (i, &x) in a.iter().enumerate() {
            for (j, &y) in b.iter().enumerate() {
                if i + j >= w {
                    continue;
                }
                // Baugh-Wooley: products with exactly one sign bit enter inverted.
                let neg = signed && (i == m - 1) != (j == n - 1);
                let p = if neg { self.nand(x, y) } else { self.and(x, y) };
                cols[i + j].push(p);
            }
        }
        if signed {
            for k in [m - 1, n - 1, m + n - 1] {
                if k < w {
                    cols[k].push(ONE);
                }
            }
        }
        self.sum_columns(cols)
    }
    /// One net per value 0..n of `addr`: 1 if the address equals it.
    fn decode(&mut self, addr: &[Net], n: usize) -> Vec<Net> {
        let k = n.next_power_of_two().trailing_zeros() as usize;
        let high = self.any(addr[k.min(addr.len())..].to_vec());
        let mut v = vec![self.not(high)];
        for i in 0..k {
            let b = addr.get(i).copied().unwrap_or(ZERO);
            let nb = self.not(b);
            let mut hi = vec![];
            for x in &mut v {
                hi.push(self.and(*x, b));
                *x = self.and(*x, nb);
            }
            v.extend(hi);
            v.truncate(n);
        }
        v
    }
    /// `words[addr]`, 0 when out of range. `words` are bit slices of equal length.
    fn select(&mut self, addr: &[Net], words: Vec<Vec<Net>>) -> Vec<Net> {
        let w = words[0].len();
        let k = words.len().next_power_of_two().trailing_zeros() as usize;
        let mut v = words;
        for i in 0..k {
            let b = addr.get(i).copied().unwrap_or(ZERO);
            let zeros = vec![ZERO; w];
            v = v
                .chunks(2)
                .map(|c| {
                    let hi = c.get(1).unwrap_or(&zeros);
                    (0..w).map(|j| self.mux(b, hi[j], c[0][j])).collect()
                })
                .collect();
        }
        let high = self.any(addr[k.min(addr.len())..].to_vec());
        let ok = self.not(high);
        v.swap_remove(0).into_iter().map(|x| self.and(ok, x)).collect()
    }

    fn lower(&mut self, n: Node) {
        let w = self.d.g.width(n) as usize;
        let v = |x: &Node| self.val[x].clone();
        let r = match self.d.g.op(n) {
            Op::Input(_) | Op::Reg(_) => return,
            Op::Sig(..) => unreachable!("resolved"),
            Op::Const(c) => {
                let b = &self.d.g.consts[*c as usize];
                (0..w as u32).map(|i| b.bit(i) as Net).collect()
            }
            Op::MemRead(m, a) => {
                let addr = v(a);
                self.mem_read(*m, addr, w)
            }
            Op::Not(a) => {
                let a = v(a);
                self.invert(&a)
            }
            Op::And(a, b) => v(a).into_iter().zip(v(b)).map(|(x, y)| self.and(x, y)).collect(),
            Op::Or(a, b) => v(a).into_iter().zip(v(b)).map(|(x, y)| self.or(x, y)).collect(),
            Op::Xor(a, b) => v(a).into_iter().zip(v(b)).map(|(x, y)| self.xor(x, y)).collect(),
            Op::Add(a, b) => {
                let (a, b) = (v(a), v(b));
                self.add(&a, &b, ZERO)
            }
            Op::Sub(a, b) => {
                let (a, b) = (v(a), v(b));
                let nb = self.invert(&b);
                self.add(&a, &nb, ONE)
            }
            Op::Mul(a, b) | Op::UMul(a, b) => {
                let (a, b) = (v(a), v(b));
                self.mul(&a, &b, w, false)
            }
            Op::SMul(a, b) => {
                let (a, b) = (v(a), v(b));
                self.mul(&a, &b, w, true)
            }
            Op::Eq(a, b) => {
                let t: Vec<_> = v(a).into_iter().zip(v(b)).collect();
                let t = t
                    .into_iter()
                    .map(|(x, y)| {
                        let d = self.xor(x, y);
                        self.not(d)
                    })
                    .collect();
                vec![self.all(t)]
            }
            Op::Ult(a, b) => {
                let (a, b) = (v(a), v(b));
                vec![self.less(&a, &b)]
            }
            Op::Slt(a, b) => {
                let (mut a, mut b) = (v(a), v(b));
                let k = a.len() - 1;
                (a[k], b[k]) = (self.not(a[k]), self.not(b[k]));
                vec![self.less(&a, &b)]
            }
            Op::Shl(a, b) => {
                let (a, b) = (v(a), v(b));
                self.shift(&a, &b, false, ZERO)
            }
            Op::Shr(a, b) => {
                let (a, b) = (v(a), v(b));
                self.shift(&a, &b, true, ZERO)
            }
            Op::Sra(a, b) => {
                let (a, b) = (v(a), v(b));
                self.shift(&a, &b, true, a[a.len() - 1])
            }
            Op::Mux(c, t, f) => {
                let c = self.val[c][0];
                v(t).into_iter().zip(v(f)).map(|(x, y)| self.mux(c, x, y)).collect()
            }
            Op::Slice(a, lo) => self.val[a][*lo as usize..*lo as usize + w].to_vec(),
            Op::Concat(p) => p.iter().flat_map(v).collect(),
            Op::Sext(a) => {
                let mut a = v(a);
                a.resize(w, a[a.len() - 1]);
                a
            }
            Op::Parity(a) => {
                let a = v(a);
                vec![self.reduce(a, Self::xor, ZERO)]
            }
            Op::Select(i, e) => {
                let (i, e) = (v(i), e.iter().map(v).collect());
                self.select(&i, e)
            }
        };
        debug_assert_eq!(r.len(), w);
        self.val.insert(n, r);
    }

    fn mem_read(&mut self, m: u32, addr: Vec<Net>, w: usize) -> Vec<Net> {
        if let MemImpl::Flops(_) = self.mems[m as usize] {
            let words = self.mem_q[m as usize].chunks(w).map(|c| c.to_vec()).collect();
            return self.select(&addr, words);
        }
        let r = self.reads.len() as u32;
        let data = self.defs.len() as Net;
        self.defs.extend((0..w).map(|_| Def::Read(r)));
        self.reads.push(ReadPort { mem: m, addr, data });
        (0..w as u32).map(|i| data + i).collect()
    }
}

/// Lowers a design.
pub fn lower(d: &Design) -> Netlist {
    let mut b = Builder {
        d,
        defs: vec![Def::Source; 2],
        map: HashMap::new(),
        val: HashMap::new(),
        reads: vec![],
        mems: vec![],
        mem_q: vec![],
    };
    let inputs: Vec<Vec<Net>> = d.inputs.iter().map(|l| (0..l.w).map(|_| b.source()).collect()).collect();
    let mut dffs: Vec<Dff> = vec![];
    let mut reg_dffs = vec![];
    let mut reg_q: Vec<Vec<Net>> = vec![];
    for r in &d.regs {
        reg_dffs.push(dffs.len() as u32);
        let q: Vec<Net> = (0..r.at.w).map(|_| b.source()).collect();
        dffs.extend(q.iter().map(|&q| Dff { q, d: ZERO, init: false }));
        reg_q.push(q);
    }
    for m in &d.mems {
        if m.depth * m.width as u64 >= MACRO_BITS {
            b.mems.push(MemImpl::Macro);
            b.mem_q.push(vec![]);
            continue;
        }
        b.mems.push(MemImpl::Flops(dffs.len() as u32));
        let mut qs = vec![];
        for a in 0..m.depth as usize {
            for i in 0..m.width {
                let q = b.source();
                dffs.push(Dff { q, d: ZERO, init: m.init.get(a).is_some_and(|x| x.bit(i)) });
                qs.push(q);
            }
        }
        b.mem_q.push(qs);
    }
    let g = &d.g;
    for n in 0..g.len() as Node {
        match *g.op(n) {
            Op::Input(i) => drop(b.val.insert(n, inputs[i as usize].clone())),
            Op::Reg(i) => drop(b.val.insert(n, reg_q[i as usize].clone())),
            _ => {}
        }
    }

    // Lower only what is reachable; children always precede parents in the graph.
    let mut need = vec![false; g.len()];
    let mut roots: Vec<Node> = d.signals.iter().map(|s| s.node).collect();
    roots.extend(d.regs.iter().map(|r| r.next));
    roots.extend(d.asserts.iter().map(|a| a.fail));
    for w in d.mems.iter().flat_map(|m| &m.writes) {
        roots.push(w.addr);
        roots.extend(w.parts.iter().flat_map(|p| [p.en, p.data]));
    }
    for r in roots {
        need[r as usize] = true;
    }
    for n in (0..g.len()).rev() {
        if need[n] {
            g.op(n as Node).children(|c| need[c as usize] = true);
        }
    }
    for n in 0..g.len() {
        if need[n] {
            b.lower(n as Node);
        }
    }

    // State updates, with the synchronous reset as gates.
    let rst = inputs[0][0];
    let nrst = b.not(rst);
    for (r, &first) in d.regs.iter().zip(&reg_dffs) {
        let next = b.val[&r.next].clone();
        for (i, x) in next.into_iter().enumerate() {
            dffs[first as usize + i].d = match &r.reset {
                None => x,
                Some(v) if v.bit(i as u32) => {
                    let nx = b.not(x);
                    b.nand(nrst, nx)
                }
                Some(_) => b.and(nrst, x),
            };
        }
    }
    let mut writes = vec![];
    for (mi, m) in d.mems.iter().enumerate() {
        let w = m.width as usize;
        let mut words = b.mem_q[mi].clone();
        for p in &m.writes {
            let addr = b.val[&p.addr].clone();
            let mut parts = vec![];
            for x in &p.parts {
                let en = b.val[&x.en][0];
                parts.push(MacroPart { lo: x.lo, en: b.and(nrst, en), data: b.val[&x.data].clone() });
            }
            match b.mems[mi] {
                MemImpl::Macro => writes.push(MacroWrite { mem: mi as u32, addr, parts }),
                MemImpl::Flops(_) => {
                    let sel = b.decode(&addr, m.depth as usize);
                    for (a, s) in sel.into_iter().enumerate() {
                        for p in &parts {
                            let en = b.and(s, p.en);
                            for (i, &x) in p.data.iter().enumerate() {
                                let at = a * w + p.lo as usize + i;
                                words[at] = b.mux(en, x, words[at]);
                            }
                        }
                    }
                }
            }
        }
        if let MemImpl::Flops(first) = b.mems[mi] {
            for (i, x) in words.into_iter().enumerate() {
                dffs[first as usize + i].d = x;
            }
        }
    }
    let val = |n: Node| b.val[&n].clone();
    let signals: Vec<Vec<Net>> = d.signals.iter().map(|s| val(s.node)).collect();
    let fails: Vec<Net> = d.asserts.iter().map(|a| val(a.fail)[0]).collect();

    // The circuit is what reaches an output, a flip-flop or a macro input. The rest only feeds probes.
    let mut live = vec![0u8; b.defs.len()];
    let mut mark = |nets: &mut dyn Iterator<Item = Net>, level: u8| {
        let mut stack: Vec<Net> = nets.collect();
        while let Some(n) = stack.pop() {
            if live[n as usize] >= level {
                continue;
            }
            live[n as usize] = level;
            match b.defs[n as usize] {
                Def::Source => {}
                Def::Gate(x, y) => stack.extend([x, y]),
                Def::Read(r) => {
                    let p = &b.reads[r as usize];
                    stack.extend(&p.addr);
                    stack.extend((0..d.mems[p.mem as usize].width).map(|i| p.data + i));
                }
            }
        }
    };
    let outs = d.signals.iter().zip(&signals).filter(|(s, _)| s.kind == SigKind::Output).flat_map(|(_, n)| n.iter().copied());
    let mut hard = outs
        .chain(dffs.iter().map(|f| f.d))
        .chain(writes.iter().flat_map(|w| w.addr.iter().copied().chain(w.parts.iter().flat_map(|p| p.data.iter().copied().chain([p.en])))));
    mark(&mut hard, 2);
    mark(&mut signals.iter().flatten().chain(&fails).copied(), 1);

    // Renumber: sources, then circuit gates, then probe gates.
    let mut new = vec![Net::MAX; b.defs.len()];
    let mut next = 0;
    for (n, def) in b.defs.iter().enumerate() {
        if !matches!(def, Def::Gate(..)) {
            new[n] = next;
            next += 1;
        }
    }
    let first_gate = next;
    let mut gates = vec![];
    let mut steps = [vec![], vec![]];
    let mut level = vec![0u32; b.defs.len()];
    for pass in [2u8, 1] {
        let steps = &mut steps[(2 - pass) as usize];
        let mut start = gates.len() as u32;
        for (n, def) in b.defs.iter().enumerate() {
            if live[n] != pass {
                continue;
            }
            match *def {
                Def::Source => {}
                Def::Gate(x, y) => {
                    level[n] = 1 + level[x as usize].max(level[y as usize]);
                    new[n] = next;
                    next += 1;
                    gates.push((new[x as usize], new[y as usize]));
                }
                Def::Read(r) => {
                    let p = &b.reads[r as usize];
                    if p.data as usize == n {
                        if gates.len() as u32 > start {
                            steps.push(Step::Gates(start, gates.len() as u32));
                        }
                        start = gates.len() as u32;
                        steps.push(Step::Read(r));
                    }
                    level[n] = p.addr.iter().map(|&a| level[a as usize]).max().unwrap_or(0);
                }
            }
        }
        if gates.len() as u32 > start {
            steps.push(Step::Gates(start, gates.len() as u32));
        }
    }
    let probe_gates = live.iter().zip(&b.defs).filter(|(l, d)| **l == 1 && matches!(d, Def::Gate(..))).count() as u32;
    let depth = level.iter().zip(&live).filter(|(_, l)| **l == 2).map(|(d, _)| *d).max().unwrap_or(0);
    let m = |n: &mut Net| *n = new[*n as usize];
    let mv = |mut v: Vec<Net>| {
        v.iter_mut().for_each(m);
        v
    };
    dffs.iter_mut().for_each(|f| {
        m(&mut f.q);
        m(&mut f.d)
    });
    for r in &mut b.reads {
        r.addr.iter_mut().for_each(m);
        m(&mut r.data);
    }
    for w in &mut writes {
        w.addr.iter_mut().for_each(m);
        for p in &mut w.parts {
            m(&mut p.en);
            p.data.iter_mut().for_each(m);
        }
    }
    let [steps, probe_steps] = steps;
    Netlist {
        nets: next,
        first_gate,
        gates,
        probe_gates,
        dffs,
        reads: b.reads,
        writes,
        steps,
        probe_steps,
        mems: b.mems,
        inputs: inputs.into_iter().map(mv).collect(),
        reg_dffs,
        signals: signals.into_iter().map(mv).collect(),
        fails: mv(fails),
        depth,
    }
}

impl Netlist {
    /// NAND gates of the circuit.
    pub fn gate_count(&self) -> usize {
        self.gates.len() - self.probe_gates as usize
    }
    /// Human-readable summary.
    pub fn stats(&self, d: &Design) -> String {
        let mut o = String::new();
        let _ = writeln!(o, "design       {}", d.top);
        let _ = writeln!(o, "nand gates   {}", self.gate_count());
        let _ = writeln!(o, "flip-flops   {}", self.dffs.len());
        let _ = writeln!(o, "logic depth  {} gates", self.depth);
        let macros: Vec<_> = d.mems.iter().enumerate().filter(|(i, _)| matches!(self.mems[*i], MemImpl::Macro)).collect();
        let _ = writeln!(o, "macros       {}", macros.len());
        for (i, m) in macros {
            let r = self.steps.iter().filter(|s| matches!(s, Step::Read(r) if self.reads[*r as usize].mem == i as u32)).count();
            let w = m.writes.len();
            let _ = writeln!(o, "  {:<28} {} x {} bits, {r} read port(s), {w} write port(s)", m.name, m.depth, m.width);
        }
        let _ = writeln!(o, "word-level   {} nodes, {} signals", d.g.len(), d.signals.len());
        o
    }
    /// Flat text form: one line per flip-flop, gate and macro port.
    pub fn dump(&self, d: &Design) -> String {
        let mut o = format!("# netlist of {}: nets 0 and 1 are the constants\n", d.top);
        let nets = |v: &[Net]| v.iter().rev().map(|n| n.to_string()).collect::<Vec<_>>().join(" ");
        for (l, n) in d.inputs.iter().zip(&self.inputs) {
            let s = &d.signals[l.sig as usize];
            let _ = writeln!(o, "input {}{} = {}", s.name, s.ty.describe(l.lo, l.w), nets(n));
        }
        for f in &self.dffs {
            let _ = writeln!(o, "dff {} <- {} init {}", f.q, f.d, f.init as u8);
        }
        let end = self.gate_count();
        for (i, (a, b)) in self.gates[..end].iter().enumerate() {
            let _ = writeln!(o, "nand {} = {a} {b}", self.first_gate + i as u32);
        }
        for s in &self.steps {
            if let Step::Read(r) = s {
                let r = &self.reads[*r as usize];
                let w = d.mems[r.mem as usize].width;
                let _ = writeln!(o, "read {} [{}] -> {}..{}", d.mems[r.mem as usize].name, nets(&r.addr), r.data, r.data + w);
            }
        }
        for w in &self.writes {
            for p in &w.parts {
                let _ = writeln!(o, "write {} [{}] if {} bit {} <- {}", d.mems[w.mem as usize].name, nets(&w.addr), p.en, p.lo, nets(&p.data));
            }
        }
        for (i, s) in d.outputs() {
            let _ = writeln!(o, "output {} = {}", s.name, nets(&self.signals[i as usize]));
        }
        o
    }
}
