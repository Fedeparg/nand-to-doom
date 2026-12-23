//! Every language construct, with values worked out by hand, on both simulators.

mod common;
use common::*;
use n2d_hdl::{Bits, Sim};

const A: (&str, &str, u64) = ("a", "bits<8>", 0xC5);
const B: (&str, &str, u64) = ("b", "bits<8>", 0x3A);

#[track_caller]
fn e8(e: &str, want: u64) {
    expr(&format!("y = {e};"), "bits<8>", &[A, B], want);
}
#[track_caller]
fn e1(e: &str, want: u64) {
    expr(&format!("y = {e};"), "bit", &[A, B], want);
}
#[track_caller]
fn e16(e: &str, want: u64) {
    expr(&format!("y = {e};"), "bits<16>", &[A, B], want);
}

#[test]
fn bitwise_and_arithmetic() {
    e8("a & b", 0x00);
    e8("a | b", 0xFF);
    e8("a ^ 0xFF", 0x3A);
    e8("~a", 0x3A);
    e8("-a", 0x3B);
    e8("a + b", 0xFF);
    e8("a + b + 1", 0x00);
    e8("a - b", 0x8B);
    e8("b - a", 0x75);
    e8("a * b", 0xA2);
    e8("a + -1", 0xC4);
}

#[test]
fn precedence() {
    e1("a & 0x0F == 5", 1); // (a & 0x0F) == 5
    e8("a | b & 0", 0xC5);
    e8("a ^ b | a & b", 0xFF);
    e8("a + b << 1", 0xFE); // + binds tighter than <<
    e16("a ++ b + 1", 0xC53B); // ++ is looser than +
    e8("a - b - 1", 0x8A);
    e1("a == 0xC5 && b == 0 || b == 0x3A", 1);
    e8("-a + 1", 0x3C);
}

#[test]
fn comparisons() {
    for (e, v) in [("a == b", 0), ("a != b", 1), ("a < b", 0), ("a <= b", 0), ("a > b", 1), ("a >= b", 1), ("a >= a", 1), ("a <= a", 1), ("a < a", 0)] {
        e1(e, v);
    }
    for (e, v) in [("slt(a, b)", 1), ("sle(a, b)", 1), ("sgt(a, b)", 0), ("sge(a, b)", 0), ("sge(a, a)", 1), ("slt(a, a)", 0)] {
        e1(e, v);
    }
    e1("slt(a, -1)", 1);
}

#[test]
fn shifts() {
    e8("a << 3", 0x28);
    e8("a >> 3", 0x18);
    e8("a >>> 3", 0xF8);
    e8("b >>> 3", 0x07);
    e8("a << 8", 0);
    e8("a >> 200", 0);
    e8("a >>> 200", 0xFF);
    for (n, l, r, s) in [(0, 0xC5, 0xC5, 0xC5), (7, 0x80, 1, 0xFF), (8, 0, 0, 0xFF), (255, 0, 0, 0xFF)] {
        let n = ("n", "bits<8>", n);
        expr("y = a << n;", "bits<8>", &[A, n], l);
        expr("y = a >> n;", "bits<8>", &[A, n], r);
        expr("y = a >>> n;", "bits<8>", &[A, n], s);
    }
}

#[test]
fn selection_and_concat() {
    e1("a[0]", 1);
    e1("a[1]", 0);
    expr("y = a[7:4];", "bits<4>", &[A], 0xC);
    expr("y = a[2 +: 3];", "bits<3>", &[A], 1);
    e16("a ++ b", 0xC53A);
    expr("y = a[7:6] ++ 0b01 ++ 5u3;", "bits<7>", &[A], 0b11_01_101);
    // Run-time positions; bits beyond the end read as 0.
    for (i, bit, part) in [(0, 1, 0x5), (2, 1, 0x1), (6, 1, 0x3), (7, 1, 0x1), (9, 0, 0)] {
        let i = ("i", "bits<4>", i);
        expr("y = a[i];", "bit", &[A, i], bit);
        expr("y = a[i +: 4];", "bits<4>", &[A, i], part);
    }
    // Arrays: element 0 is least significant, out of range reads 0.
    for (i, v) in [(0, 0x1), (1, 0x2), (2, 0x3), (3, 0)] {
        expr("let t: [bits<4>; 3] = [1, 2, 3]; y = t[i];", "bits<4>", &[("i", "bits<2>", i)], v);
    }
    expr("let t: [bits<4>; 3] = [1, 2, 3]; y = raw(t);", "bits<12>", &[], 0x321);
    expr("let t: [bits<4>; 3] = [0xA; 3]; y = raw(t);", "bits<12>", &[], 0xAAA);
}

#[test]
fn builtins() {
    e16("zext(a)", 0x00C5);
    e16("sext(a)", 0xFFC5);
    e16("sext(b)", 0x003A);
    e16("zext(a, 12) ++ 0b1111", 0x0C5F);
    e16("sext(a, 12) ++ 0b1111", 0xFC5F);
    expr("y = trunc(a);", "bits<3>", &[A], 5);
    expr("y = trunc(a, 3) ++ 0b1;", "bits<4>", &[A], 0b1011);
    expr("y = rep(a[1:0], 4);", "bits<8>", &[A], 0x55);
    e1("any(a)", 1);
    e1("all(a)", 0);
    e1("all(a | b)", 1);
    e1("parity(a)", 0);
    e1("parity(a[7:1])", 1);
    e8("reverse(a)", 0xA3);
    e8("zero()", 0);
    e8("ones()", 0xFF);
    e16("umul(a, b)", 0xC5 * 0x3A);
    e16("smul(a, b)", (-59i64 * 58) as u64 & 0xFFFF);
    expr("y = smul(a, b[3:0]);", "bits<12>", &[A, B], (-59i64 * -6) as u64 & 0xFFF);
}

#[test]
fn compile_time_integers() {
    let src = "const N: nat = 2 * (3 + 4) - 28 / 4 % 4;
        const TABLE: [bits<8>; 4] = [2, 3, 5, 7];
        module M<K: nat = clog2(N)>(in i: bits<2>, out a: bits<8>, out b: bits<8>, out c: bits<8>, out d: bits<8>, out e: bits<8>) {
          static_assert(clog2(1) == 1 && clog2(2) == 1 && clog2(3) == 2 && clog2(8) == 3 && clog2(9) == 4, \"clog2\");
          static_assert(min(3, 4) == 3 && max(3, 4) == 4 && width(i) == 2 && width([bits<3>; 5]) == 15, \"misc\");
          static_assert(-7 / 2 == -3 && 1 << 4 == 16 && 256 >> 4 == 16, \"arithmetic\");
          a = N; b = K; c = TABLE[i]; d = TABLE[3]; e = -N;
        }";
    let mut m = Both::src(src, "M");
    m.set("i", 2).is("a", 11).is("b", 4).is("c", 5).is("d", 7).is("e", 245);
}

#[test]
fn if_and_match_expressions() {
    e8("if a[0] { b } else { a }", 0x3A);
    e8("if a[1] { b } else if b[1] { 7 } else { a }", 7);
    e8("if a[0] { let t = ~a; t + 1 } else { a }", 0x3B);
    e8("match a[1:0] { 0 => a, 1 => b, _ => 0 }", 0x3A);
    e8("match a { 0b1???_0101 => 1, _ => 2 }", 1);
    e8("match a { 0x?5 => 1, _ => 2 }", 1);
    e8("match b { 0..=0x39 => 1, 0x3A..=0x3B | 0xFF => 2, _ => 3 }", 2);
    e8("match (a[0], b[0]) { (1, 1) => 1, (1, _) => 2, (0, _) => 3 }", 2);
    // First match wins.
    e8("match a { 0xC5 => 1, 0xC0..=0xCF => 2, _ => 3 }", 1);
    e8("match b[2:0] { 0b0?? => a, 0b1?? => 9 }", 0xC5);
}

#[test]
fn enums_and_structs() {
    let src = "enum Op: bits<4> { A = 3, B, C = 9 }
        enum S { X, Y, Z }
        struct P { op: Op, n: bits<8>, f: bit }
        struct G<T: type, N: nat> { valid: bit, items: [T; N] }
        type G2 = G<bits<4>, 2>;
        module M(in n: bits<8>, in raw_op: bits<4>, out y: bits<13>, out z: bits<13>, out g: bits<9>, out k: bits<8>, out s: S, out f: bits<8>) {
          let p = P(op: Op.B, n: n, f: 1);
          y = raw(p);
          z = raw(P(op: raw_op as Op, ..p));
          let q = G2(items: [5, 6], valid: 1);
          g = raw(q);
          k = match raw_op as Op { Op.A => 1, Op.B => 2, Op.C => 3 };
          s = S.Z;
          f = (0x0AAAu13 as P).n;
        }";
    let mut m = Both::src(src, "M");
    m.set("n", 0x81).set("raw_op", 3);
    // First field is most significant.
    m.is("y", 4 << 9 | 0x81 << 1 | 1).is("z", 3 << 9 | 0x81 << 1 | 1).is("g", 1 << 8 | 6 << 4 | 5).is("k", 1).is("s", 2).is("f", 0x55);
    m.is("p.op", 4).is("p.n", 0x81).is("p.f", 1).is("q.items[1]", 6).is("q.items", 0x65);
    // An encoding without a variant takes the last arm.
    m.set("raw_op", 4).is("k", 2).set("raw_op", 9).is("k", 3).set("raw_op", 0).is("k", 3);
}

#[test]
fn registers_reset_and_power_up() {
    let src = "module M(in d: bits<8>, in en: bit, out reg q: bits<8> = 7, out r: bits<8>, out both: bits<8>) {
          reg n: bits<8>;
          reg s: bits<8> = 0xF0;
          logic { if en { q <- d; s[3:0] <- d[3:0]; } }
          n <- d;
          r = n; both = s;
        }";
    let mut m = Both::src(src, "M");
    // Power-up is 0, not the reset value.
    m.is("q", 0).is("both", 0);
    m.set("d", 0x55).set("en", 1).set("rst", 1).step();
    // Reset wins over assignments; a register without reset value ignores rst.
    m.is("q", 7).is("both", 0xF0).is("r", 0x55);
    m.set("rst", 0).step().is("q", 0x55).is("both", 0xF5);
    m.set("en", 0).set("d", 1).step().is("q", 0x55).is("r", 1).is("both", 0xF5);
    // Registers can be set by the testbench.
    m.set("s", 0x12).is("both", 0x12).step().is("both", 0x12);
    m.set("s[7:4]", 0xA).is("both", 0xA2);
}

#[test]
fn registers_swap_and_shift() {
    let src = "module M(in d: bits<4>, out reg a: bits<4> = 1, out reg b: bits<4> = 2, out reg c: bits<4> = 3) { a <- b; b <- a; c <- b; }";
    let src = src.replace("in d: bits<4>, ", "");
    let mut m = Both::src(&src, "M");
    m.reset().is("a", 1).is("b", 2).is("c", 3);
    m.step().is("a", 2).is("b", 1).is("c", 2);
    m.step().is("a", 1).is("b", 2).is("c", 1);
    m.step().is("a", 2).is("b", 1).is("c", 2);
}

#[test]
fn logic_block_semantics() {
    let src = "module M(in a: bits<8>, in s: bit, out w: bits<8>, out early: bits<8>, out v: bits<8>, out arr: [bits<8>; 4], out st: bits<8>) {
          logic {
            early = w;               // signals show their settled value even before the assignment
            w = 1;
            if s { w = a; }          // last assignment wins
            var x: bits<8> = a;
            let before = x;          // variables show the latest assignment
            x = x + 1;
            x[7] = 0;
            v = x ^ before;
            for i in 0..4 { arr[i] = a + i; }
            arr[a[1:0]] = 0;         // run-time element
            var n: bits<8>;
            if s { n = 1; } else { n = 2; }
            match a[1:0] { 0 => { n = n + 10; } 1 | 2 => { n = n + 20; } _ => {} }
            st = n;
          }
        }";
    let mut m = Both::src(src, "M");
    m.set("a", 0x82).set("s", 0).is("w", 1).is("early", 1).is("v", 0x82 ^ 0x03).is("st", 22);
    m.is("arr", 0x85_00_83_82).is("arr[3]", 0x85);
    m.set("s", 1).is("w", 0x82).is("early", 0x82).is("st", 21);
    m.set("a", 3).is("st", 1).is("arr", 0x00_05_04_03);
}

#[test]
fn run_time_register_indexing() {
    let src = "module M(in i: bits<3>, in d: bits<4>, in b: bits<4>, out q: bits<20>, out f: bits<8>) {
          reg r: [bits<4>; 5] = zero();
          reg v: bits<8> = 0;
          logic { r[i] <- d; v[b +: 2] <- d[1:0]; }
          q = raw(r); f = v;
        }";
    let mut m = Both::src(src, "M");
    m.reset().set("i", 1).set("d", 0xE).set("b", 3).step().is("q", 0xE0).is("f", 0b10000);
    m.set("i", 4).set("d", 3).set("b", 7).step().is("q", 0x300E0).is("f", 0b1001_0000);
    // Out of range: nothing happens.
    m.set("i", 5).set("b", 8).step().is("q", 0x300E0).is("f", 0b1001_0000);
}

fn memory(depth: u64) {
    let src = format!(
        "module M(in a: bits<16>, in b: bits<16>, in we: bits<2>, in d: bits<16>, out now: bits<16>, out reg later: bits<16>) {{
          mem m: [bits<16>; {depth}] = [0x1111, 0x2222, 0x3333, ..];
          now = m[a];
          logic {{
            later <- m[a];
            if we[0] {{ m[a] <- d; }}
            if we[1] {{ m[b][15:8] <- d[7:0]; }}
          }}
        }}"
    );
    // The initialiser needs all elements: spell it out through a loop-free literal.
    let init: Vec<String> = (0..depth).map(|i| if i < 3 { format!("0x{:x}", 0x1111 * (i + 1)) } else { "0".into() }).collect();
    let src = src.replace("[0x1111, 0x2222, 0x3333, ..]", &format!("[{}]", init.join(", ")));
    let mut m = Both::src(&src, "M");
    m.set("a", 1).is("now", 0x2222).step().is("later", 0x2222);
    // Read during write shows the old contents.
    m.set("we", 1).set("d", 0xABCD).is("now", 0x2222).step().is("later", 0x2222).is("now", 0xABCD);
    // Two writes to one word: the textually later one wins, per bit.
    m.set("we", 3).set("b", 1).set("d", 0x1234).step().is("now", 0x3434).is("m[1]", 0x3434);
    // Out of range: reads 0, writes nothing.
    m.set("a", depth).set("b", depth + 1).is("now", 0).step().is("now", 0).is("later", 0);
    m.set("a", 0).is("now", 0x1111).set("a", 2).is("now", 0x3333);
    // Reset suppresses writes and keeps contents.
    m.set("rst", 1).set("we", 1).step().set("rst", 0).set("we", 0).is("now", 0x3333);
    m.set("m[2]", 0x77).is("now", 0x77);
}

#[test]
fn memory_in_flip_flops() {
    memory(8);
    memory(5);
}

#[test]
fn memory_macro() {
    memory(300);
}

#[test]
fn wide_memory_words() {
    let src = "struct Line { tag: bits<20>, words: [bits<32>; 4] }
        module M(in a: bits<6>, in o: bits<2>, in we: bit, in w: bit, in t: bits<20>, in d: bits<32>, out q: bits<32>, out tag: bits<20>, out hit: bit) {
          mem m: [Line; 64];
          let l = m[a];
          q = l.words[o]; tag = l.tag; hit = l.tag == t;
          logic { if we { m[a].tag <- t; } if w { m[a].words[2] <- d; } }
        }";
    let mut m = Both::src(src, "M");
    m.set("a", 9).set("o", 2).set("we", 1).set("w", 1).set("t", 0xFEDCB).set("d", 0xDEADBEEF).step();
    m.is("q", 0xDEADBEEF).is("tag", 0xFEDCB).is("hit", 1).set("o", 1).is("q", 0).set("a", 8).is("tag", 0).is("hit", 0);
    let mut want = Bits::zero(148);
    want.insert(64, &Bits::new(32, 0xDEADBEEF));
    want.insert(128, &Bits::new(20, 0xFEDCB));
    m.is_bits("m[9]", &want);
}

#[test]
fn wide_values() {
    let src = "module M(in a: bits<64>, in b: bits<64>, in s: bit, out p: bits<128>, out q: bits<128>, out sel: bits<200>, out e: bit, out par: bit,
          out x: bits<100>, out n: bits<130>, out any1: bit, out all1: bit) {
          p = umul(a, b); q = smul(a, b);
          let w = a ++ b ++ a[7:0] ++ b;
          sel = if s { w } else { ~w };
          e = w == (a ++ b ++ 0x0u8 ++ b);
          par = parity(w);
          x = w[149:50];
          n = sext(a[63:60] ++ b);
          any1 = any(p); all1 = all(~p);
        }";
    let mut m = Both::src(src, "M");
    let (a, b) = (0x8000_0000_0000_0003u64, 0xFFFF_FFFF_FFFF_FFFEu64);
    m.set("a", a).set("b", b).set("s", 1);
    let p = a as u128 * b as u128;
    let q = (a as i64 as i128 * b as i64 as i128) as u128;
    m.is_bits("p", &Bits::from_u128(128, p)).is_bits("q", &Bits::from_u128(128, q));
    let mut w = Bits::new(200, b);
    w.insert(64, &Bits::new(8, a & 0xFF));
    w.insert(72, &Bits::new(64, b));
    w.insert(136, &Bits::new(64, a));
    m.is_bits("sel", &w).is("e", 0).is_bits("x", &w.slice(50, 100)).is("any1", 1).is("all1", 0);
    m.is("par", (a.count_ones() + 2 * b.count_ones() + (a & 0xFF).count_ones()) as u64 & 1);
    let mut n = Bits::new(130, b);
    n.insert(64, &Bits::from_u128(66, (1u128 << 66) - 8));
    m.is_bits("n", &n);
    m.set("s", 0);
    let mut inv = Bits::zero(200);
    (0..200).for_each(|i| inv.set_bit(i, !w.bit(i)));
    m.is_bits("sel", &inv);
    m.set("a", 0x0123_4567_89AB_CD00).is("e", 1);
    m.set("b", 0).is("any1", 0).is("all1", 1);
}

#[test]
fn functions() {
    let src = "fn index<N>(x: bits<N>) -> bits<clog2(N)> { var r: bits<clog2(N)> = 0; for i in 0..N { if x[i] { r = r | i; } } r }
        fn first<T: type, N>(x: [T; N]) -> T { x[0] }
        fn half(n: nat) -> nat { n / 2 }
        fn tree<N>(x: bits<N>) -> bit { if N == 1 { x[0] } else { tree(x[N - 1:half(N)]) ^ tree(x[half(N) - 1:0]) } }
        module M(in x: bits<16>, in v: [bits<4>; 3], out a: bits<4>, out b: bits<4>, out c: bit) {
          a = index(x); b = first(v); c = tree(x);
        }";
    let mut m = Both::src(src, "M");
    m.set("x", 1 << 11).set("v", 0x9A7).is("a", 11).is("b", 7).is("c", 1).set("x", 3).is("c", 0);
}

#[test]
fn instances_generate_and_names() {
    let src = "module Add<W: nat, K: nat = 1>(in x: bits<W>, out y: bits<W>, out reg last: bits<W> = 0) { let sum = x + K; y = sum; last <- sum; }
        module M(in x: bits<8>, out y: bits<8>, out z: [bits<8>; 3], out inner: bits<8>) {
          inst one = Add<8>(x: x);
          inst five = Add<K: 5, W: 8>();
          five.x = one.y;
          y = five.y;
          wire chain: [bits<8>; 4];
          chain[0] = x;
          for i in 0..3 {
            inst a = Add<8, i + 10>(x: chain[i]);
            chain[i + 1] = a.y;
            z[i] = a.last;
            if i == 1 { inner = a.y; }
          }
        }";
    let mut m = Both::src(src, "M");
    m.set("x", 1).is("y", 7).is("inner", 22).step().is("z[0]", 11).is("z[1]", 22).is("z[2]", 34);
    m.is("five.sum", 7).is("one.last", 2).is("a[2].sum", 34).is("a[1].x", 11).is("a[1].last", 22).is("chain[3]", 34).is("five.y[2:0]", 7);
}

#[test]
fn bundles() {
    let src = "bundle Req<W: nat> { out valid: bit, out data: bits<W>, in ready: bit }
        module Src(in x: bits<8>, port o: Req<8>, out done: bit) { o.valid = x != 0; o.data = x; done = o.valid && o.ready; }
        module Pass(port i: flip Req<8>, port o: Req<8>) { inst r = Relay(); i <> r.i; r.o <> o; }
        module Relay(port i: flip Req<8>, port o: Req<8>) { o.valid = i.valid; o.data = i.data + 1; i.ready = o.ready; }
        module Arb(port c: [flip Req<8>; 2], out y: bits<8>, out from: bit) {
          wire data: [bits<8>; 2];
          for i in 0..2 { data[i] = c[i].data; }
          from = !c[0].valid;
          y = data[from];
          c[0].ready = 1;
          c[1].ready = from;
        }
        module M(in a: bits<8>, in b: bits<8>, out y: bits<8>, out done: bits<2>) {
          inst s0 = Src(x: a); inst s1 = Src(x: b); inst p = Pass();
          inst arb = Arb();
          s0.o <> p.i; p.o <> arb.c[0]; arb.c[1] <> s1.o;
          y = arb.y; done = s1.done ++ s0.done;
        }";
    let mut m = Both::src(src, "M");
    m.set("a", 5).set("b", 9).is("y", 6).is("done", 1).set("a", 0).is("y", 9).is("done", 2);
    m.is("arb.c[1].valid", 1).is("p.r.i.data", 0).is("s1.o.data", 9);
}

#[test]
fn bundle_ports_of_the_top_and_shorthand() {
    let src = "bundle Bus { out addr: bits<8>, in data: bits<8> }
        module Inner(port b: Bus, out q: bits<8>) { b.addr = 0x42; q = b.data; }
        module M(port b: Bus, out q: bits<8>) { inst i = Inner(b: b); q = i.q; }";
    Both::src(src, "M").set("b.data", 0x99).is("b.addr", 0x42).is("q", 0x99);
}

#[test]
fn conditional_hardware() {
    let src = "module M<K: nat = 1>(in x: bits<8>, out y: bits<8>) {
          if K == 0 { y = nonsense; } else if K == 1 { wire t: bits<8> = x + 1; y = t; } else { y = x; }
        }";
    Both::src(src, "M").set("x", 4).is("y", 5);
    let src = "module M(in x: bits<4>, out y: bits<4>) {
          logic { for i in 0..4 { y[i] = 0; if i > 0 { y[i] = x[i - 1]; } match i { 0 => { y[i] = 1; } _ => {} } } }
        }";
    Both::src(src, "M").set("x", 0b0101).is("y", 0b1011);
}

#[test]
fn recursive_modules() {
    let src = "module Sum<N: nat = 5>(in x: bits<N>, out y: bits<4>) {
          if N == 1 { y = zext(x); } else {
            inst l = Sum<N / 2>(x: x[N / 2 - 1:0]);
            inst h = Sum<N - N / 2>(x: x[N - 1:N / 2]);
            y = l.y + h.y;
          }
        }";
    Both::src(src, "Sum").set("x", 0b10111).is("y", 4);
}

#[test]
fn assertions() {
    let src = "module M(in x: bits<4>, in e: bit) { assert(x != 3, \"three\"); logic { if e { assert(x < 9, \"big\"); } } }";
    let mut m = Both::src(src, "M");
    m.set("rst", 1).set("x", 3).step().set("rst", 0).set("x", 12).step();
    assert!(m.gate.failures().is_empty() && m.fast.failures().is_empty());
    m.set("e", 1).step().set("x", 3).step().set("x", 0).step();
    let want = [(2, "input.nhdl:1:78: assertion failed in top: big".to_string()), (3, "input.nhdl:1:38: assertion failed in top: three".to_string())];
    assert_eq!(m.gate.failures(), want);
    assert_eq!(m.fast.failures(), want);
}

#[test]
fn reset_is_readable() {
    let src = "module M(out y: bit) { y = !rst; }";
    Both::src(src, "M").is("y", 1).set("rst", 1).is("y", 0);
}

#[test]
fn unused_signals_can_be_peeked() {
    let src = "module M(in a: bits<8>, out y: bit) { y = a[0]; let dead = a * 3; wire w: [bits<8>; 2] = [dead, dead + 1]; }";
    let mut m = Both::src(src, "M");
    m.set("a", 5).is("dead", 15).is("w[1]", 16).set("a", 6).is("w[1]", 19).is("w", 0x1312);
}

#[test]
fn loop_ranges() {
    let src = "module M(out a: bits<8>, out b: bits<8>, out c: bits<8>, out d: [bits<4>; 4]) {
          logic {
            var x: bits<8> = 0; for i in 2..5 { x = x + i; } a = x;
            var y: bits<8> = 0; for i in 2..=5 { y = y + i; } b = y;
            var z: bits<8> = 1; for i in 5..5 { z = 99; } for i in 3..2 { z = 98; } for i in 5..=4 { z = 97; } c = z;
          }
          for i in 1..=4 { d[i - 1] = i; }
        }";
    Both::src(src, "M").is("a", 9).is("b", 14).is("c", 1).is("d", 0x4321);
}

/// Long chains on one value become table lookups in the fast simulator; overlapping arms must keep their priority.
#[test]
fn overlapping_arms_in_long_chains() {
    let src = "module M(in x: bits<3>, out m: bits<4>, out i: bits<4>, out e: bits<4>) {
          m = match x { 1 => 1, 1 | 2 => 2, 2 | 3 => 3, 3 | 4 | 1 => 4, _ => 5 };
          i = if x == 1 { 1 } else if x == 1 || x == 2 { 2 } else if x == 2 || x == 3 { 3 } else if x == 3 || x == 4 { 4 } else { 5 };
          logic { e = 9; if x == 6 { e = 1; } if x == 6 || x == 5 { e = 2; } if x == 5 || x == 0 { e = 3; } if x == 7 { e = 4; } }
        }";
    let mut b = Both::src(src, "M");
    for (x, m, e) in [(0, 5, 3), (1, 1, 9), (2, 2, 9), (3, 3, 9), (4, 4, 9), (5, 5, 3), (6, 5, 2), (7, 5, 4)] {
        b.set("x", x).is("m", m).is("i", m).is("e", e);
    }
}
