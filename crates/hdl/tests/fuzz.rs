//! Random designs, checked against an independent evaluator that works on the generated design itself (not on
//! the compiler's IR). Every node is a named `let`, so a failure points at the first wrong operation.

mod common;
use common::*;
use n2d_hdl::{rng::Rng, Bits, Sim};
use std::fmt::Write;

#[derive(Clone, Debug)]
enum N {
    In,
    Reg(usize),
    Const(u128),
    Bin(&'static str, usize, usize),
    Cmp(&'static str, usize, usize),
    Fun(&'static str, usize, usize),
    Not(usize),
    Neg(usize),
    Shift(&'static str, usize, usize),
    ShiftBy(&'static str, usize, u32),
    Mux(usize, usize, usize),
    Slice(usize, u32),
    Bit(usize, usize),
    Part(usize, usize),
    Concat(Vec<usize>),
    Zext(usize),
    Sext(usize),
    Red(&'static str, usize),
    Reverse(usize),
    Rep(usize, u32),
    /// Scrutinee, (value, a value that an earlier arm may already cover, result) arms, default.
    Match(usize, Vec<(u128, u128, usize)>, usize),
    Mem(usize, usize),
}

struct Reg {
    w: u32,
    reset: Option<u128>,
    en: usize,
    next: usize,
}
struct Mem {
    w: u32,
    depth: u64,
    en: usize,
    addr: usize,
    data: usize,
}

struct Gen {
    r: Rng,
    nodes: Vec<(N, u32)>,
    regs: Vec<Reg>,
    mems: Vec<Mem>,
}

fn m(w: u32) -> u128 {
    if w >= 128 { !0 } else { (1 << w) - 1 }
}
fn s(x: u128, w: u32) -> i128 {
    ((x << (128 - w)) as i128) >> (128 - w)
}

impl Gen {
    fn push(&mut self, n: N, w: u32) -> usize {
        self.nodes.push((n, w));
        self.nodes.len() - 1
    }
    fn w(&self, n: usize) -> u32 {
        self.nodes[n].1
    }
    /// A recent node, more likely than an old one.
    fn any(&mut self) -> usize {
        let n = self.nodes.len() as u64;
        if self.r.chance(3) { self.r.below(n) as usize } else { (n - 1 - self.r.below(n.min(12))) as usize }
    }
    fn small(&mut self, max: u32) -> usize {
        let x = self.any();
        let w = self.w(x).min(1 + self.r.below(max as u64) as u32);
        self.fit(x, w)
    }
    /// The node converted to width w.
    fn fit(&mut self, x: usize, w: u32) -> usize {
        let have = self.w(x);
        if have == w {
            x
        } else if have > w {
            let lo = self.r.below((have - w + 1) as u64) as u32;
            self.push(N::Slice(x, lo), w)
        } else if self.r.chance(2) {
            self.push(N::Zext(x), w)
        } else {
            self.push(N::Sext(x), w)
        }
    }
    fn same(&mut self, w: u32) -> usize {
        let x = self.any();
        self.fit(x, w)
    }
    fn width(&mut self) -> u32 {
        let c = [1, 1, 2, 3, 4, 5, 8, 8, 12, 16, 31, 32, 32, 33, 63, 64, 65, 100, 127, 128];
        c[self.r.below(c.len() as u64) as usize]
    }
    fn konst(&mut self, w: u32) -> u128 {
        let b = self.r.bits(w);
        b.slice(0, w.min(64)).low() as u128 | if w > 64 { (b.slice(64, w - 64).low() as u128) << 64 } else { 0 }
    }
    fn arith(&mut self) -> usize {
        let x = self.any();
        let w = self.w(x).min(64);
        self.fit(x, w)
    }
    fn node(&mut self) -> usize {
        let pick = |r: &mut Rng, v: &[&'static str]| v[r.below(v.len() as u64) as usize];
        match self.r.below(22) {
            0 => {
                let w = self.width().min(100);
                let c = self.konst(w);
                self.push(N::Const(c), w)
            }
            1 | 2 => {
                let a = self.arith();
                let b = self.same(self.w(a));
                let op = pick(&mut self.r, &["+", "-", "*", "+", "-"]);
                self.push(N::Bin(op, a, b), self.w(a))
            }
            3 | 4 => {
                let a = self.any();
                let b = self.same(self.w(a));
                let op = pick(&mut self.r, &["&", "|", "^"]);
                self.push(N::Bin(op, a, b), self.w(a))
            }
            5 | 6 => {
                let a = self.arith();
                let b = self.same(self.w(a));
                let op = pick(&mut self.r, &["==", "!=", "<", "<=", ">", ">="]);
                self.push(N::Cmp(op, a, b), 1)
            }
            7 => {
                let a = self.arith();
                let b = self.same(self.w(a));
                let op = pick(&mut self.r, &["slt", "sle", "sgt", "sge"]);
                self.push(N::Fun(op, a, b), 1)
            }
            8 => {
                let (a, b) = (self.arith(), self.arith());
                let op = pick(&mut self.r, &["umul", "smul"]);
                self.push(N::Fun(op, a, b), self.w(a) + self.w(b))
            }
            9 => {
                let a = self.any();
                self.push(N::Not(a), self.w(a))
            }
            10 => {
                let a = self.arith();
                self.push(N::Neg(a), self.w(a))
            }
            11 => {
                let (a, b) = (self.arith(), self.small(8));
                let op = pick(&mut self.r, &["<<", ">>", ">>>"]);
                self.push(N::Shift(op, a, b), self.w(a))
            }
            12 => {
                let a = self.arith();
                let k = self.r.below(self.w(a) as u64 + 2) as u32;
                let op = pick(&mut self.r, &["<<", ">>", ">>>"]);
                self.push(N::ShiftBy(op, a, k), self.w(a))
            }
            13 | 14 => {
                let c = self.small(1);
                let a = self.any();
                let b = self.same(self.w(a));
                self.push(N::Mux(c, a, b), self.w(a))
            }
            15 => {
                let (a, i) = (self.arith(), self.small(7));
                if self.r.chance(2) {
                    self.push(N::Bit(a, i), 1)
                } else {
                    let w = 1 + self.r.below(self.w(a) as u64) as u32;
                    self.push(N::Part(a, i), w)
                }
            }
            16 | 17 => {
                let n = 2 + self.r.below(4);
                let mut v = vec![];
                let mut total = 0;
                for _ in 0..n {
                    let x = self.any();
                    if total + self.w(x) <= 128 {
                        total += self.w(x);
                        v.push(x);
                    }
                }
                if v.is_empty() { self.any() } else { self.push(N::Concat(v), total) }
            }
            18 => {
                let a = self.any();
                let op = pick(&mut self.r, &["any", "all", "parity"]);
                self.push(N::Red(op, a), 1)
            }
            19 => {
                let a = self.small(20);
                if self.r.chance(2) { self.push(N::Reverse(a), self.w(a)) } else { self.push(N::Rep(a, 3), self.w(a) * 3) }
            }
            20 => {
                let c = self.small(5);
                let d = self.any();
                let mut arms = vec![];
                for v in 0..1u128 << self.w(c) {
                    if self.r.chance(2) && v + 1 < 1 << self.w(c) {
                        let also = self.r.below(v as u64 + 1) as u128;
                        arms.push((v, also, self.same(self.w(d))));
                    }
                }
                self.push(N::Match(c, arms, d), self.w(d))
            }
            _ => {
                let k = self.r.below(self.mems.len() as u64) as usize;
                let a = self.small(12);
                self.push(N::Mem(k, a), self.mems[k].w)
            }
        }
    }
    fn text(&self, outs: &[usize]) -> String {
        let mut t = String::from("module M(");
        for (i, (n, w)) in self.nodes.iter().enumerate() {
            if let N::In = n {
                write!(t, "in n{i}: bits<{w}>, ").unwrap();
            }
        }
        for o in outs {
            write!(t, "out o{o}: bits<{}>, ", self.w(*o)).unwrap();
        }
        t.push_str(") {\n");
        for (i, r) in self.regs.iter().enumerate() {
            let init = r.reset.map_or(String::new(), |v| format!(" = 0x{v:x}"));
            writeln!(t, "reg r{i}: bits<{}>{init}; logic {{ if n{} {{ r{i} <- n{}; }} }}", r.w, r.en, r.next).unwrap();
        }
        for (i, r) in self.mems.iter().enumerate() {
            writeln!(t, "mem m{i}: [bits<{}>; {}]; logic {{ if n{} {{ m{i}[n{}] <- n{}; }} }}", r.w, r.depth, r.en, r.addr, r.data).unwrap();
        }
        for (i, (n, w)) in self.nodes.iter().enumerate() {
            let e = match n {
                N::In => continue,
                N::Reg(r) => format!("r{r}"),
                N::Const(c) => format!("0x{c:x}u{w}"),
                N::Bin(op, a, b) | N::Cmp(op, a, b) | N::Shift(op, a, b) => format!("n{a} {op} n{b}"),
                N::Fun(f, a, b) => format!("{f}(n{a}, n{b})"),
                N::Not(a) => format!("~n{a}"),
                N::Neg(a) => format!("-n{a}"),
                N::ShiftBy(op, a, k) => format!("n{a} {op} {k}"),
                N::Mux(c, a, b) => format!("if n{c} {{ n{a} }} else {{ n{b} }}"),
                N::Slice(a, lo) => format!("n{a}[{}:{lo}]", lo + w - 1),
                N::Bit(a, i) => format!("n{a}[n{i}]"),
                N::Part(a, i) => format!("n{a}[n{i} +: {w}]"),
                N::Concat(v) => v.iter().rev().map(|x| format!("n{x}")).collect::<Vec<_>>().join(" ++ "),
                N::Zext(a) => format!("zext(n{a}, {w})"),
                N::Sext(a) => format!("sext(n{a}, {w})"),
                N::Red(f, a) => format!("{f}(n{a})"),
                N::Reverse(a) => format!("reverse(n{a})"),
                N::Rep(a, k) => format!("rep(n{a}, {k})"),
                N::Match(c, arms, d) => {
                    let arms: String = arms.iter().map(|(v, o, x)| if v == o { format!("{v} => n{x}, ") } else { format!("{o} | {v} => n{x}, ") }).collect();
                    format!("match n{c} {{ {arms}_ => n{d} }}")
                }
                N::Mem(k, a) => format!("m{k}[n{a}]"),
            };
            writeln!(t, "let n{i} = {e};").unwrap();
        }
        for o in outs {
            writeln!(t, "o{o} = n{o};").unwrap();
        }
        t + "}\n"
    }
    fn eval(&self, n: usize, v: &[u128], regs: &[u128], mems: &[Vec<u128>], input: u128) -> u128 {
        let (node, w) = &self.nodes[n];
        let w = *w;
        let sg = |x: usize| s(v[x], self.w(x));
        let shift = |op: &str, a: usize, k: u128| match op {
            _ if op != ">>>" && k >= w as u128 => 0,
            "<<" => v[a] << k,
            ">>" => v[a] >> k,
            _ => (sg(a) >> k.min(127)) as u128,
        };
        let r = match node {
            N::In => input,
            N::Reg(r) => regs[*r],
            N::Const(c) => *c,
            N::Bin(op, a, b) => {
                let (a, b) = (v[*a], v[*b]);
                match *op {
                    "+" => a + b,
                    "-" => a.wrapping_sub(b),
                    "*" => a * b,
                    "&" => a & b,
                    "|" => a | b,
                    _ => a ^ b,
                }
            }
            N::Cmp(op, a, b) => {
                let (a, b) = (v[*a], v[*b]);
                (match *op {
                    "==" => a == b,
                    "!=" => a != b,
                    "<" => a < b,
                    "<=" => a <= b,
                    ">" => a > b,
                    _ => a >= b,
                }) as u128
            }
            N::Fun(f, a, b) => match *f {
                "slt" => (sg(*a) < sg(*b)) as u128,
                "sle" => (sg(*a) <= sg(*b)) as u128,
                "sgt" => (sg(*a) > sg(*b)) as u128,
                "sge" => (sg(*a) >= sg(*b)) as u128,
                "umul" => v[*a] * v[*b],
                _ => (sg(*a) * sg(*b)) as u128,
            },
            N::Not(a) => !v[*a],
            N::Neg(a) => v[*a].wrapping_neg(),
            N::Shift(op, a, b) => shift(op, *a, v[*b]),
            N::ShiftBy(op, a, k) => shift(op, *a, *k as u128),
            N::Mux(c, a, b) => v[if v[*c] != 0 { *a } else { *b }],
            N::Slice(a, lo) => v[*a] >> lo,
            N::Bit(a, i) | N::Part(a, i) => if v[*i] < 128 { v[*a] >> v[*i] } else { 0 },
            N::Concat(x) => {
                let mut at = 0;
                x.iter().fold(0, |acc, &p| {
                    let r = acc | v[p] << at;
                    at += self.w(p);
                    r
                })
            }
            N::Zext(a) => v[*a],
            N::Sext(a) => sg(*a) as u128,
            N::Red(f, a) => match *f {
                "any" => (v[*a] != 0) as u128,
                "all" => (v[*a] == m(self.w(*a))) as u128,
                _ => v[*a].count_ones() as u128 & 1,
            },
            N::Reverse(a) => (0..w).fold(0, |acc, i| acc | (v[*a] >> i & 1) << (w - 1 - i)),
            N::Rep(a, k) => (0..*k).fold(0, |acc, i| acc | v[*a] << (i * self.w(*a))),
            N::Match(c, arms, d) => arms.iter().find(|x| x.0 == v[*c] || x.1 == v[*c]).map_or(v[*d], |x| v[x.2]),
            N::Mem(k, a) => mems[*k].get(v[*a] as usize).copied().unwrap_or(0),
        };
        r & m(w)
    }
}

fn one_design(seed: u64, nodes: usize, cycles: u64) {
    let mut g = Gen { r: Rng::new(seed), nodes: vec![], regs: vec![], mems: vec![] };
    for _ in 0..6 {
        let w = g.width().min(100);
        g.push(N::In, w);
    }
    for i in 0..5 {
        let w = g.width().min(100);
        let reset = (!g.r.chance(4)).then(|| g.konst(w));
        g.regs.push(Reg { w, reset, en: 0, next: 0 });
        g.push(N::Reg(i), w);
    }
    for depth in [2 + g.r.below(14), 300] {
        let w = g.width();
        g.mems.push(Mem { w, depth, en: 0, addr: 0, data: 0 });
    }
    while g.nodes.len() < nodes {
        g.node();
    }
    for i in 0..g.regs.len() {
        g.regs[i].en = g.small(1);
        g.regs[i].next = g.same(g.regs[i].w);
    }
    for i in 0..g.mems.len() {
        g.mems[i].en = g.small(1);
        g.mems[i].addr = g.small(12);
        g.mems[i].data = g.same(g.mems[i].w);
    }
    let outs: Vec<usize> = (0..4).map(|k| g.nodes.len() - 1 - k * 3).collect();
    let text = g.text(&outs);
    let mut b = Both::src(&text, "M");
    let mut regs = vec![0u128; g.regs.len()];
    let mut mems: Vec<Vec<u128>> = g.mems.iter().map(|m| vec![0; m.depth as usize]).collect();
    let mut inputs = vec![0u128; g.nodes.len()];
    for cycle in 0..cycles {
        let rst = cycle == 0 || g.r.chance(20);
        b.set("rst", rst as u64);
        for i in 0..6 {
            if g.r.chance(2) {
                let w = g.w(i);
                inputs[i] = g.konst(w);
                let x = Bits::from_u128(w, inputs[i]);
                b.gate.poke_bits(&format!("n{i}"), &x);
                b.fast.poke_bits(&format!("n{i}"), &x);
                b.interp.poke_bits(&format!("n{i}"), &x);
            }
        }
        let mut v = vec![];
        for n in 0..g.nodes.len() {
            v.push(g.eval(n, &v, &regs, &mems, inputs[n]));
        }
        // Look at internal nodes only now and then: peeking must not be needed for correctness.
        let show: Vec<usize> = if cycle % 4 == 3 { (0..v.len()).collect() } else { vec![] };
        let names = show.iter().map(|n| (format!("n{n}"), *n)).chain(outs.iter().map(|n| (format!("o{n}"), *n)));
        for (name, n) in names {
            let want = Bits::from_u128(g.w(n), v[n]);
            let (a, c, e) = (b.gate.peek_bits(&name), b.fast.peek_bits(&name), b.interp.peek_bits(&name));
            assert!(a == want && c == want && e == want, "seed {seed} cycle {cycle}: {name} = {:?}: want {want}, gate {a}, fast {c}, interpreter {e}\n{text}", g.nodes[n]);
        }
        b.step();
        for (r, x) in g.regs.iter().zip(&mut regs) {
            match r.reset {
                Some(k) if rst => *x = k,
                _ if v[r.en] != 0 => *x = v[r.next],
                _ => {}
            }
        }
        for (k, x) in g.mems.iter().zip(&mut mems) {
            if !rst && v[k.en] != 0 {
                if let Some(e) = x.get_mut(v[k.addr] as usize) {
                    *e = v[k.data];
                }
            }
        }
        for (i, r) in g.regs.iter().enumerate() {
            b.is_bits(&format!("r{i}"), &Bits::from_u128(r.w, regs[i]));
        }
    }
    for (i, x) in mems.iter().enumerate() {
        for (a, w) in x.iter().enumerate() {
            b.is_bits(&format!("m{i}[{a}]"), &Bits::from_u128(g.mems[i].w, *w));
        }
    }
}

#[test]
fn small_random_designs() {
    (0..400).for_each(|seed| one_design(seed, 30, 40));
}

#[test]
fn large_random_designs() {
    (1000..1060).for_each(|seed| one_design(seed, 250, 40));
}
