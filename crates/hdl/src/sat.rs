//! A small satisfiability solver for `aig`: clause learning, two watched literals, activity-based decisions,
//! restarts. Problems are small and short-lived, so learned clauses are never deleted.

/// Variable `v` as literal `2v`, its negation as `2v + 1`.
pub type Lit = u32;

pub enum Answer {
    /// Value of every variable.
    Sat(Vec<bool>),
    Unsat,
    /// Gave up after the given number of conflicts.
    Unknown,
}

const UNSET: u8 = 2;
const NO: u32 = u32::MAX;

pub struct Solver {
    clauses: Vec<Vec<Lit>>,
    /// Clauses watching each literal; visited when it becomes false.
    watch: Vec<Vec<u32>>,
    /// 0 false, 1 true, by literal.
    val: Vec<u8>,
    phase: Vec<bool>,
    level: Vec<u32>,
    reason: Vec<u32>,
    trail: Vec<Lit>,
    marks: Vec<usize>,
    head: usize,
    activity: Vec<f64>,
    bump: f64,
    /// Binary max-heap of variables by activity, and the position of each variable in it.
    heap: Vec<u32>,
    at: Vec<u32>,
    contradiction: bool,
}

impl Solver {
    pub fn new(vars: usize) -> Solver {
        Solver {
            clauses: vec![],
            watch: vec![vec![]; vars * 2],
            val: vec![UNSET; vars * 2],
            phase: vec![false; vars],
            level: vec![0; vars],
            reason: vec![NO; vars],
            trail: vec![],
            marks: vec![],
            head: 0,
            activity: vec![0.0; vars],
            bump: 1.0,
            heap: (0..vars as u32).collect(),
            at: (0..vars as u32).collect(),
            contradiction: false,
        }
    }

    /// Only before `solve`. Literals of one clause must be of different variables.
    pub fn clause(&mut self, c: &[Lit]) {
        match c {
            [] => self.contradiction = true,
            [l] => match self.val[*l as usize] {
                UNSET => self.assign(*l, NO),
                v => self.contradiction |= v == 0,
            },
            _ => self.attach(c.to_vec()),
        }
    }

    fn attach(&mut self, c: Vec<Lit>) {
        let i = self.clauses.len() as u32;
        self.watch[c[0] as usize].push(i);
        self.watch[c[1] as usize].push(i);
        self.clauses.push(c);
    }

    fn assign(&mut self, l: Lit, why: u32) {
        let v = (l >> 1) as usize;
        self.val[l as usize] = 1;
        self.val[(l ^ 1) as usize] = 0;
        self.phase[v] = l & 1 == 0;
        self.level[v] = self.marks.len() as u32;
        self.reason[v] = why;
        self.trail.push(l);
    }

    /// Returns a violated clause, if any.
    fn propagate(&mut self) -> Option<u32> {
        while self.head < self.trail.len() {
            let f = self.trail[self.head] ^ 1;
            self.head += 1;
            let mut ws = std::mem::take(&mut self.watch[f as usize]);
            let (mut i, mut keep) = (0, 0);
            let mut bad = None;
            'next: while i < ws.len() {
                let ci = ws[i];
                i += 1;
                let c = &mut self.clauses[ci as usize];
                if c[0] == f {
                    c.swap(0, 1);
                }
                let first = c[0];
                if self.val[first as usize] != 1 {
                    for k in 2..c.len() {
                        if self.val[c[k] as usize] != 0 {
                            c.swap(1, k);
                            self.watch[c[1] as usize].push(ci);
                            continue 'next;
                        }
                    }
                }
                ws[keep] = ci;
                keep += 1;
                match self.val[first as usize] {
                    1 => {}
                    0 => {
                        bad = Some(ci);
                        break;
                    }
                    _ => self.assign(first, ci),
                }
            }
            while i < ws.len() {
                ws[keep] = ws[i];
                keep += 1;
                i += 1;
            }
            ws.truncate(keep);
            self.watch[f as usize] = ws;
            if bad.is_some() {
                return bad;
            }
        }
        None
    }

    fn undo(&mut self, level: usize) {
        if self.marks.len() <= level {
            return;
        }
        let from = self.marks[level];
        for l in self.trail.split_off(from) {
            self.val[l as usize] = UNSET;
            self.val[(l ^ 1) as usize] = UNSET;
            self.insert(l >> 1);
        }
        self.marks.truncate(level);
        self.head = from;
    }

    /// Learned clause (its first literal is the one to assert) and the level to return to.
    fn analyse(&mut self, mut ci: u32, seen: &mut [bool]) -> (Vec<Lit>, usize) {
        let now = self.marks.len() as u32;
        let mut out = vec![0];
        let mut open = 0;
        let mut i = self.trail.len();
        let mut l = NO;
        loop {
            for k in 0..self.clauses[ci as usize].len() {
                let q = self.clauses[ci as usize][k];
                let v = (q >> 1) as usize;
                if q == l || seen[v] || self.level[v] == 0 {
                    continue;
                }
                seen[v] = true;
                self.touch(v as u32);
                if self.level[v] == now {
                    open += 1;
                } else {
                    out.push(q);
                }
            }
            loop {
                i -= 1;
                if seen[(self.trail[i] >> 1) as usize] {
                    break;
                }
            }
            l = self.trail[i];
            seen[(l >> 1) as usize] = false;
            open -= 1;
            if open == 0 {
                break;
            }
            ci = self.reason[(l >> 1) as usize];
        }
        out[0] = l ^ 1;
        let mut back = 0;
        for k in 1..out.len() {
            seen[(out[k] >> 1) as usize] = false;
            let lv = self.level[(out[k] >> 1) as usize];
            if lv > back {
                back = lv;
                out.swap(1, k);
            }
        }
        // The swaps may have moved a literal over one not yet cleared.
        out.iter().for_each(|q| seen[(q >> 1) as usize] = false);
        (out, back as usize)
    }

    pub fn solve(mut self, max_conflicts: u64) -> Answer {
        if self.contradiction || self.propagate().is_some() {
            return Answer::Unsat;
        }
        let mut seen = vec![false; self.phase.len()];
        let (mut conflicts, mut until, mut run) = (0, 100, 100.0);
        loop {
            if let Some(ci) = self.propagate() {
                if self.marks.is_empty() {
                    return Answer::Unsat;
                }
                conflicts += 1;
                if conflicts > max_conflicts {
                    return Answer::Unknown;
                }
                let (c, back) = self.analyse(ci, &mut seen);
                self.undo(back);
                let l = c[0];
                if c.len() == 1 {
                    self.assign(l, NO);
                } else {
                    self.attach(c);
                    self.assign(l, self.clauses.len() as u32 - 1);
                }
                self.bump *= 1.05;
                continue;
            }
            if conflicts >= until {
                run *= 1.3;
                until += run as u64;
                self.undo(0);
                continue;
            }
            let v = loop {
                match self.pop() {
                    Some(v) if self.val[v as usize * 2] == UNSET => break v,
                    Some(_) => {}
                    None => return Answer::Sat((0..self.phase.len()).map(|v| self.val[v * 2] == 1).collect()),
                }
            };
            self.marks.push(self.trail.len());
            self.assign(v * 2 + !self.phase[v as usize] as u32, NO);
        }
    }

    // ---- decision order ----

    fn touch(&mut self, v: u32) {
        self.activity[v as usize] += self.bump;
        if self.activity[v as usize] > 1e100 {
            self.activity.iter_mut().for_each(|a| *a *= 1e-100);
            self.bump *= 1e-100;
        }
        if self.at[v as usize] != NO {
            self.up(self.at[v as usize] as usize);
        }
    }
    fn insert(&mut self, v: u32) {
        if self.at[v as usize] == NO {
            self.at[v as usize] = self.heap.len() as u32;
            self.heap.push(v);
            self.up(self.heap.len() - 1);
        }
    }
    fn swap(&mut self, a: usize, b: usize) {
        self.heap.swap(a, b);
        self.at[self.heap[a] as usize] = a as u32;
        self.at[self.heap[b] as usize] = b as u32;
    }
    fn above(&self, a: usize, b: usize) -> bool {
        self.activity[self.heap[a] as usize] > self.activity[self.heap[b] as usize]
    }
    fn up(&mut self, mut i: usize) {
        while i > 0 && self.above(i, (i - 1) / 2) {
            self.swap(i, (i - 1) / 2);
            i = (i - 1) / 2;
        }
    }
    fn pop(&mut self) -> Option<u32> {
        let n = self.heap.len().checked_sub(1)?;
        self.swap(0, n);
        let v = self.heap.pop()?;
        self.at[v as usize] = NO;
        let mut i = 0;
        loop {
            let mut k = i;
            for c in [2 * i + 1, 2 * i + 2] {
                if c < n && self.above(c, k) {
                    k = c;
                }
            }
            if k == i {
                return Some(v);
            }
            self.swap(i, k);
            i = k;
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::rng::Rng;

    /// Random problems around the hard ratio of clauses to variables, against trying every assignment.
    #[test]
    fn agrees_with_enumeration() {
        let mut r = Rng::new(7);
        let mut count = [0; 2];
        for _ in 0..3000 {
            let n = 3 + r.below(10) as usize;
            let m = (n as f64 * (3.0 + r.below(30) as f64 / 10.0)) as usize;
            let mut cs: Vec<Vec<Lit>> = vec![];
            for _ in 0..m {
                let mut vars: Vec<u32> = (0..n as u32).collect();
                let k = (1 + r.below(4) as usize).max(2 + r.below(2) as usize).min(n);
                (0..k).for_each(|i| vars.swap(i, i + r.below((n - i) as u64) as usize));
                cs.push(vars[..k].iter().map(|v| v * 2 + r.below(2) as u32).collect());
            }
            let ok = |x: &dyn Fn(u32) -> bool| cs.iter().all(|c| c.iter().any(|l| x(l >> 1) != (l & 1 != 0)));
            let possible = (0..1u32 << n).any(|a| ok(&|v| a >> v & 1 != 0));
            let mut s = Solver::new(n);
            cs.iter().for_each(|c| s.clause(c));
            match s.solve(u64::MAX) {
                Answer::Sat(a) => assert!(possible && ok(&|v| a[v as usize])),
                Answer::Unsat => assert!(!possible),
                Answer::Unknown => unreachable!(),
            }
            count[possible as usize] += 1;
        }
        assert!(count[0] > 300 && count[1] > 300, "{count:?}");
    }

    /// n + 1 pigeons do not fit in n holes: needs real search.
    #[test]
    fn pigeons() {
        let n = 6;
        let x = |p: u32, h: u32| (p * n + h) * 2;
        let mut s = Solver::new(((n + 1) * n) as usize);
        for p in 0..=n {
            s.clause(&(0..n).map(|h| x(p, h)).collect::<Vec<_>>());
            for q in 0..p {
                (0..n).for_each(|h| s.clause(&[x(p, h) + 1, x(q, h) + 1]));
            }
        }
        assert!(matches!(s.solve(u64::MAX), Answer::Unsat));
    }
}
