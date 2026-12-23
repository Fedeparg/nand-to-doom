//! Elaboration, part 3: expressions, functions and builtins.
//!
//! `expr(e, want)` evaluates with an optional expected type. The expectation only guides literals and
//! width-less builtins; callers that need an exact type use `typed`, which checks the result.

use crate::ast::*;
use crate::bits::Bits;
use crate::diag::{Diag, Span};
use crate::elab::*;
use crate::elab_match::Selected;
use crate::elab_stmt::{bit_select_width, Cond, Index};
use crate::ir::Node;
use crate::types::{clog2, Arg, Ty, BIT};
use std::collections::HashMap;
use std::rc::Rc;
use std::sync::Arc;

const RAW_HINT: &str = "`raw(x)` gives the bits of a value";

/// Two operands of one type, or two compile-time values.
enum Pair {
    Hw(Node, Node, Ty),
    Nat(i128, i128),
    Bool(bool, bool),
}

impl Elab {
    // ---- checked evaluation ----

    pub(crate) fn coerce(&mut self, v: Value, ty: &Ty, span: Span) -> Res<Node> {
        match v {
            Value::Hw(n, t) if t == *ty => Ok(n),
            Value::Hw(_, t) => {
                let hint = match (&t, ty) {
                    (Ty::Bits(a), Ty::Bits(b)) if a < b => "widen it with `zext` or `sext`",
                    (Ty::Bits(_), Ty::Bits(_)) => "narrow it with `trunc` or a slice",
                    (_, Ty::Bits(_)) => RAW_HINT,
                    (Ty::Bits(_), _) => "`x as T` reinterprets bits as another type of the same width",
                    _ => "the types are unrelated",
                };
                err_note(span, format!("expected `{ty}`, found `{t}`"), hint)
            }
            Value::Bool(b) if *ty == BIT => Ok(self.g.lit(1, b as u64)),
            Value::Bool(_) => err(span, format!("expected `{ty}`, found `bit`")),
            Value::Nat(n) => {
                let Ty::Bits(w) = *ty else { return err(span, format!("expected `{ty}`, found an integer")) };
                let fits = if n >= 0 { w >= 127 || n >> w == 0 } else { w >= 128 || n >= -(1i128 << (w - 1)) };
                if !fits {
                    return err(span, format!("{n} does not fit in `{ty}`"));
                }
                Ok(self.g.constant(Bits::from_i128(w, n)))
            }
        }
    }

    /// Evaluates `e`, which must have type `ty`.
    pub(crate) fn typed(&mut self, cx: &mut Cx, e: &Expr, ty: &Ty) -> Res<Node> {
        let v = self.expr(cx, e, Some(ty))?;
        self.coerce(v, ty, e.span)
    }

    /// Evaluates a hardware value that determines its own type.
    fn hw(&mut self, cx: &mut Cx, e: &Expr) -> Res<(Node, Ty)> {
        match self.expr(cx, e, None)? {
            Value::Hw(n, t) => Ok((n, t)),
            Value::Bool(b) => Ok((self.g.lit(1, b as u64), BIT)),
            Value::Nat(n) => need(e.span, format!("the integer {n} needs a width here")),
        }
    }

    /// Like `hw`, but the type must be `bits`.
    fn vector(&mut self, cx: &mut Cx, e: &Expr) -> Res<(Node, u32)> {
        match self.hw(cx, e)? {
            (n, Ty::Bits(w)) => Ok((n, w)),
            (_, t) => err_note(e.span, format!("expected `bits`, found `{t}`"), RAW_HINT),
        }
    }

    pub(crate) fn nat(&mut self, cx: &mut Cx, e: &Expr) -> Res<i128> {
        match self.expr(cx, e, None)? {
            Value::Nat(n) => Ok(n),
            _ => err(e.span, "expected a compile-time integer (`nat`)"),
        }
    }

    pub(crate) fn condition(&mut self, cx: &mut Cx, e: &Expr) -> Res<Cond> {
        match self.expr(cx, e, Some(&BIT))? {
            Value::Bool(b) => Ok(Cond::Static(b)),
            Value::Hw(n, t) if t == BIT => Ok(Cond::Dyn(n)),
            Value::Nat(_) => err_note(e.span, "a condition must be a `bit`, found an integer", "compare with `!= 0`"),
            Value::Hw(_, t) => err_note(e.span, format!("a condition must be a `bit`, found `{t}`"), "compare with `!= 0` or use `any(x)`"),
        }
    }

    // ---- selection ----

    /// Signal behind `inst.port`, `bundle.field` or `inst.bundle.field`, if that is what `b.f` is.
    pub(crate) fn port_field(&mut self, cx: &mut Cx, b: &Expr, f: &Name) -> Res<Option<(u32, Access)>> {
        if let ExprKind::Name(s) = &b.kind {
            match self.lookup(cx, s) {
                Some(Binding::Inst(i)) => {
                    return match i.port(&f.s) {
                        Some(PortBind::Sig(s, a)) => Ok(Some((*s, *a))),
                        Some(_) => err(f.span, format!("`{s}.{}` is a bundle; select one of its fields or use `<>`", f.s)),
                        None => i.no_port(f),
                    };
                }
                Some(Binding::Poison) => return Err(Fail::Silent),
                _ => {}
            }
        }
        match self.as_bundle(cx, b)? {
            None => Ok(None),
            Some(BundleRef::Many(_)) => err(b.span, "this is an array of bundles; index it first"),
            Some(BundleRef::One(i)) => match i.fields.iter().find(|(n, _, _)| *n == f.s) {
                Some((_, s, a)) => Ok(Some((*s, *a))),
                None => err(f.span, format!("bundle `{}` has no field `{}`", i.ty, f.s)),
            },
        }
    }

    pub(crate) fn mem_addr(&mut self, cx: &mut Cx, m: u32, i: &Expr) -> Res<Node> {
        let depth = self.mems[m as usize].depth;
        match self.expr(cx, i, None)? {
            Value::Nat(k) if k < 0 || k >= depth as i128 => err(i.span, format!("address {k} is out of range for a memory of {depth} words")),
            Value::Nat(k) => Ok(self.g.lit(clog2(depth as u128), k as u64)),
            Value::Bool(b) => Ok(self.g.lit(1, b as u64)),
            Value::Hw(n, Ty::Bits(w)) if w <= 64 => Ok(n),
            Value::Hw(_, Ty::Bits(_)) => err(i.span, "a memory address can have at most 64 bits"),
            Value::Hw(_, t) => err_note(i.span, format!("expected `bits`, found `{t}`"), RAW_HINT),
        }
    }

    /// Index into `n` elements.
    pub(crate) fn index(&mut self, cx: &mut Cx, i: &Expr, n: u32) -> Res<Index> {
        let k = match self.expr(cx, i, None)? {
            Value::Nat(k) => k,
            Value::Bool(_) => return err(i.span, "expected an integer index"),
            Value::Hw(_, t) if !matches!(t, Ty::Bits(_)) => return err_note(i.span, format!("expected `bits`, found `{t}`"), RAW_HINT),
            Value::Hw(_, t) if t.width() > 64 => return err(i.span, "an index can have at most 64 bits"),
            Value::Hw(x, _) => match self.g.as_const(x) {
                Some(b) => b.low() as i128,
                None => return Ok(Index::Dyn(x)),
            },
        };
        if !(0..n as i128).contains(&k) {
            return err(i.span, format!("index {k} is out of range (0 to {})", n - 1));
        }
        Ok(Index::Static(k as u32))
    }

    /// `[hi:lo]` as (lo, width).
    pub(crate) fn slice_bounds(&mut self, cx: &mut Cx, hi: &Expr, lo: &Expr, w: u32) -> Res<(u32, u32)> {
        let (h, l) = (self.nat(cx, hi)?, self.nat(cx, lo)?);
        let span = hi.span.to(lo.span);
        if l < 0 || h < l {
            return err_note(span, format!("bad slice [{h}:{l}]"), "write `[hi:lo]` with hi >= lo >= 0, both inclusive");
        }
        if h >= w as i128 {
            return err(span, format!("slice [{h}:{l}] is out of range for `bits<{w}>`"));
        }
        Ok((l as u32, (h - l + 1) as u32))
    }

    pub(crate) fn part_width(&mut self, cx: &mut Cx, n: &Expr, w: u32) -> Res<u32> {
        let k = self.count(cx, n, "slice width")?;
        if k > w {
            return err(n.span, format!("slice of {k} bits from `bits<{w}>`"));
        }
        Ok(k)
    }

    pub(crate) fn part_base(&mut self, cx: &mut Cx, base: &Expr, n: u32, w: u32) -> Res<Index> {
        match self.expr(cx, base, None)? {
            Value::Nat(b) if b >= 0 && b + n as i128 <= w as i128 => Ok(Index::Static(b as u32)),
            Value::Nat(b) => err(base.span, format!("bits {b} to {} are out of range for `bits<{w}>`", b + n as i128 - 1)),
            Value::Hw(x, Ty::Bits(bw)) if bw <= 64 => Ok(Index::Dyn(x)),
            _ => err(base.span, "expected an integer or a `bits` position of at most 64 bits"),
        }
    }

    fn select(&mut self, cx: &mut Cx, b: Node, ty: &Ty, i: &Expr, span: Span) -> Res<Value> {
        let (n, et) = match ty {
            Ty::Array(t, n) => (*n, (**t).clone()),
            Ty::Bits(w) => (*w, BIT),
            t => return err(span, format!("`{t}` cannot be indexed")),
        };
        let ew = et.width();
        let r = match self.index(cx, i, n)? {
            Index::Static(k) => self.g.slice(b, k * ew, ew),
            Index::Dyn(x) if matches!(ty, Ty::Bits(_)) || n * ew <= 64 && ew == 1 => {
                bit_select_width(ty, span)?;
                let s = self.g.shr(b, x);
                self.g.slice(s, 0, 1)
            }
            Index::Dyn(x) => {
                let e: Vec<_> = (0..n).map(|k| self.g.slice(b, k * ew, ew)).collect();
                self.g.select(x, &e)
            }
        };
        Ok(Value::Hw(r, et))
    }

    /// Value of a plain name.
    fn name_value(&mut self, cx: &mut Cx, s: &Rc<str>, span: Span) -> Res<Value> {
        let what = match self.lookup(cx, s) {
            Some(Binding::Value(v)) => return Ok(v),
            Some(Binding::Sig(id, _)) => return Ok(Value::Hw(self.sig_ref(id), self.sigs[id as usize].ty.clone())),
            Some(Binding::Var(v)) => {
                let ty = cx.vars[v as usize].ty.clone();
                return match self.current(cx, Tgt::Var(v), 0, ty.width()) {
                    Ok(n) => Ok(Value::Hw(n, ty)),
                    Err(why) => {
                        let mut d = Diag::error(span, format!("variable `{s}` may be read before it is assigned"));
                        if let Some(w) = why {
                            d = d.note(Some(w.0), w.1.clone());
                        }
                        Err(d.into())
                    }
                };
            }
            Some(Binding::Lazy(l)) => return self.force_let(cx, &l),
            Some(Binding::Busy) => return err(span, format!("`{s}` depends on itself; if this is not a loop, declare it with a type")),
            Some(Binding::Poison) => return Err(Fail::Silent),
            Some(Binding::Mem(_)) => format!("a memory; read one word with `{s}[addr]`"),
            Some(Binding::Inst(_)) => "an instance; read one of its ports".into(),
            Some(Binding::Bundle(_)) => "a bundle; read one of its fields".into(),
            Some(Binding::Type(_)) => "a type, not a value".into(),
            None => match self.top.get(s).cloned() {
                Some(TopItem::Const(c)) => return self.constant(&c),
                Some(_) => "not a value".into(),
                None => return err(span, format!("unknown name `{s}`")),
            },
        };
        err(span, format!("`{s}` is {what}"))
    }

    // ---- expressions ----

    pub(crate) fn expr(&mut self, cx: &mut Cx, e: &Expr, want: Option<&Ty>) -> Res<Value> {
        let sp = e.span;
        match &e.kind {
            ExprKind::Int { value, width: Some(w), .. } => Ok(Value::Hw(self.g.constant(Bits::from_u128(*w, *value)), Ty::Bits(*w))),
            ExprKind::Int { value, .. } => match i128::try_from(*value) {
                Ok(v) => Ok(Value::Nat(v)),
                Err(_) => err(sp, "integer too large; add a width suffix"),
            },
            ExprKind::Rst => Ok(Value::Hw(self.sig_ref(0), BIT)),
            ExprKind::Type(_) => err(sp, "expected a value, found a type"),
            ExprKind::Name(s) => self.name_value(cx, s, sp),
            ExprKind::Field(b, f) => {
                if let Some(v) = self.enum_variant(cx, b, f)? {
                    return Ok(v);
                }
                if let Some((s, _)) = self.port_field(cx, b, f)? {
                    return Ok(Value::Hw(self.sig_ref(s), self.sigs[s as usize].ty.clone()));
                }
                let (n, t) = self.hw(cx, b)?;
                let Ty::Struct(st) = &t else { return err(f.span, format!("`{t}` has no fields")) };
                let Some(fd) = st.field(&f.s) else {
                    let names: Vec<_> = st.fields.iter().map(|f| &*f.name).collect();
                    return err_note(f.span, format!("`{t}` has no field `{}`", f.s), format!("its fields are: {}", names.join(", ")));
                };
                Ok(Value::Hw(self.g.slice(n, fd.lo, fd.ty.width()), fd.ty.clone()))
            }
            ExprKind::Index(b, i) => {
                if let ExprKind::Name(s) = &b.kind {
                    if let Some(Binding::Mem(m)) = self.lookup(cx, s) {
                        let a = self.mem_addr(cx, m, i)?;
                        let ty = self.mems[m as usize].ty.clone();
                        return Ok(Value::Hw(self.g.mem_read(m, a, ty.width()), ty));
                    }
                }
                let (n, t) = self.hw(cx, b)?;
                self.select(cx, n, &t, i, sp)
            }
            ExprKind::Slice(b, hi, lo) => {
                let (n, w) = self.vector(cx, b)?;
                let (lo, k) = self.slice_bounds(cx, hi, lo, w)?;
                Ok(Value::Hw(self.g.slice(n, lo, k), Ty::Bits(k)))
            }
            ExprKind::Part(b, base, n) => {
                let (x, w) = self.vector(cx, b)?;
                let k = self.part_width(cx, n, w)?;
                let r = match self.part_base(cx, base, k, w)? {
                    Index::Static(lo) => self.g.slice(x, lo, k),
                    Index::Dyn(b) => {
                        bit_select_width(&Ty::Bits(w), sp)?;
                        let s = self.g.shr(x, b);
                        self.g.slice(s, 0, k)
                    }
                };
                Ok(Value::Hw(r, Ty::Bits(k)))
            }
            ExprKind::Unary(op, x) => self.unary(cx, *op, x, want, sp),
            ExprKind::Binary(op, a, b) => self.binary(cx, *op, a, b, want, sp),
            ExprKind::Cast(x, t) => {
                let ty = self.ty(cx, t)?;
                let as_bits = Ty::Bits(ty.width());
                let n = match self.expr(cx, x, Some(&as_bits))? {
                    Value::Hw(n, from) => {
                        if from.width() != ty.width() {
                            let msg = format!("cannot reinterpret `{from}` ({} bits) as `{ty}` ({} bits)", from.width(), ty.width());
                            return err_note(sp, msg, "`as` never changes the width; use `zext`, `sext` or `trunc`");
                        }
                        n
                    }
                    v => self.coerce(v, &as_bits, x.span)?,
                };
                Ok(Value::Hw(n, ty))
            }
            ExprKind::Call { name, args, base } => self.call(cx, name, args, base.as_deref(), want, sp),
            ExprKind::Array(v) => self.array(cx, v, want, sp),
            ExprKind::Repeat(x, n) => {
                let k = self.count(cx, n, "array length")?;
                let (x, t) = match want {
                    Some(Ty::Array(t, _)) => (self.typed(cx, x, t)?, (**t).clone()),
                    _ => self.hw(cx, x)?,
                };
                self.check_width(t.width() as u64 * k as u64, sp)?;
                Ok(Value::Hw(self.g.concat(&vec![x; k as usize]), Ty::Array(Arc::new(t), k)))
            }
            ExprKind::If(c, t, f) => match self.condition(cx, c)? {
                Cond::Static(b) => self.value_block(cx, if b { t } else { f }, want),
                Cond::Dyn(c) => {
                    let one = self.g.lit(1, 1);
                    self.branches(cx, &[(c, t), (one, f)], want)
                }
            },
            ExprKind::Match(scrut, arms) => match self.match_arms(cx, scrut, arms, sp)? {
                Selected::Static(i) => self.value_block(cx, &arms[i].body, want),
                Selected::Dyn(hits) => {
                    let bs: Vec<_> = hits.iter().map(|&(i, hit)| (hit, &arms[i].body)).collect();
                    self.branches(cx, &bs, want)
                }
            },
        }
    }

    /// `Enum.Variant`, if `b` names an enum.
    fn enum_variant(&mut self, cx: &mut Cx, b: &Expr, f: &Name) -> Res<Option<Value>> {
        let ExprKind::Name(s) = &b.kind else { return Ok(None) };
        let is_type = match self.lookup(cx, s) {
            Some(b) => matches!(b, Binding::Type(_)),
            None => matches!(self.top.get(s), Some(TopItem::Enum(_) | TopItem::Alias(_) | TopItem::Struct(_))),
        };
        if !is_type {
            return Ok(None);
        }
        let Some(Ty::Enum(en)) = self.expr_as_type(cx, b)? else { return err(b.span, format!("`{s}` is not an enum")) };
        match en.variants.iter().find(|v| *v.0 == *f.s) {
            Some((_, v)) => Ok(Some(Value::Hw(self.g.constant(v.clone()), Ty::Enum(en.clone())))),
            None => err(f.span, format!("enum `{}` has no variant `{}`", en.name, f.s)),
        }
    }

    fn array(&mut self, cx: &mut Cx, v: &[Expr], want: Option<&Ty>, sp: Span) -> Res<Value> {
        let elem = match want {
            Some(Ty::Array(t, n)) => {
                if *n as usize != v.len() {
                    return err(sp, format!("expected {n} elements, found {}", v.len()));
                }
                (**t).clone()
            }
            _ => {
                // The first element that knows its type decides.
                let mut t = need(sp, "empty array");
                for x in v {
                    t = self.hw(cx, x).map(|x| x.1);
                    if !matches!(t, Err(Fail::NeedType(_))) {
                        break;
                    }
                }
                t?
            }
        };
        self.check_width(elem.width() as u64 * v.len() as u64, sp)?;
        let mut parts = vec![];
        for x in v {
            parts.push(self.typed(cx, x, &elem)?);
        }
        Ok(Value::Hw(self.g.concat(&parts), Ty::Array(Arc::new(elem), v.len() as u32)))
    }

    /// `mux` split along the scalar parts of the type, so that fields stay independent.
    fn mux_ty(&mut self, c: Node, a: Node, b: Node, ty: &Ty) -> Node {
        if matches!(ty, Ty::Bits(_) | Ty::Enum(_)) {
            return self.g.mux(c, a, b);
        }
        let mut leaves = vec![];
        ty.leaves(0, &mut |lo, w| leaves.push((lo, w)));
        let mut v = vec![];
        for (lo, w) in leaves {
            let (x, y) = (self.g.slice(a, lo, w), self.g.slice(b, lo, w));
            v.push(self.g.mux(c, x, y));
        }
        self.g.concat(&v)
    }

    /// Value of the first branch whose condition holds; the last one is the default.
    /// All branches must have one common type.
    fn branches(&mut self, cx: &mut Cx, bs: &[(Node, &ValueBlock)], want: Option<&Ty>) -> Res<Value> {
        let path = cx.path;
        // Path condition of each branch, for assertions inside value blocks.
        let mut paths = vec![];
        let mut rest = path;
        for (c, _) in bs {
            paths.push(self.g.and(rest, *c));
            let nc = self.g.not(*c);
            rest = self.g.and(rest, nc);
        }
        let mut vals = vec![];
        for ((_, b), p) in bs.iter().zip(&paths) {
            cx.path = *p;
            let r = self.value_block(cx, b, want);
            cx.path = path;
            if let Err(f @ (Fail::Error(_) | Fail::Silent)) = r {
                return Err(f);
            }
            vals.push(r);
        }
        let own = vals.iter().find_map(|v| match v {
            Ok(Value::Hw(_, t)) => Some(t.clone()),
            Ok(Value::Bool(_)) => Some(BIT),
            _ => None,
        });
        let Some(ty) = want.cloned().or(own) else {
            return need(bs[0].1.value.span, "the branches have no width of their own");
        };
        let mut nodes = vec![];
        for (((_, b), p), v) in bs.iter().zip(&paths).zip(vals) {
            let v = match v {
                Ok(v) => v,
                Err(_) => {
                    cx.path = *p;
                    let r = self.value_block(cx, b, Some(&ty));
                    cx.path = path;
                    r?
                }
            };
            nodes.push(self.coerce(v, &ty, b.value.span)?);
        }
        let mut acc = nodes[nodes.len() - 1];
        for i in (0..nodes.len() - 1).rev() {
            acc = self.mux_ty(bs[i].0, nodes[i], acc, &ty);
        }
        Ok(Value::Hw(acc, ty))
    }

    fn value_block(&mut self, cx: &mut Cx, b: &ValueBlock, want: Option<&Ty>) -> Res<Value> {
        if b.stmts.is_empty() {
            return self.expr(cx, &b.value, want);
        }
        cx.scopes.push(Scope::new());
        cx.layers.push(Layer::new());
        cx.value_depth += 1;
        let failed = std::mem::take(&mut cx.failed);
        self.stmts(cx, &b.stmts);
        let r = if cx.failed { Err(Fail::Silent) } else { self.expr(cx, &b.value, want) };
        cx.failed |= failed;
        cx.value_depth -= 1;
        cx.layers.pop();
        cx.scopes.pop();
        r
    }

    // ---- operators ----

    fn unary(&mut self, cx: &mut Cx, op: UnOp, x: &Expr, want: Option<&Ty>, sp: Span) -> Res<Value> {
        if op == UnOp::LogicNot {
            return match self.expr(cx, x, Some(&BIT))? {
                Value::Bool(b) => Ok(Value::Bool(!b)),
                Value::Hw(n, t) if t == BIT => Ok(Value::Hw(self.g.not(n), BIT)),
                _ => err_note(x.span, "`!` needs a `bit`", "use `~x` for bitwise NOT, or `x == 0`"),
            };
        }
        let want = want.filter(|t| matches!(t, Ty::Bits(_)));
        match (self.expr(cx, x, want)?, op) {
            (Value::Nat(n), UnOp::Neg) => Ok(Value::Nat(-n)),
            (Value::Nat(_), _) => {
                let Some(t) = want else { return need(sp, "`~` of an integer needs a width") };
                let n = self.typed(cx, x, t)?;
                Ok(Value::Hw(self.g.not(n), t.clone()))
            }
            (Value::Bool(b), UnOp::BitNot) => Ok(Value::Bool(!b)),
            (Value::Bool(_), _) => err(sp, "cannot negate a condition"),
            (Value::Hw(n, Ty::Bits(w)), UnOp::Neg) => {
                arith_width(w, sp)?;
                Ok(Value::Hw(self.g.neg(n), Ty::Bits(w)))
            }
            (Value::Hw(n, Ty::Bits(w)), _) => Ok(Value::Hw(self.g.not(n), Ty::Bits(w))),
            (Value::Hw(_, t), _) => err_note(x.span, format!("expected `bits`, found `{t}`"), RAW_HINT),
        }
    }

    /// Evaluates two operands that must have the same type; either may take it from the other.
    fn pair(&mut self, cx: &mut Cx, a: &Expr, b: &Expr, want: Option<&Ty>) -> Res<Pair> {
        let l = match self.expr(cx, a, want) {
            Ok(v) => Some(v),
            Err(Fail::NeedType(_)) => None,
            Err(f) => {
                // Still look at the other side, to report independent errors.
                if let Err(g @ Fail::Error(_)) = self.expr(cx, b, want) {
                    self.report(f);
                    return Err(g);
                }
                return Err(f);
            }
        };
        if let Some(Value::Hw(n, t)) = l {
            let r = match self.expr(cx, b, Some(&t))? {
                Value::Hw(_, u) if u != t => return err(a.span.to(b.span), format!("operands have different types: `{t}` and `{u}`")),
                v => self.coerce(v, &t, b.span)?,
            };
            return Ok(Pair::Hw(n, r, t));
        }
        let r = self.expr(cx, b, want)?;
        match (l, r) {
            (l, Value::Hw(n, t)) => {
                let v = match l {
                    Some(v) => v,
                    None => self.expr(cx, a, Some(&t))?,
                };
                Ok(Pair::Hw(self.coerce(v, &t, a.span)?, n, t))
            }
            (Some(Value::Nat(x)), Value::Nat(y)) => Ok(Pair::Nat(x, y)),
            (Some(Value::Bool(x)), Value::Bool(y)) => Ok(Pair::Bool(x, y)),
            (Some(_), _) => err(a.span.to(b.span), "cannot mix an integer and a condition"),
            (None, _) => self.expr(cx, a, want).and(need(a.span, "this operand needs a width")),
        }
    }

    fn binary(&mut self, cx: &mut Cx, op: BinOp, a: &Expr, b: &Expr, want: Option<&Ty>, sp: Span) -> Res<Value> {
        use BinOp::*;
        let want = want.filter(|t| matches!(t, Ty::Bits(_)));
        match op {
            LogicAnd | LogicOr => {
                // A compile-time left operand that decides the result skips the right one, like `if`.
                let l = match self.condition(cx, a)? {
                    Cond::Static(s) if s == (op == LogicOr) => return Ok(Value::Bool(s)),
                    Cond::Static(_) => None,
                    Cond::Dyn(n) => Some(n),
                };
                match (l, self.condition(cx, b)?) {
                    (None, Cond::Static(y)) => Ok(Value::Bool(y)),
                    (None, Cond::Dyn(y)) => Ok(Value::Hw(y, BIT)),
                    (Some(x), y) => {
                        let y = match y {
                            Cond::Dyn(y) => y,
                            Cond::Static(y) => self.g.lit(1, y as u64),
                        };
                        Ok(Value::Hw(if op == LogicAnd { self.g.and(x, y) } else { self.g.or(x, y) }, BIT))
                    }
                }
            }
            Eq | Ne | Lt | Le | Gt | Ge => self.compare(cx, op, a, b, sp),
            Concat => {
                let (x, xw) = self.concat_operand(cx, a)?;
                let (y, yw) = self.concat_operand(cx, b)?;
                self.check_width(xw as u64 + yw as u64, sp)?;
                Ok(Value::Hw(self.g.concat(&[y, x]), Ty::Bits(xw + yw)))
            }
            Shl | Shr | Sra => self.shift(cx, op, a, b, want, sp),
            Or | Xor | And | Add | Sub | Mul | Div | Rem => {
                let (x, y, t) = match self.pair(cx, a, b, want)? {
                    Pair::Hw(x, y, t) => (x, y, t),
                    Pair::Nat(x, y) => {
                        let r = match op {
                            Or => Some(x | y),
                            Xor => Some(x ^ y),
                            And => Some(x & y),
                            Add => x.checked_add(y),
                            Sub => x.checked_sub(y),
                            Mul => x.checked_mul(y),
                            _ if y == 0 => return err(b.span, "division by zero"),
                            Div => x.checked_div(y),
                            _ => x.checked_rem(y),
                        };
                        return match r {
                            Some(r) => Ok(Value::Nat(r)),
                            None => err(sp, "integer overflow"),
                        };
                    }
                    Pair::Bool(x, y) => match op {
                        Or => return Ok(Value::Bool(x | y)),
                        Xor => return Ok(Value::Bool(x ^ y)),
                        And => return Ok(Value::Bool(x & y)),
                        _ => return err(sp, "arithmetic on conditions"),
                    },
                };
                let Ty::Bits(w) = t else {
                    return err_note(sp, format!("expected `bits` operands, found `{t}`"), RAW_HINT);
                };
                if matches!(op, Add | Sub | Mul) {
                    arith_width(w, sp)?;
                }
                let r = match op {
                    Or => self.g.or(x, y),
                    Xor => self.g.xor(x, y),
                    And => self.g.and(x, y),
                    Add => self.g.add(x, y),
                    Sub => self.g.sub(x, y),
                    Mul => self.g.mul(x, y),
                    _ => return err_note(sp, "`/` and `%` work only on compile-time integers", "build a sequential divider, or shift for powers of two"),
                };
                Ok(Value::Hw(r, Ty::Bits(w)))
            }
        }
    }

    fn compare(&mut self, cx: &mut Cx, op: BinOp, a: &Expr, b: &Expr, sp: Span) -> Res<Value> {
        use BinOp::*;
        let (x, y, t) = match self.pair(cx, a, b, None)? {
            Pair::Hw(x, y, t) => (x, y, t),
            Pair::Nat(x, y) => {
                return Ok(Value::Bool(match op {
                    Eq => x == y,
                    Ne => x != y,
                    Lt => x < y,
                    Le => x <= y,
                    Gt => x > y,
                    _ => x >= y,
                }))
            }
            Pair::Bool(x, y) if op == Eq => return Ok(Value::Bool(x == y)),
            Pair::Bool(x, y) if op == Ne => return Ok(Value::Bool(x != y)),
            Pair::Bool(..) => return err(sp, "conditions have no order"),
        };
        if !matches!(op, Eq | Ne) {
            let Ty::Bits(w) = t else { return err_note(sp, format!("`{t}` values have no order"), "compare `raw(x)`") };
            arith_width(w, sp)?;
        }
        let r = match op {
            Eq | Ne => self.g.eq(x, y),
            Lt | Ge => self.g.ult(x, y),
            _ => self.g.ult(y, x),
        };
        Ok(Value::Hw(if matches!(op, Ne | Ge | Le) { self.g.not(r) } else { r }, BIT))
    }

    fn shift(&mut self, cx: &mut Cx, op: BinOp, a: &Expr, b: &Expr, want: Option<&Ty>, sp: Span) -> Res<Value> {
        let l = self.expr(cx, a, want)?;
        let r = self.expr(cx, b, None)?;
        let amount = match r {
            Value::Nat(n) if n < 0 => return err(b.span, "negative shift amount"),
            Value::Nat(n) => {
                if let Value::Nat(x) = l {
                    let r = if op == BinOp::Shl { (n < 127).then(|| 1i128 << n).and_then(|k| x.checked_mul(k)) } else { Some(x >> n.min(127)) };
                    return match r {
                        Some(r) => Ok(Value::Nat(r)),
                        None => err(sp, "integer overflow"),
                    };
                }
                self.g.lit(64, n.min(1 << 40) as u64)
            }
            Value::Hw(n, Ty::Bits(w)) if w <= 64 => n,
            _ => return err(b.span, "a shift amount must be an integer or `bits` of at most 64 bits"),
        };
        let (x, w) = match l {
            Value::Hw(x, Ty::Bits(w)) => (x, w),
            Value::Nat(_) => match want {
                Some(t) => (self.typed(cx, a, t)?, t.width()),
                None => return need(a.span, "the shifted integer needs a width"),
            },
            _ => return err_note(a.span, "only `bits` can be shifted", RAW_HINT),
        };
        if self.g.as_const(amount).is_none() {
            arith_width(w, sp)?;
        }
        let r = match op {
            BinOp::Shl => self.g.shl(x, amount),
            BinOp::Shr => self.g.shr(x, amount),
            _ => self.g.sra(x, amount),
        };
        Ok(Value::Hw(r, Ty::Bits(w)))
    }

    /// Operand of `++` or `rep`: a binary literal without suffix has as many bits as digits.
    fn concat_operand(&mut self, cx: &mut Cx, e: &Expr) -> Res<(Node, u32)> {
        if let ExprKind::Int { value, width: None, bin_digits: Some(d) } = e.kind {
            return Ok((self.g.constant(Bits::from_u128(d, value)), d));
        }
        let (n, t) = self.hw(cx, e)?;
        Ok((n, t.width()))
    }

    // ---- calls ----

    fn call(&mut self, cx: &mut Cx, name: &Name, args: &[CallArg], base: Option<&Expr>, want: Option<&Ty>, sp: Span) -> Res<Value> {
        if BUILTINS.contains(&&*name.s) {
            if let Some(n) = args.iter().find_map(|a| a.name.as_ref()) {
                return err(n.span, "builtin functions take positional arguments");
            }
            return self.builtin(cx, name, args, want, sp);
        }
        if self.lookup(cx, &name.s).is_none() {
            match self.top.get(&name.s).cloned() {
                Some(TopItem::Fn(f)) => return self.call_fn(cx, &f, args, sp),
                Some(_) => {}
                None => return err(name.span, format!("unknown function or struct `{}`", name.s)),
            }
        }
        let Some(ty @ Ty::Struct(_)) = self.named_type(cx, name, &[])? else {
            return err(name.span, format!("`{}` is neither a function nor a struct", name.s));
        };
        let Ty::Struct(st) = &ty else { return Err(Fail::Silent) };
        let base = match base {
            Some(b) => Some(self.typed(cx, b, &ty)?),
            None => None,
        };
        let mut vals: Vec<Option<Node>> = vec![None; st.fields.len()];
        for a in args {
            let Some(n) = &a.name else { return err(a.value.span, format!("name the field: `{}(field: value)`", name.s)) };
            let Some(i) = st.fields.iter().position(|f| *f.name == *n.s) else {
                return err(n.span, format!("`{ty}` has no field `{}`", n.s));
            };
            let v = self.typed(cx, &a.value, &st.fields[i].ty)?;
            if vals[i].replace(v).is_some() {
                return err(n.span, format!("field `{}` is given twice", n.s));
            }
        }
        let mut parts = vec![];
        for (f, v) in st.fields.iter().zip(vals).rev() {
            parts.push(match (v, base) {
                (Some(v), _) => v,
                (None, Some(b)) => self.g.slice(b, f.lo, f.ty.width()),
                (None, None) => {
                    return err_note(sp, format!("missing field `{}`", f.name), "give every field, or take the rest from another value with `..base`")
                }
            });
        }
        Ok(Value::Hw(self.g.concat(&parts), ty.clone()))
    }

    fn call_fn(&mut self, cx: &mut Cx, f: &Rc<Fn>, args: &[CallArg], sp: Span) -> Res<Value> {
        if let Some(n) = args.iter().find_map(|a| a.name.as_ref()) {
            return err(n.span, "function arguments are positional");
        }
        if args.len() != f.args.len() {
            return err(sp, format!("`{}` takes {} argument(s), {} given", f.name.s, f.args.len(), args.len()));
        }
        if cx.fn_depth > 60 {
            return err(sp, format!("calls of `{}` are nested too deeply (endless recursion?)", f.name.s));
        }
        // Parameters are inferred from the arguments whose declared type mentions them.
        let mut scope = Scope::new();
        let mut vals: Vec<Option<Value>> = vec![None; args.len()];
        for ((a, (_, t)), v) in args.iter().zip(&f.args).zip(&mut vals) {
            if mentions(t, &f.params) {
                let (n, ty) = self.hw(cx, &a.value)?;
                infer(t, &ty, &f.params, &mut scope);
                *v = Some(Value::Hw(n, ty));
            }
        }
        if let Some(p) = f.params.iter().find(|p| !scope.contains_key(&p.name.s)) {
            return err(sp, format!("cannot infer parameter `{}` of `{}` from the arguments", p.name.s, f.name.s));
        }
        let mut callee = self.cx(String::new());
        callee.scopes = vec![scope];
        for ((a, (n, t)), v) in args.iter().zip(&f.args).zip(vals) {
            let v = if let TypeKind::Nat = t.kind {
                Value::Nat(self.nat(cx, &a.value)?)
            } else {
                let ty = self.ty(&mut callee, t)?;
                let node = match v {
                    Some(v) => self.coerce(v, &ty, a.value.span)?,
                    None => self.typed(cx, &a.value, &ty)?,
                };
                Value::Hw(node, ty)
            };
            self.declare(&mut callee, n, Binding::Value(v))?;
        }
        let ret = if let TypeKind::Nat = f.ret.kind { None } else { Some(self.ty(&mut callee, &f.ret)?) };
        // The body runs in the caller's control flow but sees only its own names.
        std::mem::swap(&mut cx.scopes, &mut callee.scopes);
        cx.fn_depth += 1;
        cx.value_depth += 1;
        let r = self.value_block(cx, &f.body, ret.as_ref());
        cx.value_depth -= 1;
        cx.fn_depth -= 1;
        std::mem::swap(&mut cx.scopes, &mut callee.scopes);
        match (r?, ret) {
            (v, Some(t)) => Ok(Value::Hw(self.coerce(v, &t, f.body.value.span)?, t)),
            (Value::Nat(n), None) => Ok(Value::Nat(n)),
            _ => err(f.body.value.span, "expected a compile-time integer (`nat`)"),
        }
    }

    fn builtin(&mut self, cx: &mut Cx, name: &Name, args: &[CallArg], want: Option<&Ty>, sp: Span) -> Res<Value> {
        let f = &*name.s;
        let (min, max) = match f {
            "zext" | "sext" | "trunc" => (1, 2),
            "zero" | "ones" => (0, 0),
            "rep" | "slt" | "sle" | "sgt" | "sge" | "umul" | "smul" | "min" | "max" => (2, 2),
            _ => (1, 1),
        };
        if args.len() < min || args.len() > max {
            let n = if min < max { format!("{min} or {max}") } else { min.to_string() };
            return err(sp, format!("`{f}` takes {n} argument(s), {} given", args.len()));
        }
        let a = |i: usize| &args[i].value;
        Ok(match f {
            "zero" | "ones" => {
                let Some(t) = want else { return need(sp, format!("`{f}()` needs a type here")) };
                let b = if f == "zero" { Bits::zero(t.width()) } else { Bits::ones(t.width()) };
                Value::Hw(self.g.constant(b), t.clone())
            }
            "zext" | "sext" | "trunc" => {
                let target = match (args.len(), want) {
                    (2, _) => self.count(cx, a(1), "width")?,
                    (_, Some(Ty::Bits(w))) => *w,
                    (_, Some(t)) => return err(sp, format!("expected `{t}`, found `bits`")),
                    (_, None) => return need(sp, format!("`{f}` needs a target width here")),
                };
                let (n, w) = self.vector(cx, a(0))?;
                let r = if f == "trunc" {
                    if target > w {
                        return err(sp, format!("cannot truncate `bits<{w}>` to {target} bits"));
                    }
                    self.g.slice(n, 0, target)
                } else {
                    if target < w {
                        return err_note(sp, format!("cannot extend `bits<{w}>` to {target} bits"), "use `trunc` or a slice to narrow");
                    }
                    if f == "zext" { self.g.zext(n, target) } else { self.g.sext(n, target) }
                };
                Value::Hw(r, Ty::Bits(target))
            }
            "rep" => {
                let (n, w) = self.concat_operand(cx, a(0))?;
                let k = self.count(cx, a(1), "repetition count")?;
                self.check_width(w as u64 * k as u64, sp)?;
                let r = if w == 1 { self.g.sext(n, k) } else { self.g.concat(&vec![n; k as usize]) };
                Value::Hw(r, Ty::Bits(w * k))
            }
            "raw" => {
                let (n, t) = self.hw(cx, a(0))?;
                Value::Hw(n, Ty::Bits(t.width()))
            }
            "any" | "all" | "parity" => {
                let (n, _) = self.vector(cx, a(0))?;
                let r = match f {
                    "any" => self.g.any(n),
                    "all" => self.g.all(n),
                    _ => self.g.parity(n),
                };
                Value::Hw(r, BIT)
            }
            "slt" | "sle" | "sgt" | "sge" => {
                let Pair::Hw(x, y, t) = self.pair(cx, a(0), a(1), None)? else {
                    return need(sp, "signed comparison of integers needs a width");
                };
                let Ty::Bits(w) = t else { return err_note(sp, format!("`{t}` values have no order"), "compare `raw(x)`") };
                arith_width(w, sp)?;
                let r = if matches!(f, "slt" | "sge") { self.g.slt(x, y) } else { self.g.slt(y, x) };
                Value::Hw(if matches!(f, "sle" | "sge") { self.g.not(r) } else { r }, BIT)
            }
            "umul" | "smul" => {
                let (x, xw) = self.vector(cx, a(0))?;
                let (y, yw) = self.vector(cx, a(1))?;
                arith_width(xw, a(0).span)?;
                arith_width(yw, a(1).span)?;
                Value::Hw(if f == "umul" { self.g.umul(x, y) } else { self.g.smul(x, y) }, Ty::Bits(xw + yw))
            }
            "reverse" => {
                let (n, w) = self.vector(cx, a(0))?;
                let v: Vec<_> = (0..w).rev().map(|i| self.g.slice(n, i, 1)).collect();
                Value::Hw(self.g.concat(&v), Ty::Bits(w))
            }
            "clog2" => match self.nat(cx, a(0))? {
                n if n < 1 => return err(sp, format!("clog2({n}) is undefined")),
                n => Value::Nat(clog2(n as u128) as i128),
            },
            "min" | "max" => {
                let (x, y) = (self.nat(cx, a(0))?, self.nat(cx, a(1))?);
                Value::Nat(if f == "min" { x.min(y) } else { x.max(y) })
            }
            _ => {
                // width(type or expression)
                let is_value = match &a(0).kind {
                    ExprKind::Name(s) => match self.lookup(cx, s) {
                        Some(b) => !matches!(b, Binding::Type(_)),
                        None => matches!(self.top.get(s), Some(TopItem::Const(_)) | None),
                    },
                    k => !matches!(k, ExprKind::Type(_)),
                };
                let t = if is_value { Some(self.hw(cx, a(0))?.1) } else { self.expr_as_type(cx, a(0))? };
                match t {
                    Some(t) => Value::Nat(t.width() as i128),
                    None => return err(a(0).span, "expected a value or a type"),
                }
            }
        })
    }
}

pub(crate) fn arith_width(w: u32, span: Span) -> Res<()> {
    if w > 64 {
        return err_note(span, format!("arithmetic on `bits<{w}>` (the limit is 64 bits)"), "split the operation into words");
    }
    Ok(())
}

/// Does a type expression mention any generic parameter?
fn mentions(t: &TypeExpr, params: &[Param]) -> bool {
    fn in_expr(e: &Expr, p: &[Param]) -> bool {
        match &e.kind {
            ExprKind::Name(s) => p.iter().any(|p| p.name.s == *s),
            ExprKind::Binary(_, a, b) => in_expr(a, p) || in_expr(b, p),
            ExprKind::Unary(_, a) => in_expr(a, p),
            ExprKind::Call { args, .. } => args.iter().any(|a| in_expr(&a.value, p)),
            ExprKind::Type(t) => mentions(t, p),
            _ => false,
        }
    }
    match &t.kind {
        TypeKind::Bits(Some(e)) => in_expr(e, params),
        TypeKind::Bits(None) | TypeKind::Nat => false,
        TypeKind::Array(t, n) => mentions(t, params) || in_expr(n, params),
        TypeKind::Named(n, args) => {
            params.iter().any(|p| p.name.s == n.s)
                || args.iter().any(|a| match &a.value {
                    GenericValue::Type(t) => mentions(t, params),
                    GenericValue::Expr(e) => in_expr(e, params),
                })
        }
    }
}

/// Binds generic parameters of `t` by matching it against `ty`. Mismatches surface later as type errors.
fn infer(t: &TypeExpr, ty: &Ty, params: &[Param], out: &mut HashMap<Rc<str>, Binding>) {
    let mut bind = |s: &Rc<str>, v: Arg| {
        if params.iter().any(|p| p.name.s == *s && p.is_type == matches!(v, Arg::Type(_))) {
            out.entry(s.clone()).or_insert(arg_binding(&v));
        }
    };
    let name = |e: &Expr| if let ExprKind::Name(s) = &e.kind { Some(s.clone()) } else { None };
    match (&t.kind, ty) {
        (TypeKind::Bits(Some(e)), Ty::Bits(w)) => {
            if let Some(s) = name(e) {
                bind(&s, Arg::Nat(*w as i128));
            }
        }
        (TypeKind::Array(et, n), Ty::Array(u, k)) => {
            if let Some(s) = name(n) {
                bind(&s, Arg::Nat(*k as i128));
            }
            infer(et, u, params, out);
        }
        (TypeKind::Named(s, args), _) => {
            bind(&s.s, Arg::Type(ty.clone()));
            let Ty::Struct(st) = ty else { return };
            if *st.def != *s.s {
                return;
            }
            for (a, v) in args.iter().zip(&st.args) {
                match (&a.value, v) {
                    (GenericValue::Expr(e), v) => {
                        if let Some(s) = name(e) {
                            bind(&s, v.clone());
                        }
                    }
                    (GenericValue::Type(_), _) => {}
                }
            }
            for (a, v) in args.iter().zip(&st.args) {
                if let (GenericValue::Type(t), Arg::Type(u)) = (&a.value, v) {
                    infer(t, u, params, out);
                }
            }
        }
        _ => {}
    }
}
