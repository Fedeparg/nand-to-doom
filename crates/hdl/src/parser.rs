//! Recursive-descent parser. See the grammar in docs/hdl/LANGUAGE.md §16.

use crate::ast::*;
use crate::diag::{Diag, SourceFile, Sources, Span};
use crate::lexer::{lex, Tok, Token};
use std::path::{Path, PathBuf};
use std::rc::Rc;

type Res<T> = Result<T, Diag>;

/// Everything loaded from one or more root files and their imports.
#[derive(Default)]
pub struct Program {
    pub sources: Sources,
    pub items: Vec<TopItem>,
    pub errors: Vec<Diag>,
}

impl Program {
    /// Loads files and, transitively, their imports. I/O problems of the root files are returned as `Err`.
    pub fn load(paths: &[PathBuf]) -> Result<Program, String> {
        let mut p = Program::default();
        for path in paths {
            let text = std::fs::read_to_string(path).map_err(|e| format!("{}: {e}", path.display()))?;
            p.add_file(path.clone(), text);
        }
        Ok(p)
    }
    /// A program made of one in-memory file (imports are resolved relative to `path`).
    pub fn from_source(path: &str, text: &str) -> Program {
        let mut p = Program::default();
        p.add_file(path.into(), text.into());
        p
    }
    fn add_file(&mut self, path: PathBuf, text: String) {
        let canon = |p: &Path| p.canonicalize().unwrap_or_else(|_| p.to_path_buf());
        if self.sources.files.iter().any(|f| canon(&f.path) == canon(&path)) {
            return;
        }
        let file = self.sources.files.len() as u32;
        let toks = lex(file, &text);
        self.sources.files.push(SourceFile { path: path.clone(), text });
        let toks = match toks {
            Ok(t) => t,
            Err(e) => return self.errors.push(e),
        };
        let mut ps = Parser { t: toks, i: 0 };
        let mut imports = vec![];
        while ps.peek() != &Tok::Eof {
            let start = ps.i;
            let r = if ps.is("import") { ps.import().map(|x| imports.push(x)) } else { ps.top_item().map(|x| self.items.push(x)) };
            if let Err(e) = r {
                self.errors.push(e);
                ps.recover(start);
            }
        }
        for (name, span) in imports {
            let target = path.parent().unwrap_or(Path::new("")).join(&*name);
            match std::fs::read_to_string(&target) {
                Ok(text) => self.add_file(target, text),
                Err(e) => self.errors.push(Diag::error(span, format!("cannot read `{}`: {e}", target.display()))),
            }
        }
    }
}

struct Parser {
    t: Vec<Token>,
    i: usize,
}

const TOP: &[&str] = &["import", "const", "type", "enum", "struct", "bundle", "module", "fn"];

impl Parser {
    fn peek(&self) -> &Tok {
        &self.t[self.i].tok
    }
    fn peek_at(&self, n: usize) -> &Tok {
        &self.t[(self.i + n).min(self.t.len() - 1)].tok
    }
    fn span(&self) -> Span {
        self.t[self.i].span
    }
    fn prev_span(&self) -> Span {
        self.t[self.i.saturating_sub(1)].span
    }
    fn is(&self, s: &str) -> bool {
        matches!(self.peek(), Tok::Sym(x) if *x == s)
    }
    fn is_at(&self, n: usize, s: &str) -> bool {
        matches!(self.peek_at(n), Tok::Sym(x) if *x == s)
    }
    fn bump(&mut self) -> Token {
        let t = self.t[self.i].clone();
        if self.i + 1 < self.t.len() {
            self.i += 1;
        }
        t
    }
    fn eat(&mut self, s: &str) -> bool {
        let r = self.is(s);
        if r {
            self.bump();
        }
        r
    }
    fn describe(&self) -> String {
        match self.peek() {
            Tok::Ident(s) => format!("`{s}`"),
            Tok::Sym(s) if s.as_bytes()[0].is_ascii_alphabetic() => format!("keyword `{s}`"),
            Tok::Sym(s) => format!("`{s}`"),
            Tok::Int { .. } => "number".into(),
            Tok::Wild { .. } => "don't-care pattern (only allowed in `match` arms)".into(),
            Tok::Str(_) => "string".into(),
            Tok::Eof => "end of file".into(),
        }
    }
    fn unexpected<T>(&self, wanted: &str) -> Res<T> {
        Err(Diag::error(self.span(), format!("expected {wanted}, found {}", self.describe())))
    }
    fn expect(&mut self, s: &str) -> Res<Span> {
        if self.is(s) {
            Ok(self.bump().span)
        } else if s == ";" {
            // Point just after the previous token: that is where the semicolon is missing.
            let p = self.prev_span();
            Err(Diag::error(Span { lo: p.hi, hi: p.hi + 1, ..p }, format!("expected `;`, found {}", self.describe())))
        } else {
            self.unexpected(&format!("`{s}`"))
        }
    }
    fn name(&mut self) -> Res<Name> {
        if let Tok::Ident(s) = self.peek() {
            let s = s.clone();
            Ok(Name { s, span: self.bump().span })
        } else {
            self.unexpected("a name")
        }
    }
    fn string(&mut self) -> Res<(Rc<str>, Span)> {
        if let Tok::Str(s) = self.peek() {
            let s = s.clone();
            Ok((s, self.bump().span))
        } else {
            self.unexpected("a string")
        }
    }
    /// Skips to the next top-level keyword that starts a line-level item.
    fn recover(&mut self, start: usize) {
        if self.i == start {
            self.bump();
        }
        while self.peek() != &Tok::Eof {
            // `type` also appears inside parameter lists, after `:`.
            if TOP.iter().any(|k| self.is(k)) && !matches!(self.t[self.i - 1].tok, Tok::Sym(":")) {
                return;
            }
            self.bump();
        }
    }
    /// `item {"," item} [","] close`
    fn list<T>(&mut self, close: &str, mut f: impl FnMut(&mut Self) -> Res<T>) -> Res<Vec<T>> {
        let mut v = vec![];
        while !self.is(close) {
            v.push(f(self)?);
            if !self.eat(",") {
                if !self.is(close) {
                    return self.unexpected(&format!("`,` or `{close}`"));
                }
                break;
            }
        }
        self.bump();
        Ok(v)
    }

    // ---- top level ----

    fn import(&mut self) -> Res<(Rc<str>, Span)> {
        self.bump();
        let s = self.string()?;
        self.expect(";")?;
        Ok(s)
    }

    fn top_item(&mut self) -> Res<TopItem> {
        let Tok::Sym(k) = *self.peek() else { return self.unexpected("`module` or another top-level item") };
        if !TOP.contains(&k) {
            return self.unexpected("`module` or another top-level item");
        }
        self.bump();
        let name = self.name()?;
        Ok(match k {
            "const" => {
                self.expect(":")?;
                let ty = self.ty()?;
                self.expect("=")?;
                let value = self.expr()?;
                self.expect(";")?;
                TopItem::Const(Rc::new(Const { name, ty, value }))
            }
            "type" => {
                self.expect("=")?;
                let ty = self.ty()?;
                self.expect(";")?;
                TopItem::Alias(Rc::new(Alias { name, ty }))
            }
            "enum" => {
                let ty = if self.eat(":") { Some(self.ty()?) } else { None };
                self.expect("{")?;
                let variants = self.list("}", |p| {
                    let n = p.name()?;
                    let v = if p.eat("=") { Some(p.expr()?) } else { None };
                    Ok((n, v))
                })?;
                TopItem::Enum(Rc::new(Enum { name, ty, variants }))
            }
            "struct" => {
                let params = self.params()?;
                self.expect("{")?;
                let fields = self.list("}", |p| {
                    let n = p.name()?;
                    p.expect(":")?;
                    Ok((n, p.ty()?))
                })?;
                TopItem::Struct(Rc::new(Struct { name, params, fields }))
            }
            "bundle" => {
                let params = self.params()?;
                self.expect("{")?;
                let fields = self.list("}", |p| {
                    let out = p.is("out");
                    if !out && !p.is("in") {
                        return p.unexpected("`in` or `out`");
                    }
                    p.bump();
                    let n = p.name()?;
                    p.expect(":")?;
                    Ok((out, n, p.ty()?))
                })?;
                TopItem::Bundle(Rc::new(Bundle { name, params, fields }))
            }
            "fn" => {
                let params = self.params()?;
                self.expect("(")?;
                let args = self.list(")", |p| {
                    let n = p.name()?;
                    p.expect(":")?;
                    Ok((n, p.ty()?))
                })?;
                self.expect("->")?;
                let ret = self.ty()?;
                let body = self.value_block()?;
                TopItem::Fn(Rc::new(Fn { name, params, args, ret, body }))
            }
            "module" => {
                let params = self.params()?;
                self.expect("(")?;
                let ports = self.list(")", |p| p.port())?;
                self.expect("{")?;
                let items = self.items()?;
                TopItem::Module(Rc::new(Module { name, params, ports, items }))
            }
            _ => unreachable!(),
        })
    }

    fn params(&mut self) -> Res<Vec<Param>> {
        if !self.eat("<") {
            return Ok(vec![]);
        }
        self.list(">", |p| {
            let name = p.name()?;
            let mut is_type = false;
            if p.eat(":") {
                is_type = p.is("type");
                if !is_type && !p.is("nat") {
                    return p.unexpected("`nat` or `type`");
                }
                p.bump();
            }
            let default = if p.eat("=") { Some(p.generic_value()?) } else { None };
            Ok(Param { name, is_type, default })
        })
    }

    fn generic_value(&mut self) -> Res<GenericValue> {
        let is_type = ["bit", "bits", "nat", "["].iter().any(|k| self.is(k))
            || matches!(self.peek(), Tok::Ident(_)) && self.is_at(1, "<");
        Ok(if is_type { GenericValue::Type(self.ty()?) } else { GenericValue::Expr(self.binary(9)?) })
    }

    fn generic_args(&mut self) -> Res<Vec<GenericArg>> {
        if !self.eat("<") {
            return Ok(vec![]);
        }
        self.list(">", |p| {
            let name = if matches!(p.peek(), Tok::Ident(_)) && p.is_at(1, ":") {
                let n = p.name()?;
                p.bump();
                Some(n)
            } else {
                None
            };
            Ok(GenericArg { name, value: p.generic_value()? })
        })
    }

    fn port(&mut self) -> Res<Port> {
        if self.eat("in") {
            let name = self.name()?;
            self.expect(":")?;
            Ok(Port { name, kind: PortKind::In(self.ty()?) })
        } else if self.eat("out") {
            let reg = self.eat("reg");
            let name = self.name()?;
            self.expect(":")?;
            let ty = self.ty()?;
            let kind = if reg {
                PortKind::OutReg(ty, if self.eat("=") { Some(self.expr()?) } else { None })
            } else {
                PortKind::Out(ty)
            };
            Ok(Port { name, kind })
        } else if self.eat("port") {
            let name = self.name()?;
            self.expect(":")?;
            Ok(Port { name, kind: PortKind::Bundle(self.bundle_type()?) })
        } else {
            self.unexpected("`in`, `out` or `port`")
        }
    }

    fn bundle_type(&mut self) -> Res<BundleType> {
        let flip = self.eat("flip");
        if self.eat("[") {
            let elem = Box::new(self.bundle_type()?);
            self.expect(";")?;
            let len = self.expr()?;
            self.expect("]")?;
            Ok(BundleType::Array { elem, len, flip })
        } else {
            let name = self.name()?;
            Ok(BundleType::Named { name, args: self.generic_args()?, flip })
        }
    }

    fn ty(&mut self) -> Res<TypeExpr> {
        let start = self.span();
        let kind = if self.eat("bit") {
            TypeKind::Bits(None)
        } else if self.eat("bits") {
            self.expect("<")?;
            let e = self.binary(9)?;
            self.expect(">")?;
            TypeKind::Bits(Some(Box::new(e)))
        } else if self.eat("nat") {
            TypeKind::Nat
        } else if self.eat("[") {
            let t = self.ty()?;
            self.expect(";")?;
            let e = self.expr()?;
            self.expect("]")?;
            TypeKind::Array(Box::new(t), Box::new(e))
        } else if matches!(self.peek(), Tok::Ident(_)) {
            let n = self.name()?;
            TypeKind::Named(n, self.generic_args()?)
        } else {
            return self.unexpected("a type");
        };
        Ok(TypeExpr { kind, span: start.to(self.prev_span()) })
    }

    // ---- module items ----

    /// Items up to and including the closing brace.
    fn items(&mut self) -> Res<Vec<Item>> {
        let mut v = vec![];
        while !self.eat("}") {
            if self.peek() == &Tok::Eof {
                return self.unexpected("`}`");
            }
            v.push(self.item()?);
        }
        Ok(v)
    }

    fn item(&mut self) -> Res<Item> {
        let start = self.span();
        let kind = match *self.peek() {
            Tok::Sym(k @ ("wire" | "reg" | "mem")) => {
                self.bump();
                let name = self.name()?;
                self.expect(":")?;
                let ty = self.ty()?;
                let has_value = self.eat("=");
                if k == "mem" && has_value && self.eat("file") {
                    self.expect("(")?;
                    let (s, sp) = self.string()?;
                    self.expect(")")?;
                    self.expect(";")?;
                    ItemKind::Mem { name, ty, init: Some(MemInit::File(s, sp)) }
                } else {
                    let value = if has_value { Some(self.expr()?) } else { None };
                    self.expect(";")?;
                    match k {
                        "wire" => ItemKind::Wire { name, ty, value },
                        "reg" => ItemKind::Reg { name, ty, reset: value },
                        _ => ItemKind::Mem { name, ty, init: value.map(MemInit::Value) },
                    }
                }
            }
            Tok::Sym("let") => {
                let (name, ty, value) = self.let_()?;
                ItemKind::Let { name, ty, value: Rc::new(value) }
            }
            Tok::Sym("inst") => {
                self.bump();
                let name = self.name()?;
                self.expect("=")?;
                let module = self.name()?;
                let args = self.generic_args()?;
                self.expect("(")?;
                let conns = self.list(")", |p| {
                    let n = p.name()?;
                    p.expect(":")?;
                    Ok((n, p.expr()?))
                })?;
                self.expect(";")?;
                ItemKind::Inst { name, module, args, conns }
            }
            Tok::Sym("logic") => {
                self.bump();
                ItemKind::Logic(self.block()?)
            }
            Tok::Sym("for") => {
                let range = self.for_range()?;
                self.expect("{")?;
                ItemKind::For { range, body: self.items()? }
            }
            Tok::Sym("if") => {
                self.bump();
                let cond = self.expr()?;
                self.expect("{")?;
                let then = self.items()?;
                let els = if self.eat("else") {
                    if self.is("if") {
                        vec![self.item()?]
                    } else {
                        self.expect("{")?;
                        self.items()?
                    }
                } else {
                    vec![]
                };
                ItemKind::If { cond, then, els }
            }
            Tok::Sym("assert" | "static_assert") => {
                let (cond, msg, is_static) = self.assert_()?;
                ItemKind::Assert { cond, msg, is_static }
            }
            Tok::Ident(_) => {
                let place = self.postfix()?;
                if self.eat("<>") {
                    let b = self.postfix()?;
                    self.expect(";")?;
                    ItemKind::Connect { a: place, b }
                } else {
                    let (op, value) = self.assign_rest()?;
                    ItemKind::Assign { place, op, value }
                }
            }
            _ => return self.unexpected("a module item"),
        };
        Ok(Item { kind, span: start.to(self.prev_span()) })
    }

    fn assign_rest(&mut self) -> Res<(AssignOp, Expr)> {
        let op = if self.eat("=") {
            AssignOp::Drive
        } else if self.eat("<-") {
            AssignOp::Next
        } else {
            return self.unexpected("`=` or `<-`");
        };
        let v = self.expr()?;
        self.expect(";")?;
        Ok((op, v))
    }

    fn let_(&mut self) -> Res<(Name, Option<TypeExpr>, Expr)> {
        self.bump();
        let name = self.name()?;
        let ty = if self.eat(":") { Some(self.ty()?) } else { None };
        self.expect("=")?;
        let value = self.expr()?;
        self.expect(";")?;
        Ok((name, ty, value))
    }

    fn assert_(&mut self) -> Res<(Expr, Rc<str>, bool)> {
        let is_static = self.is("static_assert");
        self.bump();
        self.expect("(")?;
        let cond = self.expr()?;
        self.expect(",")?;
        let (msg, _) = self.string()?;
        self.expect(")")?;
        self.expect(";")?;
        Ok((cond, msg, is_static))
    }

    fn for_range(&mut self) -> Res<ForRange> {
        self.bump();
        let var = self.name()?;
        self.expect("in")?;
        let lo = self.expr()?;
        let inclusive = self.eat("..=");
        if !inclusive {
            self.expect("..")?;
        }
        Ok(ForRange { var, lo, hi: self.expr()?, inclusive })
    }

    // ---- statements ----

    fn block(&mut self) -> Res<Block> {
        self.expect("{")?;
        let mut v = vec![];
        while !self.eat("}") {
            if self.peek() == &Tok::Eof {
                return self.unexpected("`}`");
            }
            v.push(self.stmt()?);
        }
        Ok(v)
    }

    fn stmt(&mut self) -> Res<Stmt> {
        let start = self.span();
        let kind = match self.peek() {
            Tok::Sym("let") => {
                let (name, ty, value) = self.let_()?;
                StmtKind::Let { name, ty, value }
            }
            Tok::Sym("var") => {
                self.bump();
                let name = self.name()?;
                self.expect(":")?;
                let ty = self.ty()?;
                let value = if self.eat("=") { Some(self.expr()?) } else { None };
                self.expect(";")?;
                StmtKind::Var { name, ty, value }
            }
            Tok::Sym("if") => {
                self.bump();
                let cond = self.expr()?;
                let then = self.block()?;
                let els = if self.eat("else") {
                    Some(if self.is("if") { vec![self.stmt()?] } else { self.block()? })
                } else {
                    None
                };
                StmtKind::If { cond, then, els }
            }
            Tok::Sym("match") => {
                self.bump();
                let scrut = self.scrutinee()?;
                let arms = self.arms(|p| p.block())?;
                StmtKind::Match { scrut, arms }
            }
            Tok::Sym("for") => {
                let range = self.for_range()?;
                StmtKind::For { range, body: self.block()? }
            }
            Tok::Sym("assert" | "static_assert") => {
                let (cond, msg, is_static) = self.assert_()?;
                StmtKind::Assert { cond, msg, is_static }
            }
            Tok::Ident(_) => {
                let place = self.postfix()?;
                let (op, value) = self.assign_rest()?;
                StmtKind::Assign { place, op, value }
            }
            Tok::Sym("wire" | "reg" | "mem" | "inst") => {
                return Err(Diag::error(self.span(), format!("{} declarations are not allowed inside `logic`", self.describe()))
                    .note(None, "declare it at module level, or use `let` / `var`"));
            }
            _ => return self.unexpected("a statement"),
        };
        Ok(Stmt { kind, span: start.to(self.prev_span()) })
    }

    fn scrutinee(&mut self) -> Res<Vec<Expr>> {
        // `(a, b)` is a tuple; `(a) + b` is an ordinary expression.
        if self.is("(") {
            let save = self.i;
            self.bump();
            if let Ok(first) = self.expr() {
                if self.eat(",") {
                    let mut v = vec![first];
                    v.extend(self.list(")", |p| p.expr())?);
                    return Ok(v);
                }
            }
            self.i = save;
        }
        Ok(vec![self.expr()?])
    }

    fn arms<B>(&mut self, mut body: impl FnMut(&mut Self) -> Res<B>) -> Res<Vec<Arm<B>>> {
        self.expect("{")?;
        let mut v = vec![];
        while !self.eat("}") {
            let start = self.span();
            let mut pats = vec![];
            loop {
                if self.eat("(") {
                    pats.push(self.list(")", |p| p.or_pattern())?);
                } else {
                    pats.push(vec![self.pattern()?]);
                }
                if !self.eat("|") {
                    break;
                }
            }
            let span = start.to(self.prev_span());
            self.expect("=>")?;
            let b = body(self)?;
            v.push(Arm { pats, body: b, span });
            let after_brace = matches!(self.t[self.i - 1].tok, Tok::Sym("}"));
            if !self.eat(",") && !after_brace && !self.is("}") {
                return self.unexpected("`,` or `}`");
            }
        }
        Ok(v)
    }

    fn or_pattern(&mut self) -> Res<Pat> {
        let first = self.pattern()?;
        if !self.is("|") {
            return Ok(first);
        }
        let start = first.span;
        let mut v = vec![first];
        while self.eat("|") {
            v.push(self.pattern()?);
        }
        Ok(Pat { kind: PatKind::Or(v), span: start.to(self.prev_span()) })
    }

    fn pattern(&mut self) -> Res<Pat> {
        let start = self.span();
        let kind = match self.peek().clone() {
            Tok::Ident(s) if &*s == "_" => {
                self.bump();
                PatKind::Any
            }
            Tok::Wild { value, care, digits } => {
                self.bump();
                PatKind::Wild { value, care, digits }
            }
            _ => {
                let a = self.pattern_value()?;
                if self.eat("..=") {
                    PatKind::Range(a, self.pattern_value()?)
                } else {
                    PatKind::Value(a)
                }
            }
        };
        Ok(Pat { kind, span: start.to(self.prev_span()) })
    }

    fn pattern_value(&mut self) -> Res<Expr> {
        let start = self.span();
        let mut e = match self.peek() {
            Tok::Int { .. } => return self.primary(),
            Tok::Sym("-") => return self.unary(),
            Tok::Ident(_) => self.primary()?,
            _ => return self.unexpected("a pattern"),
        };
        if self.eat(".") {
            let f = self.name()?;
            e = Expr { kind: ExprKind::Field(Box::new(e), f), span: start.to(self.prev_span()) };
        }
        Ok(e)
    }

    // ---- expressions ----

    fn value_block(&mut self) -> Res<ValueBlock> {
        self.expect("{")?;
        let mut stmts = vec![];
        loop {
            match self.peek() {
                Tok::Sym("let" | "var" | "for" | "assert" | "static_assert") => stmts.push(self.stmt()?),
                Tok::Sym("if" | "match") => {
                    // A final expression if it parses as one and is last; otherwise a statement.
                    let save = self.i;
                    let as_expr = self.expr();
                    match as_expr {
                        Ok(value) if self.is("}") => {
                            self.bump();
                            return Ok(ValueBlock { stmts, value });
                        }
                        r => {
                            let far = self.i;
                            self.i = save;
                            match self.stmt() {
                                Ok(s) => stmts.push(s),
                                // Report whichever interpretation got further.
                                Err(e) => return Err(if far > self.i { r.err().unwrap_or(e) } else { e }),
                            }
                        }
                    }
                }
                _ => {
                    let start = self.span();
                    let e = self.expr()?;
                    if self.eat("}") {
                        return Ok(ValueBlock { stmts, value: e });
                    }
                    if !self.is("=") && !self.is("<-") {
                        return self.unexpected("`}` after the block's value, or an assignment");
                    }
                    let (op, value) = self.assign_rest()?;
                    stmts.push(Stmt { kind: StmtKind::Assign { place: e, op, value }, span: start.to(self.prev_span()) });
                }
            }
        }
    }

    fn expr(&mut self) -> Res<Expr> {
        self.binary(1)
    }

    /// Operator at the cursor: (operator, precedence, number of tokens).
    fn binop(&self) -> Option<(BinOp, u8, usize)> {
        let Tok::Sym(s) = self.peek() else { return None };
        Some(match *s {
            "||" => (BinOp::LogicOr, 1, 1),
            "&&" => (BinOp::LogicAnd, 2, 1),
            "==" => (BinOp::Eq, 3, 1),
            "!=" => (BinOp::Ne, 3, 1),
            "<" => (BinOp::Lt, 3, 1),
            "<=" => (BinOp::Le, 3, 1),
            ">" => {
                let j = |n: usize| self.t.get(self.i + n).is_some_and(|t| t.joint);
                if j(0) && self.is_at(1, ">") {
                    if j(1) && self.is_at(2, ">") {
                        (BinOp::Sra, 8, 3)
                    } else {
                        (BinOp::Shr, 8, 2)
                    }
                } else if j(0) && self.is_at(1, "=") {
                    (BinOp::Ge, 3, 2)
                } else {
                    (BinOp::Gt, 3, 1)
                }
            }
            "|" => (BinOp::Or, 4, 1),
            "^" => (BinOp::Xor, 5, 1),
            "&" => (BinOp::And, 6, 1),
            "++" => (BinOp::Concat, 7, 1),
            "<<" => (BinOp::Shl, 8, 1),
            "+" => (BinOp::Add, 9, 1),
            "-" => (BinOp::Sub, 9, 1),
            "*" => (BinOp::Mul, 10, 1),
            "/" => (BinOp::Div, 10, 1),
            "%" => (BinOp::Rem, 10, 1),
            _ => return None,
        })
    }

    fn binary(&mut self, min: u8) -> Res<Expr> {
        let mut lhs = self.cast()?;
        while let Some((op, prec, n)) = self.binop() {
            if prec < min {
                break;
            }
            for _ in 0..n {
                self.bump();
            }
            let rhs = self.binary(prec + 1)?;
            let span = lhs.span.to(rhs.span);
            lhs = Expr { kind: ExprKind::Binary(op, Box::new(lhs), Box::new(rhs)), span };
            if prec == 3 && matches!(self.binop(), Some((_, 3, _))) {
                return Err(Diag::error(self.span(), "comparisons cannot be chained; add parentheses"));
            }
        }
        Ok(lhs)
    }

    fn cast(&mut self) -> Res<Expr> {
        let mut e = self.unary()?;
        while self.eat("as") {
            let t = self.ty()?;
            let span = e.span.to(t.span);
            e = Expr { kind: ExprKind::Cast(Box::new(e), t), span };
        }
        Ok(e)
    }

    fn unary(&mut self) -> Res<Expr> {
        let start = self.span();
        let op = match self.peek() {
            Tok::Sym("!") => UnOp::LogicNot,
            Tok::Sym("~") => UnOp::BitNot,
            Tok::Sym("-") => UnOp::Neg,
            _ => return self.postfix(),
        };
        self.bump();
        let e = self.unary()?;
        let span = start.to(e.span);
        Ok(Expr { kind: ExprKind::Unary(op, Box::new(e)), span })
    }

    fn postfix(&mut self) -> Res<Expr> {
        let mut e = self.primary()?;
        loop {
            let kind = if self.eat(".") {
                // Keywords are tolerated as field names.
                let n = if let Tok::Sym(k) = self.peek() {
                    if !k.as_bytes()[0].is_ascii_alphabetic() {
                        return self.unexpected("a field name");
                    }
                    Name { s: (*k).into(), span: self.bump().span }
                } else {
                    self.name()?
                };
                ExprKind::Field(Box::new(e), n)
            } else if self.eat("[") {
                let a = self.expr()?;
                let k = if self.eat(":") {
                    ExprKind::Slice(Box::new(e), Box::new(a), Box::new(self.expr()?))
                } else if self.eat("+:") {
                    ExprKind::Part(Box::new(e), Box::new(a), Box::new(self.expr()?))
                } else {
                    ExprKind::Index(Box::new(e), Box::new(a))
                };
                self.expect("]")?;
                k
            } else {
                return Ok(e);
            };
            let start = match &kind {
                ExprKind::Field(b, _) | ExprKind::Slice(b, ..) | ExprKind::Part(b, ..) | ExprKind::Index(b, _) => b.span,
                _ => unreachable!(),
            };
            e = Expr { kind, span: start.to(self.prev_span()) };
        }
    }

    fn primary(&mut self) -> Res<Expr> {
        let start = self.span();
        let kind = match self.peek().clone() {
            Tok::Int { value, width, bin_digits } => {
                self.bump();
                ExprKind::Int { value, width, bin_digits }
            }
            Tok::Sym("rst") => {
                self.bump();
                ExprKind::Rst
            }
            Tok::Ident(s) => {
                let name = Name { s, span: self.bump().span };
                if self.eat("(") {
                    self.call(name)?
                } else {
                    ExprKind::Name(name.s)
                }
            }
            Tok::Sym("(") => {
                self.bump();
                let mut e = self.expr()?;
                if self.is(",") {
                    return Err(Diag::error(self.span(), "tuples are only allowed as the value of a `match`"));
                }
                self.expect(")")?;
                e.span = start.to(self.prev_span());
                return Ok(e);
            }
            Tok::Sym("[") => {
                self.bump();
                let first = self.expr()?;
                if self.eat(";") {
                    let n = self.expr()?;
                    self.expect("]")?;
                    ExprKind::Repeat(Box::new(first), Box::new(n))
                } else {
                    let mut v = vec![first];
                    if self.eat(",") {
                        v.extend(self.list("]", |p| p.expr())?);
                    } else {
                        self.expect("]")?;
                    }
                    ExprKind::Array(v)
                }
            }
            Tok::Sym("if") => {
                self.bump();
                let c = self.expr()?;
                let t = self.value_block()?;
                if !self.is("else") {
                    return self.unexpected("`else` (an `if` used as a value needs one)");
                }
                self.bump();
                let e = if self.is("if") { ValueBlock { stmts: vec![], value: self.primary()? } } else { self.value_block()? };
                ExprKind::If(Box::new(c), Box::new(t), Box::new(e))
            }
            Tok::Sym("match") => {
                self.bump();
                let scrut = self.scrutinee()?;
                let arms = self.arms(|p| if p.is("{") { p.value_block() } else { Ok(ValueBlock { stmts: vec![], value: p.expr()? }) })?;
                ExprKind::Match(scrut, arms)
            }
            _ => return self.unexpected("an expression"),
        };
        Ok(Expr { kind, span: start.to(self.prev_span()) })
    }

    /// After `name(`.
    fn call(&mut self, name: Name) -> Res<ExprKind> {
        let mut args = vec![];
        let mut base = None;
        while !self.is(")") {
            if self.eat("..") {
                base = Some(Box::new(self.expr()?));
                break;
            }
            let brackets = (0..).take_while(|&i| self.is_at(i, "[")).count();
            if matches!(self.peek(), Tok::Ident(_)) && self.is_at(1, ":") {
                let n = self.name()?;
                self.bump();
                args.push(CallArg { name: Some(n), value: self.expr()? });
            } else if self.is_at(brackets, "bit") || self.is_at(brackets, "bits") {
                let t = self.ty()?;
                let span = t.span;
                args.push(CallArg { name: None, value: Expr { kind: ExprKind::Type(Box::new(t)), span } });
            } else {
                args.push(CallArg { name: None, value: self.expr()? });
            }
            if !self.eat(",") {
                break;
            }
        }
        if !self.is(")") {
            return self.unexpected("`,` or `)`");
        }
        self.bump();
        Ok(ExprKind::Call { name, args, base })
    }
}
