//! Fast simulator: the word-level design compiled to a compact instruction tape.
//!
//! The tape is cut into blocks of consecutive instructions in dependency order. A block runs only if one of
//! its inputs changed since it last ran; its results are compared with the previous ones and wake up
//! later blocks, registers and nothing else. Idle parts of a chip therefore cost nothing.
//!
//! Value slots: constants, inputs and registers first, then values shared between blocks, then scratch
//! space that every block reuses. All values are kept zero-extended to 64 bits.
//!
//! Blocks are interpreted here, or translated to machine code by `jit`.

use crate::bits::{mask, sign, Bits};
use crate::design::{Design, SigKind, Target};
use crate::ir::{Graph, Node, Op};
use crate::jit::Code;
use crate::narrow::{narrow, reachable, tabulate};
use crate::rng::Rng;
use crate::sim::{assert_writable, overlap, Handle, Sim, SparseMem};
use std::collections::HashMap;
use std::sync::Arc;

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
#[repr(u8)]
pub(crate) enum K {
    Not,
    And,
    Or,
    Xor,
    /// a & !b
    AndNot,
    /// a | !b
    OrNot,
    Add,
    Sub,
    Mul,
    /// High half of the unsigned 128-bit product.
    MulHi,
    /// Signed product, bits `c..c+q`.
    SMul,
    Eq,
    /// Bits `p..p+q` of a, compared with the immediate c.
    EqImm,
    Ult,
    Slt,
    Shl,
    /// (a >> b), low q bits.
    Shr,
    Sra,
    Mux,
    /// Bits `p..p+q` of a.
    Ext,
    /// a | bits `p..p+q` of b, placed at bit r.
    Ins,
    /// Bits `p..p+q` of a, shifted left by r.
    Put,
    /// Sign-extends a from p to q bits.
    Sext,
    Parity,
    /// Slot `table[b + a]`, or 0 if a >= c.
    Sel,
    /// Slot `b + a`, or 0 if a >= c.
    SelSeq,
    /// Limb p of word a of memory b.
    Mem,
}

/// `p`, `q`, `r`: small parameters (widths, positions). Unused operands are 0, which is a valid slot.
#[derive(Clone, Copy, Debug)]
pub(crate) struct Ins {
    pub k: K,
    pub p: u8,
    pub q: u8,
    pub r: u8,
    pub a: u32,
    pub b: u32,
    pub c: u32,
}

impl Ins {
    /// Operands that are value slots.
    pub fn args(&self, tables: &[u32], mut f: impl FnMut(u32)) {
        match self.k {
            K::Not | K::EqImm | K::Ext | K::Put | K::Sext | K::Parity | K::Mem => f(self.a),
            K::Mux => {
                f(self.a);
                f(self.b);
                f(self.c)
            }
            K::Sel => {
                f(self.a);
                tables[self.b as usize..(self.b + self.c) as usize].iter().for_each(|&x| f(x))
            }
            K::SelSeq => {
                f(self.a);
                (self.b..self.b + self.c).for_each(f)
            }
            _ => {
                f(self.a);
                f(self.b)
            }
        }
    }
    fn map_args(&mut self, tables: &mut [u32], m: impl Fn(u32) -> u32) {
        match self.k {
            K::Not | K::EqImm | K::Ext | K::Put | K::Sext | K::Parity | K::Mem => self.a = m(self.a),
            K::Mux => (self.a, self.b, self.c) = (m(self.a), m(self.b), m(self.c)),
            K::Sel => {
                self.a = m(self.a);
                tables[self.b as usize..(self.b + self.c) as usize].iter_mut().for_each(|x| *x = m(*x))
            }
            // The sequence consists of registers, whose slots do not move.
            K::SelSeq => self.a = m(self.a),
            _ => (self.a, self.b) = (m(self.a), m(self.b)),
        }
    }
}

/// Copy of a block result to a shared slot, with the things to wake up if it changed.
#[derive(Clone, Copy, Debug)]
pub(crate) struct Export {
    pub from: u32,
    pub to: u32,
    pub wake: Wake,
}

/// Users of a value, as bit numbers in the flag words: blocks `wakes[a..b]` and register leaves `wakes[b..c]`.
#[derive(Clone, Copy, Debug, Default)]
pub(crate) struct Wake {
    pub a: u32,
    pub b: u32,
    pub c: u32,
}

/// Instructions `i0..i1`, then exports `e0..e1`. Instruction `i` writes scratch slot `i - i0`.
#[derive(Clone, Copy, Debug)]
pub(crate) struct Block {
    pub i0: u32,
    pub i1: u32,
    pub e0: u32,
    pub e1: u32,
}

/// Bits `from..from+w` of `data` go to bits `to..` of one limb of a memory word.
#[derive(Clone, Copy)]
pub(crate) struct WriteBits {
    pub en: u32,
    pub data: u32,
    pub limb: u32,
    pub from: u8,
    pub to: u8,
    pub w: u8,
}

pub(crate) struct MemWrite {
    pub mem: u32,
    pub addr: u32,
    pub parts: Vec<WriteBits>,
}

/// The compiled design.
pub(crate) struct Tape {
    pub ins: Vec<Ins>,
    pub tables: Vec<u32>,
    pub blocks: Vec<Block>,
    pub exports: Vec<Export>,
    pub wakes: Vec<u32>,
    /// Flag words: one bit per block that must run, then (from this word on) one per register to load.
    pub reg_flags: u32,
    /// Users of input and register leaves, indexed by slot - `input0`.
    pub source_wakes: Vec<Wake>,
    pub input0: u32,
    pub reg0: u32,
    /// First scratch slot.
    pub scratch: u32,
    /// Blocks that read each memory.
    pub mem_wakes: Vec<Vec<u32>>,
    /// Slot with the next value of each register leaf.
    pub next: Vec<u32>,
    pub writes: Vec<MemWrite>,
    /// Slot that is non-zero if any assertion fails.
    pub any_fail: u32,
    /// Instructions that recompute signals without a slot of their own, for `peek`.
    pub probes: Vec<Ins>,
    pub probe_tables: Vec<u32>,
    pub probe0: u32,
    /// Slots of the limbs of every signal, and of every assertion.
    pub signals: Vec<Vec<u32>>,
    pub fails: Vec<u32>,
}

/// Instruction selection: values are numbered sources first, then instructions.
struct Select<'a> {
    g: &'a Graph,
    sources: u32,
    ins: Vec<Ins>,
    tables: Vec<u32>,
    /// Value of every node already selected.
    val: Vec<u32>,
    consts: HashMap<u64, u32>,
    input0: u32,
    reg0: u32,
    /// End of the register slots.
    end: u32,
    wide: HashMap<(Node, u32), u32>,
    /// Slots already available without computing (probe pass), by node.
    given: Option<&'a HashMap<Node, u32>>,
}

const NO: u32 = u32::MAX;

impl<'a> Select<'a> {
    fn emit(&mut self, k: K, (p, q, r): (u32, u32, u32), a: u32, b: u32, c: u32) -> u32 {
        self.ins.push(Ins { k, p: p as u8, q: q as u8, r: r as u8, a, b, c });
        self.sources + self.ins.len() as u32 - 1
    }
    fn konst(&self, x: u64) -> u32 {
        self.consts[&x]
    }
    fn v(&self, n: Node) -> u32 {
        let x = self.val[n as usize];
        debug_assert_ne!(x, NO);
        x
    }
    /// The operation of `n`, for combining it with its user. None if `n` is given: its operands may not exist then.
    fn inner(&self, n: Node) -> Option<&'a Op> {
        if self.given.is_some_and(|g| g.contains_key(&n)) { None } else { Some(self.g.op(n)) }
    }
    /// Limb of a node that stays wide.
    fn limb(&mut self, n: Node, l: u32) -> u32 {
        if let Some(&x) = self.wide.get(&(n, l)) {
            return x;
        }
        let w = self.g.width(n);
        let lw = (w - l * 64).min(64);
        let x = match *self.g.op(n) {
            Op::MemRead(m, a) => {
                let a = self.v(a);
                self.emit(K::Mem, (l, 0, 0), a, m, 0)
            }
            Op::UMul(a, b) => {
                let (a, b) = (self.v(a), self.v(b));
                // The product of the zero-extended operands already fits in w bits.
                self.emit(if l == 0 { K::Mul } else { K::MulHi }, (0, 64, 0), a, b, 0)
            }
            Op::SMul(a, b) => {
                let (wa, wb) = (self.g.width(a), self.g.width(b));
                let (a, b) = (self.v(a), self.v(b));
                let a = self.sext64(a, wa);
                let b = self.sext64(b, wb);
                self.emit(K::SMul, (0, lw, 0), a, b, l * 64)
            }
            _ => unreachable!("only memory reads and products stay wide"),
        };
        self.wide.insert((n, l), x);
        x
    }
    fn sext64(&mut self, a: u32, w: u32) -> u32 {
        if w == 64 { a } else { self.emit(K::Sext, (w, 64, 0), a, 0, 0) }
    }
    /// A value and bit offset that contain `n`, looking through a slice.
    fn field(&mut self, n: Node) -> (u32, u32) {
        if let Some(&Op::Slice(x, lo)) = self.inner(n) {
            if self.g.width(x) <= 64 {
                return (self.v(x), lo);
            }
            if lo / 64 == (lo + self.g.width(n) - 1) / 64 {
                return (self.limb(x, lo / 64), lo % 64);
            }
        }
        (self.v(n), 0)
    }
    fn node(&mut self, n: Node) {
        if let Some(&s) = self.given.and_then(|g| g.get(&n)) {
            self.val[n as usize] = s;
            return;
        }
        let g = self.g;
        let w = g.width(n);
        let r = match g.op(n) {
            Op::Const(c) => self.konst(g.consts[*c as usize].low()),
            Op::Input(i) => self.input0 + i,
            Op::Reg(i) => self.reg0 + i,
            Op::Sig(..) => unreachable!("resolved"),
            Op::MemRead(..) | Op::UMul(..) | Op::SMul(..) if w > 64 => return, // on demand, by limbs
            Op::MemRead(..) => self.limb(n, 0),
            Op::UMul(..) => self.limb(n, 0),
            Op::SMul(..) => self.limb(n, 0),
            Op::Not(a) => {
                let a = self.v(*a);
                self.emit(K::Not, (0, w, 0), a, 0, 0)
            }
            Op::And(a, b) => match (self.inner(*a), self.inner(*b)) {
                (_, Some(&Op::Not(x))) => {
                    let (a, b) = (self.v(*a), self.v(x));
                    self.emit(K::AndNot, (0, 0, 0), a, b, 0)
                }
                (Some(&Op::Not(x)), _) => {
                    let (a, b) = (self.v(*b), self.v(x));
                    self.emit(K::AndNot, (0, 0, 0), a, b, 0)
                }
                _ => self.emit(K::And, (0, 0, 0), self.v(*a), self.v(*b), 0),
            },
            Op::Or(a, b) => match (self.inner(*a), self.inner(*b)) {
                (_, Some(&Op::Not(x))) => {
                    let (a, b) = (self.v(*a), self.v(x));
                    self.emit(K::OrNot, (0, w, 0), a, b, 0)
                }
                (Some(&Op::Not(x)), _) => {
                    let (a, b) = (self.v(*b), self.v(x));
                    self.emit(K::OrNot, (0, w, 0), a, b, 0)
                }
                _ => self.emit(K::Or, (0, 0, 0), self.v(*a), self.v(*b), 0),
            },
            Op::Xor(a, b) => self.emit(K::Xor, (0, 0, 0), self.v(*a), self.v(*b), 0),
            Op::Add(a, b) => self.emit(K::Add, (0, w, 0), self.v(*a), self.v(*b), 0),
            Op::Sub(a, b) => self.emit(K::Sub, (0, w, 0), self.v(*a), self.v(*b), 0),
            Op::Mul(a, b) => self.emit(K::Mul, (0, w, 0), self.v(*a), self.v(*b), 0),
            Op::Eq(a, b) => match g.as_const(*b).map(|b| b.low()) {
                Some(k) if k <= u32::MAX as u64 => {
                    let (x, lo) = self.field(*a);
                    self.emit(K::EqImm, (lo, g.width(*a), 0), x, 0, k as u32)
                }
                _ => self.emit(K::Eq, (0, 0, 0), self.v(*a), self.v(*b), 0),
            },
            Op::Ult(a, b) => self.emit(K::Ult, (0, 0, 0), self.v(*a), self.v(*b), 0),
            Op::Slt(a, b) => self.emit(K::Slt, (64 - g.width(*a), 0, 0), self.v(*a), self.v(*b), 0),
            Op::Shl(a, b) => self.emit(K::Shl, (0, w, 0), self.v(*a), self.v(*b), 0),
            Op::Shr(a, b) => self.emit(K::Shr, (0, w, 0), self.v(*a), self.v(*b), 0),
            Op::Sra(a, b) => self.emit(K::Sra, (64 - w, w, 0), self.v(*a), self.v(*b), 0),
            Op::Mux(c, t, f) => self.emit(K::Mux, (0, 0, 0), self.v(*c), self.v(*t), self.v(*f)),
            Op::Slice(a, lo) => {
                if g.width(*a) > 64 && lo / 64 != (lo + w - 1) / 64 {
                    // Straddles two limbs.
                    let (l, o) = (lo / 64, lo % 64);
                    let (x, y) = (self.limb(*a, l), self.limb(*a, l + 1));
                    let x = self.emit(K::Ext, (o, 64 - o, 0), x, 0, 0);
                    self.emit(K::Ins, (0, w - (64 - o), 64 - o), x, y, 0)
                } else if let (Some(&Op::Shr(x, s)), 0) = (self.inner(*a), *lo) {
                    self.emit(K::Shr, (0, w, 0), self.v(x), self.v(s), 0)
                } else {
                    let (x, o) = self.field(n);
                    // The top bits need no masking, but Ext costs the same.
                    if o == 0 && g.width(*a) > 64 && w == (g.width(*a) - lo).min(64) { x } else { self.emit(K::Ext, (o, w, 0), x, 0, 0) }
                }
            }
            Op::Concat(parts) => self.concat(parts),
            Op::Sext(a) => self.emit(K::Sext, (g.width(*a), w, 0), self.v(*a), 0, 0),
            Op::Parity(a) => self.emit(K::Parity, (0, 0, 0), self.v(*a), 0, 0),
            Op::Select(i, e) => {
                let i = self.v(*i);
                let e: Vec<u32> = e.iter().map(|&x| self.v(x)).collect();
                let regs = self.reg0..self.end;
                if e.windows(2).all(|w| w[1] == w[0] + 1) && regs.contains(&e[0]) && regs.contains(&e[e.len() - 1]) {
                    self.emit(K::SelSeq, (0, 0, 0), i, e[0], e.len() as u32)
                } else {
                    let t = self.tables.len() as u32;
                    self.tables.extend(&e);
                    self.emit(K::Sel, (0, 0, 0), i, t, e.len() as u32)
                }
            }
        };
        self.val[n as usize] = r;
    }
    fn concat(&mut self, parts: &[Node]) -> u32 {
        let mut acc = NO;
        let mut at = 0;
        let mut k = 0u64;
        for &p in parts {
            let w = self.g.width(p);
            if let Some(c) = self.g.as_const(p) {
                k |= c.low() << at;
            } else if acc == NO && at == 0 {
                acc = self.v(p);
            } else {
                let (x, lo) = self.field(p);
                acc = if acc != NO { self.emit(K::Ins, (lo, w, at), acc, x, 0) } else { self.emit(K::Put, (lo, w, at), x, 0, 0) };
            }
            at += w;
        }
        if k == 0 {
            return acc;
        }
        let c = self.konst(k);
        self.emit(K::Or, (0, 0, 0), acc, c, 0)
    }
    /// The constant that `concat` will look up for these parts.
    fn concat_const(g: &Graph, parts: &[Node]) -> u64 {
        let (mut at, mut k) = (0, 0);
        for &p in parts {
            if let Some(c) = g.as_const(p) {
                k |= c.low() << at;
            }
            at += g.width(p);
        }
        k
    }
}

/// Preferred and maximum block size, in instructions.
const BLOCK_MIN: usize = 12;
const BLOCK_MAX: usize = 40;

struct Schedule {
    ins: Vec<Ins>,
    tables: Vec<u32>,
    blocks: Vec<Block>,
    /// Exported value of each entry of `exports`, whose wake lists are still empty.
    exports: Vec<Export>,
    /// Shared slot of every value that has one.
    slot: Vec<u32>,
    /// Blocks using each value outside its own block.
    users: Vec<Vec<u32>>,
    mem_wakes: Vec<Vec<u32>>,
    scratch: u32,
}

/// Orders the live instructions depth-first from the roots, cuts the sequence into blocks and assigns slots.
/// Consecutive runs of a dependency order can never depend on each other cyclically.
fn schedule(sel: &Select, roots: &[u32], mems: usize) -> Schedule {
    let src = sel.sources;
    let n = sel.ins.len();
    let mut order: Vec<u32> = vec![];
    let mut blocks: Vec<Block> = vec![];
    let mut block_of = vec![NO; n];
    let mut state = vec![0u8; n];
    let mut start = 0;
    let mut cut = |order: &Vec<u32>, block_of: &mut Vec<u32>, start: &mut usize| {
        if order.len() > *start {
            for &i in &order[*start..] {
                block_of[i as usize] = blocks.len() as u32;
            }
            blocks.push(Block { i0: *start as u32, i1: order.len() as u32, e0: 0, e1: 0 });
            *start = order.len();
        }
    };
    let mut stack: Vec<(u32, Vec<u32>)> = vec![];
    let args = |i: u32| {
        let mut v = vec![];
        sel.ins[i as usize].args(&sel.tables, |x| if x >= src { v.push(x - src) });
        v
    };
    for &r in roots {
        if r >= src && state[(r - src) as usize] == 0 {
            state[(r - src) as usize] = 1;
            stack.push((r - src, args(r - src)));
        }
        while let Some((i, kids)) = stack.last_mut() {
            match kids.pop() {
                Some(k) => {
                    if state[k as usize] == 0 {
                        state[k as usize] = 1;
                        stack.push((k, args(k)));
                    }
                }
                None => {
                    order.push(*i);
                    stack.pop();
                    if order.len() - start >= BLOCK_MAX {
                        cut(&order, &mut block_of, &mut start);
                    }
                }
            }
        }
        if order.len() - start >= BLOCK_MIN {
            cut(&order, &mut block_of, &mut start);
        }
    }
    cut(&order, &mut block_of, &mut start);

    let mut users: Vec<Vec<u32>> = vec![vec![]; src as usize + n];
    let mut mem_wakes: Vec<Vec<u32>> = vec![vec![]; mems];
    for &i in &order {
        let b = block_of[i as usize];
        let ins = &sel.ins[i as usize];
        ins.args(&sel.tables, |x| {
            let own = x >= src && block_of[(x - src) as usize] == b;
            if !own && users[x as usize].last() != Some(&b) {
                users[x as usize].push(b);
            }
        });
        if ins.k == K::Mem && mem_wakes[ins.b as usize].last() != Some(&b) {
            mem_wakes[ins.b as usize].push(b);
        }
    }
    let mut shared = vec![false; n];
    for &r in roots {
        if r >= src {
            shared[(r - src) as usize] = true;
        }
    }
    // Shared slots follow the sources, scratch follows them.
    let mut slot: Vec<u32> = (0..src).chain((0..n).map(|_| NO)).collect();
    let mut exports = vec![];
    let mut top = src;
    let mut pos = vec![0u32; n];
    for (bi, b) in blocks.iter_mut().enumerate() {
        b.e0 = exports.len() as u32;
        for (j, &i) in order[b.i0 as usize..b.i1 as usize].iter().enumerate() {
            debug_assert_eq!(block_of[i as usize], bi as u32);
            pos[i as usize] = j as u32;
            if shared[i as usize] || !users[(src + i) as usize].is_empty() {
                slot[(src + i) as usize] = top;
                exports.push(Export { from: j as u32, to: top, wake: Wake::default() });
                top += 1;
            }
        }
        b.e1 = exports.len() as u32;
    }
    let scratch = top;
    exports.iter_mut().for_each(|e| e.from += scratch);
    let mut tables = sel.tables.clone();
    let mut ins = Vec::with_capacity(order.len());
    for &i in &order {
        let b = block_of[i as usize];
        let mut x = sel.ins[i as usize];
        x.map_args(&mut tables, |v| if v >= src && block_of[(v - src) as usize] == b { scratch + pos[(v - src) as usize] } else { slot[v as usize] });
        ins.push(x);
    }
    Schedule { ins, tables, blocks, exports, slot, users, mem_wakes, scratch }
}

/// Compiles a design. Also returns the initial value slots.
fn compile(d: &Design) -> (Tape, Vec<u64>) {
    // Roots of the design proper: what must be computed every cycle.
    let ports = || d.mems.iter().enumerate().flat_map(|(i, m)| m.writes.iter().map(move |w| (i as u32, w)));
    let mut hard: Vec<Node> = d.regs.iter().map(|r| r.next).collect();
    for (_, w) in ports() {
        hard.push(w.addr);
        hard.extend(w.parts.iter().flat_map(|p| [p.en, p.data]));
    }
    hard.extend(d.outputs().map(|(_, s)| s.node));
    let named = || d.signals.iter().map(|s| s.node).chain(d.asserts.iter().map(|a| a.fail));
    let (mut g, limbs) = narrow(&d.g, &reachable(&d.g, hard.iter().copied().chain(named())));
    let mut any_fail = g.lit(1, 0);
    for a in &d.asserts {
        any_fail = g.or(any_fail, limbs[a.fail as usize][0]);
    }
    let live = reachable(&g, hard.iter().copied().chain(named()).flat_map(|n| limbs[n as usize].iter().copied()).chain([any_fail]));
    let (g, image) = tabulate(&g, &live);
    let limbs: Vec<Vec<Node>> = limbs.iter().map(|v| v.iter().map(|&n| image[n as usize]).collect()).collect();
    let any_fail = image[any_fail as usize];
    let mut hard: Vec<Node> = hard.iter().flat_map(|&n| limbs[n as usize].iter().copied()).collect();
    hard.push(any_fail);

    // Sources: constants (slot 0 is zero), inputs, registers.
    let all = reachable(&g, hard.iter().copied().chain(named().flat_map(|n| limbs[n as usize].iter().copied())));
    let mut init = vec![0u64];
    let mut consts = HashMap::from([(0u64, 0u32)]);
    for n in (0..g.len()).filter(|&n| all[n]) {
        let c = match g.op(n as Node) {
            Op::Const(c) => g.consts[*c as usize].low(),
            Op::Concat(p) => Select::concat_const(&g, p),
            _ => continue,
        };
        consts.entry(c).or_insert_with(|| {
            init.push(c);
            init.len() as u32 - 1
        });
    }
    let input0 = init.len() as u32;
    let reg0 = input0 + d.inputs.len() as u32;
    let sources = reg0 + d.regs.len() as u32;
    let new_select = |sources: u32, given| Select {
        g: &g,
        sources,
        ins: vec![],
        tables: vec![],
        val: vec![NO; g.len()],
        consts: consts.clone(),
        input0,
        reg0,
        end: reg0 + d.regs.len() as u32,
        wide: HashMap::new(),
        given,
    };
    let mut sel = new_select(sources, None);
    let live = reachable(&g, hard.iter().copied());
    for n in (0..g.len()).filter(|&n| live[n]) {
        sel.node(n as Node);
    }
    let roots: Vec<u32> = hard.iter().map(|&n| sel.v(n)).collect();
    let mut s = schedule(&sel, &roots, d.mems.len());

    // Wake lists: blocks, then registers that load the value.
    let mut loads: HashMap<u32, Vec<u32>> = HashMap::new();
    for (i, r) in d.regs.iter().enumerate() {
        loads.entry(sel.v(limbs[r.next as usize][0])).or_default().push(i as u32);
    }
    let mut wakes: Vec<u32> = vec![];
    let reg_flags = s.blocks.len().div_ceil(64) as u32;
    let mut wake = |x: u32| {
        let a = wakes.len() as u32;
        wakes.extend(&s.users[x as usize]);
        let b = wakes.len() as u32;
        wakes.extend(loads.get(&x).into_iter().flatten().map(|r| reg_flags * 64 + r));
        Wake { a, b, c: wakes.len() as u32 }
    };
    let source_wakes = (input0..sources).map(&mut wake).collect();
    let mut value_of = vec![NO; s.scratch as usize];
    for (x, &sl) in s.slot.iter().enumerate() {
        if sl != NO {
            value_of[sl as usize] = x as u32;
        }
    }
    for e in &mut s.exports {
        e.wake = wake(value_of[e.to as usize]);
    }
    let slot = |n: Node| s.slot[sel.v(n) as usize];
    let next = d.regs.iter().map(|r| slot(limbs[r.next as usize][0])).collect();
    let writes = ports()
        .map(|(mem, w)| {
            let mut parts = vec![];
            for p in &w.parts {
                let (mut at, end) = (0, d.g.width(p.data));
                while at < end {
                    let (from, to) = (at % 64, (p.lo + at) % 64);
                    let k = (64 - from).min(64 - to).min(end - at);
                    let data = slot(limbs[p.data as usize][at as usize / 64]);
                    let en = slot(limbs[p.en as usize][0]);
                    parts.push(WriteBits { en, data, limb: (p.lo + at) / 64, from: from as u8, to: to as u8, w: k as u8 });
                    at += k;
                }
            }
            MemWrite { mem, addr: slot(limbs[w.addr as usize][0]), parts }
        })
        .collect();
    let any_fail = slot(any_fail);

    // Probes compute every named value that has no slot, starting from those that do.
    let mut given: HashMap<Node, u32> = HashMap::new();
    for (n, &x) in sel.val.iter().enumerate() {
        if x != NO && s.slot[x as usize] != NO {
            given.insert(n as Node, s.slot[x as usize]);
        }
    }
    let biggest = s.blocks.iter().map(|b| b.i1 - b.i0).max().unwrap_or(0);
    let probe0 = s.scratch + biggest;
    let mut need = vec![false; g.len()];
    for n in named().flat_map(|n| limbs[n as usize].iter()) {
        need[*n as usize] = true;
    }
    for n in (0..g.len()).rev() {
        if need[n] && !given.contains_key(&(n as Node)) {
            g.op(n as Node).children(|c| need[c as usize] = true);
        }
    }
    let mut p = new_select(probe0, Some(&given));
    for n in (0..g.len()).filter(|&n| need[n]) {
        p.node(n as Node);
    }
    let slots = |n: Node| limbs[n as usize].iter().map(|&n| p.v(n)).collect::<Vec<_>>();
    let signals = d.signals.iter().map(|s| slots(s.node)).collect();
    let fails = d.asserts.iter().map(|a| slots(a.fail)[0]).collect();
    init.resize(probe0 as usize + p.ins.len(), 0);
    let t = Tape {
        ins: s.ins,
        tables: s.tables,
        blocks: s.blocks,
        exports: s.exports,
        wakes,
        reg_flags,
        source_wakes,
        input0,
        reg0,
        scratch: s.scratch,
        mem_wakes: s.mem_wakes,
        next,
        writes,
        any_fail,
        signals,
        fails,
        probe0,
        probe_tables: p.tables,
        probes: p.ins,
    };
    t.validate(init.len(), d);
    (t, init)
}

impl Tape {
    /// Checks every index once, so that the interpreter can skip bounds checks.
    fn validate(&self, slots: usize, d: &Design) {
        let ok = |x: u32| assert!((x as usize) < slots, "slot out of range");
        let check = |v: &[Ins], tables: &[u32]| {
            for i in v {
                i.args(tables, ok);
                assert!(i.k != K::Mem || (i.b as usize) < d.mems.len());
                assert!(i.p <= 64 && i.q <= 64 && i.r < 64);
                let field = matches!(i.k, K::EqImm | K::Ext | K::Ins | K::Put);
                assert!(!field || i.p < 64 && i.q >= 1);
            }
        };
        check(&self.ins, &self.tables);
        check(&self.probes, &self.probe_tables);
        for b in &self.blocks {
            assert!(b.i0 <= b.i1 && b.i1 as usize <= self.ins.len());
            assert!(b.e0 <= b.e1 && b.e1 as usize <= self.exports.len());
            assert!((self.scratch + b.i1 - b.i0) <= self.probe0);
        }
        assert!(self.probe0 as usize + self.probes.len() <= slots);
        for w in self.exports.iter().map(|e| &e.wake).chain(&self.source_wakes) {
            assert!(w.a <= w.b && w.b <= w.c && w.c as usize <= self.wakes.len());
            assert!(self.wakes[w.a as usize..w.b as usize].iter().all(|&b| (b as usize) < self.blocks.len()));
            let regs = self.reg_flags * 64..self.reg_flags * 64 + d.regs.len() as u32;
            assert!(self.wakes[w.b as usize..w.c as usize].iter().all(|r| regs.contains(r)));
        }
        self.exports.iter().for_each(|e| {
            ok(e.from);
            ok(e.to)
        });
        self.next.iter().copied().for_each(ok);
        ok(self.any_fail);
    }
}

/// Runs instructions; instruction `i` writes slot `dst + i`.
///
/// # Safety
/// All operands and `dst + ins.len()` must be in range, as established by `Tape::validate`.
#[inline(always)]
unsafe fn exec(ins: &[Ins], tables: &[u32], mems: &[SparseMem], v: &mut [u64], dst: usize) {
    debug_assert!(dst + ins.len() <= v.len());
    let v = v.as_mut_ptr();
    for (n, i) in ins.iter().enumerate() {
        let a = *v.add(i.a as usize);
        let b = || *v.add(i.b as usize);
        let m = |w: u8| !0u64 >> ((64 - w) & 63);
        let r = match i.k {
            K::Not => !a & m(i.q),
            K::And => a & b(),
            K::Or => a | b(),
            K::Xor => a ^ b(),
            K::AndNot => a & !b(),
            K::OrNot => a | !b() & m(i.q),
            K::Add => a.wrapping_add(b()) & m(i.q),
            K::Sub => a.wrapping_sub(b()) & m(i.q),
            K::Mul => a.wrapping_mul(b()) & m(i.q),
            K::MulHi => (a as u128 * b() as u128 >> 64) as u64,
            K::SMul => (a as i64 as i128 * b() as i64 as i128 >> i.c) as u64 & m(i.q),
            K::Eq => (a == b()) as u64,
            K::EqImm => (a >> i.p & m(i.q) == i.c as u64) as u64,
            K::Ult => (a < b()) as u64,
            K::Slt => (((a << i.p) as i64) < ((b() << i.p) as i64)) as u64,
            K::Shl => {
                let n = b();
                if n < 64 { a << n & m(i.q) } else { 0 }
            }
            K::Shr => {
                let n = b();
                if n < 64 { a >> n & m(i.q) } else { 0 }
            }
            K::Sra => (((a << i.p) as i64 >> i.p) >> b().min(63)) as u64 & m(i.q),
            K::Mux => {
                let (t, f) = (b(), *v.add(i.c as usize));
                if a != 0 { t } else { f }
            }
            K::Ext => a >> i.p & m(i.q),
            K::Ins => a | (b() >> i.p & m(i.q)) << i.r,
            K::Put => (a >> i.p & m(i.q)) << i.r,
            K::Sext => sign(a, i.p as u32) as u64 & m(i.q),
            K::Parity => a.count_ones() as u64 & 1,
            K::Sel => {
                if a < i.c as u64 { *v.add(*tables.get_unchecked(i.b as usize + a as usize) as usize) } else { 0 }
            }
            K::SelSeq => {
                if a < i.c as u64 { *v.add(i.b as usize + a as usize) } else { 0 }
            }
            K::Mem => mems.get_unchecked(i.b as usize).read_limb(a, i.p as usize),
        };
        *v.add(dst + n) = r;
    }
}

/// Runs one instruction; the result goes to the last slot.
#[cfg(test)]
pub(crate) fn run_one(i: &Ins, tables: &[u32], v: &mut [u64]) {
    let last = v.len() - 1;
    // SAFETY: callers pass valid slots.
    unsafe { exec(std::slice::from_ref(i), tables, &[], v, last) }
}

pub struct FastSim {
    d: Arc<Design>,
    t: Tape,
    v: Vec<u64>,
    /// Bit set of blocks to run and registers whose next value changed since the last step; see `Tape::reg_flags`.
    flags: Vec<u64>,
    any_dirty: bool,
    /// Machine code of the blocks. It refers to `t.tables` and `mems`, which never change size.
    code: Option<Code>,
    probes_stale: bool,
    /// Scratch list for `step`: register slots and their new values.
    loaded: Vec<(u32, u64)>,
    /// Registers were set behind the tape's back (reset, poke): compare them all in the next step.
    reload: bool,
    mems: Vec<SparseMem>,
    cycle: u64,
    failures: Vec<(u64, String)>,
    /// Blocks and instructions executed so far.
    ran: (u64, u64),
}

impl FastSim {
    /// Uses machine code where available, else the interpreter.
    pub fn new(d: Arc<Design>) -> FastSim {
        let mut s = FastSim::interpreted(d);
        s.code = Code::new(&s.t, &s.mems);
        s
    }

    /// Always interprets the tape. Slower, portable, same results.
    pub fn interpreted(d: Arc<Design>) -> FastSim {
        let (t, v) = compile(&d);
        let mems = d.mems.iter().map(|m| SparseMem::with_contents(m.width, m.depth, &m.init)).collect();
        let n = t.blocks.len();
        let mut flags = vec![0; t.reg_flags as usize + d.regs.len().div_ceil(64)];
        (0..n).for_each(|b| flags[b / 64] |= 1 << (b % 64));
        FastSim {
            t,
            v,
            flags,
            any_dirty: true,
            code: None,
            probes_stale: true,
            loaded: vec![],
            reload: true,
            mems,
            cycle: 0,
            failures: vec![],
            ran: (0, 0),
            d,
        }
    }

    /// Size of the compiled tape and work done so far, for people.
    pub fn profile(&self) -> String {
        let t = &self.t;
        let c = self.cycle.max(1) as f64;
        let engine = self.code.as_ref().map_or("interpreter".into(), |c| format!("{} bytes of machine code", c.size()));
        let size = format!("{} blocks, {} instructions, {} shared values, {engine}", t.blocks.len(), t.ins.len(), t.exports.len());
        format!("{size}; per cycle {:.1} blocks, {:.0} instructions", self.ran.0 as f64 / c, self.ran.1 as f64 / c)
    }

    pub(crate) fn tape(&self) -> &Tape {
        &self.t
    }
    pub(crate) fn slot(&self, i: usize) -> u64 {
        self.v[i]
    }

    /// Runs the machine code of every block on `rounds` random slot contents and compares its results, and the
    /// blocks and registers it wakes, with those of the interpreter. Returns the number of blocks tested; 0 if there is no
    /// machine code. Leaves the simulator in an arbitrary state.
    pub fn check_code(&mut self, rounds: u32, r: &mut Rng) -> Result<usize, String> {
        let Some(code) = &self.code else { return Ok(0) };
        for m in &mut self.mems {
            for a in 0..m.depth().min(16) {
                let w = m.width();
                m.write(a, &r.bits(w));
            }
        }
        let t = &self.t;
        for (k, b) in t.blocks.iter().enumerate() {
            let ins = &t.ins[b.i0 as usize..b.i1 as usize];
            let exports = &t.exports[b.e0 as usize..b.e1 as usize];
            let mut outside = vec![];
            ins.iter().for_each(|i| i.args(&t.tables, |s| if s >= t.input0 && s < t.scratch { outside.push(s) }));
            outside.extend(exports.iter().map(|e| e.to));
            outside.sort_unstable();
            outside.dedup();
            for round in 0..rounds {
                // Every other time only a few inputs change, so that some results stay the same.
                for &s in &outside {
                    if round % 2 == 0 || r.chance(8) {
                        let w = if r.chance(2) { 64 } else { 1 + r.below(8) as u32 };
                        self.v[s as usize] = r.bits(w).low();
                    }
                }
                let mut want = self.v.clone();
                let mut wake = vec![0u64; self.flags.len()];
                // SAFETY: `Tape::validate` checked all indices, and the code was made for this tape and these memories.
                unsafe { exec(ins, &t.tables, &self.mems, &mut want, t.scratch as usize) }
                for e in exports {
                    if want[e.to as usize] != want[e.from as usize] {
                        want[e.to as usize] = want[e.from as usize];
                        t.wakes[e.wake.a as usize..e.wake.c as usize].iter().for_each(|w| wake[*w as usize / 64] |= 1 << (w % 64));
                    }
                }
                let mut flags = vec![0u64; self.flags.len()];
                unsafe { code.run(k, self.v.as_mut_ptr(), flags.as_mut_ptr()) }
                // Scratch slots are private to a block: machine code may leave them alone.
                if self.v[..t.scratch as usize] != want[..t.scratch as usize] || self.v[t.probe0 as usize..] != want[t.probe0 as usize..] {
                    return Err(format!("machine code of block {k} computes a different result: {ins:?}"));
                }
                if flags != wake {
                    return Err(format!("machine code of block {k} wakes the wrong users"));
                }
            }
        }
        Ok(t.blocks.len())
    }

    /// Direct access to memory contents (index as in `Design::mems`).
    pub fn mem(&self, mem: u32) -> &SparseMem {
        &self.mems[mem as usize]
    }

    /// Value of register leaf `leaf`.
    pub fn reg(&self, leaf: usize) -> u64 {
        self.v[self.t.reg0 as usize + leaf]
    }

    /// Whether assertion `i` does not hold, reset or not.
    pub fn violated(&mut self, i: usize) -> bool {
        self.run_probes();
        self.v[self.t.fails[i] as usize] != 0
    }

    /// (memory, address) of every write port that has some enable set for the coming clock edge.
    pub fn write_addresses(&mut self) -> impl Iterator<Item = (u32, u64)> + '_ {
        self.settle();
        let v = &self.v;
        self.t.writes.iter().filter(|w| w.parts.iter().any(|p| v[p.en as usize] != 0)).map(|w| (w.mem, v[w.addr as usize]))
    }

    fn settle(&mut self) {
        if !self.any_dirty {
            return;
        }
        self.any_dirty = false;
        self.probes_stale = true;
        let t = &self.t;
        let v = &mut self.v;
        let (mut nb, mut ni) = (0, 0);
        for w in 0..t.reg_flags as usize {
            // Blocks only wake later ones, possibly in the same word.
            while self.flags[w] != 0 {
                let b = w * 64 + self.flags[w].trailing_zeros() as usize;
                self.flags[w] &= self.flags[w] - 1;
                // SAFETY: `Tape::validate` checked all indices; bits beyond `blocks.len()` are never set.
                unsafe {
                    let bl = *t.blocks.get_unchecked(b);
                    nb += 1;
                    ni += (bl.i1 - bl.i0) as u64;
                    if let Some(c) = &self.code {
                        c.run(b, v.as_mut_ptr(), self.flags.as_mut_ptr());
                        continue;
                    }
                    let ins = t.ins.get_unchecked(bl.i0 as usize..bl.i1 as usize);
                    exec(ins, &t.tables, &self.mems, v, t.scratch as usize);
                    for e in t.exports.get_unchecked(bl.e0 as usize..bl.e1 as usize) {
                        let x = *v.get_unchecked(e.from as usize);
                        let old = v.get_unchecked_mut(e.to as usize);
                        if *old != x {
                            *old = x;
                            for &k in t.wakes.get_unchecked(e.wake.a as usize..e.wake.c as usize) {
                                *self.flags.get_unchecked_mut(k as usize / 64) |= 1 << (k % 64);
                            }
                        }
                    }
                }
            }
        }
        self.ran.0 += nb;
        self.ran.1 += ni;
    }

    /// Sets an input or register slot and wakes its users.
    #[inline]
    fn set_source(&mut self, slot: u32, x: u64) {
        let old = &mut self.v[slot as usize];
        if *old == x {
            return;
        }
        *old = x;
        let w = self.t.source_wakes[(slot - self.t.input0) as usize];
        for &k in &self.t.wakes[w.a as usize..w.c as usize] {
            self.flags[k as usize / 64] |= 1 << (k % 64);
        }
        self.any_dirty |= w.a != w.b;
        self.probes_stale = true;
    }

    fn wake_readers(&mut self, mem: usize) {
        for &k in &self.t.mem_wakes[mem] {
            self.flags[k as usize / 64] |= 1 << (k % 64);
            self.any_dirty = true;
        }
        self.probes_stale = true;
    }

    fn run_probes(&mut self) {
        self.settle();
        if self.probes_stale {
            self.probes_stale = false;
            // SAFETY: checked by `Tape::validate`.
            unsafe { exec(&self.t.probes, &self.t.probe_tables, &self.mems, &mut self.v, self.t.probe0 as usize) }
        }
    }

    #[cold]
    fn record_failures(&mut self) {
        self.run_probes();
        for (i, &s) in self.t.fails.iter().enumerate() {
            if self.v[s as usize] != 0 && self.failures.len() < 100 {
                self.failures.push((self.cycle, self.d.asserts[i].msg.clone()));
            }
        }
    }

    fn write_memories(&mut self) {
        for i in 0..self.t.writes.len() {
            let w = &self.t.writes[i];
            let mut changed = false;
            for p in &w.parts {
                if self.v[p.en as usize] != 0 {
                    let m = mask(p.w as u32);
                    let x = (self.v[p.data as usize] >> p.from & m) << p.to;
                    changed |= self.mems[w.mem as usize].write_limb(self.v[w.addr as usize], p.limb as usize, x, m << p.to);
                }
            }
            if changed {
                self.wake_readers(w.mem as usize);
            }
        }
    }

    /// Loads all registers with values chosen by `f(leaf)`.
    fn load_all(&mut self, f: impl Fn(&FastSim, usize) -> u64) {
        self.flags[self.t.reg_flags as usize..].fill(0);
        let vals: Vec<u64> = (0..self.t.next.len()).map(|i| f(self, i)).collect();
        for (i, x) in vals.into_iter().enumerate() {
            self.set_source(self.t.reg0 + i as u32, x);
        }
    }
}

impl Sim for FastSim {
    fn design(&self) -> &Design {
        &self.d
    }

    fn handle(&self, name: &str) -> Handle {
        let target = crate::sim::resolve(&self.d, name);
        let mut h = Handle { target, slot: u32::MAX, shift: 0 };
        if let Target::Sig { sig, lo, w } = target {
            if lo / 64 == (lo + w - 1) / 64 {
                h.slot = self.t.signals[sig as usize][lo as usize / 64];
                h.shift = (lo % 64) as u8;
            }
        }
        h
    }

    fn get(&mut self, h: Handle) -> u64 {
        match h.target {
            Target::Sig { w, .. } if h.slot != u32::MAX => {
                if h.slot >= self.t.probe0 {
                    self.run_probes();
                } else {
                    self.settle();
                }
                self.v[h.slot as usize] >> h.shift & mask(w)
            }
            t => self.read(t).low(),
        }
    }

    fn set(&mut self, h: Handle, x: u64) {
        if let Target::Sig { sig, lo: 0, w } = h.target {
            let s = &self.d.signals[sig as usize];
            if s.kind == SigKind::Input && h.slot != u32::MAX && w == s.ty.width() && h.slot >= self.t.input0 && h.slot < self.t.reg0 {
                assert!(x & !mask(w) == 0, "value {x:#x} does not fit in {w} bits");
                return self.set_source(h.slot, x);
            }
        }
        let w = crate::sim::target_width(&self.d, h.target);
        self.write(h.target, &Bits::new(w, x));
    }

    fn read(&mut self, t: Target) -> Bits {
        match t {
            Target::Sig { sig, lo, w } => {
                self.run_probes();
                let s = &self.t.signals[sig as usize];
                let all = Bits::from_limbs(self.d.signals[sig as usize].ty.width(), s.iter().map(|&x| self.v[x as usize]).collect());
                all.slice(lo, w)
            }
            Target::MemWord { mem, addr, lo, w } => self.mems[mem as usize].read(addr).slice(lo, w),
            Target::Mem(_) => panic!("cannot read a whole memory at once"),
        }
    }

    fn write(&mut self, t: Target, x: &Bits) {
        match t {
            Target::Sig { sig, lo, w } => {
                assert_writable(&self.d, sig);
                assert_eq!(x.width(), w, "width of the value written to `{}`", self.d.signals[sig as usize].name);
                let d = self.d.clone();
                // Leaves are sorted by signal.
                let input = d.signals[sig as usize].kind == SigKind::Input;
                let first = if input { d.inputs.partition_point(|l| l.sig < sig) } else { d.regs.partition_point(|r| r.at.sig < sig) };
                let slot0 = if input { self.t.input0 } else { self.t.reg0 };
                let leaf = |i: usize| if input { d.inputs.get(i).copied() } else { d.regs.get(i).map(|r| r.at) };
                for i in first.. {
                    let Some(l) = leaf(i).filter(|l| l.sig == sig) else { break };
                    let slot = slot0 + i as u32;
                    if let Some((at, from, n)) = overlap(lo, w, l.lo, l.w) {
                        let m = mask(n) << at;
                        let new = self.v[slot as usize] & !m | x.slice(from, n).low() << at;
                        self.set_source(slot, new);
                    }
                }
                self.reload |= !input;
            }
            Target::MemWord { mem, addr, lo, .. } => {
                let m = &mut self.mems[mem as usize];
                let mut word = m.read(addr);
                word.insert(lo, x);
                m.write(addr, &word);
                self.wake_readers(mem as usize);
            }
            Target::Mem(_) => panic!("cannot write a whole memory at once"),
        }
    }

    fn step(&mut self) {
        self.settle();
        if self.v[self.t.input0 as usize] != 0 {
            // rst: registers with a reset value take it, the others load normally, memories keep their contents.
            self.load_all(|s, i| match &s.d.regs[i].reset {
                Some(b) => b.low(),
                None => s.v[s.t.next[i] as usize],
            });
            self.reload = true;
        } else {
            if self.v[self.t.any_fail as usize] != 0 {
                self.record_failures();
            }
            self.write_memories();
            if self.reload {
                self.reload = false;
                self.load_all(|s, i| s.v[s.t.next[i] as usize]);
            } else {
                // Read all next values before changing any register: one may feed another directly.
                let mut regs = std::mem::take(&mut self.loaded);
                let first = self.t.reg_flags as usize;
                for (i, w) in self.flags[first..].iter_mut().enumerate() {
                    while *w != 0 {
                        let r = i * 64 + w.trailing_zeros() as usize;
                        *w &= *w - 1;
                        regs.push((self.t.reg0 + r as u32, self.v[self.t.next[r] as usize]));
                    }
                }
                regs.drain(..).for_each(|(slot, x)| self.set_source(slot, x));
                self.loaded = regs;
            }
        }
        self.cycle += 1;
    }

    fn cycle(&self) -> u64 {
        self.cycle
    }
    fn failures(&self) -> &[(u64, String)] {
        &self.failures
    }
}
