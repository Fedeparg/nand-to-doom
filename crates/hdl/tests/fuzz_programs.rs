//! Random programs in the source language, checked against a deliberately naive interpreter of the language
//! reference: values are lists of bits, statements run one after another, an assigned place is a list of bit
//! positions. Complements `fuzz.rs` (one operator per `let`) with what that one leaves out: nested expressions
//! printed with as few parentheses as the precedence table allows, widths taken from context, `logic` blocks with
//! nested `if`/`match`/`for`, variables, run-time indices on both sides, structs, arrays, enums, functions,
//! memories with several partial writes, and hierarchies of parameterised modules.

mod common;
use common::Both;
use n2d_hdl::equiv::{equiv, Options};
use n2d_hdl::{compile_str, rng::Rng, Bits, Sim};
use std::collections::HashMap;
use std::sync::Arc;

/// Bit 0 first.
type V = Vec<bool>;

fn num(v: &[bool]) -> u128 {
    assert!(v.len() <= 128);
    v.iter().enumerate().fold(0, |a, (i, b)| a | (*b as u128) << i)
}
fn snum(v: &[bool]) -> i128 {
    let n = v.len();
    if v[n - 1] && n < 128 { num(v) as i128 - (1i128 << n) } else { num(v) as i128 }
}
fn bits(w: usize, x: u128) -> V {
    (0..w).map(|i| i < 128 && x >> i & 1 != 0).collect()
}
fn to_bits(v: &V) -> Bits {
    let mut b = Bits::zero(v.len() as u32);
    v.iter().enumerate().for_each(|(i, x)| b.set_bit(i as u32, *x));
    b
}

#[derive(Clone, PartialEq, Debug)]
enum Ty {
    B(usize),
    /// The enum `En`.
    E,
    A(Box<Ty>, usize),
    /// Index into `STRUCTS` of the program.
    S(usize),
}

/// Encodings of `enum En: bits<3>`; the others have no name.
const EN: [(&str, u128); 4] = [("A", 1), ("B", 4), ("C", 2), ("D", 7)];

#[derive(Clone, Debug)]
enum E {
    /// Text, value.
    Lit(String, V),
    /// Loop variable or parameter used as an integer, with the width it gets from context.
    Nat(String, usize),
    /// `name == k` on integers.
    NatEq(String, u64),
    Ref(String),
    /// Two operands of equal width; symbol, precedence.
    Bin(&'static str, u8, Box<E>, Box<E>),
    Un(char, Box<E>),
    ShiftBy(&'static str, Box<E>, usize),
    /// Base, index, element width.
    Index(Box<E>, Box<E>, usize),
    IndexNat(Box<E>, String, usize),
    /// Base, text of the selector, low bit, width.
    Range(Box<E>, String, usize, usize),
    Part(Box<E>, Box<E>, usize),
    Concat(Vec<E>),
    /// Function, operand, width, whether the width is written.
    Ext(&'static str, Box<E>, usize, bool),
    Rep(Box<E>, usize),
    Fun1(&'static str, Box<E>),
    Fun2(&'static str, Box<E>, Box<E>),
    If(Box<E>, Box<Block>, Box<Block>),
    Match(Vec<E>, Vec<(Pat, Block)>),
    /// Field name and value, in declaration order; written in another order if the flag is set.
    Struct(String, Vec<(String, E)>, bool),
    Array(Vec<E>),
    Repeat(Box<E>, usize),
    Cast(Box<E>, String),
    Mem(String, Box<E>, usize),
    Call(usize, Vec<E>),
}
#[derive(Clone, Debug)]
struct Block {
    stmts: Vec<S>,
    value: E,
}
/// Text, and which values of the concatenated scrutinee match.
#[derive(Clone, Debug)]
struct Pat {
    text: String,
    set: Vec<bool>,
}

#[derive(Clone, Debug)]
enum Step {
    /// Text, low bit, width.
    Range(String, usize, usize),
    Index(E, usize),
    IndexNat(String, usize),
    Part(E, usize),
}
#[derive(Clone, Debug)]
struct Place {
    root: String,
    /// Address, for memories.
    addr: Option<E>,
    steps: Vec<Step>,
    next: bool,
}
#[derive(Clone, Debug)]
enum S {
    Let(String, Option<String>, E),
    Var(String, String, E),
    Assign(Place, E),
    If(E, Vec<S>, Vec<S>),
    Match(Vec<E>, Vec<(Pat, Vec<S>)>),
    For(String, u64, u64, Vec<S>),
}

struct Func {
    args: Vec<(String, Ty)>,
    ret: Ty,
    body: Block,
}
enum Item {
    Let(String, Option<String>, E),
    Wire(String, Ty, E),
    Logic(Vec<S>),
    /// Name, module, parameter, inputs, how many of them are connected by separate assignments.
    Inst(String, usize, u64, Vec<(String, E)>, usize),
}
struct Module {
    inputs: Vec<(String, Ty)>,
    outputs: Vec<(String, Ty, E)>,
    wires: Vec<(String, Ty)>,
    regs: Vec<(String, Ty, Option<V>)>,
    mems: Vec<(String, Ty, usize, Vec<V>)>,
    /// In dependency order.
    items: Vec<Item>,
    /// Order in the text.
    order: Vec<usize>,
}
#[derive(Default)]
struct Program {
    structs: Vec<Vec<(String, Ty)>>,
    funcs: Vec<Func>,
    modules: Vec<Module>,
}

impl Program {
    fn w(&self, t: &Ty) -> usize {
        match t {
            Ty::B(w) => *w,
            Ty::E => 3,
            Ty::A(t, n) => self.w(t) * n,
            Ty::S(s) => self.structs[*s].iter().map(|f| self.w(&f.1)).sum(),
        }
    }
    fn ty(&self, t: &Ty) -> String {
        match t {
            Ty::B(1) => "bit".into(),
            Ty::B(w) => format!("bits<{w}>"),
            Ty::E => "En".into(),
            Ty::A(t, n) => format!("[{}; {n}]", self.ty(t)),
            Ty::S(s) => format!("S{s}"),
        }
    }
    /// Fields of a struct as (name, type, low bit): the first one is the most significant.
    fn fields(&self, s: usize) -> Vec<(String, Ty, usize)> {
        let mut at = self.w(&Ty::S(s));
        self.structs[s]
            .iter()
            .map(|(n, t)| {
                at -= self.w(t);
                (n.clone(), t.clone(), at)
            })
            .collect()
    }
}

// ---- the interpreter ----

#[derive(Clone, Default)]
struct Env {
    vals: HashMap<String, V>,
    nats: HashMap<String, u64>,
    mems: HashMap<String, Vec<V>>,
}

/// Memory writes of a cycle: memory, address, bit positions, data.
type Writes = Vec<(String, u128, Vec<Option<usize>>, V)>;

impl Program {
    fn block(&self, b: &Block, env: &Env) -> V {
        if b.stmts.is_empty() {
            return self.eval(&b.value, env);
        }
        let mut e = env.clone();
        self.run(&b.stmts, &mut e, &mut vec![]);
        self.eval(&b.value, &e)
    }
    fn eval(&self, e: &E, env: &Env) -> V {
        let ev = |x: &E| self.eval(x, env);
        let bit = |b: bool| vec![b];
        match e {
            E::Lit(_, v) => v.clone(),
            E::Nat(n, w) => bits(*w, env.nats[n] as u128),
            E::NatEq(n, k) => bit(env.nats[n] == *k),
            E::Ref(n) => env.vals.get(n).unwrap_or_else(|| panic!("`{n}` has no value")).clone(),
            E::Bin(op, _, a, b) => {
                let (a, b) = (ev(a), ev(b));
                let w = a.len();
                let zip = |f: fn(bool, bool) -> bool| a.iter().zip(&b).map(|(x, y)| f(*x, *y)).collect::<V>();
                match *op {
                    "&" | "&&" => zip(|x, y| x && y),
                    "|" | "||" => zip(|x, y| x || y),
                    "^" => zip(|x, y| x != y),
                    "==" => bit(a == b),
                    "!=" => bit(a != b),
                    "<" => bit(num(&a) < num(&b)),
                    "<=" => bit(num(&a) <= num(&b)),
                    ">" => bit(num(&a) > num(&b)),
                    ">=" => bit(num(&a) >= num(&b)),
                    "+" => bits(w, num(&a) + num(&b)),
                    "-" => bits(w, num(&a) + (1 << w) - num(&b)),
                    "*" => bits(w, num(&a) * num(&b)),
                    _ => shift(op, &a, num(&b)),
                }
            }
            E::Un('-', a) => {
                let a = ev(a);
                bits(a.len(), (1u128 << a.len()) - num(&a))
            }
            E::Un(_, a) => ev(a).iter().map(|x| !x).collect(),
            E::ShiftBy(op, a, k) => shift(op, &ev(a), *k as u128),
            E::Index(a, i, ew) => {
                let (a, i) = (ev(a), num(&ev(i)));
                (0..*ew).map(|k| i < (a.len() / ew) as u128 && a[i as usize * ew + k]).collect()
            }
            E::IndexNat(a, i, ew) => {
                let i = env.nats[i] as usize;
                ev(a)[i * ew..(i + 1) * ew].to_vec()
            }
            E::Range(a, _, lo, w) => ev(a)[*lo..lo + w].to_vec(),
            E::Part(a, i, w) => {
                let (a, i) = (ev(a), num(&ev(i)));
                (0..*w as u128).map(|k| i + k < a.len() as u128 && a[(i + k) as usize]).collect()
            }
            E::Concat(v) => v.iter().rev().flat_map(ev).collect(),
            E::Ext(f, a, w, _) => {
                let a = ev(a);
                let fill = *f == "sext" && a[a.len() - 1];
                (0..*w).map(|i| a.get(i).copied().unwrap_or(fill)).collect()
            }
            E::Rep(a, n) => ev(a).repeat(*n),
            E::Fun1(f, a) => {
                let a = ev(a);
                match *f {
                    "raw" => a,
                    "reverse" => a.into_iter().rev().collect(),
                    "any" => bit(a.contains(&true)),
                    "all" => bit(!a.contains(&false)),
                    _ => bit(a.iter().filter(|x| **x).count() % 2 == 1),
                }
            }
            E::Fun2(f, a, b) => {
                let (a, b) = (ev(a), ev(b));
                let w = a.len() + b.len();
                match *f {
                    "slt" => bit(snum(&a) < snum(&b)),
                    "sle" => bit(snum(&a) <= snum(&b)),
                    "sgt" => bit(snum(&a) > snum(&b)),
                    "sge" => bit(snum(&a) >= snum(&b)),
                    "umul" => bits(w, num(&a) * num(&b)),
                    _ => bits(w, (snum(&a) * snum(&b)) as u128),
                }
            }
            E::If(c, a, b) => self.block(if ev(c)[0] { a } else { b }, env),
            E::Match(s, arms) => self.block(&arms[self.arm(s, arms.iter().map(|a| &a.0), env)].1, env),
            E::Struct(_, f, _) => f.iter().rev().flat_map(|x| ev(&x.1)).collect(),
            E::Array(v) => v.iter().flat_map(ev).collect(),
            E::Repeat(a, n) => ev(a).repeat(*n),
            E::Cast(a, _) => ev(a),
            E::Mem(m, a, w) => {
                let a = num(&ev(a));
                env.mems[m].get(a.min(1 << 60) as usize).cloned().unwrap_or(vec![false; *w])
            }
            E::Call(f, args) => {
                let f = &self.funcs[*f];
                let vals = f.args.iter().zip(args).map(|((n, _), a)| (n.clone(), ev(a))).collect();
                self.block(&f.body, &Env { vals, ..Env::default() })
            }
        }
    }
    fn arm<'a>(&self, s: &[E], pats: impl Iterator<Item = &'a Pat>, env: &Env) -> usize {
        let v: V = s.iter().flat_map(|x| self.eval(x, env)).collect();
        let v = num(&v) as usize;
        let mut last = 0;
        for (i, p) in pats.enumerate() {
            if p.set[v] {
                return i;
            }
            last = i;
        }
        last
    }
    fn run(&self, b: &[S], env: &mut Env, writes: &mut Writes) {
        for s in b {
            match s {
                S::Let(n, _, e) | S::Var(n, _, e) => {
                    let v = self.eval(e, env);
                    env.vals.insert(n.clone(), v);
                }
                S::Assign(p, e) => {
                    let v = self.eval(e, env);
                    // Assignments to registers collect in a shadow copy, `name'`.
                    let root = if p.next { format!("{}'", p.root) } else { p.root.clone() };
                    let width = if p.addr.is_some() { env.mems[&p.root][0].len() } else { env.vals[&root].len() };
                    let mut at: Vec<Option<usize>> = (0..width).map(Some).collect();
                    for s in &p.steps {
                        let take = |lo: u128, w: usize| (0..w as u128).map(|k| at.get((lo + k).min(1 << 60) as usize).copied().flatten()).collect();
                        at = match s {
                            Step::Range(_, lo, w) => take(*lo as u128, *w),
                            Step::Index(i, w) => {
                                let i = num(&self.eval(i, env));
                                take(i.saturating_mul(*w as u128), *w)
                            }
                            Step::IndexNat(i, w) => take(env.nats[i] as u128 * *w as u128, *w),
                            Step::Part(b, w) => take(num(&self.eval(b, env)), *w),
                        };
                    }
                    assert_eq!(at.len(), v.len(), "{p:?} = {e:?}");
                    if let Some(a) = &p.addr {
                        let a = num(&self.eval(a, env));
                        writes.push((p.root.clone(), a, at, v));
                    } else if let Some(t) = env.vals.get_mut(&root) {
                        at.iter().zip(v).for_each(|(i, x)| if let Some(i) = i { t[*i] = x });
                    }
                }
                S::If(c, t, f) => {
                    let c = self.eval(c, env)[0];
                    self.run(if c { t } else { f }, env, writes)
                }
                S::Match(s, arms) => {
                    let i = self.arm(s, arms.iter().map(|a| &a.0), env);
                    self.run(&arms[i].1, env, writes)
                }
                S::For(n, lo, hi, b) => {
                    for i in *lo..*hi {
                        env.nats.insert(n.clone(), i);
                        self.run(b, env, writes);
                    }
                }
            }
        }
    }
}

fn shift(op: &str, a: &V, k: u128) -> V {
    let w = a.len() as u128;
    (0..w)
        .map(|i| match op {
            "<<" => i >= k && a[(i - k) as usize],
            _ if i + k < w => a[(i + k) as usize],
            ">>" => false,
            _ => a[a.len() - 1],
        })
        .collect()
}

/// State of an instance, and after `cycle` all its named values.
struct Inst {
    module: usize,
    param: u64,
    regs: Vec<V>,
    mems: Vec<Vec<V>>,
    subs: HashMap<String, Inst>,
    vals: HashMap<String, V>,
    next: Vec<V>,
    writes: Writes,
}

impl Inst {
    fn new(p: &Program, module: usize, param: u64) -> Inst {
        let m = &p.modules[module];
        let sub = |i: &Item| if let Item::Inst(n, m, k, ..) = i { Some((n.clone(), Inst::new(p, *m, *k))) } else { None };
        Inst {
            module,
            param,
            regs: m.regs.iter().map(|r| vec![false; p.w(&r.1)]).collect(),
            mems: m.mems.iter().map(|(_, t, d, init)| (0..*d).map(|i| init.get(i).cloned().unwrap_or(vec![false; p.w(t)])).collect()).collect(),
            subs: m.items.iter().filter_map(sub).collect(),
            vals: HashMap::new(),
            next: vec![],
            writes: vec![],
        }
    }
    /// Settles everything for the given inputs.
    fn settle(&mut self, p: &Program, inputs: Vec<V>) {
        let m = &p.modules[self.module];
        let mut env = Env::default();
        env.nats.insert("P".into(), self.param);
        env.vals.extend(m.inputs.iter().map(|x| x.0.clone()).zip(inputs));
        for (r, v) in m.regs.iter().zip(&self.regs) {
            env.vals.insert(r.0.clone(), v.clone());
            env.vals.insert(format!("{}'", r.0), v.clone());
        }
        env.mems = m.mems.iter().map(|x| x.0.clone()).zip(self.mems.iter().cloned()).collect();
        for (n, t) in &m.wires {
            env.vals.insert(n.clone(), vec![false; p.w(t)]);
        }
        self.writes.clear();
        for it in &m.items {
            match it {
                Item::Let(n, _, e) | Item::Wire(n, _, e) => {
                    let v = p.eval(e, &env);
                    env.vals.insert(n.clone(), v);
                }
                Item::Logic(b) => p.run(b, &mut env, &mut self.writes),
                Item::Inst(n, k, _, ins, _) => {
                    let sub = self.subs.get_mut(n).unwrap();
                    sub.settle(p, ins.iter().map(|x| p.eval(&x.1, &env)).collect());
                    for (o, ..) in &p.modules[*k].outputs {
                        env.vals.insert(format!("{n}.{o}"), sub.vals[o].clone());
                    }
                }
            }
        }
        for (o, _, e) in &m.outputs {
            let v = p.eval(e, &env);
            env.vals.insert(o.clone(), v);
        }
        self.next = m.regs.iter().map(|r| env.vals[&format!("{}'", r.0)].clone()).collect();
        self.vals = env.vals;
    }
    fn edge(&mut self, p: &Program, rst: bool) {
        let m = &p.modules[self.module];
        self.regs = m.regs.iter().zip(&self.next).map(|(r, n)| r.2.clone().filter(|_| rst).unwrap_or(n.clone())).collect();
        for (name, a, at, v) in if rst { vec![] } else { std::mem::take(&mut self.writes) } {
            let k = m.mems.iter().position(|x| x.0 == name).unwrap();
            if let Some(word) = self.mems[k].get_mut(a.min(1 << 60) as usize) {
                at.iter().zip(v).for_each(|(i, x)| if let Some(i) = i { word[*i] = x });
            }
        }
        self.subs.values_mut().for_each(|s| s.edge(p, rst));
    }
}

// ---- source text ----

impl Program {
    /// Text of an expression for a position that binds as tightly as `min` (1 to 10 for operators, 11 for a cast, 12 for a prefix operator, 13 for a suffix).
    fn e(&self, e: &E, min: u8) -> String {
        let (prec, t) = match e {
            E::Lit(t, _) => (if t.contains('-') { 12 } else { 14 }, t.clone()),
            E::Nat(n, _) | E::Ref(n) => (14, n.clone()),
            E::NatEq(n, k) => (3, format!("{n} == {k}")),
            // Comparisons do not chain; everything else associates to the left.
            E::Bin(op, p, a, b) => (*p, format!("{} {op} {}", self.e(a, if *p == 3 { 4 } else { *p }), self.e(b, p + 1))),
            E::Un(op, a) => (12, format!("{op}{}", self.e(a, 12))),
            E::ShiftBy(op, a, k) => (8, format!("{} {op} {k}", self.e(a, 8))),
            E::Index(a, i, _) => (13, format!("{}[{}]", self.e(a, 13), self.e(i, 0))),
            E::IndexNat(a, i, _) => (13, format!("{}[{i}]", self.e(a, 13))),
            E::Range(a, t, ..) => (13, format!("{}{t}", self.e(a, 13))),
            E::Part(a, i, w) => (13, format!("{}[{} +: {w}]", self.e(a, 13), self.e(i, 0))),
            E::Concat(v) => (7, v.iter().enumerate().map(|(i, x)| self.e(x, if i == 0 { 7 } else { 8 })).collect::<Vec<_>>().join(" ++ ")),
            E::Ext(f, a, w, true) => (14, format!("{f}({}, {w})", self.e(a, 0))),
            E::Ext(f, a, ..) | E::Fun1(f, a) => (14, format!("{f}({})", self.e(a, 0))),
            E::Rep(a, n) => (14, format!("rep({}, {n})", self.e(a, 0))),
            E::Fun2(f, a, b) => (14, format!("{f}({}, {})", self.e(a, 0), self.e(b, 0))),
            E::If(c, a, b) => (0, format!("if {} {{ {} }} else {{ {} }}", self.e(c, 0), self.b(a), self.b(b))),
            E::Match(s, arms) => {
                let arms: Vec<_> = arms.iter().map(|(p, b)| if b.stmts.is_empty() { format!("{} => {},", p.text, self.e(&b.value, 0)) } else { format!("{} => {{ {} }}", p.text, self.b(b)) }).collect();
                (0, format!("match {} {{ {} }}", self.scrut(s), arms.join(" ")))
            }
            E::Struct(n, f, swap) => {
                let mut f: Vec<_> = f.iter().map(|(n, x)| format!("{n}: {}", self.e(x, 0))).collect();
                if *swap {
                    f.reverse();
                }
                (14, format!("{n}({})", f.join(", ")))
            }
            E::Array(v) => (14, format!("[{}]", v.iter().map(|x| self.e(x, 0)).collect::<Vec<_>>().join(", "))),
            E::Repeat(a, n) => (14, format!("[{}; {n}]", self.e(a, 0))),
            E::Cast(a, t) => (11, format!("{} as {t}", self.e(a, 11))),
            E::Mem(m, a, _) => (13, format!("{m}[{}]", self.e(a, 0))),
            E::Call(f, a) => (14, format!("f{f}({})", a.iter().map(|x| self.e(x, 0)).collect::<Vec<_>>().join(", "))),
        };
        if prec < min { format!("({t})") } else { t }
    }
    fn scrut(&self, s: &[E]) -> String {
        // The first element of a tuple is the most significant one here; the interpreter wants bit 0 first.
        if s.len() == 1 { self.e(&s[0], 1) } else { format!("({})", s.iter().map(|x| self.e(x, 0)).collect::<Vec<_>>().join(", ")) }
    }
    fn b(&self, b: &Block) -> String {
        let mut t = self.stmts(&b.stmts);
        // A value that starts with a name could be mistaken for nothing else: an assignment needs `=`.
        t.push_str(&self.e(&b.value, 0));
        t
    }
    fn place(&self, p: &Place) -> String {
        let mut t = p.root.clone();
        if let Some(a) = &p.addr {
            t += &format!("[{}]", self.e(a, 0));
        }
        for s in &p.steps {
            t += &match s {
                Step::Range(t, ..) => t.clone(),
                Step::Index(i, _) => format!("[{}]", self.e(i, 0)),
                Step::IndexNat(i, _) => format!("[{i}]"),
                Step::Part(b, w) => format!("[{} +: {w}]", self.e(b, 0)),
            };
        }
        t
    }
    fn stmts(&self, b: &[S]) -> String {
        let mut t = String::new();
        for s in b {
            t += &match s {
                S::Let(n, None, e) => format!("let {n} = {}; ", self.e(e, 0)),
                S::Let(n, Some(ty), e) => format!("let {n}: {ty} = {}; ", self.e(e, 0)),
                S::Var(n, ty, e) => format!("var {n}: {ty} = {}; ", self.e(e, 0)),
                S::Assign(p, e) => format!("{} {} {}; ", self.place(p), if p.next { "<-" } else { "=" }, self.e(e, 0)),
                S::If(c, a, b) if b.is_empty() => format!("if {} {{ {}}} ", self.e(c, 0), self.stmts(a)),
                S::If(c, a, b) => format!("if {} {{ {}}} else {{ {}}} ", self.e(c, 0), self.stmts(a), self.stmts(b)),
                S::Match(s, arms) => {
                    let arms: String = arms.iter().map(|(p, b)| format!("{} => {{ {}}} ", p.text, self.stmts(b))).collect();
                    format!("match {} {{ {arms}}} ", self.scrut(s))
                }
                S::For(n, lo, hi, b) => format!("for {n} in {lo}..{hi} {{ {}}} ", self.stmts(b)),
            };
        }
        t
    }
    fn text(&self) -> String {
        let mut t = format!("enum En: bits<3> {{ {} }}\n", EN.map(|(n, v)| format!("{n} = {v}")).join(", "));
        for (i, s) in self.structs.iter().enumerate() {
            t += &format!("struct S{i} {{ {} }}\n", s.iter().map(|(n, x)| format!("{n}: {}", self.ty(x))).collect::<Vec<_>>().join(", "));
        }
        for (i, f) in self.funcs.iter().enumerate() {
            let args: Vec<_> = f.args.iter().map(|(n, x)| format!("{n}: {}", self.ty(x))).collect();
            t += &format!("fn f{i}({}) -> {} {{ {} }}\n", args.join(", "), self.ty(&f.ret), self.b(&f.body));
        }
        let lit = |v: &V| format!("0x{}u{}", &to_bits(v).to_string()[2..], v.len());
        // A literal has at most 128 bits; wider ones are glued together.
        let glue = |v: &V| format!("({})", v.chunks(100).rev().map(|c| lit(&c.to_vec())).collect::<Vec<_>>().join(" ++ "));
        for (i, m) in self.modules.iter().enumerate() {
            t += &format!("module M{i}<P: nat = 3>(");
            m.inputs.iter().for_each(|(n, x)| t += &format!("in {n}: {}, ", self.ty(x)));
            m.outputs.iter().for_each(|(n, x, _)| t += &format!("out {n}: {}, ", self.ty(x)));
            t += ") {\n";
            m.wires.iter().for_each(|(n, x)| t += &format!("  wire {n}: {};\n", self.ty(x)));
            for (n, x, r) in &m.regs {
                let r = r.as_ref().map_or(String::new(), |v| format!(" = {} as {}", glue(v), self.ty(x)));
                t += &format!("  reg {n}: {}{r};\n", self.ty(x));
            }
            for (n, x, d, init) in &m.mems {
                let v: Vec<_> = init.iter().map(|v| format!("{} as {}", glue(v), self.ty(x))).collect();
                t += &format!("  mem {n}: [{}; {d}]{};\n", self.ty(x), if v.is_empty() { String::new() } else { format!(" = [{}]", v.join(", ")) });
            }
            for &k in &m.order {
                t += &match &m.items[k] {
                    Item::Let(n, None, e) => format!("  let {n} = {};\n", self.e(e, 0)),
                    Item::Let(n, Some(ty), e) => format!("  let {n}: {ty} = {};\n", self.e(e, 0)),
                    Item::Wire(n, ty, e) => format!("  wire {n}: {} = {};\n", self.ty(ty), self.e(e, 0)),
                    Item::Logic(b) => format!("  logic {{ {}}}\n", self.stmts(b)),
                    Item::Inst(n, k, p, ins, apart) => {
                        let (a, b) = ins.split_at(ins.len() - apart);
                        let a: Vec<_> = a.iter().map(|(n, e)| format!("{n}: {}", self.e(e, 0))).collect();
                        let b: String = b.iter().map(|(i, e)| format!("  {n}.{i} = {};\n", self.e(e, 0))).collect();
                        format!("{b}  inst {n} = M{k}<{p}>({});\n", a.join(", "))
                    }
                };
            }
            m.outputs.iter().for_each(|(n, _, e)| t += &format!("  {n} = {};\n", self.e(e, 0)));
            t += "}\n";
        }
        t
    }
}

// ---- random programs ----

struct Gen {
    r: Rng,
    p: Program,
    fresh: u32,
    /// What expressions may mention here.
    seen: Vec<(String, Ty)>,
    /// Integers and their largest value.
    nats: Vec<(String, u64)>,
    mems: Vec<(String, Ty, usize)>,
    /// Addresses within addresses.
    nesting: u32,
    /// Things that are certainly not constant.
    state: Vec<(String, Ty)>,
    /// Depth of expressions allowed here: blocks within expressions must get simpler.
    limit: u32,
    /// Expressions left for this module or function; then only leaves follow.
    budget: u32,
}

type Tgts = Vec<(String, Ty, bool)>;

impl Gen {
    fn below(&mut self, n: usize) -> usize {
        self.r.below(n as u64) as usize
    }
    fn one_in(&mut self, n: u64) -> bool {
        self.r.chance(n)
    }
    fn pick<T: Clone>(&mut self, v: &[T]) -> T {
        v[self.below(v.len())].clone()
    }
    fn name(&mut self, p: &str) -> String {
        self.fresh += 1;
        format!("{p}{}", self.fresh)
    }
    fn value(&mut self, w: usize) -> V {
        let b = self.r.bits(w as u32);
        (0..w as u32).map(|i| b.bit(i)).collect()
    }
    fn width(&mut self) -> usize {
        self.pick(&[1, 1, 2, 3, 4, 5, 7, 8, 8, 13, 16, 31, 32, 32, 33, 48, 63, 64, 65, 70, 128, 130, 200])
    }
    fn ty(&mut self, depth: u32) -> Ty {
        match self.below(if depth == 0 { 6 } else { 9 }) {
            0..=4 => Ty::B(self.width()),
            5 => Ty::E,
            6 if !self.p.structs.is_empty() => Ty::S(self.below(self.p.structs.len())),
            _ => {
                let t = self.ty(depth - 1);
                Ty::A(Box::new(t), 1 + self.below(6))
            }
        }
    }
    /// Reads a random visible thing of exactly this type, possibly part of a bigger one.
    fn reference(&mut self, t: &Ty) -> Option<E> {
        for _ in 0..6 {
            let mems = if self.one_in(4) { self.mems.clone() } else { vec![] };
            let (mut e, mut have) = if !mems.is_empty() {
                let (m, t, d) = self.pick(&mems);
                let e = self.address(d);
                (E::Mem(m, Box::new(e), self.p.w(&t)), t)
            } else if self.seen.is_empty() {
                return None;
            } else {
                // Recent names are more interesting.
                let n = self.seen.len();
                let i = if self.one_in(2) { self.below(n) } else { n - 1 - self.below(n.min(6)) };
                (E::Ref(self.seen[i].0.clone()), self.seen[i].1.clone())
            };
            loop {
                if have == *t {
                    return Some(e);
                }
                match have.clone() {
                    Ty::S(s) => {
                        let (n, ft, lo) = {
                            let f = self.p.fields(s);
                            self.pick(&f)
                        };
                        e = E::Range(Box::new(e), format!(".{n}"), lo, self.p.w(&ft));
                        have = ft;
                    }
                    Ty::A(et, n) => {
                        e = self.element(e, n, self.p.w(&et));
                        have = *et;
                    }
                    Ty::E => match t {
                        Ty::B(3) => return Some(E::Fun1("raw", Box::new(e))),
                        _ => break,
                    },
                    Ty::B(w) => {
                        let Ty::B(k) = *t else { break };
                        if k > w {
                            return Some(E::Ext(self.pick(&["zext", "sext"]), Box::new(e), k, true));
                        }
                        return Some(self.cut(e, w, k));
                    }
                }
            }
        }
        None
    }
    fn element(&mut self, e: E, n: usize, ew: usize) -> E {
        let nat = self.nats.iter().rev().find(|x| x.1 < n as u64).cloned();
        match (self.below(3), nat) {
            (0, Some((i, _))) => E::IndexNat(Box::new(e), i, ew),
            (0 | 1, _) => {
                let i = self.address(n);
                E::Index(Box::new(e), Box::new(i), ew)
            }
            _ => {
                let i = self.below(n);
                E::Range(Box::new(e), format!("[{i}]"), i * ew, ew)
            }
        }
    }
    /// `k` of the `w` bits of a vector.
    fn cut(&mut self, e: E, w: usize, k: usize) -> E {
        let lo = self.below(w - k + 1);
        let e = Box::new(e);
        match self.below(4) {
            0 if w <= 64 => {
                if k == 1 && self.one_in(2) {
                    let i = self.address(w);
                    E::Index(e, Box::new(i), 1)
                } else {
                    let i = self.position(w, k);
                    E::Part(e, Box::new(i), k)
                }
            }
            1 => E::Range(e, format!("[{lo} +: {k}]"), lo, k),
            _ if k == 1 => E::Range(e, format!("[{lo}]"), lo, 1),
            2 if lo == 0 => E::Ext("trunc", e, k, true),
            _ => E::Range(e, format!("[{}:{lo}]", lo + k - 1), lo, k),
        }
    }
    /// An index that is often in range for `n` elements.
    fn address(&mut self, n: usize) -> E {
        self.position(n, 1)
    }
    /// A position for `k` of `n` things. It is an error if the compiler finds out that a constant one is out of range, so
    /// anything that may turn out to be constant has to be in range.
    fn position(&mut self, n: usize, k: usize) -> E {
        let fit = (usize::BITS - (n - 1).leading_zeros()).max(1) as usize;
        let any = k == 1 && n == 1 << fit;
        if self.nesting < 2 && (any || !self.state.is_empty()) {
            self.nesting += 1;
            let e = if any && (self.state.is_empty() || self.one_in(2)) {
                Some(self.expr(&Ty::B(fit), 1, false))
            } else {
                // Some bits of a register or input, perhaps combined with a constant.
                let w = if self.one_in(3) { 1 + self.below(64) } else { fit };
                let state = self.state.clone();
                let seen = std::mem::replace(&mut self.seen, state);
                let (nats, mems) = (std::mem::take(&mut self.nats), std::mem::take(&mut self.mems));
                let e = self.reference(&Ty::B(w));
                (self.seen, self.nats, self.mems) = (seen, nats, mems);
                if self.one_in(3) {
                    let (op, p) = self.pick(&[("^", 5), ("+", 9), ("-", 9)]);
                    let x = self.literal(w, true);
                    e.map(|e| E::Bin(op, p, Box::new(e), Box::new(x)))
                } else {
                    e
                }
            };
            self.nesting -= 1;
            if let Some(e) = e.filter(|e| !matches!(e, E::Lit(..))) {
                return e;
            }
        }
        let x = self.below(n - k + 1);
        E::Lit(format!("{x}u{fit}"), bits(fit, x as u128))
    }
    fn literal(&mut self, w: usize, ctx: bool) -> E {
        let nat = self.nats.iter().rev().find(|x| w >= 60 || x.1 < 1 << w).cloned();
        if let (true, Some((n, _)), true) = (ctx, nat, self.one_in(3)) {
            return E::Nat(n, w);
        }
        if ctx && w > 1 && self.one_in(6) {
            // A negative integer in two's complement.
            let k = 1 + self.below(1 << (w - 1).min(12));
            return E::Lit(format!("-{k}"), (0..w).map(|i| i >= 64 || (-(k as i64)) >> i & 1 != 0).collect());
        }
        let mut v = self.value(w);
        // Integers without a width are limited to 127 bits.
        v.iter_mut().skip(if ctx { 120 } else { 128 }).for_each(|b| *b = false);
        let x = num(&v[..w.min(128)]);
        let t = match self.below(3) {
            0 => format!("{x}"),
            1 => format!("0x{x:x}"),
            _ => format!("0b{x:b}"),
        };
        E::Lit(if ctx && self.one_in(2) { t } else { format!("{t}u{w}") }, v)
    }
    /// Is this an integer without a type, whose arithmetic would not wrap?
    fn is_nat(e: &E) -> bool {
        match e {
            E::Lit(t, _) => !t.contains('u'),
            E::Nat(..) => true,
            // Only one branch counts if the condition is known.
            E::If(c, a, b) => matches!(**c, E::NatEq(..)) && (Self::is_nat(&a.value) || Self::is_nat(&b.value)),
            _ => false,
        }
    }
    /// An operand that is not a bare integer.
    fn operand(&mut self, t: &Ty, depth: u32, ctx: bool) -> E {
        loop {
            let e = self.expr(t, depth, ctx);
            if !Self::is_nat(&e) {
                return e;
            }
        }
    }
    /// Two operands of the same width; one of them may take it from the other.
    fn pair(&mut self, t: &Ty, depth: u32, ctx: bool) -> (Box<E>, Box<E>) {
        let a = self.operand(t, depth, ctx);
        // Without context the other operand has to supply the width, so only one may lack it.
        let b = self.expr(t, depth, true);
        let (a, b) = (Box::new(a), Box::new(b));
        if self.one_in(2) { (a, b) } else { (b, a) }
    }
    fn cond(&mut self, depth: u32) -> E {
        if let (Some((n, max)), true) = (self.nats.last().cloned(), self.one_in(6)) {
            return E::NatEq(n, self.r.below(max + 2));
        }
        self.operand(&Ty::B(1), depth, false)
    }
    fn vblock(&mut self, t: &Ty, depth: u32, ctx: bool) -> Block {
        let mark = self.seen.len();
        let mut stmts = vec![];
        if self.one_in(3) {
            let outer = self.limit;
            self.limit = outer.min(depth);
            for _ in 0..1 + self.below(2) {
                self.let_or_var(depth, &mut stmts);
            }
            let vars: Tgts = self.seen[mark..].iter().filter(|x| x.0.starts_with('v')).map(|x| (x.0.clone(), x.1.clone(), false)).collect();
            if !vars.is_empty() {
                let mems = std::mem::take(&mut self.mems);
                let k = 1 + self.below(3);
                stmts.extend(self.stmts(&vars, &[], 1, k));
                self.mems = mems;
            }
            self.limit = outer;
        }
        let value = self.expr(t, depth, ctx);
        self.seen.truncate(mark);
        Block { stmts, value }
    }
    fn let_or_var(&mut self, depth: u32, out: &mut Vec<S>) {
        let t = self.ty(1);
        let typed = self.one_in(2);
        if self.one_in(2) {
            let e = self.operand(&t, depth, typed);
            let n = self.name("l");
            out.push(S::Let(n.clone(), typed.then(|| self.p.ty(&t)), e));
            self.seen.push((n, t));
        } else {
            let e = self.expr(&t, depth, true);
            let n = self.name("v");
            out.push(S::Var(n.clone(), self.p.ty(&t), e));
            self.seen.push((n, t));
        }
    }
    /// A random expression of type `t`. With `ctx`, the position supplies the type.
    fn expr(&mut self, t: &Ty, depth: u32, ctx: bool) -> E {
        let depth = if self.budget == 0 { 0 } else { depth.min(self.limit) };
        self.budget = self.budget.saturating_sub(1);
        if depth == 0 || self.one_in(5) {
            if !self.one_in(4) {
                if let Some(e) = self.reference(t) {
                    return e;
                }
            }
            return match t {
                Ty::B(w) => self.literal(*w, ctx),
                Ty::E if self.one_in(5) => E::Cast(Box::new(self.literal(3, true)), "En".into()),
                Ty::E => {
                    let (n, v) = self.pick(&EN);
                    E::Lit(format!("En.{n}"), bits(3, v))
                }
                _ if ctx && self.one_in(3) => {
                    let one = self.one_in(2);
                    E::Lit(if one { "ones()" } else { "zero()" }.into(), vec![one; self.p.w(t)])
                }
                _ => self.construct(t, 0),
            };
        }
        let d = depth - 1;
        // Forms that exist for every type.
        match self.below(9) {
            0 => {
                let c = self.cond(d);
                // Branches without a width of their own take it from a sibling, unless only one of them is elaborated.
                let fixed = matches!(c, E::NatEq(..));
                let (a, b) = (self.vblock(t, d, ctx), self.vblock(t, d, ctx || !fixed));
                if !ctx && Self::is_nat(&a.value) {
                    return a.value;
                }
                return E::If(Box::new(c), Box::new(a), Box::new(b));
            }
            1 => {
                let (s, pats) = self.patterns(d);
                let mut arms: Vec<(Pat, Block)> = vec![];
                for p in pats {
                    let b = self.vblock(t, d, ctx);
                    arms.push((p, b));
                }
                return E::Match(s, arms);
            }
            2 => {
                let fs: Vec<usize> = (0..self.p.funcs.len()).filter(|&f| self.p.funcs[f].ret == *t).collect();
                if !fs.is_empty() {
                    let f = self.pick(&fs);
                    let tys: Vec<Ty> = self.p.funcs[f].args.iter().map(|a| a.1.clone()).collect();
                    return E::Call(f, tys.iter().map(|t| self.expr(t, d, true)).collect());
                }
            }
            _ => {}
        }
        let Ty::B(w) = *t else {
            if self.one_in(3) {
                let raw = Ty::B(self.p.w(t));
                let e = self.operand(&raw, d, true);
                return E::Cast(Box::new(e), self.p.ty(t));
            }
            return if *t == Ty::E { self.expr(t, 0, ctx) } else { self.construct(t, d) };
        };
        if w == 1 && !self.one_in(3) {
            return self.bit(d);
        }
        let b = Box::new;
        for _ in 0..20 {
            return match self.below(16) {
                0..=2 if w <= 64 => {
                    let (x, y) = self.pair(t, d, ctx);
                    let (op, p) = self.pick(&[("+", 9), ("-", 9), ("*", 10)]);
                    E::Bin(op, p, x, y)
                }
                3 | 4 => {
                    let (x, y) = self.pair(t, d, ctx);
                    let (op, p) = self.pick(&[("&", 6), ("|", 4), ("^", 5)]);
                    E::Bin(op, p, x, y)
                }
                5 => {
                    let op = if w <= 64 && self.one_in(2) { '-' } else { '~' };
                    E::Un(op, b(self.operand(t, d, ctx)))
                }
                6 if w <= 64 => {
                    let x = self.operand(t, d, ctx);
                    let k = if self.one_in(4) { 1 + self.below(64) } else { 1 + self.below(7) };
                    let n = self.operand(&Ty::B(k), d, false);
                    E::Bin(self.pick(&["<<", ">>", ">>>"]), 8, b(x), b(n))
                }
                7 => {
                    let x = self.operand(t, d, ctx);
                    E::ShiftBy(self.pick(&["<<", ">>", ">>>"]), b(x), self.below(w + 3))
                }
                8 | 9 if w > 1 => {
                    let mut left = w;
                    let mut v = vec![];
                    while left > 0 {
                        let k = if v.len() >= 3 { left } else { 1 + self.below(left) };
                        v.push(self.operand(&Ty::B(k), d, false));
                        left -= k;
                    }
                    E::Concat(v)
                }
                10 if w > 1 => {
                    let k = 1 + self.below(w);
                    let e = self.operand(&Ty::B(k), d, false);
                    E::Ext(self.pick(&["zext", "sext"]), b(e), w, !ctx || self.one_in(2))
                }
                11 => {
                    let have = w + self.below(40);
                    let e = self.operand(&Ty::B(have), d, false);
                    self.cut(e, have, w)
                }
                12 if w % 2 == 0 && w > 1 => {
                    let n = self.pick(&[2, w]);
                    E::Rep(b(self.operand(&Ty::B(w / n), d, false)), n)
                }
                13 if w > 1 && w <= 128 => {
                    let k = (w - w.min(64)).max(1) + self.below(w.min(64) - (w - w.min(64)).max(1) + 1);
                    let k = k.min(w - 1);
                    let (x, y) = (self.operand(&Ty::B(k), d, false), self.operand(&Ty::B(w - k), d, false));
                    if w - k > 64 || k > 64 { continue } else { E::Fun2(self.pick(&["umul", "smul"]), b(x), b(y)) }
                }
                14 => E::Fun1("reverse", b(self.operand(t, d, false))),
                15 => {
                    let ts: Vec<Ty> = self.seen.iter().map(|x| x.1.clone()).filter(|x| self.p.w(x) == w).collect();
                    if ts.is_empty() {
                        continue;
                    }
                    let t = self.pick(&ts);
                    E::Fun1("raw", b(self.operand(&t, d, false)))
                }
                _ => continue,
            };
        }
        self.expr(t, 0, ctx)
    }
    fn bit(&mut self, d: u32) -> E {
        let b = Box::new;
        let w = self.width();
        match self.below(6) {
            0 => {
                let t = if self.one_in(3) { self.ty(1) } else { Ty::B(w) };
                let (x, y) = if let Ty::B(_) = t { self.pair(&t, d, false) } else { (b(self.expr(&t, d, false)), b(self.expr(&t, d, true))) };
                E::Bin(self.pick(&["==", "!="]), 3, x, y)
            }
            1 => {
                let (x, y) = self.pair(&Ty::B(w.min(64)), d, false);
                E::Bin(self.pick(&["<", "<=", ">", ">="]), 3, x, y)
            }
            2 => {
                let (x, y) = self.pair(&Ty::B(w.min(64)), d, false);
                E::Fun2(self.pick(&["slt", "sle", "sgt", "sge"]), x, y)
            }
            3 => {
                let t = Ty::B(1);
                let (x, y) = (self.operand(&t, d, false), self.operand(&t, d, false));
                let (op, p) = self.pick(&[("&&", 2), ("||", 1)]);
                E::Bin(op, p, b(x), b(y))
            }
            4 => E::Un('!', b(self.operand(&Ty::B(1), d, false))),
            _ => {
                let e = self.operand(&Ty::B(w), d, false);
                E::Fun1(self.pick(&["any", "all", "parity"]), b(e))
            }
        }
    }
    fn construct(&mut self, t: &Ty, d: u32) -> E {
        match t {
            Ty::S(s) => {
                let f = self.p.structs[*s].clone();
                let v = f.iter().map(|(n, t)| (n.clone(), self.expr(t, d, true))).collect();
                E::Struct(format!("S{s}"), v, self.one_in(2))
            }
            Ty::A(t, n) if self.one_in(3) => E::Repeat(Box::new(self.operand(t, d, false)), *n),
            Ty::A(t, n) => {
                // The first element supplies the type if nothing else does.
                let mut v = vec![self.operand(t, d, false)];
                (1..*n).for_each(|_| v.push(self.expr(t, d, true)));
                E::Array(v)
            }
            _ => self.expr(t, 0, false),
        }
    }
    /// A scrutinee and arms that cover everything, each of them reachable.
    fn patterns(&mut self, d: u32) -> (Vec<E>, Vec<Pat>) {
        if self.one_in(4) {
            let s = self.operand(&Ty::E, d, false);
            let k = 1 + self.below(4);
            let mut order = EN.to_vec();
            (0..4).for_each(|i| order.swap(i, 3 - self.r.below(4 - i as u64) as usize));
            let one = |x: u128| (0..8).map(|v| v == x).collect::<Vec<_>>();
            let mut v: Vec<Pat> = order[..k].iter().map(|(n, x)| Pat { text: format!("En.{n}"), set: one(*x) }).collect();
            if k < 4 || self.one_in(2) {
                v.push(Pat { text: "_".into(), set: vec![true; 8] });
            }
            return (vec![s], v);
        }
        let ws: Vec<usize> = (0..self.pick(&[1, 1, 2, 3])).map(|_| self.pick(&[1, 2, 3, 3, 4])).collect();
        let s: Vec<E> = ws.iter().map(|w| self.operand(&Ty::B(*w), d, false)).collect();
        let n: usize = 1 << ws.iter().sum::<usize>();
        let mut left = vec![true; n];
        let mut out = vec![];
        for _ in 0..self.below(12) {
            let alts = 1 + self.below(2);
            let (mut set, mut texts) = (vec![false; n], vec![]);
            for _ in 0..alts {
                let mut lo = 0;
                let mut hit = vec![true; n];
                let mut parts = vec![];
                for w in &ws {
                    let (text, ok) = self.pattern(*w);
                    (0..n).for_each(|v| hit[v] &= ok[v >> lo & ((1 << w) - 1)]);
                    parts.push(text);
                    lo += w;
                }
                (0..n).for_each(|v| set[v] |= hit[v]);
                texts.push(if ws.len() == 1 { parts[0].clone() } else { format!("({})", parts.join(", ")) });
            }
            if (0..n).any(|v| left[v] && set[v]) {
                (0..n).for_each(|v| left[v] &= !set[v]);
                out.push(Pat { text: texts.join(" | "), set });
            }
        }
        if left.contains(&true) {
            out.push(Pat { text: "_".into(), set: vec![true; n] });
        }
        (s, out)
    }
    fn pattern(&mut self, w: usize) -> (String, Vec<bool>) {
        let n = 1usize << w;
        match self.below(6) {
            0 => ("_".into(), vec![true; n]),
            1 => {
                let (a, b) = (self.below(n), self.below(n));
                let (a, b) = (a.min(b), a.max(b));
                (format!("{a}..={b}"), (0..n).map(|v| v >= a && v <= b).collect())
            }
            2 | 3 => {
                let (x, care) = (self.below(n), self.below(n));
                if care == n - 1 {
                    return (format!("{x}"), (0..n).map(|v| v == x).collect());
                }
                let digits: String = (0..w).rev().map(|i| if care >> i & 1 == 0 { '?' } else { (b'0' + (x >> i & 1) as u8) as char }).collect();
                (format!("0b{digits}"), (0..n).map(|v| (v ^ x) & care == 0).collect())
            }
            _ => {
                let x = self.below(n);
                (if self.one_in(3) { format!("{x}u{w}") } else { format!("{x}") }, (0..n).map(|v| v == x).collect())
            }
        }
    }
    /// A random part of a target, and its type.
    fn place(&mut self, root: String, t: Ty, next: bool, dynamic: bool) -> (Place, Ty) {
        let (mut t, mut steps) = (t, vec![]);
        while !self.one_in(3) {
            match t.clone() {
                Ty::S(s) => {
                    let f = self.p.fields(s);
                    let (n, ft, lo) = self.pick(&f);
                    steps.push(Step::Range(format!(".{n}"), lo, self.p.w(&ft)));
                    t = ft;
                }
                Ty::A(et, n) => {
                    let ew = self.p.w(&et);
                    let nat = self.nats.iter().rev().find(|x| x.1 < n as u64).cloned();
                    steps.push(match (self.below(3), nat) {
                        (0, Some((i, _))) => Step::IndexNat(i, ew),
                        (0 | 1, _) if dynamic => Step::Index(self.address(n), ew),
                        _ => {
                            let i = self.below(n);
                            Step::Range(format!("[{i}]"), i * ew, ew)
                        }
                    });
                    t = *et;
                }
                Ty::B(w) => {
                    let k = 1 + self.below(w);
                    let lo = self.below(w - k + 1);
                    if dynamic && w <= 64 && self.one_in(2) {
                        if self.one_in(2) {
                            steps.push(Step::Index(self.address(w), 1));
                            t = Ty::B(1);
                            continue;
                        }
                        steps.push(Step::Part(self.position(w, k), k));
                    } else {
                        steps.push(Step::Range(if self.one_in(2) { format!("[{lo} +: {k}]") } else { format!("[{}:{lo}]", lo + k - 1) }, lo, k));
                    }
                    t = Ty::B(k);
                }
                Ty::E => break,
            }
        }
        (Place { root, addr: None, steps, next }, t)
    }
    /// Statements that assign parts of `tgts` and write words of `mems`.
    fn stmts(&mut self, tgts: &Tgts, mems: &[(String, Ty, usize)], depth: u32, n: usize) -> Vec<S> {
        let mark = self.seen.len();
        let mut tgts = tgts.clone();
        let mut out = vec![];
        for _ in 0..n {
            match self.below(if depth == 0 || self.budget == 0 { 5 } else { 9 }) {
                0 => {
                    self.let_or_var(1, &mut out);
                    let (n, t) = self.seen[self.seen.len() - 1].clone();
                    if n.starts_with('v') {
                        tgts.push((n, t, false));
                    }
                }
                1 if !mems.is_empty() => {
                    let (m, t, d) = self.pick(mems);
                    let (mut p, t) = self.place(m, t, true, false);
                    p.addr = Some(self.address(d));
                    out.push(S::Assign(p, self.expr(&t, 2, true)));
                }
                5 | 6 => {
                    let c = self.cond(2);
                    let (a, b) = (1 + self.below(3), self.below(3));
                    let (a, b) = (self.stmts(&tgts, mems, depth - 1, a), self.stmts(&tgts, mems, depth - 1, b));
                    out.push(S::If(c, a, b));
                }
                7 => {
                    let (s, pats) = self.patterns(1);
                    let arms = pats
                        .into_iter()
                        .map(|p| {
                            let n = self.below(3);
                            (p, self.stmts(&tgts, mems, depth - 1, n))
                        })
                        .collect();
                    out.push(S::Match(s, arms));
                }
                8 => {
                    let v = self.name("i");
                    let lo = self.r.below(3);
                    let hi = lo + self.r.below(4);
                    self.nats.push((v.clone(), hi.max(1) - 1));
                    let n = 1 + self.below(2);
                    let b = self.stmts(&tgts, mems, depth - 1, n);
                    self.nats.pop();
                    out.push(S::For(v, lo, hi, b));
                }
                _ if !tgts.is_empty() => {
                    let (n, t, next) = self.pick(&tgts);
                    let (p, t) = self.place(n, t, next, true);
                    out.push(S::Assign(p, self.expr(&t, 3, true)));
                }
                _ => {}
            }
        }
        self.seen.truncate(mark);
        out
    }
    fn function(&mut self) {
        self.budget = 40;
        let args: Vec<(String, Ty)> = (0..1 + self.below(3)).map(|_| (self.name("a"), self.ty(1))).collect();
        let ret = self.ty(1);
        let (nats, mems) = (std::mem::take(&mut self.nats), std::mem::take(&mut self.mems));
        self.seen = args.clone();
        let body = self.vblock(&ret, 3, true);
        self.seen.clear();
        (self.nats, self.mems) = (nats, mems);
        self.p.funcs.push(Func { args, ret, body });
    }
    fn module(&mut self, size: usize, top: bool) {
        self.budget = 400;
        let mut m = Module { inputs: vec![], outputs: vec![], wires: vec![], regs: vec![], mems: vec![], items: vec![], order: vec![] };
        for _ in 0..3 + self.below(3) {
            m.inputs.push((self.name("x"), self.ty(1)));
        }
        for _ in 0..1 + self.below(4) {
            let t = self.ty(2);
            let w = self.p.w(&t);
            let reset = (!self.one_in(4)).then(|| self.value(w));
            m.regs.push((self.name("r"), t, reset));
        }
        for _ in 0..self.below(3) {
            let t = self.ty(1);
            let w = self.p.w(&t);
            // Both kinds: flip-flops and macros.
            let d = if self.one_in(2) { 1 + self.below(9) } else { 4096 / w + 1 + self.below(3) };
            let init = if d < 10 && self.one_in(2) { (0..d).map(|_| self.value(w)).collect() } else { vec![] };
            m.mems.push((self.name("m"), t, d, init));
        }
        self.nats = vec![("P".into(), 7)];
        self.mems = m.mems.iter().map(|x| (x.0.clone(), x.1.clone(), x.2)).collect();
        self.seen = m.inputs.iter().cloned().chain(m.regs.iter().map(|r| (r.0.clone(), r.1.clone()))).collect();
        // An instance may get constant inputs.
        self.state = self.seen[if top { 0 } else { m.inputs.len() }..].to_vec();
        for _ in 0..size {
            match self.below(5) {
                0 => {
                    let t = self.ty(1);
                    let typed = self.one_in(2);
                    let e = self.operand(&t, 4, typed);
                    let n = self.name("l");
                    m.items.push(Item::Let(n.clone(), typed.then(|| self.p.ty(&t)), e));
                    self.seen.push((n, t));
                }
                1 => {
                    let t = self.ty(1);
                    let e = self.expr(&t, 4, true);
                    let n = self.name("w");
                    m.items.push(Item::Wire(n.clone(), t.clone(), e));
                    self.seen.push((n, t));
                }
                2 if !self.p.modules.is_empty() => {
                    let k = self.below(self.p.modules.len());
                    let ins = self.p.modules[k].inputs.clone();
                    let ins: Vec<_> = ins.into_iter().map(|(n, t)| (n, self.expr(&t, 2, true))).collect();
                    let n = self.name("u");
                    for (o, t, _) in &self.p.modules[k].outputs {
                        self.seen.push((format!("{n}.{o}"), t.clone()));
                    }
                    let apart = self.below(ins.len() + 1);
                    m.items.push(Item::Inst(n, k, self.r.below(8), ins, apart));
                }
                _ => {
                    let new: Vec<(String, Ty)> = (0..1 + self.below(3)).map(|_| (self.name("w"), self.ty(2))).collect();
                    // Defaults first: there are no latches.
                    let mut b: Vec<S> = vec![];
                    for (n, t) in &new {
                        b.push(S::Assign(Place { root: n.clone(), addr: None, steps: vec![], next: false }, self.expr(t, 2, true)));
                    }
                    let tgts = new.iter().map(|(n, t)| (n.clone(), t.clone(), false)).collect();
                    let k = 2 + self.below(5);
                    b.extend(self.stmts(&tgts, &[], 3, k));
                    m.items.push(Item::Logic(b));
                    m.wires.extend(new.iter().cloned());
                    self.seen.extend(new);
                }
            }
        }
        self.budget += 200;
        // State is updated from anything: one block for most of it, and one of their own for some registers.
        let regs: Tgts = m.regs.iter().map(|r| (r.0.clone(), r.1.clone(), true)).collect();
        let (own, rest): (Tgts, Tgts) = regs.into_iter().partition(|_| self.one_in(4));
        let mems = self.mems.clone();
        for r in own {
            let k = 1 + self.below(4);
            let b = self.stmts(&vec![r], &[], 2, k);
            m.items.push(Item::Logic(b));
        }
        let k = 4 + self.below(6);
        let b = self.stmts(&rest, &mems, 3, k);
        m.items.push(Item::Logic(b));
        for _ in 0..2 + self.below(3) {
            let t = self.ty(1);
            let e = self.expr(&t, 2, true);
            m.outputs.push((self.name("o"), t, e));
        }
        m.order = (0..m.items.len()).collect();
        for i in (1..m.order.len()).rev() {
            let j = self.below(i + 1);
            m.order.swap(i, j);
        }
        self.p.modules.push(m);
        self.seen.clear();
        self.state.clear();
    }
}

fn compare(p: &Program, i: &Inst, prefix: &str, b: &mut Both, all: bool, ctx: &dyn Fn() -> String) {
    let m = &p.modules[i.module];
    let mut names: Vec<&String> = m.outputs.iter().map(|o| &o.0).filter(|_| all || prefix.is_empty()).collect();
    if all {
        names.extend(m.inputs.iter().chain(&m.wires).map(|x| &x.0).chain(m.regs.iter().map(|x| &x.0)));
        names.extend(m.items.iter().filter_map(|x| if let Item::Let(n, ..) | Item::Wire(n, ..) = x { Some(n) } else { None }));
    }
    for n in names {
        let want = to_bits(&i.vals[n]);
        let name = format!("{prefix}{n}");
        let (g, f, e) = (b.gate.peek_bits(&name), b.fast.peek_bits(&name), b.interp.peek_bits(&name));
        assert!(g == want && f == want && e == want, "{name}: want {want}, gate {g}, fast {f}, interpreter {e}\n{}", ctx());
    }
    if all {
        for (n, s) in &i.subs {
            compare(p, s, &format!("{prefix}{n}."), b, all, ctx);
        }
    }
}
fn compare_mems(p: &Program, i: &Inst, prefix: &str, b: &mut Both, ctx: &dyn Fn() -> String) {
    for (m, words) in p.modules[i.module].mems.iter().zip(&i.mems) {
        for (a, w) in words.iter().enumerate() {
            let name = format!("{prefix}{}[{a}]", m.0);
            let want = to_bits(w);
            let (g, f, e) = (b.gate.peek_bits(&name), b.fast.peek_bits(&name), b.interp.peek_bits(&name));
            assert!(g == want && f == want && e == want, "{name}: want {want}, gate {g}, fast {f}, interpreter {e}\n{}", ctx());
        }
    }
    for (n, s) in &i.subs {
        compare_mems(p, s, &format!("{prefix}{n}."), b, ctx);
    }
}

/// Returns false if the program was rejected for an index that turned out to be constant and out of range.
fn one(seed: u64, modules: usize, size: usize, cycles: u64) -> bool {
    let mut g = Gen { r: Rng::new(seed), p: Program::default(), fresh: 0, seen: vec![], nats: vec![], mems: vec![], nesting: 0, state: vec![], limit: 9, budget: 0 };
    for _ in 0..3 {
        let f = (0..1 + g.below(4)).map(|i| (format!("f{i}"), g.ty(1))).collect();
        g.p.structs.push(f);
    }
    (0..3).for_each(|_| g.function());
    (0..modules).for_each(|i| g.module(size, i == modules - 1));
    let text = g.p.text();
    let top = format!("M{}", modules - 1);
    let d = match compile_str(&text, &top) {
        Ok(d) => Arc::new(d),
        Err(e) if e.lines().filter(|l| l.contains("error: ")).all(|l| l.contains("out of range")) => {
            println!("seed {seed}: skipped: {}", e.lines().take(3).map(|l| l.chars().take(400).collect::<String>()).collect::<Vec<_>>().join("\n"));
            return false;
        }
        Err(e) => panic!("seed {seed}: rejected:\n{e}\n{text}"),
    };
    let mut b = Both::new(&d);
    let mut top = Inst::new(&g.p, modules - 1, 3);
    let inputs = g.p.modules[modules - 1].inputs.clone();
    let mut vals: Vec<V> = inputs.iter().map(|x| vec![false; g.p.w(&x.1)]).collect();
    for cycle in 0..cycles {
        let rst = cycle == 0 || g.one_in(20);
        b.set("rst", rst as u64);
        for (i, (n, _)) in inputs.iter().enumerate() {
            if g.one_in(2) {
                vals[i] = g.value(vals[i].len());
                let x = to_bits(&vals[i]);
                b.gate.poke_bits(n, &x);
                b.fast.poke_bits(n, &x);
                b.interp.poke_bits(n, &x);
            }
        }
        top.settle(&g.p, vals.clone());
        let ctx = || format!("seed {seed} cycle {cycle}\n{text}");
        compare(&g.p, &top, "", &mut b, cycle % 4 == 3, &ctx);
        b.step();
        top.edge(&g.p, rst);
    }
    compare_mems(&g.p, &top, "", &mut b, &|| format!("seed {seed} at the end\n{text}"));
    if let Err(e) = equiv(&d, Options { cycles: 20, lanes: 4, seed, ..Options::default() }) {
        panic!("seed {seed}: {e}\n{text}");
    }
    println!("seed {seed}: {} characters, {} gates", text.len(), b.gate.net.gate_count());
    // The proof may give up on such a program, but it must not find a difference.
    if seed % 4 == 0 && b.gate.net.gate_count() < 3000 {
        match n2d_hdl::prove::prove(&d, 300) {
            Ok(p) => println!("seed {seed}: {} of {} bits proven, open: {:?}", p.proved, p.points, &p.unknown[..p.unknown.len().min(5)]),
            Err(e) => panic!("seed {seed}: {e}\n{text}"),
        }
    }
    true
}

fn many(seeds: std::ops::Range<u64>, modules: usize, size: usize, cycles: u64) {
    // For longer runs: N2D_FUZZ_SEEDS=FIRST..LAST
    let seeds = match std::env::var("N2D_FUZZ_SEEDS") {
        Ok(s) => {
            let (a, b) = s.split_once("..").expect("FIRST..LAST");
            a.parse().unwrap()..b.parse().unwrap()
        }
        _ => seeds,
    };
    let n = seeds.end - seeds.start;
    let rejected = seeds.filter(|&s| !one(s, modules, size, cycles)).count() as u64;
    assert!(rejected <= n / 20, "{rejected} of {n} programs rejected");
}

#[test]
fn single_modules() {
    many(0..150, 1, 5, 30);
}

#[test]
fn hierarchies() {
    many(10_000..10_040, 4, 5, 20);
}
