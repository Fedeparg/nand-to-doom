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
    let tmp = std::env::temp_dir().join(format!("nhdl-test-{}", std::process::id()));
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
