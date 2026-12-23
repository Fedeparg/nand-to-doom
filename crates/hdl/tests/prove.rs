//! The equivalence proof itself: it must accept the real netlist and must not accept a damaged one.

mod common;
use common::*;
use n2d_hdl::equiv::{equiv_from, Options};
use n2d_hdl::gates::{lower, Netlist};
use n2d_hdl::prove::{prove, prove_netlist};
use n2d_hdl::{rng::Rng, Design, FastSim, GateSim};
use std::sync::Arc;

fn complete(d: &Arc<Design>) {
    match prove(d, 100_000) {
        Ok(p) => assert!(p.unknown.is_empty() && p.proved == p.points && p.points > 0, "{}: {} of {} proven, not: {:?}", d.top, p.proved, p.points, p.unknown),
        Err(e) => panic!("{e}"),
    }
}

#[test]
fn examples_are_proven() {
    for (file, top, params) in [
        ("counter.nhdl", "Counter", vec![("W", 33)]),
        ("priority_encoder.nhdl", "PriorityEncoder", vec![("N", 21)]),
        ("bundle_link.nhdl", "Soc", vec![]),
        ("ripple_adder.nhdl", "RippleAdder", vec![]),
        ("alu.nhdl", "Alu", vec![]),
        ("regfile.nhdl", "RegFile", vec![]),
        ("traffic_light.nhdl", "TrafficLight", vec![]),
        ("sync_ram.nhdl", "SyncRam", vec![]),
        ("sync_ram.nhdl", "SyncRam", vec![("WORDS", 20)]),
        ("fifo.nhdl", "Fifo", vec![]),
        ("decoder.nhdl", "Decoder", vec![]),
        ("muldiv.nhdl", "MulDiv", vec![]),
        ("acc16.nhdl", "Acc16", vec![]),
    ] {
        complete(&example(file, top, &params));
    }
}

/// Small enough to try every state and input on 64 lanes, and with redundant logic, so that some damage is harmless.
const SMALL: [(&str, u32); 5] = [
    ("module M(in a: bits<4>, in b: bits<4>, out s: bits<4>, out l: bit, out q: bit) { s = a - b; l = slt(a, b); q = a <= b || a == b; }", 9),
    ("module M(in a: bits<5>, in n: bits<4>, out x: bits<5>, out y: bits<5>) { x = a >>> n; y = a << n[2:0]; }", 10),
    ("module M(in a: bits<3>, in b: bits<4>, out p: bits<7>, out s: bits<7>) { p = umul(a, b); s = smul(a, b); }", 8),
    ("module M(in en: bit, in d: bits<3>, out reg q: bits<4> = 5) { reg r: bits<2>; logic { if en { q <- q + zext(d); r <- d[1:0]; } else if q == 9 { q <- r ++ r; } assert(q != 7, \"seven\"); } }", 11),
    ("module M(in e: bits<2>, in a: bits<3>, in b: bits<3>, in d: bits<2>, out q: bits<2>) { mem m: [bits<2>; 1]; q = m[b]; logic { if e[0] { m[a] <- d; } if e[1] { m[b][0] <- a[0]; } } }", 13),
];

/// Changes one gate so that it still only depends on earlier nets.
fn damage(net: &mut Netlist, r: &mut Rng) -> String {
    let k = r.below(net.gate_count() as u64) as usize;
    let old = net.gates[k];
    let limit = net.first_gate as u64 + k as u64;
    loop {
        let (a, b) = old;
        net.gates[k] = match r.below(5) {
            0 => (r.below(limit) as u32, b),
            1 => (a, r.below(limit) as u32),
            2 => (a, a),
            3 => (0, b),
            _ => (a, 1),
        };
        if net.gates[k] != old {
            return format!("gate {k}: {old:?} became {:?}", net.gates[k]);
        }
    }
}

/// Tries every combination of state and input for one cycle. Does the netlist behave like the fast simulator?
fn exhaustive(d: &Arc<Design>, net: &Netlist, width: u32) -> bool {
    use n2d_hdl::design::Target;
    use n2d_hdl::{Bits, Sim};
    let mut leaves: Vec<Target> = d.inputs.iter().chain(d.regs.iter().map(|r| &r.at)).map(|l| Target::Sig { sig: l.sig, lo: l.lo, w: l.w }).collect();
    for (i, m) in d.mems.iter().enumerate() {
        leaves.extend((0..m.depth).map(|a| Target::MemWord { mem: i as u32, addr: a, lo: 0, w: m.width }));
    }
    let w = |t: &Target| n2d_hdl::sim::target_width(d, *t);
    assert_eq!(leaves.iter().map(w).sum::<u32>(), width, "{}", d.signals.iter().map(|s| &*s.name).collect::<Vec<_>>().join(" "));
    let mut fast = FastSim::new(d.clone());
    let mut gate = GateSim::with_netlist(d.clone(), net.clone(), 1);
    for x in 0..1u64 << width {
        let mut at = 0;
        for t in &leaves {
            let v = Bits::new(w(t), x >> at);
            fast.write(*t, &v);
            gate.write(*t, &v);
            at += w(t);
        }
        let see = |s: &mut dyn Sim, all: bool| {
            let mut v: Vec<Bits> = d.outputs().map(|(i, s)| Target::Sig { sig: i, lo: 0, w: s.ty.width() }).map(|t| s.read(t)).collect();
            v.extend(leaves.iter().filter(|_| all).map(|t| s.read(*t)));
            v
        };
        if see(&mut fast, false) != see(&mut gate, false) {
            return false;
        }
        for i in 0..d.asserts.len() {
            if fast.violated(i) != gate.violated(i, 0) {
                return false;
            }
        }
        fast.step();
        gate.step();
        if see(&mut fast, true) != see(&mut gate, true) {
            return false;
        }
    }
    true
}

/// The verdict on every damaged netlist is compared with the truth.
#[test]
fn verdicts_on_damaged_netlists_are_right() {
    let mut r = Rng::new(5);
    let mut count = [0; 2];
    for (src, width) in SMALL {
        let d = compile(src, "M");
        complete(&d);
        assert!(exhaustive(&d, &lower(&d), width));
        for _ in 0..150 {
            let mut net = lower(&d);
            let what = damage(&mut net, &mut r);
            let same = exhaustive(&d, &net, width);
            match prove_netlist(&d, &net, 100_000) {
                Ok(p) => assert!(same && p.unknown.is_empty(), "{what} in {src}: accepted, but the truth is {same}; {:?}", p.unknown),
                Err(e) => assert!(!same, "{what} in {src}: harmless, but: {e}"),
            }
            count[same as usize] += 1;
        }
    }
    println!("{} harmful, {} harmless", count[0], count[1]);
    assert!(count[0] > 400 && count[1] > 5, "{count:?}");
}

/// On a bigger design: whatever simulation can tell apart must not be proven equal.
#[test]
fn damage_that_simulation_sees_is_never_accepted() {
    let mut r = Rng::new(6);
    let mut missed = 0;
    for (file, top) in [("acc16.nhdl", "Acc16"), ("fifo.nhdl", "Fifo"), ("alu.nhdl", "Alu"), ("sync_ram.nhdl", "SyncRam")] {
        let d = example(file, top, &[]);
        for n in 0..25 {
            let mut net = lower(&d);
            let what = damage(&mut net, &mut r);
            let o = Options { cycles: 300, lanes: 8, seed: n, scramble: true };
            let seen = equiv_from(&d, GateSim::with_netlist(d.clone(), net.clone(), 8), o, |_, _, _| {}).is_err();
            let proof = prove_netlist(&d, &net, 100_000);
            assert!(!(seen && proof.as_ref().is_ok_and(|p| p.unknown.is_empty())), "{top}: {what}: simulation sees it, the proof does not");
            missed += (!seen && proof.is_err()) as u32;
        }
    }
    println!("{missed} of 100 differences were found by the proof only");
}

#[test]
fn machine_code_agrees_with_the_interpreter_block_by_block() {
    for (file, top) in [("acc16.nhdl", "Acc16"), ("fifo.nhdl", "Fifo"), ("alu.nhdl", "Alu"), ("sync_ram.nhdl", "SyncRam"), ("muldiv.nhdl", "MulDiv"), ("decoder.nhdl", "Decoder")] {
        let n = FastSim::new(example(file, top, &[])).check_code(500, &mut Rng::new(1)).unwrap();
        assert!(n > 0 || !cfg!(all(target_arch = "x86_64", target_os = "linux")));
    }
}

/// Damage outside the gates: what registers load, power-up values, ports of macros, assertions, names.
#[test]
fn damaged_connections_are_never_accepted() {
    let mut r = Rng::new(7);
    let (mut refuted, mut open) = (0, 0);
    let wide = "module M(in we: bits<2>, in a: bits<8>, in b: bits<8>, in d: bits<32>, out q: bits<32>, out reg n: bits<4> = 3) {
        mem m: [bits<32>; 200]; q = m[b];
        logic { if we[0] { m[a] <- d; } if we[1] { m[b][7:0] <- d[31:24]; } n <- n + zext(we); assert(n != 9, \"nine\"); } }";
    for d in [compile(wide, "M"), example("fifo.nhdl", "Fifo", &[]), example("sync_ram.nhdl", "SyncRam", &[])] {
        complete(&d);
        for _ in 0..120 {
            let mut net = lower(&d);
            // Not a net the original already uses in that place, and one that is certainly not equal: the opposite
            // constant or an input bit would do, but any net shows more; equal ones are sorted out below.
            let other = r.below(net.nets as u64) as u32;
            let pick = |r: &mut Rng, n: usize| r.below(n.max(1) as u64) as usize;
            let what = match r.below(7) {
                0 if !net.dffs.is_empty() => {
                    let i = pick(&mut r, net.dffs.len());
                    net.dffs[i].d = other;
                    "dff input"
                }
                1 if !net.dffs.is_empty() => {
                    let i = pick(&mut r, net.dffs.len());
                    net.dffs[i].init ^= true;
                    "power-up value"
                }
                2 if !net.reads.is_empty() => {
                    let i = pick(&mut r, net.reads.len());
                    let k = pick(&mut r, net.reads[i].addr.len());
                    net.reads[i].addr[k] = other;
                    "read address"
                }
                3 if !net.writes.is_empty() => {
                    let i = pick(&mut r, net.writes.len());
                    let k = pick(&mut r, net.writes[i].addr.len());
                    net.writes[i].addr[k] = other;
                    "write address"
                }
                4 if !net.writes.is_empty() => {
                    let i = pick(&mut r, net.writes.len());
                    let k = pick(&mut r, net.writes[i].parts.len());
                    net.writes[i].parts[k].en = other;
                    "write enable"
                }
                5 if !net.writes.is_empty() => {
                    let i = pick(&mut r, net.writes.len());
                    let k = pick(&mut r, net.writes[i].parts.len());
                    let b = pick(&mut r, net.writes[i].parts[k].data.len());
                    net.writes[i].parts[k].data[b] = other;
                    "write data"
                }
                6 if !net.fails.is_empty() => {
                    net.fails[0] = other;
                    "assertion"
                }
                _ => continue,
            };
            // Is it really different? Simulation is the judge; what it cannot tell apart is not counted.
            let o = Options { cycles: 400, lanes: 16, seed: 1, scramble: true };
            let gate = std::panic::catch_unwind(|| GateSim::with_netlist(d.clone(), net.clone(), 16));
            let seen = gate.is_ok_and(|g| equiv_from(&d, g, o, |_, _, _| {}).is_err());
            match prove_netlist(&d, &net, 100_000) {
                Ok(p) if p.unknown.is_empty() => assert!(!seen && what != "power-up value", "{what} replaced by net {other}: accepted"),
                Ok(_) => open += 1,
                Err(_) => refuted += 1,
            }
        }
    }
    println!("{refuted} refuted, {open} unknown");
    assert!(refuted > 100, "{refuted} refuted, {open} unknown");
}

/// Giving up must be reported as such: with hardly any effort allowed, a damaged netlist may stay unknown, not become equal.
#[test]
fn little_effort_means_unknown_not_equal() {
    let mut r = Rng::new(8);
    let mut open = 0;
    for (src, width) in SMALL {
        let d = compile(src, "M");
        for _ in 0..40 {
            let mut net = lower(&d);
            let what = damage(&mut net, &mut r);
            match prove_netlist(&d, &net, 0) {
                Ok(p) if p.unknown.is_empty() => assert!(exhaustive(&d, &net, width), "{what} in {src}: accepted"),
                Ok(_) => open += 1,
                Err(e) => assert!(!exhaustive(&d, &net, width), "{what} in {src}: harmless, but: {e}"),
            }
        }
    }
    println!("{open} of 200 unknown");
}

/// Damage to the chip itself, one gate at a time. Takes minutes, and reads the files of `rtl/`:
/// `cargo test --release -p n2d-hdl --test prove -- --ignored --nocapture`, N2D_DAMAGE=netlists per module.
#[test]
#[ignore = "long"]
fn damaged_chip_modules() {
    let n: u64 = std::env::var("N2D_DAMAGE").map_or(20, |s| s.parse().unwrap());
    let mut r = Rng::new(9);
    for (file, top, n) in [
        ("core/alu.nhdl", "Alu", n),
        ("core/muldiv.nhdl", "MulDiv", n),
        ("core/csr.nhdl", "CsrFile", n),
        ("core/mmu.nhdl", "Tlb", n),
        ("soc/memory.nhdl", "Cache", n),
        ("soc/uart.nhdl", "Uart", n),
        ("soc/net.nhdl", "Net", n),
        ("core/core.nhdl", "Core", n.div_ceil(4)),
    ] {
        let d = Arc::new(n2d_hdl::compile_files(&[repo("rtl").join(file)], top, &[]).unwrap_or_else(|e| panic!("{e}")).design);
        let good = lower(&d);
        // Refuted, unknown, accepted; refuted ones that simulation missed.
        let mut count = [0; 4];
        for k in 0..n {
            let mut net = good.clone();
            let what = damage(&mut net, &mut r);
            let o = Options { cycles: 2000, lanes: 8, seed: k, scramble: true };
            let seen = equiv_from(&d, GateSim::with_netlist(d.clone(), net.clone(), 8), o, |_, _, _| {}).is_err();
            match prove_netlist(&d, &net, 3_000) {
                Ok(p) if p.unknown.is_empty() => {
                    assert!(!seen, "{top}: {what}: simulation sees it, but it was accepted");
                    count[2] += 1;
                }
                Ok(_) => count[1] += 1,
                Err(_) => {
                    count[0] += 1;
                    count[3] += !seen as u32;
                }
            }
        }
        println!("{top}: {} refuted ({} of them missed by 2000 cycles x 8 stimuli), {} unknown, {} accepted as harmless", count[0], count[3], count[1], count[2]);
    }
}
