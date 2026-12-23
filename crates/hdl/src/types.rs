//! Data types.

use crate::bits::Bits;
use std::fmt;
use std::sync::Arc as Rc;

#[derive(Clone)]
pub enum Ty {
    Bits(u32),
    Enum(Rc<EnumTy>),
    Struct(Rc<StructTy>),
    Array(Rc<Ty>, u32),
}

pub struct EnumTy {
    pub name: Rc<str>,
    pub w: u32,
    pub variants: Vec<(Rc<str>, Bits)>,
}

pub struct Field {
    pub name: Rc<str>,
    pub ty: Ty,
    /// Position of its least significant bit.
    pub lo: u32,
}

/// Argument of a generic definition.
#[derive(Clone, PartialEq)]
pub enum Arg {
    Nat(i128),
    Type(Ty),
}

pub struct StructTy {
    /// Name of the definition, without arguments.
    pub def: Rc<str>,
    pub args: Vec<Arg>,
    pub fields: Vec<Field>,
    pub w: u32,
}

impl StructTy {
    pub fn field(&self, name: &str) -> Option<&Field> {
        self.fields.iter().find(|f| &*f.name == name)
    }
}

pub const BIT: Ty = Ty::Bits(1);

impl PartialEq for Ty {
    fn eq(&self, o: &Ty) -> bool {
        match (self, o) {
            (Ty::Bits(a), Ty::Bits(b)) => a == b,
            (Ty::Enum(a), Ty::Enum(b)) => a.name == b.name,
            (Ty::Struct(a), Ty::Struct(b)) => a.def == b.def && a.args == b.args,
            (Ty::Array(a, n), Ty::Array(b, m)) => n == m && a == b,
            _ => false,
        }
    }
}

impl Ty {
    pub fn width(&self) -> u32 {
        match self {
            Ty::Bits(w) => *w,
            Ty::Enum(e) => e.w,
            Ty::Struct(s) => s.w,
            Ty::Array(t, n) => t.width() * n,
        }
    }
    /// Calls `f(lo, width)` for every scalar part, least significant first.
    pub fn leaves(&self, lo: u32, f: &mut impl FnMut(u32, u32)) {
        match self {
            Ty::Bits(w) => f(lo, *w),
            Ty::Enum(e) => f(lo, e.w),
            Ty::Struct(s) => s.fields.iter().rev().for_each(|x| x.ty.leaves(lo + x.lo, f)),
            Ty::Array(t, n) => (0..*n).for_each(|i| t.leaves(lo + i * t.width(), f)),
        }
    }
    /// Name suffix for bits `lo..lo+w`: `.rd`, `[3]`, `[7:4]`...
    pub fn describe(&self, lo: u32, w: u32) -> String {
        if lo == 0 && w == self.width() {
            return String::new();
        }
        match self {
            Ty::Struct(s) => {
                for f in &s.fields {
                    if f.lo <= lo && lo + w <= f.lo + f.ty.width() {
                        return format!(".{}{}", f.name, f.ty.describe(lo - f.lo, w));
                    }
                }
            }
            Ty::Array(t, _) => {
                let ew = t.width();
                if lo / ew == (lo + w - 1) / ew {
                    return format!("[{}]{}", lo / ew, t.describe(lo % ew, w));
                }
            }
            _ => {}
        }
        if w == 1 { format!("[{lo}]") } else { format!("[{}:{lo}]", lo + w - 1) }
    }
    /// Resolves a textual suffix (`.rd`, `[3]`, `[7:4]`, combined) to a bit range.
    pub fn locate(&self, suffix: &str) -> Option<(u32, u32)> {
        if suffix.is_empty() {
            return Some((0, self.width()));
        }
        let add = |base: u32, r: Option<(u32, u32)>| r.map(|(l, w)| (l + base, w));
        if let Some(rest) = suffix.strip_prefix('.') {
            let end = rest.find(['.', '[']).unwrap_or(rest.len());
            let Ty::Struct(s) = self else { return None };
            let f = s.field(&rest[..end])?;
            return add(f.lo, f.ty.locate(&rest[end..]));
        }
        let rest = suffix.strip_prefix('[')?;
        let end = rest.find(']')?;
        let (inner, rest) = (&rest[..end], &rest[end + 1..]);
        if let Some((h, l)) = inner.split_once(':') {
            let (h, l): (u32, u32) = (h.trim().parse().ok()?, l.trim().parse().ok()?);
            if h < l || h >= self.width() {
                return None;
            }
            return add(l, Ty::Bits(h - l + 1).locate(rest));
        }
        let i: u32 = inner.trim().parse().ok()?;
        match self {
            Ty::Array(t, n) if i < *n => add(i * t.width(), t.locate(rest)),
            Ty::Bits(w) if i < *w => add(i, BIT.locate(rest)),
            _ => None,
        }
    }
    /// Human-readable value (enum variants by name).
    pub fn show(&self, v: &Bits) -> String {
        match self {
            Ty::Bits(_) => v.to_string(),
            Ty::Enum(e) => match e.variants.iter().find(|(_, x)| x == v) {
                Some((n, _)) => format!("{}.{n}", e.name),
                None => v.to_string(),
            },
            Ty::Struct(s) => {
                let f: Vec<_> = s.fields.iter().map(|f| format!("{}: {}", f.name, f.ty.show(&v.slice(f.lo, f.ty.width())))).collect();
                format!("{}({})", s.def, f.join(", "))
            }
            Ty::Array(t, n) => {
                let f: Vec<_> = (0..*n).map(|i| t.show(&v.slice(i * t.width(), t.width()))).collect();
                format!("[{}]", f.join(", "))
            }
        }
    }
}

impl fmt::Display for Arg {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Arg::Nat(n) => write!(f, "{n}"),
            Arg::Type(t) => write!(f, "{t}"),
        }
    }
}

pub fn show_args(args: &[Arg]) -> String {
    if args.is_empty() {
        return String::new();
    }
    format!("<{}>", args.iter().map(|a| a.to_string()).collect::<Vec<_>>().join(", "))
}

impl fmt::Display for Ty {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Ty::Bits(1) => write!(f, "bit"),
            Ty::Bits(w) => write!(f, "bits<{w}>"),
            Ty::Enum(e) => write!(f, "{}", e.name),
            Ty::Struct(s) => write!(f, "{}{}", s.def, show_args(&s.args)),
            Ty::Array(t, n) => write!(f, "[{t}; {n}]"),
        }
    }
}

/// Bits needed to number `n` things, at least 1.
pub fn clog2(n: u128) -> u32 {
    if n <= 2 { 1 } else { 128 - (n - 1).leading_zeros() }
}
