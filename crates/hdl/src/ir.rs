//! Word-level netlist: a hash-consed DAG of operators with local simplification at construction.

use crate::bits::{mask, sign, Bits};
use std::collections::HashMap;

pub type Node = u32;

#[derive(Clone, PartialEq, Eq, Hash, Debug)]
pub enum Op {
    /// Index into `Graph::consts`.
    Const(u32),
    /// Testbench-driven leaf (index into `Design::inputs`).
    Input(u32),
    /// Current value of a register leaf (index into `Design::regs`).
    Reg(u32),
    /// Unresolved reference to bits `lo..lo+w` of a signal. Only exists during elaboration.
    Sig(u32, u32),
    /// Word `addr` of a memory; 0 if out of range.
    MemRead(u32, Node),
    Not(Node),
    And(Node, Node),
    Or(Node, Node),
    Xor(Node, Node),
    Add(Node, Node),
    Sub(Node, Node),
    /// Low bits of the product of two operands of the result's width.
    Mul(Node, Node),
    /// Full products; result width is the sum of the operand widths.
    UMul(Node, Node),
    SMul(Node, Node),
    Eq(Node, Node),
    Ult(Node, Node),
    Slt(Node, Node),
    Shl(Node, Node),
    Shr(Node, Node),
    Sra(Node, Node),
    Mux(Node, Node, Node),
    Slice(Node, u32),
    /// Element 0 is least significant.
    Concat(Box<[Node]>),
    Sext(Node),
    Parity(Node),
    /// `elems[idx]`, 0 if out of range.
    Select(Node, Box<[Node]>),
}

impl Op {
    pub fn children(&self, mut f: impl FnMut(Node)) {
        match self {
            Op::Const(_) | Op::Input(_) | Op::Reg(_) | Op::Sig(..) => {}
            Op::MemRead(_, a) | Op::Not(a) | Op::Slice(a, _) | Op::Sext(a) | Op::Parity(a) => f(*a),
            Op::And(a, b) | Op::Or(a, b) | Op::Xor(a, b) | Op::Add(a, b) | Op::Sub(a, b) | Op::Mul(a, b)
            | Op::UMul(a, b) | Op::SMul(a, b) | Op::Eq(a, b) | Op::Ult(a, b) | Op::Slt(a, b) | Op::Shl(a, b)
            | Op::Shr(a, b) | Op::Sra(a, b) => {
                f(*a);
                f(*b)
            }
            Op::Mux(a, b, c) => {
                f(*a);
                f(*b);
                f(*c)
            }
            Op::Concat(v) => v.iter().for_each(|&x| f(x)),
            Op::Select(i, v) => {
                f(*i);
                v.iter().for_each(|&x| f(x))
            }
        }
    }
}

#[derive(Default, Clone)]
pub struct Graph {
    ops: Vec<Op>,
    widths: Vec<u32>,
    map: HashMap<(Op, u32), Node>,
    pub consts: Vec<Bits>,
    const_map: HashMap<Bits, u32>,
}

impl Graph {
    pub fn len(&self) -> usize {
        self.ops.len()
    }
    pub fn is_empty(&self) -> bool {
        self.ops.is_empty()
    }
    pub fn op(&self, n: Node) -> &Op {
        &self.ops[n as usize]
    }
    pub fn width(&self, n: Node) -> u32 {
        self.widths[n as usize]
    }
    /// Adds a node without simplification.
    pub fn raw(&mut self, op: Op, w: u32) -> Node {
        if let Some(&n) = self.map.get(&(op.clone(), w)) {
            return n;
        }
        let n = self.ops.len() as Node;
        self.ops.push(op.clone());
        self.widths.push(w);
        self.map.insert((op, w), n);
        n
    }
    pub fn constant(&mut self, b: Bits) -> Node {
        let w = b.width();
        let i = match self.const_map.get(&b) {
            Some(&i) => i,
            None => {
                let i = self.consts.len() as u32;
                self.consts.push(b.clone());
                self.const_map.insert(b, i);
                i
            }
        };
        self.raw(Op::Const(i), w)
    }
    pub fn lit(&mut self, w: u32, x: u64) -> Node {
        self.constant(Bits::new(w, x))
    }
    pub fn as_const(&self, n: Node) -> Option<&Bits> {
        match self.ops[n as usize] {
            Op::Const(i) => Some(&self.consts[i as usize]),
            _ => None,
        }
    }
    fn is_zero(&self, n: Node) -> bool {
        self.as_const(n).is_some_and(|b| b.is_zero())
    }
    fn is_ones(&self, n: Node) -> bool {
        self.as_const(n).is_some_and(|b| b.is_ones())
    }
    fn both(&self, a: Node, b: Node) -> Option<(Bits, Bits)> {
        Some((self.as_const(a)?.clone(), self.as_const(b)?.clone()))
    }
    /// If every operand is constant, evaluates `op` with the reference semantics.
    fn fold(&mut self, op: &Op, w: u32) -> Option<Node> {
        let mut args = vec![];
        let mut ok = true;
        op.children(|c| match self.as_const(c) {
            Some(b) if ok => args.push(b.clone()),
            _ => ok = false,
        });
        if !ok {
            return None;
        }
        let v = eval(op, w, &args)?;
        Some(self.constant(v))
    }
    fn make(&mut self, op: Op, w: u32) -> Node {
        match self.fold(&op, w) {
            Some(n) => n,
            None => self.raw(op, w),
        }
    }

    pub fn not(&mut self, a: Node) -> Node {
        if let Op::Not(x) = *self.op(a) {
            return x;
        }
        let w = self.width(a);
        self.make(Op::Not(a), w)
    }
    fn is_not_of(&self, a: Node, b: Node) -> bool {
        matches!(*self.op(a), Op::Not(x) if x == b) || matches!(*self.op(b), Op::Not(x) if x == a)
    }
    pub fn and(&mut self, a: Node, b: Node) -> Node {
        debug_assert_eq!(self.width(a), self.width(b));
        let (a, b) = (a.min(b), a.max(b));
        let w = self.width(a);
        if a == b || self.is_ones(b) || self.is_zero(a) {
            return a;
        }
        if self.is_ones(a) || self.is_zero(b) {
            return b;
        }
        if self.is_not_of(a, b) {
            return self.lit(w, 0);
        }
        self.make(Op::And(a, b), w)
    }
    pub fn or(&mut self, a: Node, b: Node) -> Node {
        debug_assert_eq!(self.width(a), self.width(b));
        let (a, b) = (a.min(b), a.max(b));
        let w = self.width(a);
        if a == b || self.is_zero(b) || self.is_ones(a) {
            return a;
        }
        if self.is_zero(a) || self.is_ones(b) {
            return b;
        }
        if self.is_not_of(a, b) {
            return self.constant(Bits::ones(w));
        }
        self.make(Op::Or(a, b), w)
    }
    pub fn xor(&mut self, a: Node, b: Node) -> Node {
        debug_assert_eq!(self.width(a), self.width(b));
        let (a, b) = (a.min(b), a.max(b));
        let w = self.width(a);
        if a == b {
            return self.lit(w, 0);
        }
        for (x, y) in [(a, b), (b, a)] {
            if self.is_zero(x) {
                return y;
            }
            if self.is_ones(x) {
                return self.not(y);
            }
        }
        self.make(Op::Xor(a, b), w)
    }
    pub fn add(&mut self, a: Node, b: Node) -> Node {
        let (a, b) = (a.min(b), a.max(b));
        let w = self.width(a);
        for (x, y) in [(a, b), (b, a)] {
            if self.is_zero(x) {
                return y;
            }
            // (y' + c1) + c2 => y' + (c1 + c2)
            if self.as_const(x).is_some() {
                if let Op::Add(p, q) = *self.op(y) {
                    for (c, r) in [(p, q), (q, p)] {
                        if self.as_const(c).is_some() {
                            let k = self.make(Op::Add(x, c), w);
                            return self.add(r, k);
                        }
                    }
                }
            }
        }
        self.make(Op::Add(a, b), w)
    }
    pub fn sub(&mut self, a: Node, b: Node) -> Node {
        let w = self.width(a);
        if a == b {
            return self.lit(w, 0);
        }
        if self.as_const(b).is_some() {
            let z = self.lit(w, 0);
            let m = self.make(Op::Sub(z, b), w);
            return self.add(a, m);
        }
        self.make(Op::Sub(a, b), w)
    }
    pub fn neg(&mut self, a: Node) -> Node {
        let z = self.lit(self.width(a), 0);
        self.sub(z, a)
    }
    pub fn mul(&mut self, a: Node, b: Node) -> Node {
        let w = self.width(a);
        for (x, y) in [(a, b), (b, a)] {
            if let Some(c) = self.as_const(x).and_then(|c| c.to_u64()) {
                if c == 0 {
                    return self.lit(w, 0);
                }
                if c.is_power_of_two() {
                    return self.shl_const(y, c.trailing_zeros() as u64);
                }
            }
        }
        self.make(Op::Mul(a.min(b), a.max(b)), w)
    }
    pub fn umul(&mut self, a: Node, b: Node) -> Node {
        let w = self.width(a) + self.width(b);
        self.make(Op::UMul(a, b), w)
    }
    pub fn smul(&mut self, a: Node, b: Node) -> Node {
        let w = self.width(a) + self.width(b);
        self.make(Op::SMul(a, b), w)
    }
    pub fn eq(&mut self, a: Node, b: Node) -> Node {
        debug_assert_eq!(self.width(a), self.width(b));
        if a == b {
            return self.lit(1, 1);
        }
        if let Some((x, y)) = self.both(a, b) {
            return self.lit(1, (x == y) as u64);
        }
        let (x, c) = if self.as_const(a).is_some() { (b, a) } else { (a, b) };
        if let Some(cv) = self.as_const(c).cloned() {
            if self.width(x) == 1 {
                return if cv.is_zero() { self.not(x) } else { x };
            }
            // Drop constant parts of a concatenation.
            if let Op::Concat(parts) = self.op(x).clone() {
                if parts.iter().any(|&p| self.as_const(p).is_some()) {
                    let (mut lo, mut keep, mut kc) = (0, vec![], vec![]);
                    for &p in parts.iter() {
                        let w = self.width(p);
                        let want = cv.slice(lo, w);
                        match self.as_const(p) {
                            Some(v) if *v != want => return self.lit(1, 0),
                            Some(_) => {}
                            None => {
                                keep.push(p);
                                kc.push(want);
                            }
                        }
                        lo += w;
                    }
                    let x = self.concat(&keep);
                    let c = self.constant(Bits::concat(&kc));
                    return self.eq(x, c);
                }
            }
            return self.raw(Op::Eq(x, c), 1);
        }
        if self.width(a) == 1 {
            let x = self.xor(a, b);
            return self.not(x);
        }
        self.raw(Op::Eq(a.min(b), a.max(b)), 1)
    }
    pub fn any(&mut self, a: Node) -> Node {
        let z = self.lit(self.width(a), 0);
        let e = self.eq(a, z);
        self.not(e)
    }
    pub fn all(&mut self, a: Node) -> Node {
        let o = self.constant(Bits::ones(self.width(a)));
        self.eq(a, o)
    }
    pub fn ult(&mut self, a: Node, b: Node) -> Node {
        if a == b || self.is_zero(b) || self.is_ones(a) {
            return self.lit(1, 0);
        }
        if self.is_zero(a) {
            return self.any(b);
        }
        if self.width(a) == 1 {
            let na = self.not(a);
            return self.and(na, b);
        }
        self.make(Op::Ult(a, b), 1)
    }
    pub fn slt(&mut self, a: Node, b: Node) -> Node {
        if a == b {
            return self.lit(1, 0);
        }
        if self.is_zero(b) {
            return self.slice(a, self.width(a) - 1, 1);
        }
        self.make(Op::Slt(a, b), 1)
    }
    fn shl_const(&mut self, a: Node, n: u64) -> Node {
        let w = self.width(a);
        if n >= w as u64 {
            return self.lit(w, 0);
        }
        if n == 0 {
            return a;
        }
        let n = n as u32;
        let (z, s) = (self.lit(n, 0), self.slice(a, 0, w - n));
        self.concat(&[z, s])
    }
    pub fn shl(&mut self, a: Node, n: Node) -> Node {
        if let Some(c) = self.as_const(n) {
            let c = c.to_u64().unwrap_or(u64::MAX);
            return self.shl_const(a, c);
        }
        let w = self.width(a);
        if self.is_zero(a) {
            return a;
        }
        self.make(Op::Shl(a, n), w)
    }
    pub fn shr(&mut self, a: Node, n: Node) -> Node {
        let w = self.width(a);
        if let Some(c) = self.as_const(n) {
            let c = c.to_u64().unwrap_or(u64::MAX);
            if c >= w as u64 {
                return self.lit(w, 0);
            }
            let s = self.slice(a, c as u32, w - c as u32);
            return self.zext(s, w);
        }
        if self.is_zero(a) {
            return a;
        }
        self.make(Op::Shr(a, n), w)
    }
    pub fn sra(&mut self, a: Node, n: Node) -> Node {
        let w = self.width(a);
        if let Some(c) = self.as_const(n) {
            let c = c.to_u64().unwrap_or(u64::MAX).min(w as u64 - 1) as u32;
            let s = self.slice(a, c, w - c);
            return self.sext(s, w);
        }
        self.make(Op::Sra(a, n), w)
    }
    pub fn mux(&mut self, c: Node, t: Node, f: Node) -> Node {
        debug_assert_eq!(self.width(c), 1);
        debug_assert_eq!(self.width(t), self.width(f));
        if t == f || self.is_ones(c) {
            return t;
        }
        if self.is_zero(c) {
            return f;
        }
        if let Op::Not(x) = *self.op(c) {
            return self.mux(x, f, t);
        }
        if let Op::Mux(c2, a, _) = *self.op(t) {
            if c2 == c {
                return self.mux(c, a, f);
            }
        }
        if let Op::Mux(c2, _, b) = *self.op(f) {
            if c2 == c {
                return self.mux(c, t, b);
            }
        }
        // mux(c, t, mux(d, t, f)) => mux(c | d, t, f)
        if let Op::Mux(d, t2, f2) = *self.op(f) {
            if t2 == t {
                let cd = self.or(c, d);
                return self.mux(cd, t, f2);
            }
        }
        if self.width(t) == 1 {
            if self.is_ones(t) || t == c {
                return self.or(c, f);
            }
            if self.is_zero(f) || f == c {
                return self.and(c, t);
            }
            if self.is_zero(t) {
                let nc = self.not(c);
                return self.and(nc, f);
            }
            if self.is_ones(f) {
                let nc = self.not(c);
                return self.or(nc, t);
            }
        }
        let w = self.width(t);
        self.raw(Op::Mux(c, t, f), w)
    }
    pub fn slice(&mut self, a: Node, lo: u32, w: u32) -> Node {
        let aw = self.width(a);
        debug_assert!(w >= 1 && lo + w <= aw);
        if w == aw {
            return a;
        }
        match self.op(a).clone() {
            Op::Sig(s, l) => self.raw(Op::Sig(s, l + lo), w),
            Op::Slice(x, l) => self.slice(x, l + lo, w),
            Op::Sext(x) if lo + w <= self.width(x) => self.slice(x, lo, w),
            Op::Concat(parts) => {
                let mut out = vec![];
                let mut p0 = 0;
                for &p in parts.iter() {
                    let pw = self.width(p);
                    let (s, e) = (lo.max(p0), (lo + w).min(p0 + pw));
                    if s < e {
                        out.push(self.slice(p, s - p0, e - s));
                    }
                    p0 += pw;
                }
                self.concat(&out)
            }
            _ => self.make(Op::Slice(a, lo), w),
        }
    }
    /// `parts[0]` is least significant.
    pub fn concat(&mut self, parts: &[Node]) -> Node {
        let mut v: Vec<Node> = vec![];
        for &p in parts {
            match self.op(p).clone() {
                Op::Concat(q) => q.iter().for_each(|&x| self.push_part(&mut v, x)),
                _ => self.push_part(&mut v, p),
            }
        }
        if v.len() == 1 {
            return v[0];
        }
        let w = v.iter().map(|&x| self.width(x)).sum();
        self.raw(Op::Concat(v.into()), w)
    }
    fn push_part(&mut self, v: &mut Vec<Node>, p: Node) {
        if let Some(&l) = v.last() {
            let lw = self.width(l);
            let w = lw + self.width(p);
            if let Some((a, b)) = self.both(l, p) {
                v.pop();
                let c = self.constant(Bits::concat(&[a, b]));
                return v.push(c);
            }
            let joined = match (self.op(l), self.op(p)) {
                (&Op::Slice(x, a), &Op::Slice(y, b)) if x == y && a + lw == b => Some((x, a)),
                _ => None,
            };
            if let Some((x, a)) = joined {
                v.pop();
                let s = self.slice(x, a, w);
                return v.push(s);
            }
            if let (&Op::Sig(x, a), &Op::Sig(y, b)) = (self.op(l), self.op(p)) {
                if x == y && a + lw == b {
                    v.pop();
                    let s = self.raw(Op::Sig(x, a), w);
                    return v.push(s);
                }
            }
        }
        v.push(p);
    }
    pub fn zext(&mut self, a: Node, w: u32) -> Node {
        let aw = self.width(a);
        if aw == w {
            return a;
        }
        let z = self.lit(w - aw, 0);
        self.concat(&[a, z])
    }
    pub fn sext(&mut self, a: Node, w: u32) -> Node {
        if self.width(a) == w {
            return a;
        }
        if let Op::Sext(x) = *self.op(a) {
            return self.sext(x, w);
        }
        self.make(Op::Sext(a), w)
    }
    pub fn parity(&mut self, a: Node) -> Node {
        if self.width(a) == 1 {
            return a;
        }
        self.make(Op::Parity(a), 1)
    }
    pub fn select(&mut self, idx: Node, elems: &[Node]) -> Node {
        let w = self.width(elems[0]);
        if let Some(i) = self.as_const(idx) {
            return match i.to_u64().and_then(|i| elems.get(i as usize)) {
                Some(&e) => e,
                None => self.lit(w, 0),
            };
        }
        let iw = self.width(idx);
        let n = if iw < 32 { elems.len().min(1 << iw) } else { elems.len() };
        let full = iw < 32 && n == 1 << iw;
        if full && elems[..n].iter().all(|&e| e == elems[0]) {
            return elems[0];
        }
        if full && n == 2 {
            return self.mux(idx, elems[1], elems[0]);
        }
        self.raw(Op::Select(idx, elems[..n].into()), w)
    }
    /// Re-creates node `n` of `src` here, with its operands translated by `m`.
    pub fn copy(&mut self, src: &Graph, n: Node, m: impl Fn(Node) -> Node) -> Node {
        let w = src.width(n);
        match src.op(n) {
            Op::Const(c) => self.constant(src.consts[*c as usize].clone()),
            op @ (Op::Input(_) | Op::Reg(_) | Op::Sig(..)) => self.raw(op.clone(), w),
            Op::MemRead(k, a) => self.mem_read(*k, m(*a), w),
            Op::Not(a) => self.not(m(*a)),
            Op::And(a, b) => self.and(m(*a), m(*b)),
            Op::Or(a, b) => self.or(m(*a), m(*b)),
            Op::Xor(a, b) => self.xor(m(*a), m(*b)),
            Op::Add(a, b) => self.add(m(*a), m(*b)),
            Op::Sub(a, b) => self.sub(m(*a), m(*b)),
            Op::Mul(a, b) => self.mul(m(*a), m(*b)),
            Op::UMul(a, b) => self.umul(m(*a), m(*b)),
            Op::SMul(a, b) => self.smul(m(*a), m(*b)),
            Op::Eq(a, b) => self.eq(m(*a), m(*b)),
            Op::Ult(a, b) => self.ult(m(*a), m(*b)),
            Op::Slt(a, b) => self.slt(m(*a), m(*b)),
            Op::Shl(a, b) => self.shl(m(*a), m(*b)),
            Op::Shr(a, b) => self.shr(m(*a), m(*b)),
            Op::Sra(a, b) => self.sra(m(*a), m(*b)),
            Op::Mux(a, b, c) => self.mux(m(*a), m(*b), m(*c)),
            Op::Slice(a, lo) => self.slice(m(*a), *lo, w),
            Op::Concat(v) => {
                let v: Vec<_> = v.iter().map(|x| m(*x)).collect();
                self.concat(&v)
            }
            Op::Sext(a) => self.sext(m(*a), w),
            Op::Parity(a) => self.parity(m(*a)),
            Op::Select(i, v) => {
                let v: Vec<_> = v.iter().map(|x| m(*x)).collect();
                self.select(m(*i), &v)
            }
        }
    }
    pub fn mem_read(&mut self, mem: u32, addr: Node, w: u32) -> Node {
        self.raw(Op::MemRead(mem, addr), w)
    }
}

/// Reference semantics of a pure operator on constants. `None` for leaves and memory reads.
/// Arithmetic operands are at most 64 bits wide.
pub fn eval(op: &Op, w: u32, a: &[Bits]) -> Option<Bits> {
    let b1 = |b: bool| Bits::new(1, b as u64);
    let amount = |x: &Bits| x.to_u64().unwrap_or(u64::MAX);
    Some(match op {
        Op::Const(_) | Op::Input(_) | Op::Reg(_) | Op::Sig(..) | Op::MemRead(..) => return None,
        Op::Not(_) => a[0].not(),
        Op::And(..) => a[0].and(&a[1]),
        Op::Or(..) => a[0].or(&a[1]),
        Op::Xor(..) => a[0].xor(&a[1]),
        Op::Add(..) => Bits::new(w, a[0].low().wrapping_add(a[1].low())),
        Op::Sub(..) => Bits::new(w, a[0].low().wrapping_sub(a[1].low())),
        Op::Mul(..) => Bits::new(w, a[0].low().wrapping_mul(a[1].low())),
        Op::UMul(..) => Bits::from_u128(w, a[0].low() as u128 * a[1].low() as u128),
        Op::SMul(..) => Bits::from_i128(w, a[0].signed() as i128 * a[1].signed() as i128),
        Op::Eq(..) => b1(a[0] == a[1]),
        Op::Ult(..) => b1(a[0].low() < a[1].low()),
        Op::Slt(..) => b1(a[0].signed() < a[1].signed()),
        Op::Shl(..) => Bits::new(w, if amount(&a[1]) >= w as u64 { 0 } else { a[0].low() << a[1].low() }),
        Op::Shr(..) => Bits::new(w, if amount(&a[1]) >= w as u64 { 0 } else { a[0].low() >> a[1].low() }),
        Op::Sra(..) => Bits::new(w, (sign(a[0].low(), w) >> amount(&a[1]).min(63)) as u64 & mask(w)),
        Op::Mux(..) => if a[0].is_zero() { a[2].clone() } else { a[1].clone() },
        Op::Slice(_, lo) => a[0].slice(*lo, w),
        Op::Concat(_) => Bits::concat(a),
        Op::Sext(_) => a[0].sext(w),
        Op::Parity(_) => b1(a[0].parity()),
        Op::Select(..) => {
            let i = amount(&a[0]);
            if i < a.len() as u64 - 1 { a[1 + i as usize].clone() } else { Bits::zero(w) }
        }
    })
}
