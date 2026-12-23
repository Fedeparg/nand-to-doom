//! Source files, spans and error reporting.

use std::fmt::Write;
use std::path::PathBuf;

/// A byte range of one source file.
#[derive(Clone, Copy, PartialEq, Eq, Debug, Default, Hash)]
pub struct Span {
    pub file: u32,
    pub lo: u32,
    pub hi: u32,
}
impl Span {
    pub fn to(self, o: Span) -> Span {
        Span { file: self.file, lo: self.lo.min(o.lo), hi: self.hi.max(o.hi) }
    }
}

pub struct SourceFile {
    pub path: PathBuf,
    pub text: String,
}

#[derive(Default)]
pub struct Sources {
    pub files: Vec<SourceFile>,
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Severity {
    Error,
    Warning,
}

#[derive(Clone, Debug)]
pub struct Diag {
    pub severity: Severity,
    pub span: Span,
    pub msg: String,
    pub notes: Vec<(Option<Span>, String)>,
}

impl Diag {
    pub fn error(span: Span, msg: impl Into<String>) -> Diag {
        Diag { severity: Severity::Error, span, msg: msg.into(), notes: vec![] }
    }
    pub fn warning(span: Span, msg: impl Into<String>) -> Diag {
        Diag { severity: Severity::Warning, span, msg: msg.into(), notes: vec![] }
    }
    pub fn note(mut self, span: Option<Span>, msg: impl Into<String>) -> Diag {
        self.notes.push((span, msg.into()));
        self
    }
}

impl Sources {
    /// 1-based line and column (in characters), and the text of the line.
    pub fn locate(&self, s: Span) -> (usize, usize, &str) {
        let Some(f) = self.files.get(s.file as usize) else { return (0, 0, "") };
        let lo = (s.lo as usize).min(f.text.len());
        let start = f.text[..lo].rfind('\n').map_or(0, |i| i + 1);
        let line = f.text[..start].matches('\n').count() + 1;
        let end = f.text[start..].find('\n').map_or(f.text.len(), |i| start + i);
        (line, f.text[start..lo].chars().count() + 1, &f.text[start..end])
    }
    /// `file:line:col`
    pub fn position(&self, s: Span) -> String {
        let (l, c, _) = self.locate(s);
        let p = self.files.get(s.file as usize).map_or("?".into(), |f| f.path.display().to_string());
        format!("{p}:{l}:{c}")
    }
    fn excerpt(&self, s: Span, out: &mut String) {
        let (line, col, text) = self.locate(s);
        if line == 0 {
            return;
        }
        let shown = text.replace('\t', " ");
        let len = (s.hi.saturating_sub(s.lo) as usize).clamp(1, shown.chars().count().saturating_sub(col - 1).max(1));
        let _ = writeln!(out, "{line:5} | {shown}");
        let _ = writeln!(out, "      | {}{}", " ".repeat(col - 1), "^".repeat(len));
    }
    pub fn render(&self, d: &Diag) -> String {
        let mut o = String::new();
        let kind = if d.severity == Severity::Error { "error" } else { "warning" };
        let _ = writeln!(o, "{}: {kind}: {}", self.position(d.span), d.msg);
        self.excerpt(d.span, &mut o);
        for (s, m) in &d.notes {
            match s {
                Some(s) => {
                    let _ = writeln!(o, "{}: note: {m}", self.position(*s));
                    self.excerpt(*s, &mut o);
                }
                None => {
                    let _ = writeln!(o, "      = note: {m}");
                }
            }
        }
        o
    }
    pub fn render_all(&self, ds: &[Diag]) -> String {
        ds.iter().map(|d| self.render(d)).collect()
    }
}
