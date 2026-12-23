//! Elaboration, part 2: symbolic execution of statements.
//!
//! Every assignable target maps to a list of adjacent pieces, each with a symbolic value. Branches run
//! in their own layer and are merged with multiplexers, so a block ends up as one expression per piece.

use crate::ast::*;
use crate::bits::Bits;
use crate::design::{SigKind, WritePart, WritePort};
use crate::diag::{Diag, Span};
use crate::elab::*;
use crate::elab_match::Selected;
use crate::ir::{Node, Op};
use crate::types::{Ty, BIT};
use std::collections::BTreeSet;
use std::rc::Rc;

/// One step of the path from a target to the assigned part.
pub(crate) enum Step {
    Range { lo: u32, w: u32 },
    /// Element `idx` of `n`, each `ew` bits.
    Elem { idx: Node, n: u32, ew: u32 },
    /// `w` bits from bit `base`.
    Part { base: Node, w: u32 },
}

pub(crate) enum PlaceBase {
    Tgt(Tgt),
    Mem(u32, Node),
}

pub(crate) struct Place {
    pub base: PlaceBase,
    pub steps: Vec<Step>,
    pub ty: Ty,
}

impl Place {
    /// Target and bit offset, if every index is compile-time.
    pub fn as_static(&self) -> Option<(Tgt, u32)> {
        let PlaceBase::Tgt(t) = self.base else { return None };
        let mut lo = 0;
        for s in &self.steps {
            let Step::Range { lo: l, .. } = s else { return None };
            lo += l;
        }
        Some((t, lo))
    }
}

pub(crate) enum Cond {
    Static(bool),
    Dyn(Node),
}
pub(crate) enum Index {
    Static(u32),
    Dyn(Node),
}

impl Elab {
    fn tgt_ty(&self, cx: &Cx, t: Tgt) -> Ty {
        match t {
            Tgt::Sig(s) => self.sigs[s as usize].ty.clone(),
            Tgt::Var(v) => cx.vars[v as usize].ty.clone(),
        }
    }

    fn pieces(&self, cx: &Cx, t: Tgt) -> Vec<Piece> {
        match cx.layers.iter().rev().find_map(|l| l.get(&t)) {
            Some(p) => p.clone(),
            None => vec![Piece { lo: 0, w: self.tgt_ty(cx, t).width(), v: PV::Never }],
        }
    }

    fn write(&mut self, cx: &mut Cx, t: Tgt, lo: u32, w: u32, v: PV) {
        let mut p = match cx.layers.last_mut().and_then(|l| l.remove(&t)) {
            Some(p) => p,
            None => self.pieces(cx, t),
        };
        self.split(&mut p, lo);
        self.split(&mut p, lo + w);
        let a = p.partition_point(|x| x.lo < lo);
        let b = p.partition_point(|x| x.lo < lo + w);
        p.splice(a..b, [Piece { lo, w, v }]);
        if let Some(l) = cx.layers.last_mut() {
            l.insert(t, p);
        }
    }

    /// Makes `at` a piece boundary.
    fn split(&mut self, p: &mut Vec<Piece>, at: u32) {
        let i = p.partition_point(|x| x.lo + x.w <= at);
        if i >= p.len() || p[i].lo == at {
            return;
        }
        let Piece { lo, w, v } = p[i].clone();
        let (w0, w1) = (at - lo, lo + w - at);
        let (a, b) = match v {
            PV::Node(n) => (PV::Node(self.g.slice(n, 0, w0)), PV::Node(self.g.slice(n, w0, w1))),
            o => (o.clone(), o),
        };
        p.splice(i..=i, [Piece { lo, w: w0, v: a }, Piece { lo: at, w: w1, v: b }]);
    }

    /// What an unassigned piece means: registers hold, anything else is an error.
    fn hold(&mut self, t: Tgt, lo: u32, w: u32) -> Option<Node> {
        match t {
            Tgt::Sig(s) if self.sigs[s as usize].kind == SigKind::Reg => Some(self.g.raw(Op::Sig(s, lo), w)),
            _ => None,
        }
    }

    /// Merges the effects of two branches, `cond ? t : e`. `tn`/`en` explain a value missing in that branch.
    fn merge(&mut self, cx: &Cx, cond: Node, t: Layer, e: Layer, tn: &Why, en: &Why) -> Layer {
        let mut out = Layer::new();
        let keys: BTreeSet<Tgt> = t.keys().chain(e.keys()).copied().collect();
        for k in keys {
            let mut a = t.get(&k).cloned().unwrap_or_else(|| self.pieces(cx, k));
            let mut b = e.get(&k).cloned().unwrap_or_else(|| self.pieces(cx, k));
            for x in b.iter().map(|x| x.lo).collect::<Vec<_>>() {
                self.split(&mut a, x);
            }
            for x in a.iter().map(|x| x.lo).collect::<Vec<_>>() {
                self.split(&mut b, x);
            }
            let mut r = Vec::with_capacity(a.len());
            for (x, y) in a.into_iter().zip(b) {
                let (lo, w) = (x.lo, x.w);
                let v = match (x.v, y.v) {
                    (PV::Never, PV::Never) => PV::Never,
                    (PV::Node(p), PV::Node(q)) => PV::Node(self.g.mux(cond, p, q)),
                    (PV::Partial(p), _) | (_, PV::Partial(p)) => PV::Partial(p),
                    (PV::Never, PV::Node(q)) => match self.hold(k, lo, w) {
                        Some(h) => PV::Node(self.g.mux(cond, h, q)),
                        None => PV::Partial(tn.clone()),
                    },
                    (PV::Node(p), PV::Never) => match self.hold(k, lo, w) {
                        Some(h) => PV::Node(self.g.mux(cond, p, h)),
                        None => PV::Partial(en.clone()),
                    },
                };
                r.push(Piece { lo, w, v });
            }
            out.insert(k, r);
        }
        out
    }

    /// Turns the block's pending assignments into drivers, checking completeness.
    pub(crate) fn finish_block(&mut self, cx: &mut Cx) {
        let layer = cx.layers.pop().unwrap_or_default();
        if cx.failed {
            // Some assignments are unknown; global checks are skipped after errors anyway.
            return;
        }
        for (t, ps) in layer {
            let Tgt::Sig(s) = t else { continue };
            let span = cx.assigned_at.get(&s).copied().unwrap_or(self.sigs[s as usize].span);
            for p in ps {
                let r = match p.v {
                    PV::Never => Ok(()),
                    PV::Node(n) => self.drive(s, p.lo, n, span),
                    PV::Partial(why) => {
                        let sig = &self.sigs[s as usize];
                        let what = format!("{}{}", sig.name, sig.ty.describe(p.lo, p.w));
                        Err(Diag::error(span, format!("`{what}` is not assigned on every path through this `logic` block"))
                            .note(Some(why.0), why.1.clone())
                            .note(None, "assign a default at the top of the block, or cover the missing path (there are no latches)")
                            .into())
                    }
                };
                if let Err(f) = r {
                    self.report(f);
                    break;
                }
            }
        }
    }

    pub(crate) fn scoped_stmts(&mut self, cx: &mut Cx, b: &[Stmt]) {
        cx.scopes.push(Scope::new());
        self.stmts(cx, b);
        cx.scopes.pop();
    }

    pub(crate) fn stmts(&mut self, cx: &mut Cx, b: &[Stmt]) {
        for s in b {
            if let Err(f) = self.stmt(cx, s) {
                self.report(f);
                cx.failed = true;
            }
        }
    }

    /// Runs `b` in a new layer under condition `c` and returns its effects.
    fn branch(&mut self, cx: &mut Cx, c: Node, b: &[Stmt]) -> Layer {
        let path = cx.path;
        cx.path = self.g.and(path, c);
        cx.layers.push(Layer::new());
        self.scoped_stmts(cx, b);
        cx.path = path;
        cx.layers.pop().unwrap_or_default()
    }

    fn stmt(&mut self, cx: &mut Cx, s: &Stmt) -> Res<()> {
        match &s.kind {
            StmtKind::Let { name, ty, value } => {
                let r = self.let_value(cx, ty.as_ref(), value).map(Binding::Value);
                self.declare_or_poison(cx, name, r);
            }
            StmtKind::Var { name, ty, value } => {
                let r = self.var(cx, name, ty, value.as_ref());
                self.declare_or_poison(cx, name, r);
            }
            StmtKind::Assign { place, op, value } => {
                let p = self.place(cx, place, *op)?;
                let n = self.typed(cx, value, &p.ty)?;
                self.assign(cx, p, n, place.span)?;
            }
            StmtKind::If { cond, then, els } => {
                let els = els.as_deref().unwrap_or(&[]);
                match self.condition(cx, cond)? {
                    Cond::Static(c) => self.scoped_stmts(cx, if c { then } else { els }),
                    Cond::Dyn(c) => {
                        let t = self.branch(cx, c, then);
                        let nc = self.g.not(c);
                        let e = self.branch(cx, nc, els);
                        let why = |x: bool| Rc::new((cond.span, format!("not assigned when this condition is {x}")));
                        let l = self.merge(cx, c, t, e, &why(true), &why(false));
                        self.apply(cx, l);
                    }
                }
            }
            StmtKind::Match { scrut, arms } => match self.match_arms(cx, scrut, arms, s.span)? {
                Selected::Static(i) => self.scoped_stmts(cx, &arms[i].body),
                Selected::Dyn(hits) => {
                    let why = |i: usize| Rc::new((arms[i].span, "not assigned in this arm".to_string()));
                    let mut results = vec![];
                    let mut rest = self.g.lit(1, 1);
                    for &(i, hit) in &hits {
                        let c = self.g.and(rest, hit);
                        results.push((i, hit, self.branch(cx, c, &arms[i].body)));
                        let nh = self.g.not(hit);
                        rest = self.g.and(rest, nh);
                    }
                    let Some((i, _, mut acc)) = results.pop() else { return Ok(()) };
                    let mut acc_why = why(i);
                    while let Some((i, hit, l)) = results.pop() {
                        let w = why(i);
                        acc = self.merge(cx, hit, l, acc, &w, &acc_why);
                        acc_why = w;
                    }
                    self.apply(cx, acc);
                }
            },
            StmtKind::For { range, body } => {
                for i in self.range(cx, range)? {
                    cx.scopes.push(Scope::new());
                    self.declare_or_poison(cx, &range.var, Ok(Binding::Value(Value::Nat(i))));
                    self.scoped_stmts(cx, body);
                    cx.scopes.pop();
                    if cx.failed {
                        break; // one iteration's worth of errors is enough
                    }
                }
            }
            StmtKind::Assert { cond, msg, is_static } => self.assertion(cx, cond, msg, *is_static, s.span)?,
        }
        Ok(())
    }

    /// Applies a branch result on top of the current layer.
    fn apply(&mut self, cx: &mut Cx, l: Layer) {
        if let Some(top) = cx.layers.last_mut() {
            top.extend(l);
        }
    }

    fn var(&mut self, cx: &mut Cx, name: &Name, ty: &TypeExpr, value: Option<&Expr>) -> Res<Binding> {
        let ty = self.ty(cx, ty)?;
        let init = match value {
            Some(v) => PV::Node(self.typed(cx, v, &ty)?),
            None => PV::Never,
        };
        let id = cx.vars.len() as u32;
        let w = ty.width();
        cx.vars.push(VarInfo { name: name.s.clone(), ty, depth: cx.value_depth });
        self.write(cx, Tgt::Var(id), 0, w, init);
        Ok(Binding::Var(id))
    }

    pub(crate) fn let_value(&mut self, cx: &mut Cx, ty: Option<&TypeExpr>, value: &Expr) -> Res<Value> {
        match ty {
            Some(TypeExpr { kind: TypeKind::Nat, .. }) => Ok(Value::Nat(self.nat(cx, value)?)),
            Some(t) => {
                let t = self.ty(cx, t)?;
                Ok(Value::Hw(self.typed(cx, value, &t)?, t))
            }
            None => self.expr(cx, value, None),
        }
    }

    // ---- places ----

    fn sig_place(&mut self, cx: &mut Cx, s: u32, a: Access, op: AssignOp, span: Span) -> Res<Place> {
        let sig = &self.sigs[s as usize];
        match (a, op) {
            (Access::Read(w), _) => return err(span, format!("`{}` is {w} and cannot be assigned here", sig.name)),
            (Access::Drive, AssignOp::Next) => return err(span, format!("`{}` is not a register; assign it with `=`", sig.name)),
            (Access::Next, AssignOp::Drive) => return err(span, format!("`{}` is a register; assign its next value with `<-`", sig.name)),
            _ => {}
        }
        if cx.value_depth > 0 {
            return err(span, "a value block can only assign its own variables");
        }
        cx.assigned_at.insert(s, span);
        Ok(Place { base: PlaceBase::Tgt(Tgt::Sig(s)), steps: vec![], ty: sig.ty.clone() })
    }

    pub(crate) fn place(&mut self, cx: &mut Cx, e: &Expr, op: AssignOp) -> Res<Place> {
        match &e.kind {
            ExprKind::Name(s) => {
                let what = match self.lookup(cx, s) {
                    Some(Binding::Sig(id, a)) => return self.sig_place(cx, id, a, op, e.span),
                    Some(Binding::Var(v)) => {
                        let vi = &cx.vars[v as usize];
                        if op == AssignOp::Next {
                            return err(e.span, format!("`{}` is a variable; assign it with `=`", vi.name));
                        }
                        if vi.depth != cx.value_depth {
                            return err(e.span, "a value block can only assign its own variables");
                        }
                        return Ok(Place { base: PlaceBase::Tgt(Tgt::Var(v)), steps: vec![], ty: vi.ty.clone() });
                    }
                    Some(Binding::Poison) => return Err(Fail::Silent),
                    Some(Binding::Mem(_)) => "a memory; assign one word, `m[addr] <- x`",
                    Some(Binding::Value(_) | Binding::Lazy(_) | Binding::Busy) => "a constant or `let` and cannot be assigned",
                    Some(Binding::Inst(_)) => "an instance; assign one of its inputs",
                    Some(Binding::Bundle(_)) => "a bundle; assign its fields or use `<>`",
                    Some(Binding::Type(_)) => "a type",
                    None if self.top.contains_key(s) => "a top-level item and cannot be assigned",
                    None => return err(e.span, format!("unknown name `{s}`")),
                };
                err(e.span, format!("`{s}` is {what}"))
            }
            ExprKind::Field(b, f) => {
                if let Some((s, a)) = self.port_field(cx, b, f)? {
                    return self.sig_place(cx, s, a, op, e.span);
                }
                let mut p = self.place(cx, b, op)?;
                let Ty::Struct(st) = &p.ty else { return err(f.span, format!("`{}` has no fields", p.ty)) };
                let Some(fd) = st.field(&f.s) else { return err(f.span, format!("`{}` has no field `{}`", p.ty, f.s)) };
                p.steps.push(Step::Range { lo: fd.lo, w: fd.ty.width() });
                p.ty = fd.ty.clone();
                Ok(p)
            }
            ExprKind::Index(b, i) => {
                if let ExprKind::Name(s) = &b.kind {
                    if let Some(Binding::Mem(m)) = self.lookup(cx, s) {
                        return self.mem_place(cx, m, i, op, e.span);
                    }
                }
                let mut p = self.place(cx, b, op)?;
                let (n, et) = match &p.ty {
                    Ty::Array(t, n) => (*n, (**t).clone()),
                    Ty::Bits(w) => (*w, BIT),
                    t => return err(e.span, format!("`{t}` cannot be indexed")),
                };
                let ew = et.width();
                p.steps.push(match self.index(cx, i, n)? {
                    Index::Static(k) => Step::Range { lo: k * ew, w: ew },
                    Index::Dyn(idx) => {
                        bit_select_width(&p.ty, e.span)?;
                        Step::Elem { idx, n, ew }
                    }
                });
                p.ty = et;
                Ok(p)
            }
            ExprKind::Slice(b, hi, lo) => {
                let mut p = self.place(cx, b, op)?;
                let Ty::Bits(w) = p.ty else { return err(e.span, format!("`{}` cannot be sliced", p.ty)) };
                let (lo, n) = self.slice_bounds(cx, hi, lo, w)?;
                p.steps.push(Step::Range { lo, w: n });
                p.ty = Ty::Bits(n);
                Ok(p)
            }
            ExprKind::Part(b, base, n) => {
                let mut p = self.place(cx, b, op)?;
                let Ty::Bits(w) = p.ty else { return err(e.span, format!("`{}` cannot be sliced", p.ty)) };
                let n = self.part_width(cx, n, w)?;
                p.steps.push(match self.part_base(cx, base, n, w)? {
                    Index::Static(lo) => Step::Range { lo, w: n },
                    Index::Dyn(base) => {
                        bit_select_width(&p.ty, e.span)?;
                        Step::Part { base, w: n }
                    }
                });
                p.ty = Ty::Bits(n);
                Ok(p)
            }
            _ => err(e.span, "this cannot be assigned"),
        }
    }

    fn mem_place(&mut self, cx: &mut Cx, m: u32, addr: &Expr, op: AssignOp, span: Span) -> Res<Place> {
        if op == AssignOp::Drive {
            return err(span, "memory writes are clocked; use `<-`");
        }
        if cx.value_depth > 0 {
            return err(span, "a value block can only assign its own variables");
        }
        let Some(block) = cx.block else {
            return err_note(span, "memories are written inside `logic`", "write `logic { m[addr] <- data; }`");
        };
        let mem = &mut self.mems[m as usize];
        match mem.writer {
            Some((b, at)) if b != block => {
                return Err(Diag::error(span, format!("memory `{}` is written from two `logic` blocks", mem.name)).note(Some(at), "also written here").into());
            }
            _ => mem.writer = Some((block, span)),
        }
        let ty = mem.ty.clone();
        let a = self.mem_addr(cx, m, addr)?;
        Ok(Place { base: PlaceBase::Mem(m, a), steps: vec![], ty })
    }

    // ---- assignment ----

    fn assign(&mut self, cx: &mut Cx, p: Place, val: Node, span: Span) -> Res<()> {
        let w = self.g.width(val);
        if let Some((t, lo)) = p.as_static() {
            self.write(cx, t, lo, w, PV::Node(val));
            return Ok(());
        }
        // Static prefix: offset and width of the container that holds the first variable step.
        let stat = p.steps.iter().take_while(|s| matches!(s, Step::Range { .. })).count();
        let (mut lo, mut container) = (0, None);
        for s in &p.steps[..stat] {
            if let Step::Range { lo: l, w } = s {
                lo += l;
                container = Some(*w);
            }
        }
        let t = match p.base {
            PlaceBase::Mem(m, addr) => {
                if stat < p.steps.len() {
                    return err(span, "the part of a memory word being written must be selected by compile-time indices");
                }
                let part = WritePart { lo, en: cx.path, data: val };
                let ws = &mut self.mems[m as usize].writes;
                match ws.last_mut() {
                    Some(w) if w.addr == addr => w.parts.push(part),
                    _ => ws.push(WritePort { addr, parts: vec![part] }),
                }
                return Ok(());
            }
            PlaceBase::Tgt(t) => t,
        };
        let cw = container.unwrap_or_else(|| self.tgt_ty(cx, t).width());
        // Arrays are updated element by element, bit vectors as a whole.
        let (rest, chunks) = match p.steps[stat] {
            Step::Elem { idx, n, ew } if n * ew > 64 || ew > 1 => {
                let v: Vec<_> = (0..n).map(|k| (self.is_index(idx, k), lo + k * ew, ew)).collect();
                (stat + 1, v)
            }
            _ => (stat, vec![(self.g.lit(1, 1), lo, cw)]),
        };
        let missing: Why = Rc::new((span, "only the selected element is assigned here".to_string()));
        for (hit, lo, w) in chunks {
            let v = match self.current(cx, t, lo, w) {
                Ok(cur) => {
                    let new = self.update(cur, &p.steps[rest..], val);
                    PV::Node(self.g.mux(hit, new, cur))
                }
                Err(why) => PV::Partial(why.unwrap_or_else(|| missing.clone())),
            };
            self.write(cx, t, lo, w, v);
        }
        Ok(())
    }

    /// Value assigned so far to a range, holds included. `Err` if some of it is unassigned.
    pub(crate) fn current(&mut self, cx: &Cx, t: Tgt, lo: u32, w: u32) -> Result<Node, Option<Why>> {
        let mut parts = vec![];
        for p in self.pieces(cx, t) {
            let (a, b) = (p.lo.max(lo), (p.lo + p.w).min(lo + w));
            if a >= b {
                continue;
            }
            parts.push(match p.v {
                PV::Node(n) => self.g.slice(n, a - p.lo, b - a),
                PV::Never => self.hold(t, a, b - a).ok_or(None)?,
                PV::Partial(p) => return Err(Some(p)),
            });
        }
        Ok(self.g.concat(&parts))
    }

    /// `idx == k`, for any width of `idx`.
    fn is_index(&mut self, idx: Node, k: u32) -> Node {
        let w = self.g.width(idx);
        if w < 32 && k >> w != 0 {
            return self.g.lit(1, 0);
        }
        let k = self.g.lit(w, k as u64);
        self.g.eq(idx, k)
    }

    /// `cur` with the part selected by `steps` replaced by `val`.
    fn update(&mut self, cur: Node, steps: &[Step], val: Node) -> Node {
        let Some(s) = steps.first() else { return val };
        let cw = self.g.width(cur);
        match *s {
            Step::Range { lo, w } => {
                let old = self.g.slice(cur, lo, w);
                let mut v = vec![];
                if lo > 0 {
                    v.push(self.g.slice(cur, 0, lo));
                }
                v.push(self.update(old, &steps[1..], val));
                if lo + w < cw {
                    v.push(self.g.slice(cur, lo + w, cw - lo - w));
                }
                self.g.concat(&v)
            }
            Step::Elem { idx, n, ew } if n * ew > 64 || ew > 1 => {
                let mut v = vec![];
                for k in 0..n {
                    let old = self.g.slice(cur, k * ew, ew);
                    let new = self.update(old, &steps[1..], val);
                    let hit = self.is_index(idx, k);
                    v.push(self.g.mux(hit, new, old));
                }
                self.g.concat(&v)
            }
            Step::Elem { idx: base, .. } | Step::Part { base, .. } => {
                // Bits at a variable position: shift a mask and the new value into place.
                let w = if let Step::Part { w, .. } = *s { w } else { 1 };
                let new = if steps.len() == 1 {
                    val
                } else {
                    let old = self.g.shr(cur, base);
                    let old = self.g.slice(old, 0, w);
                    self.update(old, &steps[1..], val)
                };
                let ones = self.g.constant(Bits::ones(w));
                let m = self.g.zext(ones, cw);
                let m = self.g.shl(m, base);
                let nm = self.g.not(m);
                let keep = self.g.and(cur, nm);
                let z = self.g.zext(new, cw);
                let put = self.g.shl(z, base);
                self.g.or(keep, put)
            }
        }
    }
}

/// Selecting bits with a signal is limited to 64-bit vectors.
pub(crate) fn bit_select_width(ty: &Ty, span: Span) -> Res<()> {
    match ty {
        Ty::Bits(w) if *w > 64 => err_note(span, "a signal can only select bits of vectors up to 64 bits wide", "use an array of smaller elements"),
        _ => Ok(()),
    }
}
