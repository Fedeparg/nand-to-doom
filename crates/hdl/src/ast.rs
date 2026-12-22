//! Syntax tree.

use crate::diag::Span;
use std::rc::Rc;

#[derive(Clone, Debug)]
pub struct Name {
    pub s: Rc<str>,
    pub span: Span,
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum UnOp {
    LogicNot,
    BitNot,
    Neg,
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum BinOp {
    LogicOr,
    LogicAnd,
    Eq,
    Ne,
    Lt,
    Le,
    Gt,
    Ge,
    Or,
    Xor,
    And,
    Concat,
    Shl,
    Shr,
    Sra,
    Add,
    Sub,
    Mul,
    Div,
    Rem,
}

#[derive(Clone, Debug)]
pub struct Expr {
    pub kind: ExprKind,
    pub span: Span,
}

#[derive(Clone, Debug)]
pub enum ExprKind {
    Int { value: u128, width: Option<u32>, bin_digits: Option<u32> },
    Name(Rc<str>),
    Rst,
    Field(Box<Expr>, Name),
    Index(Box<Expr>, Box<Expr>),
    /// `x[hi:lo]`
    Slice(Box<Expr>, Box<Expr>, Box<Expr>),
    /// `x[base +: width]`
    Part(Box<Expr>, Box<Expr>, Box<Expr>),
    Unary(UnOp, Box<Expr>),
    Binary(BinOp, Box<Expr>, Box<Expr>),
    Cast(Box<Expr>, TypeExpr),
    Call { name: Name, args: Vec<CallArg>, base: Option<Box<Expr>> },
    Array(Vec<Expr>),
    Repeat(Box<Expr>, Box<Expr>),
    If(Box<Expr>, Box<ValueBlock>, Box<ValueBlock>),
    Match(Vec<Expr>, Vec<Arm<ValueBlock>>),
    /// A type where only `width()` accepts one.
    Type(Box<TypeExpr>),
}

#[derive(Clone, Debug)]
pub struct CallArg {
    pub name: Option<Name>,
    pub value: Expr,
}

#[derive(Clone, Debug)]
pub struct ValueBlock {
    pub stmts: Vec<Stmt>,
    pub value: Expr,
}

#[derive(Clone, Debug)]
pub struct Arm<B> {
    /// Alternatives; each has one pattern per scrutinee element (or a single `Any`).
    pub pats: Vec<Vec<Pat>>,
    pub body: B,
    pub span: Span,
}

#[derive(Clone, Debug)]
pub struct Pat {
    pub kind: PatKind,
    pub span: Span,
}

#[derive(Clone, Debug)]
pub enum PatKind {
    Any,
    Wild { value: u128, care: u128, digits: u32 },
    Value(Expr),
    Range(Expr, Expr),
    /// Alternatives nested inside a tuple pattern.
    Or(Vec<Pat>),
}

#[derive(Clone, Debug)]
pub struct TypeExpr {
    pub kind: TypeKind,
    pub span: Span,
}

#[derive(Clone, Debug)]
pub enum TypeKind {
    Bits(Option<Box<Expr>>),
    Nat,
    Named(Name, Vec<GenericArg>),
    Array(Box<TypeExpr>, Box<Expr>),
}

#[derive(Clone, Debug)]
pub struct GenericArg {
    pub name: Option<Name>,
    pub value: GenericValue,
}

#[derive(Clone, Debug)]
pub enum GenericValue {
    Type(TypeExpr),
    Expr(Expr),
}

#[derive(Clone, Debug)]
pub struct Param {
    pub name: Name,
    pub is_type: bool,
    pub default: Option<GenericValue>,
}

#[derive(Clone, Debug)]
pub struct Stmt {
    pub kind: StmtKind,
    pub span: Span,
}

pub type Block = Vec<Stmt>;

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum AssignOp {
    Drive,
    Next,
}

#[derive(Clone, Debug)]
pub struct ForRange {
    pub var: Name,
    pub lo: Expr,
    pub hi: Expr,
    pub inclusive: bool,
}

#[derive(Clone, Debug)]
pub enum StmtKind {
    Let { name: Name, ty: Option<TypeExpr>, value: Expr },
    Var { name: Name, ty: TypeExpr, value: Option<Expr> },
    Assign { place: Expr, op: AssignOp, value: Expr },
    If { cond: Expr, then: Block, els: Option<Block> },
    Match { scrut: Vec<Expr>, arms: Vec<Arm<Block>> },
    For { range: ForRange, body: Block },
    Assert { cond: Expr, msg: Rc<str>, is_static: bool },
}

#[derive(Clone, Debug)]
pub struct Item {
    pub kind: ItemKind,
    pub span: Span,
}

#[derive(Clone, Debug)]
pub enum MemInit {
    Value(Expr),
    File(Rc<str>, Span),
}

#[derive(Clone, Debug)]
pub enum ItemKind {
    Wire { name: Name, ty: TypeExpr, value: Option<Expr> },
    Let { name: Name, ty: Option<TypeExpr>, value: Rc<Expr> },
    Reg { name: Name, ty: TypeExpr, reset: Option<Expr> },
    Mem { name: Name, ty: TypeExpr, init: Option<MemInit> },
    Inst { name: Name, module: Name, args: Vec<GenericArg>, conns: Vec<(Name, Expr)> },
    Assign { place: Expr, op: AssignOp, value: Expr },
    Connect { a: Expr, b: Expr },
    Logic(Block),
    For { range: ForRange, body: Vec<Item> },
    If { cond: Expr, then: Vec<Item>, els: Vec<Item> },
    Assert { cond: Expr, msg: Rc<str>, is_static: bool },
}

#[derive(Clone, Debug)]
pub enum BundleType {
    Named { name: Name, args: Vec<GenericArg>, flip: bool },
    Array { elem: Box<BundleType>, len: Expr, flip: bool },
}

#[derive(Clone, Debug)]
pub enum PortKind {
    In(TypeExpr),
    Out(TypeExpr),
    OutReg(TypeExpr, Option<Expr>),
    Bundle(BundleType),
}

#[derive(Clone, Debug)]
pub struct Port {
    pub name: Name,
    pub kind: PortKind,
}

#[derive(Debug)]
pub struct Module {
    pub name: Name,
    pub params: Vec<Param>,
    pub ports: Vec<Port>,
    pub items: Vec<Item>,
}

#[derive(Debug)]
pub struct Bundle {
    pub name: Name,
    pub params: Vec<Param>,
    /// (is_out, name, type)
    pub fields: Vec<(bool, Name, TypeExpr)>,
}

#[derive(Debug)]
pub struct Struct {
    pub name: Name,
    pub params: Vec<Param>,
    pub fields: Vec<(Name, TypeExpr)>,
}

#[derive(Debug)]
pub struct Enum {
    pub name: Name,
    pub ty: Option<TypeExpr>,
    pub variants: Vec<(Name, Option<Expr>)>,
}

#[derive(Debug)]
pub struct Fn {
    pub name: Name,
    pub params: Vec<Param>,
    pub args: Vec<(Name, TypeExpr)>,
    pub ret: TypeExpr,
    pub body: ValueBlock,
}

#[derive(Debug)]
pub struct Const {
    pub name: Name,
    pub ty: TypeExpr,
    pub value: Expr,
}

#[derive(Debug)]
pub struct Alias {
    pub name: Name,
    pub ty: TypeExpr,
}

#[derive(Clone, Debug)]
pub enum TopItem {
    Module(Rc<Module>),
    Bundle(Rc<Bundle>),
    Struct(Rc<Struct>),
    Enum(Rc<Enum>),
    Fn(Rc<Fn>),
    Const(Rc<Const>),
    Alias(Rc<Alias>),
}

impl TopItem {
    pub fn name(&self) -> &Name {
        match self {
            TopItem::Module(x) => &x.name,
            TopItem::Bundle(x) => &x.name,
            TopItem::Struct(x) => &x.name,
            TopItem::Enum(x) => &x.name,
            TopItem::Fn(x) => &x.name,
            TopItem::Const(x) => &x.name,
            TopItem::Alias(x) => &x.name,
        }
    }
}
