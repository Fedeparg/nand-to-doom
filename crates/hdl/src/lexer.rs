//! Tokens. `>` is always a single token so that `Pair<bits<8>>` needs no special care;
//! the parser glues adjacent ones into `>=`, `>>` and `>>>`.

use crate::diag::{Diag, Span};
use std::rc::Rc;

#[derive(Clone, PartialEq, Debug)]
pub enum Tok {
    Ident(Rc<str>),
    /// Keyword or punctuation.
    Sym(&'static str),
    Int { value: u128, width: Option<u32>, bin_digits: Option<u32> },
    /// Literal with `?` digits: bits of `care` are compared with `value`.
    Wild { value: u128, care: u128, digits: u32 },
    Str(Rc<str>),
    Eof,
}

#[derive(Clone, Debug)]
pub struct Token {
    pub tok: Tok,
    pub span: Span,
    /// No white space between this token and the next one.
    pub joint: bool,
}

pub const KEYWORDS: &[&str] = &[
    "as", "assert", "bit", "bits", "bundle", "const", "else", "enum", "file", "flip", "fn", "for", "if", "import", "in",
    "inst", "let", "logic", "match", "mem", "module", "nat", "out", "port", "reg", "rst", "static_assert", "struct",
    "type", "var", "wire",
];

const PUNCT: &[&str] = &[
    "..=", "<<", "<=", "<-", "<>", "==", "!=", "=>", "->", "&&", "||", "++", "+:", "..", "(", ")", "{", "}", "[", "]",
    "<", ">", "=", "+", "-", "*", "/", "%", "&", "|", "^", "~", "!", ",", ";", ":", ".",
];

pub fn lex(file: u32, src: &str) -> Result<Vec<Token>, Diag> {
    let b = src.as_bytes();
    let mut out: Vec<Token> = vec![];
    let mut i = 0;
    let sp = |lo: usize, hi: usize| Span { file, lo: lo as u32, hi: hi as u32 };
    loop {
        let before = i;
        loop {
            if i < b.len() && b[i].is_ascii_whitespace() {
                i += 1;
            } else if b[i..].starts_with(b"//") {
                while i < b.len() && b[i] != b'\n' {
                    i += 1;
                }
            } else if b[i..].starts_with(b"/*") {
                match src[i + 2..].find("*/") {
                    Some(n) => i += n + 4,
                    None => return Err(Diag::error(sp(i, i + 2), "unterminated comment")),
                }
            } else {
                break;
            }
        }
        if i != before {
            if let Some(t) = out.last_mut() {
                t.joint = false;
            }
        }
        if i >= b.len() {
            out.push(Token { tok: Tok::Eof, span: sp(b.len(), b.len()), joint: false });
            return Ok(out);
        }
        let start = i;
        let c = b[i];
        let tok = if c.is_ascii_alphabetic() || c == b'_' {
            while i < b.len() && (b[i].is_ascii_alphanumeric() || b[i] == b'_') {
                i += 1;
            }
            let s = &src[start..i];
            match KEYWORDS.iter().find(|k| **k == s) {
                Some(k) => Tok::Sym(k),
                None => Tok::Ident(s.into()),
            }
        } else if c.is_ascii_digit() {
            number(src, &mut i).map_err(|m| Diag::error(sp(start, i.max(start + 1)), m))?
        } else if c == b'"' {
            i += 1;
            let mut s = String::new();
            loop {
                match src[i..].chars().next() {
                    None | Some('\n') => return Err(Diag::error(sp(start, i), "unterminated string")),
                    Some('"') => break,
                    Some('\\') => {
                        i += 1;
                        s.push(match b.get(i) {
                            Some(b'n') => '\n',
                            Some(b'"') => '"',
                            Some(b'\\') => '\\',
                            _ => return Err(Diag::error(sp(i - 1, i + 1), "unknown escape in string")),
                        });
                        i += 1;
                    }
                    Some(ch) => {
                        s.push(ch);
                        i += ch.len_utf8();
                    }
                }
            }
            i += 1;
            Tok::Str(s.into())
        } else if let Some(p) = PUNCT.iter().find(|p| b[i..].starts_with(p.as_bytes())) {
            i += p.len();
            Tok::Sym(p)
        } else {
            let ch = src[i..].chars().next().unwrap_or('?');
            return Err(Diag::error(sp(i, i + ch.len_utf8()), format!("unexpected character `{ch}`")));
        };
        out.push(Token { tok, span: sp(start, i), joint: true });
    }
}

fn number(src: &str, i: &mut usize) -> Result<Tok, String> {
    let b = src.as_bytes();
    let (radix, shift) = match b.get(*i + 1) {
        Some(b'x' | b'X') if b[*i] == b'0' => (16, 4),
        Some(b'b' | b'B') if b[*i] == b'0' => (2, 1),
        _ => (10, 0),
    };
    if radix != 10 {
        *i += 2;
    }
    let (mut value, mut care, mut digits, mut wild) = (0u128, 0u128, 0u32, false);
    while let Some(&c) = b.get(*i) {
        if c == b'_' {
            *i += 1;
            continue;
        }
        if c == b'?' && radix != 10 {
            if digits * shift >= 128 {
                return Err("literal too long (max 128 bits)".into());
            }
            value <<= shift;
            care <<= shift;
            wild = true;
        } else if let Some(d) = (c as char).to_digit(radix) {
            value = value.checked_mul(radix as u128).and_then(|v| v.checked_add(d as u128)).ok_or("literal too large (max 128 bits)")?;
            if radix != 10 {
                care = care << shift | (radix as u128 - 1);
            }
        } else {
            break;
        }
        digits += 1;
        *i += 1;
    }
    if digits == 0 {
        return Err("expected digits".into());
    }
    let mut width = None;
    if b.get(*i) == Some(&b'u') {
        *i += 1;
        let s = *i;
        while b.get(*i).is_some_and(|c| c.is_ascii_digit()) {
            *i += 1;
        }
        let w: u32 = src[s..*i].parse().map_err(|_| "expected a width after `u`")?;
        if w == 0 || w > 65536 {
            return Err("literal width must be 1 to 65536".into());
        }
        if w < 128 && value >> w != 0 {
            return Err(format!("value does not fit in {w} bits"));
        }
        width = Some(w);
    }
    if b.get(*i).is_some_and(|c| c.is_ascii_alphanumeric() || *c == b'_') {
        *i += 1;
        return Err("invalid digit in number".into());
    }
    if wild {
        if width.is_some() {
            return Err("a pattern with `?` cannot have a width suffix".into());
        }
        return Ok(Tok::Wild { value, care, digits: digits * shift });
    }
    Ok(Tok::Int { value, width, bin_digits: (radix == 2).then_some(digits) })
}

#[cfg(test)]
mod tests {
    use super::*;
    fn toks(s: &str) -> Vec<Tok> {
        lex(0, s).unwrap().into_iter().map(|t| t.tok).collect()
    }
    #[test]
    fn numbers() {
        assert_eq!(toks("0xFFu8")[0], Tok::Int { value: 255, width: Some(8), bin_digits: None });
        assert_eq!(toks("0b1_01")[0], Tok::Int { value: 5, width: None, bin_digits: Some(3) });
        assert_eq!(toks("0b1?0")[0], Tok::Wild { value: 4, care: 5, digits: 3 });
        assert_eq!(toks("0..4").len(), 4);
        for bad in ["0x", "9u3", "12ab", "0b12", "\"abc", "/* x", "#"] {
            assert!(lex(0, bad).is_err(), "{bad}");
        }
    }
    #[test]
    fn joint_gt() {
        let t = lex(0, "a >> b > > c").unwrap();
        assert!(t[1].joint && !t[4].joint);
    }
}
