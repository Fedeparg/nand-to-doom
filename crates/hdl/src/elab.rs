//! Elaboration, part 1: instances, parameters, types, scopes and module items.
//!
//! `elab_stmt.rs` executes `logic` blocks symbolically, `elab_expr.rs` evaluates expressions,
//! `elab_match.rs` handles patterns, and `resolve.rs` turns the result into a flat `Design`.

use crate::ast::*;
use crate::bits::Bits;
use crate::design::{Assertion, SigKind, WritePort};
use crate::diag::{Diag, Severity, Span};
use crate::ir::{Graph, Node, Op};
use crate::parser::Program;
use crate::types::{clog2, show_args, Arg, EnumTy, Field, StructTy, Ty, BIT};
use std::collections::{BTreeMap, HashMap, HashSet};
use std::rc::Rc;
use std::sync::Arc;

pub const MAX_WIDTH: u32 = 65536;

/// Failure of one construct. Already-reported problems propagate as `Silent`.
#[derive(Debug)]
pub enum Fail {
    /// The expression has no width of its own; retry with an expected type.
    NeedType(Box<Diag>),
    Error(Box<Diag>),
    Silent,
}
pub(crate) type Res<T> = Result<T, Fail>;

impl From<Diag> for Fail {
    fn from(d: Diag) -> Fail {
        Fail::Error(Box::new(d))
    }
}

pub(crate) fn err<T>(span: Span, msg: impl Into<String>) -> Res<T> {
    Err(Diag::error(span, msg).into())
}
pub(crate) fn err_note<T>(span: Span, msg: impl Into<String>, note: impl Into<String>) -> Res<T> {
    Err(Diag::error(span, msg).note(None, note).into())
}
pub(crate) fn need<T>(span: Span, msg: impl Into<String>) -> Res<T> {
    let hint = "nothing here determines a width; give one explicitly, e.g. `5u8`, `zext(x, 32)` or a declared type";
    Err(Fail::NeedType(Box::new(Diag::error(span, msg).note(None, hint))))
}

#[derive(Clone, PartialEq)]
pub(crate) enum Value {
    Nat(i128),
    /// Compile-time condition.
    Bool(bool),
    Hw(Node, Ty),
}

#[derive(Clone, Copy, PartialEq, Eq)]
pub(crate) enum Access {
    /// Driven with `=` here; readable.
    Drive,
    /// Assigned with `<-` here; readable.
    Next,
    /// Read-only here; the text says what it is.
    Read(&'static str),
}

pub(crate) struct BundleInst {
    pub ty: String,
    pub fields: Vec<(Rc<str>, u32, Access)>,
}

#[derive(Clone)]
pub(crate) enum BundleRef {
    One(Rc<BundleInst>),
    Many(Vec<BundleRef>),
}

#[derive(Clone)]
pub(crate) enum PortBind {
    Sig(u32, Access),
    Bundle(BundleRef),
}

pub(crate) struct InstInfo {
    pub module: Rc<str>,
    pub ports: Vec<(Rc<str>, PortBind)>,
}

impl InstInfo {
    pub fn port(&self, name: &str) -> Option<&PortBind> {
        self.ports.iter().find(|(n, _)| **n == *name).map(|x| &x.1)
    }
    pub fn no_port<T>(&self, f: &Name) -> Res<T> {
        let names: Vec<_> = self.ports.iter().map(|x| &*x.0).collect();
        err_note(f.span, format!("module `{}` has no port `{}`", self.module, f.s), format!("its ports are: {}", names.join(", ")))
    }
}

#[derive(Clone)]
pub(crate) enum Binding {
    Value(Value),
    Type(Ty),
    Sig(u32, Access),
    Var(u32),
    Mem(u32),
    Inst(Rc<InstInfo>),
    Bundle(BundleRef),
    Lazy(Rc<LazyLet>),
    /// A `let` being evaluated.
    Busy,
    /// Declaration failed; uses are silent.
    Poison,
}

/// Module-level `let`, evaluated on first use.
pub(crate) struct LazyLet {
    pub name: Name,
    pub ty: Option<TypeExpr>,
    pub value: Rc<Expr>,
    pub suffix: String,
}

pub struct Driver {
    pub lo: u32,
    pub w: u32,
    pub node: Node,
    pub span: Span,
}

/// Signal under construction.
pub struct ESig {
    pub name: String,
    pub ty: Ty,
    pub kind: SigKind,
    pub reset: Option<Bits>,
    /// By lowest bit; never overlapping.
    pub drivers: BTreeMap<u32, Driver>,
    pub span: Span,
}

pub struct EMem {
    pub name: String,
    pub ty: Ty,
    pub depth: u64,
    pub init: Vec<Bits>,
    pub writes: Vec<WritePort>,
    /// Block that writes it.
    pub(crate) writer: Option<(u32, Span)>,
}

#[derive(Clone, Copy, PartialEq, Eq, PartialOrd, Ord, Debug)]
pub(crate) enum Tgt {
    Sig(u32),
    Var(u32),
}

/// Why some path does not assign a value.
pub(crate) type Why = Rc<(Span, String)>;

/// Symbolic value of a range of a target within a block.
#[derive(Clone)]
pub(crate) enum PV {
    Node(Node),
    /// Not touched by this block so far.
    Never,
    /// Assigned on some paths only.
    Partial(Why),
}
#[derive(Clone)]
pub(crate) struct Piece {
    pub lo: u32,
    pub w: u32,
    pub v: PV,
}
pub(crate) type Layer = BTreeMap<Tgt, Vec<Piece>>;

pub(crate) struct VarInfo {
    pub name: Rc<str>,
    pub ty: Ty,
    /// `Cx::value_depth` at its declaration.
    pub depth: u32,
}

pub(crate) type Scope = HashMap<Rc<str>, Binding>;

/// Lexical and control-flow context.
pub(crate) struct Cx {
    pub prefix: String,
    /// Generate indices, appended to declared names.
    pub suffix: String,
    pub scopes: Vec<Scope>,
    /// Pending assignments, innermost branch last.
    pub layers: Vec<Layer>,
    pub vars: Vec<VarInfo>,
    /// Condition under which the current statement runs.
    pub path: Node,
    /// Nesting of value blocks and function bodies; only variables of the current one are assignable.
    pub value_depth: u32,
    pub fn_depth: u32,
    pub block: Option<u32>,
    /// Last assignment to each signal, for messages.
    pub assigned_at: HashMap<u32, Span>,
    pub failed: bool,
}

struct Work {
    module: Rc<Module>,
    scope: Scope,
    prefix: String,
    label: String,
    depth: u32,
}

pub struct Elab {
    pub(crate) prog: Rc<Program>,
    pub(crate) top: HashMap<Rc<str>, TopItem>,
    consts: HashMap<Rc<str>, Option<Value>>,
    enums: HashMap<Rc<str>, Option<Ty>>,
    pub g: Graph,
    pub sigs: Vec<ESig>,
    pub mems: Vec<EMem>,
    pub asserts: Vec<Assertion>,
    pub diags: Vec<Diag>,
    seen: HashSet<(Span, String)>,
    work: Vec<Work>,
    blocks: u32,
    depth: u32,
    instance: Option<String>,
    type_depth: u32,
}

pub(crate) const BUILTINS: &[&str] = &[
    "zext", "sext", "trunc", "rep", "raw", "any", "all", "parity", "slt", "sle", "sgt", "sge", "umul", "smul", "reverse",
    "zero", "ones", "clog2", "min", "max", "width",
];

impl Elab {
    pub fn new(prog: Rc<Program>) -> Elab {
        let mut e = Elab {
            top: HashMap::new(),
            consts: HashMap::new(),
            enums: HashMap::new(),
            g: Graph::default(),
            sigs: vec![],
            mems: vec![],
            asserts: vec![],
            diags: prog.errors.clone(),
            seen: HashSet::new(),
            work: vec![],
            blocks: 0,
            depth: 0,
            instance: None,
            type_depth: 0,
            prog: prog.clone(),
        };
        for it in &prog.items {
            let n = it.name();
            if BUILTINS.contains(&&*n.s) {
                e.diags.push(Diag::error(n.span, format!("`{}` is a builtin function", n.s)));
            } else if let Some(old) = e.top.get(&n.s) {
                let d = Diag::error(n.span, format!("`{}` is defined twice", n.s)).note(Some(old.name().span), "first defined here");
                e.diags.push(d);
            } else {
                e.top.insert(n.s.clone(), it.clone());
            }
        }
        e.new_sig("rst".into(), BIT, SigKind::Input, None, Span::default());
        e
    }

    pub fn has_errors(&self) -> bool {
        self.diags.iter().any(|d| d.severity == Severity::Error)
    }

    pub(crate) fn report(&mut self, f: Fail) {
        let (Fail::NeedType(d) | Fail::Error(d)) = f else { return };
        let mut d = *d;
        if self.seen.insert((d.span, d.msg.clone())) {
            if let Some(i) = &self.instance {
                d.notes.push((None, format!("in instance {i}")));
            }
            self.diags.push(d);
        }
    }

    pub(crate) fn cx(&mut self, prefix: String) -> Cx {
        Cx {
            prefix,
            suffix: String::new(),
            scopes: vec![Scope::new()],
            layers: vec![Layer::new()],
            vars: vec![],
            path: self.g.lit(1, 1),
            value_depth: 0,
            fn_depth: 0,
            block: None,
            assigned_at: HashMap::new(),
            failed: false,
        }
    }

    // ---- instances ----

    /// Elaborates `name` as the top module with the given parameter overrides.
    pub fn elaborate_top(&mut self, name: &str, params: &[(String, i128)]) {
        let Some(TopItem::Module(m)) = self.top.get(name).cloned() else {
            self.diags.push(Diag::error(Span::default(), format!("there is no module named `{name}`")));
            return;
        };
        let mut given = HashMap::new();
        for (k, v) in params {
            if !m.params.iter().any(|p| *p.name.s == **k && !p.is_type) {
                self.diags.push(Diag::error(m.name.span, format!("module `{name}` has no `nat` parameter `{k}`")));
                return;
            }
            given.insert(Rc::from(k.as_str()), Arg::Nat(*v));
        }
        let mut cx = self.cx(String::new());
        let r = self
            .bind_params(&mut cx, &m.name, &m.params, given, m.name.span)
            .and_then(|args| self.instantiate(&m, &args, String::new(), true, m.name.span));
        if let Err(f) = r {
            self.report(f);
        }
        while let Some(w) = self.work.pop() {
            self.instance = Some(w.label);
            self.depth = w.depth;
            let mut cx = self.cx(w.prefix);
            cx.scopes = vec![w.scope];
            self.items(&mut cx, &w.module.items);
        }
        self.instance = None;
    }

    /// Creates the port signals of an instance and queues its body.
    fn instantiate(&mut self, m: &Rc<Module>, args: &[Arg], prefix: String, top: bool, span: Span) -> Res<InstInfo> {
        if self.depth > 100 {
            return err(span, format!("instances of `{}` are nested too deeply (recursive instantiation?)", m.name.s));
        }
        let mut cx = self.cx(prefix.clone());
        for (p, a) in m.params.iter().zip(args) {
            cx.scopes[0].insert(p.name.s.clone(), arg_binding(a));
        }
        let mut ports = vec![];
        for p in &m.ports {
            let r = self.port(&mut cx, p, &prefix, top, span).map(|(inner, outer)| {
                ports.push((p.name.s.clone(), outer));
                inner
            });
            self.declare_or_poison(&mut cx, &p.name, r);
        }
        let label = match prefix.strip_suffix('.') {
            None => format!("top (`{}{}`)", m.name.s, show_args(args)),
            Some(p) => format!("`{p}` (`{}{}`)", m.name.s, show_args(args)),
        };
        let scope = cx.scopes.swap_remove(0);
        self.work.push(Work { module: m.clone(), scope, prefix, label, depth: self.depth + 1 });
        Ok(InstInfo { module: m.name.s.clone(), ports })
    }

    pub(crate) fn new_sig(&mut self, name: String, ty: Ty, kind: SigKind, reset: Option<Bits>, span: Span) -> u32 {
        self.sigs.push(ESig { name, ty, kind, reset, drivers: BTreeMap::new(), span });
        self.sigs.len() as u32 - 1
    }

    /// Returns the binding inside the module and the view from its parent.
    fn port(&mut self, cx: &mut Cx, p: &Port, prefix: &str, top: bool, inst: Span) -> Res<(Binding, PortBind)> {
        let name = format!("{prefix}{}", p.name.s);
        let span = p.name.span;
        let (in_kind, out_kind) = if top { (SigKind::Input, SigKind::Output) } else { (SigKind::Wire, SigKind::Wire) };
        const CHILD_OUT: Access = Access::Read("an output of the instance");
        Ok(match &p.kind {
            PortKind::In(t) => {
                let ty = self.ty(cx, t)?;
                // An undriven input is the instantiating module's mistake: report it there.
                let s = self.new_sig(name, ty, in_kind, None, if top { span } else { inst });
                (Binding::Sig(s, Access::Read("an input port")), PortBind::Sig(s, Access::Drive))
            }
            PortKind::Out(t) => {
                let ty = self.ty(cx, t)?;
                let s = self.new_sig(name, ty, out_kind, None, span);
                (Binding::Sig(s, Access::Drive), PortBind::Sig(s, CHILD_OUT))
            }
            PortKind::OutReg(t, reset) => {
                let ty = self.ty(cx, t)?;
                let reset = self.reset_value(cx, reset.as_ref(), &ty)?;
                let s = self.new_sig(name.clone(), ty.clone(), SigKind::Reg, reset, span);
                if top {
                    // The register keeps the port's name; a separate output signal mirrors it.
                    let node = self.sig_ref(s);
                    let o = self.new_sig(name, ty, SigKind::Output, None, span);
                    self.drive(o, 0, node, span)?;
                }
                (Binding::Sig(s, Access::Next), PortBind::Sig(s, CHILD_OUT))
            }
            PortKind::Bundle(b) => {
                let (inner, outer) = self.bundle_port(cx, b, false, &name, top, (span, inst))?;
                (Binding::Bundle(inner), PortBind::Bundle(outer))
            }
        })
    }

    fn bundle_port(&mut self, cx: &mut Cx, b: &BundleType, flip: bool, name: &str, top: bool, (span, inst): (Span, Span)) -> Res<(BundleRef, BundleRef)> {
        let (bn, args, flip) = match b {
            BundleType::Array { elem, len, flip: f } => {
                let n = self.count(cx, len, "array length")?;
                let (mut i, mut o) = (vec![], vec![]);
                for k in 0..n {
                    let (a, b) = self.bundle_port(cx, elem, flip ^ f, &format!("{name}[{k}]"), top, (span, inst))?;
                    i.push(a);
                    o.push(b);
                }
                return Ok((BundleRef::Many(i), BundleRef::Many(o)));
            }
            BundleType::Named { name, args, flip: f } => (name, args, flip ^ f),
        };
        let Some(TopItem::Bundle(def)) = self.top.get(&bn.s).cloned() else {
            return err(bn.span, format!("`{}` is not a bundle", bn.s));
        };
        let given = self.generic_args(cx, &def.name, &def.params, args, bn.span)?;
        let mut fcx = self.cx(String::new());
        let args = self.bind_params(&mut fcx, &def.name, &def.params, given, bn.span)?;
        let ty = format!("{}{}", bn.s, show_args(&args));
        let (mut inner, mut outer): (Vec<(Rc<str>, u32, Access)>, Vec<_>) = (vec![], vec![]);
        for (out, f, t) in &def.fields {
            if inner.iter().any(|(n, _, _)| *n == f.s) {
                return err(f.span, format!("field `{}` is declared twice", f.s));
            }
            let fty = self.ty(&mut fcx, t)?;
            let drives = *out != flip;
            let kind = match (top, drives) {
                (true, true) => SigKind::Output,
                (true, false) => SigKind::Input,
                _ => SigKind::Wire,
            };
            let s = self.new_sig(format!("{name}.{}", f.s), fty, kind, None, if top || drives { span } else { inst });
            let (i, o) = if drives {
                (Access::Drive, Access::Read("an output of the instance"))
            } else {
                (Access::Read("an input of this module"), Access::Drive)
            };
            inner.push((f.s.clone(), s, i));
            outer.push((f.s.clone(), s, o));
        }
        let one = |fields| BundleRef::One(Rc::new(BundleInst { ty: ty.clone(), fields }));
        Ok((one(inner), one(outer)))
    }

    // ---- generics and types ----

    /// Evaluates explicit generic arguments in the caller's context.
    fn generic_args(&mut self, cx: &mut Cx, def: &Name, params: &[Param], args: &[GenericArg], span: Span) -> Res<HashMap<Rc<str>, Arg>> {
        let mut out = HashMap::new();
        for (i, a) in args.iter().enumerate() {
            let p = match &a.name {
                Some(n) => match params.iter().find(|p| p.name.s == n.s) {
                    Some(p) => p,
                    None => return err(n.span, format!("`{}` has no parameter `{}`", def.s, n.s)),
                },
                None => match params.get(i) {
                    Some(p) => p,
                    None => return err(span, format!("`{}` takes {} parameter(s), {} given", def.s, params.len(), args.len())),
                },
            };
            let v = self.generic_value(cx, p, &a.value)?;
            if out.insert(p.name.s.clone(), v).is_some() {
                return err(span, format!("parameter `{}` is given twice", p.name.s));
            }
        }
        Ok(out)
    }

    fn generic_value(&mut self, cx: &mut Cx, p: &Param, v: &GenericValue) -> Res<Arg> {
        match (p.is_type, v) {
            (true, GenericValue::Type(t)) => Ok(Arg::Type(self.ty(cx, t)?)),
            (true, GenericValue::Expr(e)) => match self.expr_as_type(cx, e)? {
                Some(t) => Ok(Arg::Type(t)),
                None => err(e.span, format!("parameter `{}` is a type", p.name.s)),
            },
            (false, GenericValue::Expr(e)) => Ok(Arg::Nat(self.nat(cx, e)?)),
            (false, GenericValue::Type(t)) => err(t.span, format!("parameter `{}` is a `nat`, not a type", p.name.s)),
        }
    }

    /// Completes `given` with defaults and binds all parameters in the innermost scope of `cx`.
    fn bind_params(&mut self, cx: &mut Cx, def: &Name, params: &[Param], mut given: HashMap<Rc<str>, Arg>, span: Span) -> Res<Vec<Arg>> {
        let mut out = vec![];
        for p in params {
            let v = match (given.remove(&p.name.s), &p.default) {
                (Some(v), _) => v,
                (None, Some(d)) => self.generic_value(cx, p, d)?,
                (None, None) => return err(span, format!("missing parameter `{}` of `{}`", p.name.s, def.s)),
            };
            if let Some(s) = cx.scopes.last_mut() {
                s.insert(p.name.s.clone(), arg_binding(&v));
            }
            out.push(v);
        }
        Ok(out)
    }

    pub(crate) fn check_width(&self, w: u64, span: Span) -> Res<()> {
        if w == 0 || w > MAX_WIDTH as u64 {
            return err(span, format!("width {w} is out of range (1 to {MAX_WIDTH})"));
        }
        Ok(())
    }

    /// A positive compile-time count.
    pub(crate) fn count(&mut self, cx: &mut Cx, e: &Expr, what: &str) -> Res<u32> {
        let n = self.nat(cx, e)?;
        if n < 1 || n > MAX_WIDTH as i128 {
            return err(e.span, format!("{what} is {n}, but must be 1 to {MAX_WIDTH}"));
        }
        Ok(n as u32)
    }

    pub(crate) fn ty(&mut self, cx: &mut Cx, t: &TypeExpr) -> Res<Ty> {
        match &t.kind {
            TypeKind::Bits(None) => Ok(BIT),
            TypeKind::Bits(Some(e)) => Ok(Ty::Bits(self.count(cx, e, "width")?)),
            TypeKind::Nat => err(t.span, "`nat` is a compile-time type and cannot be used for hardware"),
            TypeKind::Array(e, n) => {
                let et = self.ty(cx, e)?;
                let n = self.count(cx, n, "array length")?;
                self.check_width(et.width() as u64 * n as u64, t.span)?;
                Ok(Ty::Array(Arc::new(et), n))
            }
            TypeKind::Named(n, args) => match self.named_type(cx, n, args)? {
                Some(t) => Ok(t),
                None => err(n.span, format!("`{}` is not a type", n.s)),
            },
        }
    }

    pub(crate) fn named_type(&mut self, cx: &mut Cx, n: &Name, args: &[GenericArg]) -> Res<Option<Ty>> {
        match self.lookup(cx, &n.s) {
            Some(Binding::Type(t)) if args.is_empty() => return Ok(Some(t)),
            Some(Binding::Poison) => return Err(Fail::Silent),
            Some(_) => return Ok(None),
            None => {}
        }
        if self.type_depth > 50 {
            return err(n.span, format!("type `{}` is defined in terms of itself", n.s));
        }
        self.type_depth += 1;
        let r = self.top_type(cx, n, args);
        self.type_depth -= 1;
        r
    }

    fn top_type(&mut self, cx: &mut Cx, n: &Name, args: &[GenericArg]) -> Res<Option<Ty>> {
        let Some(item) = self.top.get(&n.s).cloned() else {
            return err(n.span, format!("unknown name `{}`", n.s));
        };
        if !matches!(item, TopItem::Struct(_)) && !args.is_empty() {
            return err(n.span, format!("`{}` takes no parameters", n.s));
        }
        match item {
            TopItem::Alias(a) => {
                let mut c = self.cx(String::new());
                Ok(Some(self.ty(&mut c, &a.ty)?))
            }
            TopItem::Enum(e) => {
                if let Some(t) = self.enums.get(&n.s) {
                    return t.clone().map(Some).ok_or(Fail::Silent);
                }
                let r = self.enum_type(&e);
                self.enums.insert(n.s.clone(), r.as_ref().ok().cloned());
                Ok(Some(r?))
            }
            TopItem::Struct(s) => {
                let given = self.generic_args(cx, &s.name, &s.params, args, n.span)?;
                let mut c = self.cx(String::new());
                let args = self.bind_params(&mut c, &s.name, &s.params, given, n.span)?;
                let mut fields: Vec<Field> = vec![];
                let mut w = 0u64;
                for (f, t) in s.fields.iter().rev() {
                    if fields.iter().any(|x| *x.name == *f.s) {
                        return err(f.span, format!("field `{}` is declared twice", f.s));
                    }
                    let ty = self.ty(&mut c, t)?;
                    let lo = w as u32;
                    w += ty.width() as u64;
                    self.check_width(w, s.name.span)?;
                    fields.push(Field { name: Arc::from(&*f.s), ty, lo });
                }
                fields.reverse();
                self.check_width(w, s.name.span)?;
                Ok(Some(Ty::Struct(Arc::new(StructTy { def: Arc::from(&*n.s), args, fields, w: w as u32 }))))
            }
            _ => Ok(None),
        }
    }

    fn enum_type(&mut self, e: &Enum) -> Res<Ty> {
        let mut cx = self.cx(String::new());
        if e.variants.is_empty() {
            return err(e.name.span, "an enum needs at least one variant");
        }
        let mut vals: Vec<(&Name, i128)> = vec![];
        let mut next = 0;
        for (n, v) in &e.variants {
            if let Some(v) = v {
                next = self.nat(&mut cx, v)?;
            }
            if let Some(o) = vals.iter().find(|o| o.0.s == n.s || o.1 == next) {
                let what = if o.0.s == n.s { "name".into() } else { format!("encoding {next}") };
                return Err(Diag::error(n.span, format!("duplicate enum {what}")).note(Some(o.0.span), "already used here").into());
            }
            if next < 0 {
                return err(n.span, "enum encodings cannot be negative");
            }
            vals.push((n, next));
            next += 1;
        }
        let max = vals.iter().map(|v| v.1).max().unwrap_or(0);
        let w = match &e.ty {
            Some(t) => match self.ty(&mut cx, t)? {
                Ty::Bits(w) => w,
                _ => return err(t.span, "the representation of an enum must be `bits<N>`"),
            },
            None => clog2(max as u128 + 1),
        };
        if let Some(v) = vals.iter().find(|v| w < 127 && v.1 >> w != 0) {
            return err(v.0.span, format!("encoding {} does not fit in {w} bits", v.1));
        }
        let variants = vals.iter().map(|v| (Arc::from(&*v.0.s), Bits::from_i128(w, v.1))).collect();
        Ok(Ty::Enum(Arc::new(EnumTy { name: Arc::from(&*e.name.s), w, variants })))
    }

    pub(crate) fn expr_as_type(&mut self, cx: &mut Cx, e: &Expr) -> Res<Option<Ty>> {
        match &e.kind {
            ExprKind::Type(t) => Ok(Some(self.ty(cx, t)?)),
            ExprKind::Name(s) if self.lookup(cx, s).is_some() || self.top.contains_key(s) => {
                self.named_type(cx, &Name { s: s.clone(), span: e.span }, &[])
            }
            _ => Ok(None),
        }
    }

    // ---- scopes ----

    pub(crate) fn lookup(&self, cx: &Cx, n: &str) -> Option<Binding> {
        cx.scopes.iter().rev().find_map(|s| s.get(n)).cloned()
    }

    pub(crate) fn declare(&mut self, cx: &mut Cx, n: &Name, b: Binding) -> Res<()> {
        if BUILTINS.contains(&&*n.s) {
            return err(n.span, format!("`{}` is a builtin function", n.s));
        }
        if &*n.s == "_" {
            return err(n.span, "`_` is not a name");
        }
        if self.lookup(cx, &n.s).is_some() {
            return err(n.span, format!("`{}` is already declared in this module or function", n.s));
        }
        if let Some(s) = cx.scopes.last_mut() {
            s.insert(n.s.clone(), b);
        }
        Ok(())
    }

    /// Declares `n` with the result of `r`, or poisons it.
    pub(crate) fn declare_or_poison(&mut self, cx: &mut Cx, n: &Name, r: Res<Binding>) {
        let b = match r {
            Ok(b) => b,
            Err(f) => {
                self.report(f);
                cx.failed = true;
                Binding::Poison
            }
        };
        if let Err(f) = self.declare(cx, n, b) {
            self.report(f);
            cx.failed = true;
        }
    }

    // ---- module items ----

    /// Items of a module or generate body, in the current innermost scope.
    fn items(&mut self, cx: &mut Cx, items: &[Item]) {
        // 1. `let`s are visible everywhere and evaluated on first use.
        for it in items {
            if let ItemKind::Let { name, ty, value } = &it.kind {
                let l = LazyLet { name: name.clone(), ty: ty.clone(), value: value.clone(), suffix: cx.suffix.clone() };
                self.declare_or_poison(cx, name, Ok(Binding::Lazy(Rc::new(l))));
            }
        }
        // 2. Declarations.
        for it in items {
            self.reset_flow(cx);
            let (name, r) = match &it.kind {
                ItemKind::Wire { name, ty, .. } => {
                    let r = self.ty(cx, ty).map(|t| Binding::Sig(self.new_sig(cx.full(name), t, SigKind::Wire, None, name.span), Access::Drive));
                    (name, r)
                }
                ItemKind::Reg { name, ty, reset } => (name, self.reg_decl(cx, name, ty, reset.as_ref())),
                ItemKind::Mem { name, ty, init } => (name, self.mem_decl(cx, name, ty, init.as_ref())),
                ItemKind::Inst { name, module, args, .. } => (name, self.inst_decl(cx, name, module, args)),
                _ => continue,
            };
            self.declare_or_poison(cx, name, r);
        }
        // 3. Behaviour.
        for it in items {
            self.reset_flow(cx);
            if let Err(f) = self.item(cx, it) {
                self.report(f);
            }
        }
    }

    fn reset_flow(&mut self, cx: &mut Cx) {
        cx.layers = vec![Layer::new()];
        cx.vars.clear();
        cx.path = self.g.lit(1, 1);
        cx.block = None;
        cx.assigned_at.clear();
        cx.failed = false;
    }

    fn reset_value(&mut self, cx: &mut Cx, e: Option<&Expr>, ty: &Ty) -> Res<Option<Bits>> {
        let Some(e) = e else { return Ok(None) };
        let n = self.typed(cx, e, ty)?;
        match self.g.as_const(n) {
            Some(b) => Ok(Some(b.clone())),
            None => err(e.span, "a reset value must be a compile-time constant"),
        }
    }

    fn reg_decl(&mut self, cx: &mut Cx, name: &Name, ty: &TypeExpr, reset: Option<&Expr>) -> Res<Binding> {
        let t = self.ty(cx, ty)?;
        let reset = self.reset_value(cx, reset, &t)?;
        Ok(Binding::Sig(self.new_sig(cx.full(name), t, SigKind::Reg, reset, name.span), Access::Next))
    }

    fn mem_decl(&mut self, cx: &mut Cx, name: &Name, ty: &TypeExpr, init: Option<&MemInit>) -> Res<Binding> {
        let TypeKind::Array(et, n) = &ty.kind else {
            return err(ty.span, "a memory needs an array type, e.g. `[bits<32>; 1024]`");
        };
        let et = self.ty(cx, et)?;
        let depth = self.nat(cx, n)?;
        if !(1..=1i128 << 32).contains(&depth) {
            return err(n.span, format!("memory depth is {depth}, but must be 1 to 2^32"));
        }
        let depth = depth as u64;
        let w = et.width();
        let init = match init {
            None => vec![],
            Some(MemInit::Value(e)) => {
                if depth * w as u64 > MAX_WIDTH as u64 {
                    return err(e.span, "initialiser too large; use `file(\"...\")`");
                }
                let n = self.typed(cx, e, &Ty::Array(Arc::new(et.clone()), depth as u32))?;
                match self.g.as_const(n) {
                    Some(b) => (0..depth as u32).map(|i| b.slice(i * w, w)).collect(),
                    None => return err(e.span, "initial memory contents must be compile-time constant"),
                }
            }
            Some(MemInit::File(f, span)) => {
                let base = self.prog.sources.files.get(span.file as usize).and_then(|f| f.path.parent()).map(|p| p.to_path_buf());
                let path = base.unwrap_or_default().join(&**f);
                match std::fs::read_to_string(&path).map_err(|e| e.to_string()).and_then(|t| parse_hex(&t, w, depth)) {
                    Ok(v) => v,
                    Err(e) => return err(*span, format!("{}: {e}", path.display())),
                }
            }
        };
        self.mems.push(EMem { name: cx.full(name), ty: et, depth, init, writes: vec![], writer: None });
        Ok(Binding::Mem(self.mems.len() as u32 - 1))
    }

    fn inst_decl(&mut self, cx: &mut Cx, name: &Name, module: &Name, args: &[GenericArg]) -> Res<Binding> {
        let m = match self.top.get(&module.s) {
            Some(TopItem::Module(m)) => m.clone(),
            Some(_) => return err(module.span, format!("`{}` is not a module", module.s)),
            None => return err(module.span, format!("unknown module `{}`", module.s)),
        };
        let given = self.generic_args(cx, &m.name, &m.params, args, module.span)?;
        let mut pcx = self.cx(String::new());
        let args = self.bind_params(&mut pcx, &m.name, &m.params, given, module.span)?;
        let info = self.instantiate(&m, &args, cx.full(name) + ".", false, module.span)?;
        Ok(Binding::Inst(Rc::new(info)))
    }

    fn item(&mut self, cx: &mut Cx, it: &Item) -> Res<()> {
        match &it.kind {
            ItemKind::Wire { name, value: Some(v), .. } => {
                let Some(Binding::Sig(s, _)) = self.lookup(cx, &name.s) else { return Err(Fail::Silent) };
                let ty = self.sigs[s as usize].ty.clone();
                let n = self.typed(cx, v, &ty)?;
                self.drive(s, 0, n, name.span)
            }
            ItemKind::Wire { .. } | ItemKind::Reg { .. } | ItemKind::Mem { .. } => Ok(()),
            ItemKind::Let { name, .. } => match self.lookup(cx, &name.s) {
                Some(Binding::Lazy(l)) => self.force_let(cx, &l).map(|_| ()),
                _ => Ok(()),
            },
            ItemKind::Inst { name, conns, .. } => {
                let Some(Binding::Inst(info)) = self.lookup(cx, &name.s) else { return Err(Fail::Silent) };
                for (i, (p, e)) in conns.iter().enumerate() {
                    let r = if conns[..i].iter().any(|(n, _)| n.s == p.s) {
                        err(p.span, format!("port `{}` is connected twice", p.s))
                    } else {
                        self.connect_port(cx, &info, p, e)
                    };
                    if let Err(f) = r {
                        self.report(f);
                    }
                }
                Ok(())
            }
            ItemKind::Assign { place, op, value } => {
                let p = self.place(cx, place, *op)?;
                let n = self.typed(cx, value, &p.ty)?;
                match p.as_static() {
                    Some((Tgt::Sig(s), lo)) => self.drive(s, lo, n, place.span),
                    _ => err_note(place.span, "a module-level assignment needs a compile-time index", "use a `logic` block to assign through a signal index"),
                }
            }
            ItemKind::Connect { a, b } => {
                let x = self.bundle(cx, a)?;
                let y = self.bundle(cx, b)?;
                self.connect(&x, &y, a.span.to(b.span))
            }
            ItemKind::Logic(b) => {
                self.blocks += 1;
                cx.block = Some(self.blocks);
                self.scoped_stmts(cx, b);
                self.finish_block(cx);
                Ok(())
            }
            ItemKind::For { range, body } => {
                let old = cx.suffix.clone();
                for i in self.range(cx, range)? {
                    cx.suffix = format!("{old}[{i}]");
                    cx.scopes.push(Scope::new());
                    self.declare_or_poison(cx, &range.var, Ok(Binding::Value(Value::Nat(i))));
                    self.items(cx, body);
                    cx.scopes.pop();
                }
                cx.suffix = old;
                Ok(())
            }
            ItemKind::If { cond, then, els } => {
                let Value::Bool(c) = self.expr(cx, cond, None)? else {
                    return err_note(cond.span, "a module-level `if` needs a compile-time condition", "use a `logic` block or an `if` expression for run-time conditions");
                };
                cx.scopes.push(Scope::new());
                self.items(cx, if c { then } else { els });
                cx.scopes.pop();
                Ok(())
            }
            ItemKind::Assert { cond, msg, is_static } => self.assertion(cx, cond, msg, *is_static, it.span),
        }
    }

    fn connect_port(&mut self, cx: &mut Cx, info: &InstInfo, p: &Name, e: &Expr) -> Res<()> {
        match info.port(&p.s) {
            None => info.no_port(p),
            Some(PortBind::Sig(s, Access::Drive)) => {
                let ty = self.sigs[*s as usize].ty.clone();
                let n = self.typed(cx, e, &ty)?;
                self.drive(*s, 0, n, p.span)
            }
            Some(PortBind::Sig(..)) => err_note(p.span, format!("`{}` is an output of `{}`", p.s, info.module), "read outputs with a dot, e.g. `inst.port`"),
            Some(PortBind::Bundle(b)) => {
                let o = self.bundle(cx, e)?;
                self.connect(b, &o, p.span.to(e.span))
            }
        }
    }

    fn bundle(&mut self, cx: &mut Cx, e: &Expr) -> Res<BundleRef> {
        match self.as_bundle(cx, e)? {
            Some(b) => Ok(b),
            None => err(e.span, "expected a bundle port"),
        }
    }

    /// The bundle (or array of bundles) denoted by `e`, if it is one.
    pub(crate) fn as_bundle(&mut self, cx: &mut Cx, e: &Expr) -> Res<Option<BundleRef>> {
        match &e.kind {
            ExprKind::Name(s) => match self.lookup(cx, s) {
                Some(Binding::Bundle(b)) => Ok(Some(b)),
                Some(Binding::Poison) => Err(Fail::Silent),
                _ => Ok(None),
            },
            ExprKind::Field(b, f) => {
                let ExprKind::Name(s) = &b.kind else { return Ok(None) };
                match self.lookup(cx, s) {
                    Some(Binding::Inst(i)) => Ok(match i.port(&f.s) {
                        Some(PortBind::Bundle(b)) => Some(b.clone()),
                        _ => None,
                    }),
                    Some(Binding::Poison) => Err(Fail::Silent),
                    _ => Ok(None),
                }
            }
            ExprKind::Index(b, i) => {
                let Some(BundleRef::Many(v)) = self.as_bundle(cx, b)? else { return Ok(None) };
                let Value::Nat(k) = self.expr(cx, i, None)? else {
                    return err_note(i.span, "a bundle array needs a compile-time index", "copy the field you need to an array of signals and index that");
                };
                match usize::try_from(k).ok().and_then(|k| v.get(k)) {
                    Some(b) => Ok(Some(b.clone())),
                    None => err(i.span, format!("index {k} is out of range for {} bundles", v.len())),
                }
            }
            _ => Ok(None),
        }
    }

    fn connect(&mut self, a: &BundleRef, b: &BundleRef, span: Span) -> Res<()> {
        match (a, b) {
            (BundleRef::One(a), BundleRef::One(b)) => {
                if a.ty != b.ty {
                    return err(span, format!("cannot connect bundle `{}` to `{}`", a.ty, b.ty));
                }
                for ((n, sa, aa), (_, sb, ab)) in a.fields.iter().zip(&b.fields) {
                    let (dst, src) = match (aa, ab) {
                        (Access::Drive, Access::Read(_)) => (*sa, *sb),
                        (Access::Read(_), Access::Drive) => (*sb, *sa),
                        _ => {
                            let note = "connect instance ports of opposite orientation, or an instance port to a port of this module with the same orientation";
                            return err_note(span, format!("both ends have the same direction for field `{n}`"), note);
                        }
                    };
                    let node = self.sig_ref(src);
                    self.drive(dst, 0, node, span)?;
                }
                Ok(())
            }
            (BundleRef::Many(a), BundleRef::Many(b)) if a.len() == b.len() => a.iter().zip(b).try_for_each(|(x, y)| self.connect(x, y, span)),
            _ => err(span, "bundle arrays have different shapes"),
        }
    }

    pub(crate) fn sig_ref(&mut self, s: u32) -> Node {
        let w = self.sigs[s as usize].ty.width();
        self.g.raw(Op::Sig(s, 0), w)
    }

    /// Adds a driver for bits `lo..` of a signal.
    pub(crate) fn drive(&mut self, s: u32, lo: u32, node: Node, span: Span) -> Res<()> {
        let w = self.g.width(node);
        let sig = &mut self.sigs[s as usize];
        if let Some((_, d)) = sig.drivers.range(..lo + w).next_back().filter(|(_, d)| d.lo + d.w > lo) {
            let (l, h) = (lo.max(d.lo), (lo + w).min(d.lo + d.w));
            let what = format!("{}{}", sig.name, sig.ty.describe(l, h - l));
            let note = if d.span == span { "driven here, in another iteration" } else { "also driven here" };
            return Err(Diag::error(span, format!("`{what}` has more than one driver")).note(Some(d.span), note).into());
        }
        sig.drivers.insert(lo, Driver { lo, w, node, span });
        Ok(())
    }

    pub(crate) fn assertion(&mut self, cx: &mut Cx, cond: &Expr, msg: &str, is_static: bool, span: Span) -> Res<()> {
        let c = self.expr(cx, cond, None)?;
        if is_static {
            return match c {
                Value::Bool(true) => Ok(()),
                Value::Bool(false) => err(span, format!("static assertion failed: {msg}")),
                _ => err(cond.span, "`static_assert` needs a compile-time condition"),
            };
        }
        let c = self.coerce(c, &BIT, cond.span)?;
        let nc = self.g.not(c);
        let fail = self.g.and(cx.path, nc);
        let name = cx.prefix.strip_suffix('.').unwrap_or("top");
        let msg = format!("{}: assertion failed in {name}: {msg}", self.prog.sources.position(span));
        self.asserts.push(Assertion { fail, msg });
        Ok(())
    }

    pub(crate) fn range(&mut self, cx: &mut Cx, r: &ForRange) -> Res<std::ops::Range<i128>> {
        let (lo, hi) = (self.nat(cx, &r.lo)?, self.nat(cx, &r.hi)?);
        let hi = if r.inclusive { hi + 1 } else { hi };
        if hi - lo > MAX_WIDTH as i128 {
            return err(r.hi.span, format!("loop runs {} times (limit {MAX_WIDTH})", hi - lo));
        }
        Ok(lo..hi)
    }

    /// Evaluates a module-level `let` in its own scope and binds the result.
    pub(crate) fn force_let(&mut self, cx: &mut Cx, l: &LazyLet) -> Res<Value> {
        let s = &l.name.s;
        let at = cx.scopes.iter().rposition(|x| x.contains_key(s)).unwrap_or(0);
        let deeper = cx.scopes.split_off(at + 1);
        cx.scopes[at].insert(s.clone(), Binding::Busy);
        let mut c = self.cx(cx.prefix.clone());
        c.scopes = std::mem::take(&mut cx.scopes);
        c.suffix = l.suffix.clone();
        let r = self.let_value(&mut c, l.ty.as_ref(), &l.value).and_then(|v| match v {
            Value::Hw(n, ty) => {
                let id = self.new_sig(c.full(&l.name), ty.clone(), SigKind::Wire, None, l.name.span);
                self.drive(id, 0, n, l.name.span)?;
                Ok((Binding::Sig(id, Access::Read("a `let`")), Value::Hw(self.sig_ref(id), ty)))
            }
            v => Ok((Binding::Value(v.clone()), v)),
        });
        cx.scopes = c.scopes;
        let (b, r) = match r {
            Ok((b, v)) => (b, Ok(v)),
            Err(f) => {
                self.report(f);
                (Binding::Poison, Err(Fail::Silent))
            }
        };
        cx.scopes[at].insert(s.clone(), b);
        cx.scopes.extend(deeper);
        r
    }

    /// Value of a top-level `const`.
    pub(crate) fn constant(&mut self, c: &Const) -> Res<Value> {
        match self.consts.get(&c.name.s) {
            Some(Some(v)) => return Ok(v.clone()),
            Some(None) => return err(c.name.span, format!("constant `{}` is erroneous or depends on itself", c.name.s)),
            None => {}
        }
        self.consts.insert(c.name.s.clone(), None);
        let mut cx = self.cx(String::new());
        let v = self.let_value(&mut cx, Some(&c.ty), &c.value)?;
        if matches!(v, Value::Hw(n, _) if self.g.as_const(n).is_none()) {
            return err(c.value.span, "a `const` must be a compile-time constant");
        }
        self.consts.insert(c.name.s.clone(), Some(v.clone()));
        Ok(v)
    }
}

impl Cx {
    /// Hierarchical name of something declared here.
    pub fn full(&self, n: &Name) -> String {
        format!("{}{}{}", self.prefix, n.s, self.suffix)
    }
}

pub(crate) fn arg_binding(a: &Arg) -> Binding {
    match a {
        Arg::Nat(n) => Binding::Value(Value::Nat(*n)),
        Arg::Type(t) => Binding::Type(t.clone()),
    }
}

/// Parses the text format of `file("...")` and of the `load` command of simulation scripts.
pub fn parse_hex(text: &str, w: u32, depth: u64) -> Result<Vec<Bits>, String> {
    let mut out: Vec<Bits> = vec![];
    let mut at = 0u64;
    for (ln, line) in text.lines().enumerate() {
        for tok in line.split("//").next().unwrap_or("").split_whitespace() {
            let bad = |m: &str| format!("line {}: {m} `{tok}`", ln + 1);
            if let Some(a) = tok.strip_prefix('@') {
                at = u64::from_str_radix(a, 16).map_err(|_| bad("bad address"))?;
                continue;
            }
            let mut b = Bits::zero(w);
            for (n, c) in tok.chars().rev().filter(|c| *c != '_').enumerate() {
                let d = c.to_digit(16).ok_or_else(|| bad("bad hexadecimal word"))?;
                for i in (0..4).filter(|i| d >> i & 1 != 0) {
                    if n as u32 * 4 + i >= w {
                        return Err(bad(&format!("wider than {w} bits:")));
                    }
                    b.set_bit(n as u32 * 4 + i, true);
                }
            }
            if at >= depth {
                return Err(bad(&format!("beyond the {depth} words of the memory:")));
            }
            if out.len() <= at as usize {
                out.resize(at as usize + 1, Bits::zero(w));
            }
            out[at as usize] = b;
            at += 1;
        }
    }
    Ok(out)
}
