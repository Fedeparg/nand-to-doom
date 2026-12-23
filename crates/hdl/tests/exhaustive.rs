//! Every operator on every pair of values of 1 to 4 bits, against plain integer arithmetic.

mod common;
use common::*;
use n2d_hdl::Sim;

/// Operator with `a` and `b`, result width for operand widths (w, w), value.
type Case = (&'static str, fn(u32) -> u32, fn(i64, i64, u32) -> i64);

/// Two's complement value.
fn s(x: i64, w: u32) -> i64 {
    if x >> (w - 1) & 1 != 0 { x - (1 << w) } else { x }
}

const CASES: [Case; 24] = [
    ("a + b", |w| w, |a, b, _| a + b),
    ("a - b", |w| w, |a, b, _| a - b),
    ("a & b", |w| w, |a, b, _| a & b),
    ("a | b", |w| w, |a, b, _| a | b),
    ("a ^ b", |w| w, |a, b, _| a ^ b),
    ("~a", |w| w, |a, _, _| !a),
    ("-a", |w| w, |a, _, _| -a),
    ("a == b", |_| 1, |a, b, _| (a == b) as i64),
    ("a != b", |_| 1, |a, b, _| (a != b) as i64),
    ("a < b", |_| 1, |a, b, _| (a < b) as i64),
    ("a <= b", |_| 1, |a, b, _| (a <= b) as i64),
    ("a > b", |_| 1, |a, b, _| (a > b) as i64),
    ("a >= b", |_| 1, |a, b, _| (a >= b) as i64),
    ("slt(a, b)", |_| 1, |a, b, w| (s(a, w) < s(b, w)) as i64),
    ("sle(a, b)", |_| 1, |a, b, w| (s(a, w) <= s(b, w)) as i64),
    ("a << b", |w| w, |a, b, _| a << b),
    ("a >> b", |w| w, |a, b, _| a >> b),
    ("a >>> b", |w| w, |a, b, w| s(a, w) >> b),
    ("umul(a, b)", |w| 2 * w, |a, b, _| a * b),
    ("smul(a, b)", |w| 2 * w, |a, b, w| s(a, w) * s(b, w)),
    ("a ++ b", |w| 2 * w, |a, b, w| a << w | b),
    ("any(a) && all(b)", |_| 1, |a, b, w| (a != 0 && b == (1 << w) - 1) as i64),
    ("if a[0] { a } else { b }", |w| w, |a, b, _| if a & 1 != 0 { a } else { b }),
    ("sext(a) - zext(b)", |w| 2 * w, |a, b, w| s(a, w) - b),
];

#[test]
fn every_operator_on_every_small_value() {
    for w in 1..=4 {
        let mut ports = String::new();
        let mut body = String::new();
        for (i, c) in CASES.iter().enumerate() {
            ports += &format!(", out y{i}: bits<{}>", c.1(w));
            body += &format!("y{i} = {};\n", c.0);
        }
        let mut m = Both::src(&format!("module M(in a: bits<{w}>, in b: bits<{w}>{ports}) {{\n{body}}}"), "M");
        for a in 0..1 << w {
            for b in 0..1 << w {
                m.set("a", a).set("b", b);
                for (i, c) in CASES.iter().enumerate() {
                    let want = c.2(a as i64, b as i64, w) as u64 & ((1 << c.1(w)) - 1);
                    assert_eq!(m.gate.peek(&format!("y{i}")), want, "{} with a = {a}, b = {b}, {w} bits", c.0);
                    m.is(&format!("y{i}"), want);
                }
            }
        }
    }
}
