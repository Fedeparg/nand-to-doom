//! Every static check: each case must be rejected, at the right place and with the right message.

use n2d_hdl::compile_str;

/// The source marks the expected error position with `@`. The first error must be there and contain `want`.
#[track_caller]
fn fails(src: &str, want: &str) {
    let at = src.find('@').expect("position mark");
    let text = src.replacen('@', "", 1);
    let line = text[..at].matches('\n').count() + 1;
    let col = at - text[..at].rfind('\n').map_or(0, |i| i + 1) + 1;
    let e = match compile_str(&text, "M") {
        Ok(_) => panic!("accepted:\n{text}\nexpected: {want}"),
        Err(e) => e,
    };
    let first = e.lines().next().unwrap_or("");
    assert!(e.lines().any(|l| l.contains("error: ") && l.contains(want)), "expected `{want}`, got:\n{e}");
    assert!(first.starts_with(&format!("input.nhdl:{line}:{col}: ")), "expected position {line}:{col}, got:\n{e}");
}

/// Wraps module items; inputs a, b: bits<8>, c: bit; outputs must be declared by the case.
#[track_caller]
fn item(items: &str, want: &str) {
    fails(&format!("module M(in a: bits<8>, in b: bits<8>, in c: bit) {{\n{items}\n}}"), want);
}

#[test]
fn width_mismatches() {
    item("wire w: bits<4> = @a;", "expected `bits<4>`, found `bits<8>`");
    item("let w = @a + a[3:0];", "operands have different types");
    item("let w = @a == 0b1u3;", "operands have different types");
    item("wire w: bits<4> = @16;", "16 does not fit in `bits<4>`");
    item("wire w: bits<4> = @-9;", "-9 does not fit in `bits<4>`");
    item("let w = @9u3;", "does not fit");
    item("wire w: bits<9> = @a ++ b;", "expected `bits<9>`, found `bits<16>`");
    item("let w = if @a { b } else { b };", "a condition must be a `bit`");
    item("let w = !@a;", "`!` needs a `bit`");
    item("let w = @zext(a, 4);", "cannot extend");
    item("let w = @trunc(a, 9);", "cannot truncate");
    item("let w = @a as bits<9>;", "cannot reinterpret `bits<8>` (8 bits) as `bits<9>` (9 bits)");
}

#[test]
fn missing_width_context() {
    item("reg r: bits<8> = 0; r <- a; let w = @zext(a) ++ b;", "width");
    item("let w = a ++ @5;", "width");
}

#[test]
fn bad_selection() {
    item("let w = a[@8];", "index 8 is out of range (0 to 7)");
    item("let w = a[@8:1];", "out of range");
    item("let w = a[@2:3];", "bad slice");
    item("wire t: [bits<8>; 2] = [a, b]; let w = t[@2];", "index 2 is out of range (0 to 1)");
    item("mem m: [bits<8>; 5]; let w = m[@5];", "address 5 is out of range");
}

#[test]
fn names() {
    item("wire w: bits<8> = @x;", "unknown name `x`");
    item("wire w: @Foo = a;", "unknown name `Foo`");
    item("inst i = @Foo();", "unknown module `Foo`");
    item("wire w: bits<8> = a; wire @w: bits<8> = b;", "already declared");
    item("let @a = b;", "already declared");
    item("logic { let @a = b; }", "already declared");
    item("let w = @foo(a);", "unknown function or struct");
    item("let w = a.@x;", "has no fields");
    fails("struct S { x: bit } struct @S { y: bit } module M() {}", "`S` is defined twice");
    fails("enum E { A, B } module M() { let x = E.@C; }", "has no variant `C`");
    fails("struct S { x: bit } module M(in s: S) { let x = s.@y; }", "has no field `y`");
    fails("struct S { x: bit, y: bit } module M() { let x = @S(x: 1); }", "missing field `y`");
}

#[test]
fn ports_and_parameters() {
    let sub = "module Sub<N: nat>(in x: bits<N>, out y: bits<N>) { y = x; }\nmodule M(in a: bits<8>) { ";
    fails(&format!("{sub}inst s = Sub<8>(@z: a); }}"), "no port `z`");
    fails(&format!("{sub}inst s = Sub<8>(@y: a); }}"), "is an output");
    fails(&format!("{sub}inst s = Sub<8>(x: a, @x: a); }}"), "connected twice");
    fails(&format!("{sub}inst s = @Sub(x: a); }}"), "missing parameter `N`");
    fails(&format!("{sub}inst s = @Sub<8, 9>(x: a); }}"), "1 parameter(s), 2 given");
    fails(&format!("{sub}inst s = Sub<@bit>(x: a); }}"), "is a `nat`, not a type");
    fails(&format!("{sub}inst s = Sub<7>(x: @a); }}"), "expected `bits<7>`, found `bits<8>`");
    fails(&format!("{sub}inst s = @Sub<8>(); }}"), "`s.x` is never driven");
    fails("module M() { inst m = @M(); }", "nested too deeply");
}

#[test]
fn drivers() {
    fails("module M(out @y: bit) {}", "`y` is never driven");
    fails("module M(in a: bits<4>, out @y: bits<8>) { y[3:0] = a; }", "`y[7:4]` is never driven");
    item("wire @w: bits<8>; let x = w;", "`w` is never driven");
    item("wire w: bits<8> = a; @w = b;", "more than one driver");
    item("wire w: bits<8>; w[4:0] = 0; @w[7:4] = 0;", "more than one driver");
    item("wire w: bits<8>; w = a; logic { @w = b; }", "more than one driver");
    item("reg r: bits<8> = 0; logic { r <- a; } logic { @r <- b; }", "more than one driver");
    item("mem m: [bits<8>; 4]; logic { m[0] <- a; } logic { @m[1] <- a; }", "written from two `logic` blocks");
    item("@a = b;", "cannot be assigned here");
    item("reg r: bits<8> = 0; @r = a;", "is a register; assign its next value with `<-`");
    item("wire w: bits<8>; @w <- a;", "is not a register; assign it with `=`");
}

#[test]
fn incomplete_assignment() {
    item("wire w: bits<8>; logic { if c { @w = a; } }", "`w` is not assigned on every path");
    item("wire w: bits<8>; logic { match a { 0 => { @w = a; } _ => {} } }", "`w` is not assigned on every path");
    item("wire w: bits<8>; logic { w[3:0] = 0; if c { @w = a; } }", "not assigned on every path");
    item("wire w: bits<8>; logic { var v: bits<8>; if c { v = a; } w = @v; }", "may be read before it is assigned");
}

#[test]
fn matches() {
    item("wire w: bits<8> = @match a[1:0] { 0 => a, 1 => b, 2 => a };", "does not cover every value");
    item("wire w: bits<8> = @match a { 0b0??????? => a, 0b10?????? => b, 0b110????? => 0 };", "does not cover every value");
    item("logic { @match (c, a[0]) { (0, _) => {} (1, 1) => {} } }", "does not cover every value");
    item("wire w: bits<8> = match a[1:0] { 0 => a, _ => b, @1 => a };", "can never match");
    item("wire w: bits<8> = match a[1:0] { 0b0? => a, 0b1? => b, @0..=2 => a };", "can never match");
    item("wire w: bits<8> = match a { @0b0? => a, _ => b };", "2 bits but the value has 8");
    item("wire w: bits<8> = match a { @b => a, _ => b };", "is not a constant");
    item("wire w: bits<8> = match a { @300 => a, _ => b };", "300 does not fit");
    fails("enum E { A, B, C } module M(in e: E, out y: bit) { y = @match e { E.A => 1, E.B => 0 }; }", "does not cover every value");
    fails("enum E: bits<2> { A = 1, @B = 1 } module M() { let x = E.A; }", "duplicate enum");
}

#[test]
fn combinational_loops() {
    item("wire x: bits<8>; @x = x + 1;", "combinational loop");
    item("wire x: bits<8>; wire y: bits<8>; x = y & a; @y = x | b;", "combinational loop");
    item("mem m: [bits<8>; 256]; wire x: bits<8>; @x = m[x];", "combinational loop");
    // Through instances; the position is the first signal on the cycle, whichever that is.
    let e = compile_str("module Inv(in x: bit, out y: bit) { y = !x; }\nmodule M() { inst p = Inv(); inst q = Inv(); p.x = q.y; q.x = p.y; }", "M");
    let e = e.map(|_| ()).unwrap_err();
    assert!(e.contains("combinational loop") && e.contains("`p.x`") && e.contains("`q.y`"), "{e}");
    // Separately driven parts are independent.
    let ok = "module M(in a: bit, out y: bits<4>) { y[0] = a; for i in 1..4 { y[i] = !y[i - 1]; } }";
    compile_str(ok, "M").map(|_| ()).unwrap();
}

#[test]
fn compile_time_rules() {
    item("@static_assert(width(a) == 9, \"nine\");", "static assertion failed: nine");
    item("if @c { }", "compile-time condition");
    item("wire w: bits<8>; @w[a[2:0]] = 1;", "compile-time index");
    item("reg r: bits<8> = @a; r <- b;", "a reset value must be a compile-time constant");
    item("let w = @a / b;", "work only on compile-time integers");
    item("wire w: bits<4 / @0>;", "division by zero");
    item("wire w: @nat = 4;", "compile-time type");
    item("wire w: bits<@0>;", "but must be 1 to");
    fails("const @A: nat = B; const B: nat = A; module M() { let x = A + 0; }", "depends on itself");
    fails("fn f(x: bits<4>) -> bits<4> { @f(x) } module M(in a: bits<4>) { let y = f(a); }", "nested too deeply");
}

#[test]
fn types_and_limits() {
    item("wire w: bits<65>; w = zext(a); let x = @w + w;", "limit is 64 bits");
    fails("enum E { A, B } module M(in e: E) { let x = @e < e; }", "values have no order");
    fails("enum E { A, B } enum F { A, B } module M(in e: E) { let x = @e == F.A; }", "different types");
    fails("struct S { x: @S2 } struct S2 { y: S } module M(in s: S) {}", "defined in terms of itself");
    fails("bundle B { out x: bit } module P(port p: B) { p.x = 1; } module M() { inst a = P(); inst b = P(); @a.p <> b.p; }", "same direction");
    fails("bundle B { out x: bit } bundle C { out x: bit } module P(port p: B) { p.x = 1; } module Q(port p: flip C) {} module M() { inst a = P(); inst b = Q(); @a.p <> b.p; }", "cannot connect bundle");
}

#[test]
fn syntax() {
    fails("module M() { wire w: bit = 1@ }", "expected `;`");
    fails("module M() { let x = 1 < 2 @< 3; }", "comparisons cannot be chained");
    fails("module M() { let x = @$; }", "unexpected character");
    fails("module M() {} @/* open", "unterminated comment");
    fails("module M() { let @reg = 1; }", "expected");
}

#[test]
fn several_errors_are_reported() {
    let e = compile_str("module M(in a: bits<8>) {\n wire x: bits<4> = a;\n wire y: bits<4> = zz;\n}", "M").map(|_| ()).unwrap_err();
    assert!(e.contains("input.nhdl:2:20: error:") && e.contains("input.nhdl:3:20: error:"), "{e}");
}

#[test]
fn never_assigned_register_warns() {
    let p = std::rc::Rc::new(n2d_hdl::parser::Program::from_source("input.nhdl", "module M(out y: bit) { reg r: bit = 1; y = r; }"));
    let w = n2d_hdl::elaborate(&p, "M", &[]).map(|c| c.warnings).unwrap();
    assert!(w.contains("input.nhdl:1:28: warning:") && w.contains("never assigned"), "{w}");
}
