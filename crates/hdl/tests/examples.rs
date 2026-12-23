//! The designs of `rtl/examples`: each must be equivalent on both simulators, and behave as specified.

mod common;
use common::*;
use n2d_hdl::{rng::Rng, FastSim, Sim, Vcd};
use std::collections::VecDeque;

#[test]
fn every_example_is_equivalent() {
    let all: [(&str, &str, &[(&str, i128)]); 13] = [
        ("counter.nhdl", "Counter", &[]),
        ("counter.nhdl", "Counter", &[("W", 33)]),
        ("priority_encoder.nhdl", "PriorityEncoder", &[]),
        ("priority_encoder.nhdl", "PriorityEncoder", &[("N", 21)]),
        ("bundle_link.nhdl", "Soc", &[]),
        ("ripple_adder.nhdl", "RippleAdder", &[]),
        ("alu.nhdl", "Alu", &[]),
        ("regfile.nhdl", "RegFile", &[]),
        ("traffic_light.nhdl", "TrafficLight", &[]),
        ("sync_ram.nhdl", "SyncRam", &[]),
        ("sync_ram.nhdl", "SyncRam", &[("WORDS", 20)]),
        ("fifo.nhdl", "Fifo", &[]),
        ("decoder.nhdl", "Decoder", &[]),
    ];
    for (file, top, params) in all {
        check_equiv(&example(file, top, params), 1500, 3);
    }
    // No example file may be missing from this suite.
    let listed = ["muldiv.nhdl", "acc16.nhdl", "acc16_cluster.nhdl"];
    for f in std::fs::read_dir(repo("rtl/examples")).unwrap() {
        let name = f.unwrap().file_name().into_string().unwrap();
        assert!(!name.ends_with(".nhdl") || listed.contains(&&*name) || all.iter().any(|x| x.0 == name), "{name} is not tested");
    }
}

#[test]
fn alu_against_model() {
    let mut b = Both::new(&example("alu.nhdl", "Alu", &[]));
    let mut r = Rng::new(5);
    for _ in 0..3000 {
        let (x, y) = (r.bits(32).low() as u32, r.bits(32).low() as u32);
        let op = [0, 1, 2, 3, 4, 5, 6, 7, 8, 13][r.below(10) as usize];
        let sh = y & 31;
        let want = match op {
            0 => x.wrapping_add(y),
            1 => x << sh,
            2 => ((x as i32) < y as i32) as u32,
            3 => (x < y) as u32,
            4 => x ^ y,
            5 => x >> sh,
            6 => x | y,
            7 => x & y,
            8 => x.wrapping_sub(y),
            _ => (x as i32 >> sh) as u32,
        };
        b.set("op", op).set("a", x as u64).set("b", y as u64).is("y", want as u64).is("is_zero", (want == 0) as u64);
    }
}

#[test]
fn fifo_against_model() {
    let mut b = Both::new(&example("fifo.nhdl", "Fifo", &[]));
    let mut r = Rng::new(9);
    let mut q: VecDeque<u64> = VecDeque::new();
    b.reset();
    for i in 0..2000 {
        // Alternate between filling and draining phases.
        let (push, pop) = (!r.chance(if i / 50 % 2 == 0 { 4 } else { 2 }), r.chance(if i / 50 % 2 == 0 { 4 } else { 1 }));
        let x = r.below(256);
        b.set("enq.valid", push as u64).set("enq.data", x).set("deq.ready", pop as u64);
        b.is("enq.ready", (q.len() < 4) as u64).is("deq.valid", !q.is_empty() as u64);
        if let Some(&f) = q.front() {
            b.is("deq.data", f);
        }
        let room = q.len() < 4;
        if pop {
            q.pop_front();
        }
        if push && room {
            q.push_back(x);
        }
        b.step();
    }
    assert!(b.fast.failures().is_empty());
}

#[test]
fn traffic_light_sequence() {
    let mut b = Both::new(&example("traffic_light.nhdl", "TrafficLight", &[]));
    b.reset().set("tick", 1).set("car", 1);
    let mut seen = vec![];
    for _ in 0..40 {
        seen.push(b.fast.peek("light"));
        b.is("light", *seen.last().unwrap()).is("walk", (*seen.last().unwrap() == 0) as u64).step();
    }
    let want: Vec<u64> = [(0, 6), (1, 10), (2, 3)].iter().cycle().flat_map(|&(l, n)| vec![l; n]).take(40).collect();
    assert_eq!(seen, want);
}

#[test]
fn muldiv_against_model() {
    let d = example("muldiv.nhdl", "MulDiv", &[]);
    check_equiv(&d, 3000, 11);
    let mut b = Both::new(&d);
    let mut r = Rng::new(77);
    b.reset();
    let directed = [(0x8000_0000u32, 0xFFFF_FFFFu32), (5, 0), (0x8000_0000, 0), (0, 5), (0xFFFF_FFFF, 0xFFFF_FFFF), (7, 0xFFFF_FFFE), (0xFFFF_FFF9, 2)];
    for i in 0..600 {
        let (x, y) = directed.get(i / 8).copied().unwrap_or_else(|| (r.bits(32).low() as u32, r.bits(32).low() as u32));
        let op = i as u64 % 8;
        let (sx, sy) = (x as i32, y as i32);
        // The RISC-V definition, including division by zero and overflow.
        let want = match op {
            0 => x.wrapping_mul(y),
            1 => ((sx as i64 * sy as i64) >> 32) as u32,
            2 => ((sx as i64 * y as i64) >> 32) as u32,
            3 => ((x as u64 * y as u64) >> 32) as u32,
            4 => if y == 0 { !0 } else { sx.wrapping_div(sy) as u32 },
            5 => x.checked_div(y).unwrap_or(!0),
            6 => if y == 0 { x } else { sx.wrapping_rem(sy) as u32 },
            _ => x.checked_rem(y).unwrap_or(x),
        };
        b.is("req_ready", 1).set("req_valid", 1);
        b.set("req.op", op).set("req.a", x as u64).set("req.b", y as u64);
        b.step().set("req_valid", 0);
        let mut n = 0;
        while b.fast.peek("rsp_valid") == 0 {
            b.is("rsp_valid", 0).step();
            n += 1;
            assert!(n <= 32);
        }
        assert_eq!(n, if op < 4 || y == 0 { 0 } else { 32 });
        b.is("rsp_valid", 1).is("rsp", want as u64).set("rsp_ready", 1).step().set("rsp_ready", 0);
    }
}

/// Instruction-level model of the accumulator computer.
struct Acc {
    m: Vec<u16>,
    pc: u16,
    acc: u16,
    x: u16,
    sp: u16,
    /// zero, neg, carry
    f: (bool, bool, bool),
    out: Vec<u16>,
}

impl Acc {
    /// Executes one instruction; false if it was Halt.
    fn step(&mut self, io_in: u16) -> bool {
        let i = self.m[self.pc as usize];
        let (op, mode, imm) = (i >> 12, i >> 10 & 3, i & 0x3FF);
        self.pc = (self.pc + 1) & 0x3FF;
        let ea = match mode {
            1 => (imm + (self.x & 0x3FF)) & 0x3FF,
            2 => self.m[imm as usize] & 0x3FF,
            _ => imm,
        };
        let simm = ((imm << 6) as i16 >> 6) as u16;
        let v = if mode == 3 { simm } else { self.m[ea as usize] };
        // The operation field of an indirect instruction sees the final address in place of imm.
        let field = if mode == 2 { ea } else { imm };
        let a = self.acc;
        let mut carry = false;
        let r = match op {
            3 => {
                carry = a as u32 + v as u32 > 0xFFFF;
                a.wrapping_add(v)
            }
            4 | 15 => {
                carry = v > a;
                a.wrapping_sub(v)
            }
            5 => a & v,
            6 => a | v,
            7 => a ^ v,
            8 => {
                let n = (v & 15) as u32;
                match v >> 4 & 3 {
                    0 => a << n,
                    1 => a >> n,
                    2 => (a as i16 >> n) as u16,
                    _ => a.rotate_right(n),
                }
            }
            9 => {
                carry = a as u32 * v as u32 > 0xFFFF;
                a.wrapping_mul(v)
            }
            _ => v,
        };
        match op {
            0 => return false,
            2 => self.m[ea as usize] = a,
            10 => self.pc = v & 0x3FF,
            11 => {
                let c = field >> 7;
                let t = [self.f.0, !self.f.0, self.f.1, !self.f.1, self.f.2, !self.f.2, true, true][c as usize];
                if t {
                    self.pc = (self.pc.wrapping_add(((field << 9) as i16 >> 9) as u16)) & 0x3FF;
                }
            }
            12 => self.x = if mode == 2 { a } else { self.x.wrapping_add(simm) },
            13 => {
                if mode == 3 {
                    self.m[self.sp as usize] = self.pc;
                    self.sp = (self.sp.wrapping_sub(1)) & 0x3FF;
                    self.pc = imm;
                } else {
                    self.sp = (self.sp + 1) & 0x3FF;
                    self.pc = self.m[self.sp as usize] & 0x3FF;
                }
            }
            14 => {
                if mode == 3 && imm & 1 == 1 { self.acc = io_in } else { self.out.push(a) }
            }
            _ => {
                self.f = (r == 0, r >> 15 == 1, carry);
                if op != 15 {
                    self.acc = r;
                }
            }
        }
        true
    }
}

#[test]
fn acc16_against_model() {
    let d = example("acc16.nhdl", "Acc16", &[]);
    check_equiv(&d, 1500, 21);
    let mut r = Rng::new(4242);
    let mut executed = 0;
    for _ in 0..60 {
        // Random programs with few Halts; self-modifying code is welcome.
        let words: Vec<u16> = (0..1024)
            .map(|_| {
                let w = r.next() as u16;
                if w >> 12 == 0 && !r.chance(8) { w | 0x3000 } else { w }
            })
            .collect();
        let mut model = Acc { m: words.clone(), pc: 0, acc: 0, x: 0, sp: 0x3FF, f: (false, false, false), out: vec![] };
        let mut b = Both::new(&d);
        for (a, w) in words.iter().enumerate() {
            b.set(&format!("ram.words[{a}]"), *w as u64);
        }
        b.reset().set("io_in", 0xBEEF);
        let mut outs = vec![];
        for n in 0..400u64 {
            let alive = model.step(0xBEEF);
            let mut c = 0;
            while b.fast.peek("retired") == n && b.fast.peek("halted") == 0 {
                b.step();
                c += 1;
                assert!(c <= 6);
                if b.fast.peek("io_strobe") == 1 {
                    outs.push(b.fast.peek("io_out") as u16);
                }
            }
            b.is("halted", !alive as u64).is("acc", model.acc as u64).is("x", model.x as u64).is("sp", model.sp as u64);
            b.is("pc", model.pc as u64).is("flags.zero", model.f.0 as u64).is("flags.neg", model.f.1 as u64).is("flags.carry", model.f.2 as u64);
            executed += 1;
            if !alive {
                break;
            }
        }
        assert_eq!(outs, model.out);
        for (a, w) in model.m.iter().enumerate() {
            b.is(&format!("ram.words[{a}]"), *w as u64);
        }
    }
    assert!(executed > 5000, "only {executed} instructions executed");
}

#[test]
fn vcd_dump() {
    let d = example("counter.nhdl", "Counter", &[]);
    let mut s = FastSim::new(d.clone());
    let mut buf = vec![];
    let mut v = Vcd::new(&mut buf, &d, &[]).unwrap();
    s.poke("en", 1);
    for _ in 0..3 {
        v.sample(&mut s).unwrap();
        s.step();
    }
    v.finish().unwrap();
    let t = String::from_utf8(buf).unwrap();
    assert!(t.contains("$enddefinitions") && t.contains("$var") && t.contains(" count "), "{t}");
    assert!(t.contains("b10 ") || t.contains("b00000010 "), "{t}");
}

#[test]
fn cluster_runs_its_program_on_both_simulators() {
    let d = example("acc16_cluster.nhdl", "Acc16Cluster", &[]);
    check_equiv(&d, 300, 5);
    let (mut g, mut f) = (n2d_hdl::GateSim::new(d.clone()), FastSim::new(d.clone()));
    let script = std::fs::read_to_string(repo("rtl/examples/acc16_cluster.sim")).unwrap();
    let mut vcd: Option<Vcd<Vec<u8>>> = None;
    // The script runner compares all outputs of both simulators in every cycle.
    n2d_hdl::script::run(&script, &repo("rtl/examples"), &mut [&mut g, &mut f], &mut vcd, &mut std::io::sink()).unwrap();
    assert!(f.peek("retired") > 250);
    for i in 0..d.regs.len() {
        assert_eq!(g.reg_lane(i, 0), f.reg(i));
    }
    for m in 0..d.mems.len() as u32 {
        assert_eq!(g.macro_mem(m, 0).unwrap().first_difference(f.mem(m)), None);
    }
}
