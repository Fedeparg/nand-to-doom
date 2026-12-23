//! And-inverter graph with equivalence detection, the engine of `prove`.
//!
//! Every node has a signature: its value under many input patterns. While `merging` is on, a new node whose
//! signature equals that of an earlier node is compared with it by the SAT solver and replaced by it if the
//! two are proven equal. A pattern that tells them apart joins the signatures. Only proofs merge nodes;
//! signatures merely suggest candidates.

use crate::rng::Rng;
use crate::sat::{Answer, Solver};
use std::collections::{BinaryHeap, HashMap};

/// Node `n` as literal `2n`, its complement as `2n + 1`.
pub type Lit = u32;
pub const FALSE: Lit = 0;
pub const TRUE: Lit = 1;

const VAR: u32 = u32::MAX;
/// Pattern words: fixed ones, then those that collect counterexamples.
const FIXED: usize = 8;
const WORDS: usize = 24;
/// After this many comparisons without a result, all others that need the solver count as unknown too: products of
/// different structure would otherwise keep it busy for hours.
const PATIENCE: u64 = 100;

#[derive(Debug, PartialEq)]
pub enum Verdict {
    Equal,
    /// Values of the variables that make the two differ; variables not listed do not matter.
    Differ(Vec<(u32, bool)>),
    Unknown,
}

pub struct Aig {
    /// Operands; `(VAR, _)` for variables. Node 0 is the constant 0.
    nodes: Vec<(Lit, Lit)>,
    map: HashMap<(Lit, Lit), Lit>,
    sig: Vec<[u64; WORDS]>,
    /// Nodes that may serve as replacement, by the hash of their fixed signature words.
    class: HashMap<u64, Vec<u32>>,
    next_word: usize,
    r: Rng,
    pub merging: bool,
    /// (SAT calls, nodes merged, candidates told apart, undecided)
    pub effort: (u64, u64, u64, u64),
    given_up: u64,
}

impl Aig {
    pub fn new() -> Aig {
        let mut g = Aig {
            nodes: vec![(VAR, VAR)],
            map: HashMap::new(),
            sig: vec![[0; WORDS]],
            class: HashMap::new(),
            next_word: 0,
            r: Rng::new(99),
            merging: false,
            effort: (0, 0, 0, 0),
            given_up: 0,
        };
        g.register(0);
        g
    }
    pub fn len(&self) -> usize {
        self.nodes.len()
    }

    pub fn var(&mut self) -> Lit {
        let mut s = [0; WORDS];
        for x in &mut s {
            // Uniform words, and some where the variable is mostly 0 or mostly 1.
            let (a, b, c) = (self.r.next(), self.r.next(), self.r.next());
            *x = match self.r.below(4) {
                0 => a & b & c,
                1 => a | b | c,
                _ => a,
            };
        }
        self.nodes.push((VAR, VAR));
        self.sig.push(s);
        let n = self.nodes.len() as u32 - 1;
        self.register(n);
        n * 2
    }
    pub fn is_var(&self, n: u32) -> bool {
        n != 0 && self.nodes[n as usize].0 == VAR
    }

    fn ands(&self, l: Lit) -> Option<(Lit, Lit)> {
        Some(self.nodes[(l >> 1) as usize]).filter(|x| x.0 != VAR)
    }

    pub fn and(&mut self, a: Lit, b: Lit) -> Lit {
        let (mut a, mut b) = (a.min(b), a.max(b));
        if a == FALSE || a == b ^ 1 {
            return FALSE;
        }
        if a == TRUE || a == b {
            return b;
        }
        // One operand inside the other.
        for (x, y) in [(a, b), (b, a)] {
            if let Some((p, q)) = self.ands(y) {
                if y & 1 == 0 {
                    // x & (p & q)
                    if x == p || x == q {
                        return y;
                    }
                    if x == p ^ 1 || x == q ^ 1 {
                        return FALSE;
                    }
                } else {
                    // x & !(p & q)
                    if x == p ^ 1 || x == q ^ 1 {
                        return x;
                    }
                    if x == p {
                        return self.and(x, q ^ 1);
                    }
                    if x == q {
                        return self.and(x, p ^ 1);
                    }
                }
            }
        }
        // !(x & y) & !(!x & !y) is x ^ y: build it from operands without complement.
        let mut flip = 0;
        if a & 1 != 0 && b & 1 != 0 {
            if let (Some((p, q)), Some((r, s))) = (self.ands(a), self.ands(b)) {
                if (p ^ 1 == r && q ^ 1 == s) || (p ^ 1 == s && q ^ 1 == r) {
                    flip = (p ^ q) & 1;
                    let (p, q) = (p & !1, q & !1);
                    let (x, y) = (self.node(p, q), self.node(p | 1, q | 1));
                    (a, b) = ((x ^ 1).min(y ^ 1), (x ^ 1).max(y ^ 1));
                }
            }
        }
        self.node(a, b) ^ flip
    }

    fn node(&mut self, a: Lit, b: Lit) -> Lit {
        let (a, b) = (a.min(b), a.max(b));
        if let Some(&l) = self.map.get(&(a, b)) {
            return l;
        }
        let mut s = [0; WORDS];
        for (i, x) in s.iter_mut().enumerate() {
            *x = self.word(a, i) & self.word(b, i);
        }
        self.nodes.push((a, b));
        self.sig.push(s);
        let n = self.nodes.len() as u32 - 1;
        let l = if self.merging { self.merge(n) } else { None };
        if l.is_none() {
            self.register(n);
        }
        let l = l.unwrap_or(n * 2);
        self.map.insert((a, b), l);
        l
    }

    fn word(&self, l: Lit, i: usize) -> u64 {
        self.sig[(l >> 1) as usize][i] ^ (l as u64 & 1).wrapping_neg()
    }

    /// Hash of the fixed words, equal for complements.
    fn hash(&self, n: u32) -> u64 {
        let s = &self.sig[n as usize];
        let flip = (s[0] & 1).wrapping_neg();
        s[..FIXED].iter().fold(0, |h: u64, x| (h ^ x ^ flip).wrapping_mul(0x9e37_79b9_7f4a_7c15).rotate_left(29))
    }
    fn register(&mut self, n: u32) {
        let h = self.hash(n);
        self.class.entry(h).or_default().push(n);
    }

    fn merge(&mut self, n: u32) -> Option<Lit> {
        let h = self.hash(n);
        let mut tried = 0;
        let mut i = 0;
        while let Some(&m) = self.class.get(&h).and_then(|c| c.get(i)) {
            i += 1;
            let flip = ((self.sig[n as usize][0] ^ self.sig[m as usize][0]) & 1) as u32;
            let l = m * 2 | flip;
            if (0..WORDS).any(|w| self.sig[n as usize][w] != self.word(l, w)) {
                continue;
            }
            match self.compare(n * 2, l, 300) {
                Verdict::Equal => {
                    self.effort.1 += 1;
                    return Some(l);
                }
                Verdict::Differ(_) => self.effort.2 += 1,
                Verdict::Unknown => self.effort.3 += 1,
            }
            tried += 1;
            if tried == 8 {
                break;
            }
        }
        None
    }

    /// Are two literals equal for all values of the variables?
    pub fn compare(&mut self, a: Lit, b: Lit, max_conflicts: u64) -> Verdict {
        if a == b {
            return Verdict::Equal;
        }
        if a == b ^ 1 {
            return Verdict::Differ(vec![]);
        }
        if self.given_up >= PATIENCE {
            return Verdict::Unknown;
        }
        // First look at the nearest logic only, everything below being free: enough for most proofs.
        for size in [150, 1500, usize::MAX] {
            self.effort.0 += 1;
            let (vars, whole, answer) = self.window(a, b, size, max_conflicts);
            match answer {
                Answer::Unsat => return Verdict::Equal,
                Answer::Unknown if whole => break,
                Answer::Sat(v) if whole => {
                    let model: Vec<(u32, bool)> = vars.iter().zip(v).filter(|(n, _)| self.is_var(**n)).map(|(n, x)| (*n, x)).collect();
                    self.learn(&model);
                    return Verdict::Differ(model);
                }
                _ => {}
            }
        }
        self.given_up += 1;
        Verdict::Unknown
    }

    /// Asks for `a != b` over the `size` topmost nodes of their cones. Returns the nodes of the problem's
    /// variables and whether the cones were complete.
    fn window(&self, a: Lit, b: Lit, size: usize, max_conflicts: u64) -> (Vec<u32>, bool, Answer) {
        let mut index: HashMap<u32, u32> = HashMap::new();
        let mut vars: Vec<u32> = vec![];
        let mut heap = BinaryHeap::new();
        let mut inside = vec![];
        for l in [a, b] {
            index.entry(l >> 1).or_insert_with(|| {
                vars.push(l >> 1);
                heap.push(l >> 1);
                vars.len() as u32 - 1
            });
        }
        while let Some(n) = heap.pop() {
            if inside.len() >= size {
                heap.push(n);
                break;
            }
            if n != 0 && self.is_var(n) {
                continue;
            }
            inside.push(n);
            for l in self.ands(n * 2).into_iter().flat_map(|(p, q)| [p, q]) {
                index.entry(l >> 1).or_insert_with(|| {
                    vars.push(l >> 1);
                    heap.push(l >> 1);
                    vars.len() as u32 - 1
                });
            }
        }
        let whole = heap.iter().all(|&n| self.is_var(n));
        let lit = |l: Lit| index[&(l >> 1)] * 2 | l & 1;
        let mut s = Solver::new(vars.len());
        for &n in &inside {
            let x = index[&n] * 2;
            match self.ands(n * 2) {
                None => s.clause(&[x | 1]),
                Some((p, q)) => {
                    let (p, q) = (lit(p), lit(q));
                    s.clause(&[x | 1, p]);
                    s.clause(&[x | 1, q]);
                    s.clause(&[x, p ^ 1, q ^ 1]);
                }
            }
        }
        let (x, y) = (lit(a), lit(b));
        s.clause(&[x, y]);
        s.clause(&[x ^ 1, y ^ 1]);
        (vars, whole, s.solve(max_conflicts))
    }

    /// Adds a pattern, and close relatives of it, to all signatures.
    fn learn(&mut self, model: &[(u32, bool)]) {
        let i = FIXED + self.next_word % (WORDS - FIXED);
        self.next_word += 1;
        for &(n, v) in model {
            // Bit 0 is the pattern itself; elsewhere one variable in eight is flipped.
            let flips = self.r.next() & self.r.next() & self.r.next() & !1;
            self.sig[n as usize][i] = (v as u64).wrapping_neg() ^ flips;
        }
        for n in 1..self.nodes.len() {
            let (a, b) = self.nodes[n];
            if a != VAR {
                self.sig[n][i] = self.word(a, i) & self.word(b, i);
            }
        }
    }

    /// Value of a literal for given variables; those not listed are 0.
    pub fn eval(&self, l: Lit, model: &HashMap<u32, bool>) -> bool {
        let mut memo: HashMap<u32, bool> = HashMap::new();
        let mut stack = vec![l >> 1];
        while let Some(&n) = stack.last() {
            if memo.contains_key(&n) {
                stack.pop();
                continue;
            }
            let v = match self.ands(n * 2) {
                None => n != 0 && model.get(&n).copied().unwrap_or(false),
                Some((p, q)) => match (memo.get(&(p >> 1)), memo.get(&(q >> 1))) {
                    (Some(x), Some(y)) => (*x != (p & 1 != 0)) && (*y != (q & 1 != 0)),
                    _ => {
                        stack.extend([p >> 1, q >> 1]);
                        continue;
                    }
                },
            };
            memo.insert(n, v);
            stack.pop();
        }
        memo[&(l >> 1)] != (l & 1 != 0)
    }

    // ---- derived gates ----

    pub fn or(&mut self, a: Lit, b: Lit) -> Lit {
        self.and(a ^ 1, b ^ 1) ^ 1
    }
    pub fn xor(&mut self, a: Lit, b: Lit) -> Lit {
        let (p, q) = (self.and(a, b), self.and(a ^ 1, b ^ 1));
        self.and(p ^ 1, q ^ 1)
    }
    pub fn mux(&mut self, c: Lit, t: Lit, f: Lit) -> Lit {
        let (p, q) = (self.and(c, t), self.and(c ^ 1, f));
        self.or(p, q)
    }
}
