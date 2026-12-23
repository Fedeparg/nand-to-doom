//! The testbench interface and the command line.

mod common;
use common::*;
use n2d_hdl::equiv::{equiv_with, Options};
use n2d_hdl::{Design, FastSim, GateSim, Sim};
use std::process::Command;

const RAM: &str = "module M(in a: bits<25>, in we: bit, in d: bits<32>, out reg q: bits<32>) {
    mem ram: [bits<32>; 1 << 25];
    logic { q <- ram[a]; if we { ram[a] <- d; } }
}";

#[test]
fn large_ram_is_sparse() {
    let d = compile(RAM, "M");
    for mut s in [Box::new(FastSim::new(d.clone())) as Box<dyn Sim>, Box::new(GateSim::new(d.clone()))] {
        let bytes: Vec<u8> = (0..10_001u32).map(|i| (i * 7) as u8).collect();
        s.mem_load("ram", 0x7FF_0003, &bytes);
        assert_eq!(s.mem_dump("ram", 0x7FF_0003, bytes.len()), bytes);
        assert_eq!(s.mem_dump("ram", 0x7FF_0000, 4), [0, 0, 0, 0]);
        assert_eq!(s.mem_read("ram", 0x7FF_0004 / 4), u32::from_le_bytes([7, 14, 21, 28]) as u64);
        let (a, we, dd, q) = (s.handle("a"), s.handle("we"), s.handle("d"), s.handle("q"));
        s.set(a, 0x7FF_0004 / 4);
        s.set(we, 1);
        s.set(dd, 0xCAFE_F00D);
        s.step();
        assert_eq!(s.get(q), 0x1C15_0E07);
        s.set(we, 0);
        s.step();
        assert_eq!(s.get(q), 0xCAFE_F00D);
        s.mem_write("ram", 0, 5);
        s.set(a, 0);
        s.step();
        assert_eq!(s.get(q), 5);
        assert_eq!(s.cycle(), 3);
    }
}

#[test]
fn designs_and_simulators_can_move_between_threads() {
    fn shared<T: Send + Sync>() {}
    fn send<T: Send>() {}
    shared::<Design>();
    send::<FastSim>();
    send::<GateSim>();
}

#[test]
#[should_panic(expected = "no signal named `nope`")]
fn unknown_name() {
    FastSim::new(compile(RAM, "M")).peek("nope");
}

#[test]
#[should_panic(expected = "does not fit in 1 bits")]
fn value_too_wide() {
    FastSim::new(compile(RAM, "M")).poke("we", 2);
}

#[test]
#[should_panic(expected = "is combinational and cannot be poked")]
fn poke_of_a_wire() {
    let mut s = FastSim::new(compile("module M(in a: bit, out y: bit) { y = !a; }", "M"));
    s.poke("y", 1);
}

#[test]
fn directed_stimulus_reaches_the_design() {
    // Random inputs would practically never open this lock.
    let src = "module M(in k: bits<64>, out reg open: bit = 0) { logic { if k == 0x0123_4567_89AB_CDEF { open <- 1; } } }";
    let d = compile(src, "M");
    let mut hits = 0;
    let o = Options { cycles: 50, scramble: false, ..Options::default() };
    equiv_with(&d, o, |cycle, lane, pokes| {
        if cycle == 20 && lane == 3 {
            pokes.push(("k".into(), 0x0123_4567_89AB_CDEF));
            pokes.push(("rst".into(), 0));
            hits += 1;
        }
    })
    .unwrap();
    assert_eq!(hits, 1);
}

/// A checker that cannot fail proves nothing: start the two simulators from different states.
#[test]
fn a_difference_is_noticed() {
    let d = compile("module M(in d: bits<8>, out reg q: bits<8> = 0) { q <- q + d; }", "M");
    let (mut g, mut f) = (GateSim::new(d.clone()), FastSim::new(d.clone()));
    g.poke("q", 1);
    let mut none: Option<n2d_hdl::Vcd<Vec<u8>>> = None;
    let e = n2d_hdl::script::step(&mut [&mut g, &mut f], &mut none).unwrap_err();
    assert!(e.contains("simulators disagree on `q`"), "{e}");
}

#[track_caller]
fn nhdl(args: &[&str]) -> (bool, String) {
    let o = Command::new(env!("CARGO_BIN_EXE_nhdl")).current_dir(repo("rtl/examples")).args(args).output().unwrap();
    (o.status.success(), String::from_utf8(o.stdout).unwrap() + &String::from_utf8(o.stderr).unwrap())
}

#[test]
fn command_line() {
    let tmp = std::path::PathBuf::from(env!("CARGO_TARGET_TMPDIR")).join("command-line");
    std::fs::create_dir_all(&tmp).unwrap();
    let file = |n: &str, text: &str| {
        let p = tmp.join(n);
        std::fs::write(&p, text).unwrap();
        p.to_str().unwrap().to_string()
    };
    let (ok, t) = nhdl(&["check", "acc16_cluster.nhdl"]);
    assert!(ok && t.contains("ok: 4 module(s)"), "{t}");
    let (ok, t) = nhdl(&["stats", "sync_ram.nhdl"]);
    assert!(ok && t.contains("nand gates") && t.contains("1024 x 32 bits"), "{t}");
    let (ok, t) = nhdl(&["elab", "ripple_adder.nhdl", "--top", "RippleAdder", "-P", "W=2"]);
    assert!(ok && t.contains("nand"), "{t}");
    let script = file("s", "reset\npoke en 1\nstep 5 # five\nexpect count 5\nuntil wrap 1 1000\nexpect count 255\nprint count\n");
    let vcd = tmp.join("x.vcd");
    for engine in ["fast", "gate"] {
        let (ok, t) = nhdl(&["sim", "counter.nhdl", "--engine", engine, "--script", &script, "--vcd", vcd.to_str().unwrap()]);
        assert!(ok && t.contains("count = "), "{t}");
        assert!(std::fs::read_to_string(&vcd).unwrap().contains("$enddefinitions"));
    }
    let (ok, t) = nhdl(&["equiv", "counter.nhdl", "--cycles", "300", "--script", &script]);
    assert!(ok && t.contains("agrees on both") && t.contains("300 cycles x 8 stimuli"), "{t}");
    let bad = file("b", "reset\nexpect count 1\n");
    let (ok, t) = nhdl(&["sim", "counter.nhdl", "--script", &bad]);
    assert!(!ok && t.contains("line 2: cycle 1: expected count"), "{t}");
    let broken = file("e.nhdl", "module M(in a: bits<8>, out y: bits<4>) {\n  y = a;\n}\n");
    let (ok, t) = nhdl(&["check", &broken]);
    assert!(!ok && t.contains("e.nhdl:2:7: error: expected `bits<4>`, found `bits<8>`"), "{t}");
    let (ok, _) = nhdl(&["frobnicate"]);
    assert!(!ok);
    std::fs::remove_dir_all(&tmp).unwrap();
}

/// Compiles a module with a 6-word ROM initialised from a file with the given contents.
fn rom(name: &str, hex: &str) -> Result<Design, String> {
    let dir = std::path::PathBuf::from(env!("CARGO_TARGET_TMPDIR")).join(name);
    std::fs::create_dir_all(&dir).unwrap();
    std::fs::write(dir.join("rom.hex"), hex).unwrap();
    let src = dir.join("rom.nhdl");
    // The path is relative to the source file, not to the working directory.
    std::fs::write(&src, "module M(in a: bits<3>, out y: bits<12>) { mem m: [bits<12>; 6] = file(\"rom.hex\"); y = m[a]; }").unwrap();
    n2d_hdl::compile_files(&[src], "M", &[]).map(|c| c.design)
}

#[test]
fn memory_from_a_file() {
    let d = std::sync::Arc::new(rom("rom-good", "// comment 999\n12 abc // 1 2 3\n@4 7\n8\n@1 FFF\n").unwrap());
    let mut b = Both::new(&d);
    for (a, v) in [(0, 0x12), (1, 0xFFF), (2, 0), (3, 0), (4, 7), (5, 8), (6, 0)] {
        b.set("a", a).is("y", v);
    }
    check_equiv(&d, 200, 1);
}

#[test]
fn bad_memory_files() {
    for (name, hex, want) in [
        ("rom-long", "1 2 3 4 5 6 7", "beyond the 6 words"),
        ("rom-address", "@6 1", "beyond the 6 words"),
        ("rom-wide", "1 1000", "wider than 12 bits"),
        ("rom-digit", "1 xyz", "bad hexadecimal word"),
    ] {
        let e = rom(name, hex).map(|_| ()).unwrap_err();
        assert!(e.contains("rom.hex") && e.contains(want), "{e}");
    }
    let e = n2d_hdl::compile_str("module M() { mem m: [bit; 4] = file(\"missing.hex\"); let x = m[0]; }", "M").map(|_| ()).unwrap_err();
    assert!(e.contains("input.nhdl:1:") && e.contains("missing.hex"), "{e}");
}

#[test]
fn comparing_nothing_is_not_a_success() {
    let d = compile("module M(in a: bit, out y: bit) { y = !a; }", "M");
    assert!(equiv_with(&d, Options { cycles: 0, ..Options::default() }, |_, _, _| {}).is_err());
    for args in [&["--cycles", "0"][..], &["--cycles", "0", "--no-prove"], &["--no-sim", "--no-prove"]] {
        let (ok, t) = nhdl(&[&["equiv", "counter.nhdl"], args].concat());
        assert!(!ok && t.contains("nothing"), "{t}");
    }
    let (ok, t) = nhdl(&["equiv", "counter.nhdl", "--no-sim"]);
    assert!(ok && t.contains("proven equal") && t.contains("not simulated") && t.contains("equiv: Counter ok:"), "{t}");
    let (ok, t) = nhdl(&["equiv", "counter.nhdl", "--no-prove"]);
    assert!(ok && !t.contains("ok:"), "testing alone must not claim equality: {t}");
}

/// Assertions are part of what the simulators must agree on.
#[test]
fn a_wrong_assertion_is_noticed() {
    let d = compile("module M(in a: bits<4>, out y: bit) { y = a[0]; assert(a != 9, \"nine\"); }", "M");
    let mut net = n2d_hdl::gates::lower(&d);
    net.fails[0] = 0;
    let e = n2d_hdl::equiv::equiv_from(&d, GateSim::with_netlist(d.clone(), net, 8), Options::default(), |_, _, _| {}).unwrap_err();
    assert!(e.contains("nine"), "{e}");
}

/// How much of the circuit the stimulus reached is part of the result.
#[test]
fn unexercised_gates_are_counted() {
    let d = compile("module M(in k: bits<64>, in a: bits<8>, out y: bits<8>) { y = if k == 0x0123_4567_89AB_CDEF { ~a } else { a }; }", "M");
    let r = equiv_with(&d, Options::default(), |_, _, _| {}).unwrap();
    assert!(r.exercised > 0 && r.exercised < r.gates, "{r:?}");
}

/// Addresses beyond the end of a macro read 0 and write nothing, on every engine.
#[test]
fn macro_addresses_beyond_the_end() {
    let src = "module M(in we: bit, in a: bits<16>, in d: bits<32>, out q: bits<32>) { mem m: [bits<32>; 200]; q = m[a]; logic { if we { m[a] <- d; } } }";
    let design = compile(src, "M");
    assert!(matches!(n2d_hdl::gates::lower(&design).mems[0], n2d_hdl::gates::MemImpl::Macro));
    let mut b = Both::new(&design);
    b.set("rst", 0);
    b.set("we", 1);
    for (a, d) in [(199, 7), (200, 9), (255, 9), (199 + 256, 9), (0x8000, 9), (0xFFFF, 9)] {
        b.set("a", a);
        b.set("d", d);
        b.step();
    }
    b.set("we", 0);
    for a in [199u64, 200, 255, 199 + 256, 0x8000, 0xFFFF, 0, 455 - 256] {
        b.set("a", a);
        b.is("q", if a == 199 { 7 } else { 0 });
    }
}

/// Two loops may each declare an `r`. Both must stay visible, and the written netlist must keep their memories apart.
#[test]
fn equal_names_in_different_scopes_stay_apart() {
    let src = "module M(in we: bit, in a: bits<7>, in d: bits<64>, out x: bits<64>, out y: bits<64>, out reg reg_out: bit = 0) {
        reg_out <- 1;
        for i in 0..1 { reg r: bits<8> = 1; r <- 1; mem m: [bits<64>; 128]; x = m[a]; logic { if we { m[a] <- d; } } }
        for i in 0..1 { reg r: bits<8> = 2; r <- 2; mem m: [bits<64>; 128]; y = m[a]; logic { if we { m[a] <- ~d; } } }
    }";
    let d = compile(src, "M");
    // An `out reg` is a register and an output of the same name and value.
    let mut names: Vec<&String> = d.signals.iter().map(|s| &s.name).filter(|n| *n != "reg_out").chain(d.mems.iter().map(|m| &m.name)).collect();
    names.sort();
    assert!(names.windows(2).all(|w| w[0] != w[1]), "{names:?}");
    let mut b = Both::new(&d);
    b.reset().step();
    b.is("reg_out", 1).is("r[0]", 1).is("r[0]'2", 2);
    let text = n2d_hdl::gates::lower(&d).dump(&d);
    let mut mems: Vec<&str> = text.lines().filter_map(|l| l.strip_prefix("write ")?.split(" [").next()).collect();
    mems.sort();
    mems.dedup();
    assert_eq!(mems.len(), 2, "{mems:?}");
}
