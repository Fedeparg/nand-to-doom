//! Turns elaborated signals and drivers into a flat `Design`: checks that everything is driven,
//! replaces signal references by their drivers and finds combinational loops.

use crate::design::*;
use crate::diag::{Diag, Span};
use crate::elab::Elab;
use crate::ir::{Graph, Node, Op};
use crate::types::Ty;
use std::collections::HashMap;

const NONE: Node = Node::MAX;

struct Resolver<'a> {
    e: &'a Elab,
    g: Graph,
    /// New node of every old node.
    memo: Vec<Node>,
    /// State or input leaves of a signal: (lo, w, node).
    leaves: Vec<Vec<(u32, u32, Node)>>,
}

/// Scalar parts of a type, at most 64 bits each.
fn split_leaves(ty: &Ty) -> Vec<(u32, u32)> {
    let mut v = vec![];
    ty.leaves(0, &mut |lo, w| (0..w).step_by(64).for_each(|o| v.push((lo + o, (w - o).min(64)))));
    v
}

pub fn resolve(mut e: Elab, top: &str) -> Result<(Design, Vec<Diag>), Vec<Diag>> {
    if e.has_errors() {
        return Err(e.diags);
    }
    check_driven(&mut e);
    if e.has_errors() {
        return Err(e.diags);
    }
    let mut r = Resolver { memo: vec![NONE; e.g.len()], g: Graph::default(), leaves: vec![vec![]; e.sigs.len()], e: &e };
    let mut d = Design { top: top.into(), ..Design::default() };
    // State and inputs first: they are the sources of the graph.
    for (i, s) in e.sigs.iter().enumerate() {
        if !matches!(s.kind, SigKind::Reg | SigKind::Input) {
            continue;
        }
        for (lo, w) in split_leaves(&s.ty) {
            let at = Leaf { sig: i as u32, lo, w };
            let n = if s.kind == SigKind::Reg {
                let reset = s.reset.as_ref().map(|b| b.slice(lo, w));
                d.regs.push(RegLeaf { at, next: NONE, reset });
                r.g.raw(Op::Reg(d.regs.len() as u32 - 1), w)
            } else {
                d.inputs.push(at);
                r.g.raw(Op::Input(d.inputs.len() as u32 - 1), w)
            };
            r.leaves[i].push((lo, w, n));
        }
    }
    let run = |r: &mut Resolver, d: &mut Design| -> Result<(), Diag> {
        for i in 0..d.regs.len() {
            let Leaf { sig, lo, w } = d.regs[i].at;
            d.regs[i].next = r.driven(sig, lo, w)?;
        }
        for m in &e.mems {
            let mut writes = vec![];
            for p in &m.writes {
                let mut parts = vec![];
                for x in &p.parts {
                    let (en, data) = (r.node(x.en)?, r.node(x.data)?);
                    if r.g.as_const(en).is_some_and(|b| b.is_zero()) {
                        continue;
                    }
                    parts.push(WritePart { lo: x.lo, en, data });
                }
                writes.push(WritePort { addr: r.node(p.addr)?, parts });
            }
            writes.retain(|w: &WritePort| !w.parts.is_empty());
            d.mems.push(Memory { name: m.name.clone(), ty: m.ty.clone(), width: m.ty.width(), depth: m.depth, init: m.init.clone(), writes });
        }
        for a in &e.asserts {
            let fail = r.node(a.fail)?;
            if !r.g.as_const(fail).is_some_and(|b| b.is_zero()) {
                d.asserts.push(Assertion { fail, msg: a.msg.clone() });
            }
        }
        for (i, s) in e.sigs.iter().enumerate() {
            let node = r.value(i as u32, 0, s.ty.width())?;
            d.signals.push(Signal { name: s.name.clone(), ty: s.ty.clone(), kind: s.kind, node });
        }
        Ok(())
    };
    if let Err(x) = run(&mut r, &mut d) {
        return Err(e.diags.into_iter().chain([x]).collect());
    }
    d.g = r.g;
    // Different scopes may declare the same name: the second `x` is known as `x'2` outside, and so on.
    let mut names = HashMap::new();
    let mut add = |name: &mut String, x: NameRef| {
        let first = name.clone();
        let mut n = 1;
        while names.contains_key(name) {
            n += 1;
            *name = format!("{first}'{n}");
        }
        names.insert(name.clone(), x);
    };
    for i in 0..d.signals.len() {
        // An `out reg` of the top module makes two signals: a register, and an output that always equals it.
        // The name stands for the register.
        if d.signals[i].kind == SigKind::Output && i > 0 && e.sigs[i - 1].kind == SigKind::Reg && e.sigs[i - 1].name == e.sigs[i].name {
            d.signals[i].name = d.signals[i - 1].name.clone();
            continue;
        }
        add(&mut d.signals[i].name, NameRef::Sig(i as u32));
    }
    d.mems.iter_mut().enumerate().for_each(|(i, m)| add(&mut m.name, NameRef::Mem(i as u32)));
    d.names = names;
    Ok((d, e.diags))
}

fn check_driven(e: &mut Elab) {
    let mut found = vec![];
    for s in &e.sigs {
        match s.kind {
            SigKind::Input => continue,
            SigKind::Reg => {
                if s.drivers.is_empty() {
                    found.push(Diag::warning(s.span, format!("register `{}` is never assigned", s.name)));
                }
                continue;
            }
            _ => {}
        }
        let mut at = 0;
        let end = s.ty.width();
        let gap = s.drivers.values().map(|d| (d.lo, d.lo + d.w)).chain([(end, end)]).find_map(|(lo, hi)| {
            let g = (at < lo).then_some((at, lo - at));
            at = hi;
            g
        });
        if let Some((lo, w)) = gap {
            let d = Diag::error(s.span, format!("`{}{}` is never driven", s.name, s.ty.describe(lo, w)));
            found.push(d);
        }
    }
    e.diags.extend(found);
}

impl Resolver<'_> {
    /// Value of bits of a signal as seen by readers.
    fn value(&mut self, s: u32, lo: u32, w: u32) -> Result<Node, Diag> {
        if !self.leaves[s as usize].is_empty() {
            return Ok(self.from_leaves(s, lo, w));
        }
        self.driven(s, lo, w)
    }

    fn from_leaves(&mut self, s: u32, lo: u32, w: u32) -> Node {
        let ls = &self.leaves[s as usize];
        let a = ls.partition_point(|l| l.0 + l.1 <= lo);
        let mut parts = vec![];
        for &(l, lw, n) in ls[a..].iter().take_while(|l| l.0 < lo + w) {
            let (x, y) = (l.max(lo), (l + lw).min(lo + w));
            parts.push(self.g.slice(n, x - l, y - x));
        }
        self.g.concat(&parts)
    }

    /// Value of the drivers of bits of a signal; undriven register bits hold.
    fn driven(&mut self, s: u32, lo: u32, w: u32) -> Result<Node, Diag> {
        for (_, _, n) in self.overlaps(s, lo, w) {
            self.node(n)?;
        }
        Ok(self.join(s, lo, w))
    }

    /// Drivers that touch the range, as (lo, w, old node).
    fn overlaps(&self, s: u32, lo: u32, w: u32) -> Vec<(u32, u32, Node)> {
        let ds = &self.e.sigs[s as usize].drivers;
        let first = ds.range(..=lo).next_back().map_or(lo, |(l, _)| *l);
        ds.range(first..lo + w).map(|(_, d)| (d.lo, d.w, d.node)).filter(|d| d.0 + d.1 > lo).collect()
    }

    /// Concatenates already resolved drivers.
    fn join(&mut self, s: u32, lo: u32, w: u32) -> Node {
        let mut at = lo;
        let mut parts = vec![];
        for (dl, dw, n) in self.overlaps(s, lo, w) {
            if dl > at {
                parts.push(self.from_leaves(s, at, dl - at));
                at = dl;
            }
            let end = (dl + dw).min(lo + w);
            parts.push(self.g.slice(self.memo[n as usize], at - dl, end - at));
            at = end;
        }
        if at < lo + w {
            parts.push(self.from_leaves(s, at, lo + w - at));
        }
        self.g.concat(&parts)
    }

    fn is_wire(&self, s: u32) -> bool {
        self.leaves[s as usize].is_empty()
    }

    /// Resolves an old node, depth first without recursion.
    fn node(&mut self, root: Node) -> Result<Node, Diag> {
        if self.memo[root as usize] != NONE {
            return Ok(self.memo[root as usize]);
        }
        let mut stack: Vec<(Node, Vec<Node>)> = vec![(root, self.children(root))];
        let mut open: HashMap<Node, usize> = HashMap::from([(root, 0)]);
        while let Some((n, kids)) = stack.last_mut() {
            let n = *n;
            match kids.pop() {
                Some(k) if self.memo[k as usize] != NONE => {}
                Some(k) => {
                    if let Some(&at) = open.get(&k) {
                        let path: Vec<Node> = stack[at..].iter().map(|x| x.0).collect();
                        return Err(self.loop_error(&path));
                    }
                    open.insert(k, stack.len());
                    let c = self.children(k);
                    stack.push((k, c));
                }
                None => {
                    self.memo[n as usize] = self.rebuild(n);
                    open.remove(&n);
                    stack.pop();
                }
            }
        }
        Ok(self.memo[root as usize])
    }

    fn children(&self, n: Node) -> Vec<Node> {
        if let Op::Sig(s, lo) = *self.e.g.op(n) {
            return if self.is_wire(s) { self.overlaps(s, lo, self.e.g.width(n)).iter().map(|d| d.2).collect() } else { vec![] };
        }
        let mut v = vec![];
        self.e.g.op(n).children(|c| v.push(c));
        v
    }

    fn rebuild(&mut self, n: Node) -> Node {
        let e = self.e;
        match *e.g.op(n) {
            Op::Sig(s, lo) => {
                let w = e.g.width(n);
                if self.is_wire(s) { self.join(s, lo, w) } else { self.from_leaves(s, lo, w) }
            }
            _ => self.g.copy(&e.g, n, |x| self.memo[x as usize]),
        }
    }

    fn loop_error(&self, path: &[Node]) -> Diag {
        let mut names: Vec<(String, Span)> = vec![];
        for &n in path {
            if let Op::Sig(s, lo) = *self.e.g.op(n) {
                let sig = &self.e.sigs[s as usize];
                let name = format!("{}{}", sig.name, sig.ty.describe(lo, self.e.g.width(n)));
                let span = sig.drivers.range(..=lo).next_back().map_or(sig.span, |(_, d)| d.span);
                if names.last().map(|x| &x.0) != Some(&name) {
                    names.push((name, span));
                }
            }
        }
        let list: Vec<_> = names.iter().map(|x| format!("`{}`", x.0)).collect();
        let mut d = Diag::error(names.first().map_or(Span::default(), |x| x.1), format!("combinational loop through {}", list.join(", ")));
        for (n, s) in names.iter().take(8) {
            d = d.note(Some(*s), format!("`{n}` is assigned here"));
        }
        d.note(None, "each signal in the list depends on the next one, and the last on the first; use a register, or a `var` for running values in a block")
    }
}
