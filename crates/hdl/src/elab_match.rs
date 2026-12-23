//! Elaboration, part 4: `match` patterns, exhaustiveness and reachability.
//!
//! Coverage is computed exactly on cubes (value, care mask) over the concatenated scrutinee.

use crate::ast::*;
use crate::bits::Bits;
use crate::diag::{Diag, Span};
use crate::elab::*;
use crate::elab_expr::arith_width;
use crate::ir::Node;
use crate::types::{Ty, BIT};

type Cube = (u128, u128);

pub(crate) enum Selected {
    /// Decided at compile time.
    Static(usize),
    /// (arm, condition ignoring earlier arms); the last condition is constant 1.
    Dyn(Vec<(usize, Node)>),
}

/// Give up exact coverage analysis beyond this many cubes.
const MAX_CUBES: usize = 20_000;

impl Elab {
    pub(crate) fn match_arms<B>(&mut self, cx: &mut Cx, scrut: &[Expr], arms: &[Arm<B>], span: Span) -> Res<Selected> {
        let mut vals = vec![];
        for s in scrut {
            vals.push(match self.expr(cx, s, None)? {
                Value::Bool(b) => Value::Hw(self.g.lit(1, b as u64), BIT),
                v => v,
            });
        }
        let hw_types = || vals.iter().filter_map(|v| if let Value::Hw(_, t) = v { Some(t) } else { None });
        let all_nat = hw_types().next().is_none();
        let total: u32 = hw_types().map(|t| t.width()).sum();
        let has_enum = hw_types().any(|t| matches!(t, Ty::Enum(_)));
        if arms.is_empty() {
            return err(span, "`match` has no arms");
        }
        // Values not covered yet; `None` when not tracked. Enums start with their variants only.
        let mut left: Option<Vec<Cube>> = (total <= 128).then(|| vec![(0, 0)]);
        let mut lo = 0;
        for t in hw_types() {
            if let (Ty::Enum(e), Some(l)) = (t, &left) {
                if l.len() * e.variants.len() > MAX_CUBES {
                    left = None;
                } else {
                    let care = ones128(e.w) << lo;
                    let with = |&(v, c): &Cube| e.variants.iter().map(move |x| (v | x.1.to_u128() << lo, c | care)).collect::<Vec<_>>();
                    left = Some(l.iter().flat_map(with).collect());
                }
            }
            lo += t.width();
        }
        let mut hits = vec![];
        let mut done = false;
        for (i, arm) in arms.iter().enumerate() {
            let mut hit = self.g.lit(1, 0);
            let mut cubes: Vec<Cube> = vec![];
            let mut possible = false;
            for alt in &arm.pats {
                let catch_all = alt.len() == 1 && matches!(alt[0].kind, PatKind::Any);
                if alt.len() != vals.len() && !catch_all {
                    return err(arm.span, format!("this pattern has {} element(s), the value has {}", alt.len(), vals.len()));
                }
                let mut c = self.g.lit(1, 1);
                let mut cs: Vec<Cube> = vec![(0, 0)];
                let mut lo = 0;
                let mut alive = true;
                for (k, v) in vals.iter().enumerate() {
                    if catch_all {
                        break;
                    }
                    match v {
                        Value::Nat(n) => alive &= self.nat_pattern(cx, *n, &alt[k])?,
                        Value::Hw(n, t) => {
                            let (h, pc) = self.pattern(cx, *n, t, &alt[k])?;
                            c = self.g.and(c, h);
                            if left.is_some() {
                                cs = cs.iter().flat_map(|&(v, m)| pc.iter().map(move |&(a, b)| (v | a << lo, m | b << lo))).collect();
                            }
                            lo += t.width();
                        }
                        Value::Bool(_) => {}
                    }
                }
                if alive {
                    possible = true;
                    hit = self.g.or(hit, c);
                    cubes.extend(cs);
                }
            }
            if !possible {
                continue; // excluded by a compile-time element
            }
            if all_nat {
                return Ok(Selected::Static(i));
            }
            let catch_all = arm.pats.iter().any(|a| a.iter().all(|p| matches!(p.kind, PatKind::Any)));
            let useless = match &left {
                // A final `_` after every variant of an enum still catches unnamed encodings.
                Some(_) if catch_all && has_enum => done,
                Some(l) => !cubes.iter().any(|c| l.iter().any(|u| (u.0 ^ c.0) & u.1 & c.1 == 0)),
                None => done,
            };
            if useless {
                return err(arm.span, "this arm can never match: earlier arms cover it");
            }
            if let Some(l) = &mut left {
                for c in &cubes {
                    *l = subtract(l, *c);
                }
                if l.len() > MAX_CUBES {
                    left = None;
                }
            }
            done |= catch_all;
            hits.push((i, hit));
        }
        if all_nat {
            return err(span, "no arm matches this compile-time value");
        }
        if !done && left.as_ref().map_or(true, |l| !l.is_empty()) {
            let mut d = Diag::error(span, "`match` does not cover every value");
            if let Some(&(v, c)) = left.as_ref().and_then(|l| l.first()) {
                let mut parts = vec![];
                let mut lo = 0;
                for t in hw_types() {
                    parts.push(show_cube(t, v >> lo, c >> lo));
                    lo += t.width();
                }
                let text = parts.join(", ");
                d = d.note(None, format!("for example, not covered: {}", if parts.len() == 1 { text } else { format!("({text})") }));
            }
            return Err(d.note(None, "add the missing arms or a final `_ => ...`").into());
        }
        // Everything is covered, so whatever reaches the last arm belongs to it.
        if let Some(l) = hits.last_mut() {
            l.1 = self.g.lit(1, 1);
        }
        Ok(Selected::Dyn(hits))
    }

    fn nat_pattern(&mut self, cx: &mut Cx, n: i128, p: &Pat) -> Res<bool> {
        Ok(match &p.kind {
            PatKind::Any => true,
            PatKind::Value(e) => self.nat(cx, e)? == n,
            PatKind::Range(a, b) => (self.nat(cx, a)?..=self.nat(cx, b)?).contains(&n),
            PatKind::Wild { value, care, .. } => n >= 0 && n as u128 & care == *value,
            PatKind::Or(v) => {
                let mut r = false;
                for p in v {
                    r |= self.nat_pattern(cx, n, p)?;
                }
                r
            }
        })
    }

    fn pattern_const(&mut self, cx: &mut Cx, e: &Expr, t: &Ty) -> Res<Bits> {
        if let ExprKind::Name(s) = &e.kind {
            let known = match self.lookup(cx, s) {
                Some(b) => matches!(b, Binding::Value(_) | Binding::Poison),
                None => self.top.contains_key(s),
            };
            if !known {
                return err_note(e.span, format!("`{s}` is not a constant"), "patterns do not bind names; use `_` to match anything");
            }
        }
        let n = self.typed(cx, e, t)?;
        match self.g.as_const(n) {
            Some(b) => Ok(b.clone()),
            None => err(e.span, "a pattern must be a constant"),
        }
    }

    /// Match condition and the cubes it covers (cubes are only meaningful for widths up to 128).
    fn pattern(&mut self, cx: &mut Cx, n: Node, t: &Ty, p: &Pat) -> Res<(Node, Vec<Cube>)> {
        let w = t.width();
        match &p.kind {
            PatKind::Any => Ok((self.g.lit(1, 1), vec![(0, 0)])),
            PatKind::Or(v) => {
                let (mut c, mut cubes) = (self.g.lit(1, 0), vec![]);
                for p in v {
                    let (h, k) = self.pattern(cx, n, t, p)?;
                    c = self.g.or(c, h);
                    cubes.extend(k);
                }
                Ok((c, cubes))
            }
            PatKind::Value(e) => {
                let b = self.pattern_const(cx, e, t)?;
                let v = b.to_u128();
                let k = self.g.constant(b);
                Ok((self.g.eq(n, k), vec![(v, ones128(w))]))
            }
            PatKind::Wild { value, care, digits } => {
                let Ty::Bits(_) = t else { return err(p.span, format!("a don't-care pattern cannot match `{t}`")) };
                let hex = self.source_text(p.span).get(..2).is_some_and(|s| s.eq_ignore_ascii_case("0x"));
                let ok = if hex { digits.div_ceil(4) == w.div_ceil(4) && value & !ones128(w) == 0 } else { *digits == w };
                if !ok {
                    return err_note(p.span, format!("this pattern has {digits} bits but the value has {w}"), "a pattern with `?` must spell out every bit");
                }
                let care = care & ones128(w);
                // Compare each run of cared-for bits separately.
                let mut c = self.g.lit(1, 1);
                let mut i = 0;
                while i < w {
                    let run = (care >> i).trailing_ones();
                    if run == 0 {
                        i += 1;
                        continue;
                    }
                    let f = self.g.slice(n, i, run);
                    let v = self.g.constant(Bits::from_u128(run, value >> i));
                    let e = self.g.eq(f, v);
                    c = self.g.and(c, e);
                    i += run;
                }
                Ok((c, vec![(*value, care)]))
            }
            PatKind::Range(a, b) => {
                let Ty::Bits(_) = t else { return err(p.span, format!("a range cannot match `{t}`")) };
                arith_width(w, p.span)?;
                let (a, b) = (self.pattern_const(cx, a, t)?, self.pattern_const(cx, b, t)?);
                let (lo, hi) = (a.to_u128(), b.to_u128());
                if lo > hi {
                    return err(p.span, "empty range pattern");
                }
                let (a, b) = (self.g.constant(a), self.g.constant(b));
                let (below, above) = (self.g.ult(n, a), self.g.ult(b, n));
                let out = self.g.or(below, above);
                Ok((self.g.not(out), range_cubes(lo, hi, w)))
            }
        }
    }

    fn source_text(&self, s: Span) -> &str {
        self.prog.sources.files.get(s.file as usize).and_then(|f| f.text.get(s.lo as usize..s.hi as usize)).unwrap_or("")
    }
}

fn ones128(w: u32) -> u128 {
    if w >= 128 { !0 } else { (1 << w) - 1 }
}

/// Removes cube `c` from a set of disjoint cubes.
fn subtract(set: &[Cube], c: Cube) -> Vec<Cube> {
    let mut out = Vec::with_capacity(set.len());
    for &(mut v, mut m) in set {
        if (v ^ c.0) & m & c.1 != 0 {
            out.push((v, m));
            continue;
        }
        // Peel off one half per bit that `c` cares about and this cube does not.
        let mut free = c.1 & !m;
        while free != 0 {
            let b = free & free.wrapping_neg();
            free &= !b;
            m |= b;
            out.push((v | (!c.0 & b), m));
            v |= c.0 & b;
        }
    }
    out
}

/// Aligned power-of-two blocks covering `lo..=hi`.
fn range_cubes(mut lo: u128, hi: u128, w: u32) -> Vec<Cube> {
    let mut out = vec![];
    while lo <= hi {
        let mut k = lo.trailing_zeros().min(w);
        while lo + ((1u128 << k) - 1) > hi {
            k -= 1;
        }
        out.push((lo, ones128(w) & !((1u128 << k) - 1)));
        lo += 1u128 << k;
    }
    out
}

/// Text of an uncovered cube, for messages.
fn show_cube(t: &Ty, v: u128, care: u128) -> String {
    let w = t.width();
    if let Ty::Enum(_) = t {
        return t.show(&Bits::from_u128(w, v));
    }
    let digit = |i: u32| match (care >> i & 1, v >> i & 1) {
        (0, _) => '?',
        (_, b) => (b'0' + b as u8) as char,
    };
    if care & ones128(w) == 0 { "_".into() } else { format!("0b{}", (0..w).rev().map(digit).collect::<String>()) }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn cube_algebra_matches_enumeration() {
        let w = 6;
        let sets = [vec![(0b10_0000, 0b11_0000), (0b00_0101, 0b00_1111)], range_cubes(5, 41, w), vec![(0, 0)]];
        for cubes in sets {
            let mut left = vec![(0u128, 0u128)];
            for c in &cubes {
                left = subtract(&left, *c);
            }
            for x in 0..64u128 {
                let covered = cubes.iter().any(|c| (x ^ c.0) & c.1 == 0);
                let n = left.iter().filter(|c| (x ^ c.0) & c.1 == 0).count();
                assert_eq!(n, !covered as usize, "{x}");
            }
        }
        let r = range_cubes(5, 41, w);
        for x in 0..64u128 {
            assert_eq!(r.iter().any(|c| (x ^ c.0) & c.1 == 0), (5..=41).contains(&x));
        }
    }
}
