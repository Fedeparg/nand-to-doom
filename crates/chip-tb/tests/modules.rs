//! Checks of single modules and of the constants shared with the contract.
use n2d_hdl::{FastSim, Sim};

struct Rng(u64);
impl Rng {
    fn next(&mut self) -> u32 {
        self.0 ^= self.0 << 13;
        self.0 ^= self.0 >> 7;
        self.0 ^= self.0 << 17;
        (self.0 >> 16) as u32
    }
    /// Random with a taste for corner cases.
    fn word(&mut self) -> u32 {
        const ODD: [u32; 8] = [0, 1, 2, 0x7fff_ffff, 0x8000_0000, 0x8000_0001, 0xffff_ffff, 0xffff_fffe];
        match self.next() % 4 {
            0 => ODD[self.next() as usize % 8],
            1 => self.next() >> (self.next() % 32),
            _ => self.next(),
        }
    }
}

fn sim(file: &str, top: &str) -> FastSim {
    let mut s = FastSim::new(chip_tb::compile(file, top, &[]).unwrap_or_else(|e| panic!("{e}")));
    s.reset(1);
    s
}

#[test]
fn constants_match_the_contract() {
    let read = |p: &str| std::fs::read_to_string(chip_tb::rtl_dir().join(p)).unwrap();
    let mut def = std::collections::HashMap::new();
    for l in read("../contracts/n2d.def").lines() {
        let l = l.split('#').next().unwrap_or("");
        if let Some((n, v)) = l.split_once('=') {
            def.insert(n.trim().to_string(), number(v));
        }
    }
    let mut seen = 0;
    for l in read("defs.nhdl").lines() {
        let Some(c) = l.strip_prefix("const N2D_") else { continue };
        let (name, rest) = c.split_once(':').unwrap();
        let value = rest.split_once('=').unwrap().1.split(';').next().unwrap();
        assert_eq!(Some(&number(value)), def.get(&format!("N2D_{name}")), "N2D_{name}");
        seen += 1;
    }
    assert!(seen > 20);
}

fn number(s: &str) -> u64 {
    let s = s.trim().replace('_', "");
    s.strip_prefix("0x").map_or_else(|| s.parse(), |h| u64::from_str_radix(h, 16)).unwrap()
}

#[test]
fn multiply_and_divide() {
    let mut s = sim("core/muldiv.nhdl", "MulDiv");
    let mut r = Rng(0x1234_5678_9abc_def1);
    for _ in 0..20_000 {
        let (op, a, b) = (r.next() % 8, r.word(), r.word());
        s.poke("op", op as u64);
        s.poke("a", a as u64);
        s.poke("b", b as u64);
        s.poke("start", 1);
        s.step();
        s.poke("start", 0);
        s.poke("a", r.next() as u64); // operands need not stay
        let mut wait = 0;
        while s.peek("done") == 0 {
            s.step();
            wait += 1;
            assert!(wait <= 16);
        }
        let (sa, sb) = (a as i32, b as i32);
        let want = match op {
            0 => a.wrapping_mul(b),
            1 => (sa as i64 * sb as i64 >> 32) as u32,
            2 => (sa as i64 * b as i64 >> 32) as u32,
            3 => (a as u64 * b as u64 >> 32) as u32,
            4 if b == 0 => !0,
            4 => sa.wrapping_div(sb) as u32,
            5 => a.checked_div(b).unwrap_or(!0),
            6 if b == 0 => a,
            6 => sa.wrapping_rem(sb) as u32,
            _ => a.checked_rem(b).unwrap_or(a),
        };
        assert_eq!(s.peek("result") as u32, want, "op {op} {a:#x} {b:#x}");
    }
}

#[test]
fn queue_against_a_model() {
    let mut s = sim("soc/fifo.nhdl", "Queue");
    let mut model = std::collections::VecDeque::new();
    let mut r = Rng(99);
    for i in 0..20_000u32 {
        // Phases that mostly fill and mostly drain, to reach both ends.
        let bias = if i / 1500 % 2 == 0 { 6 } else { 2 };
        let (push, pop, v) = (r.next() % 8 < bias, r.next() % 8 >= bias, r.next());
        s.poke("push", push as u64);
        s.poke("pop", pop as u64);
        s.poke("din", v as u64);
        assert_eq!(s.peek("count"), model.len() as u64);
        assert_eq!(s.peek("dout") as u32, model.front().copied().unwrap_or(0));
        s.step();
        let room = model.len() < 256;
        if pop {
            model.pop_front();
        }
        if push && room {
            model.push_back(v);
        }
    }
}

#[test]
fn plic_claims_by_priority() {
    let mut s = sim("soc/plic.nhdl", "Plic");
    fn write(s: &mut FastSim, a: u64, v: u64) {
        s.poke("regs.addr", a);
        s.poke("regs.wdata", v);
        s.poke("regs.write", 1);
        s.step();
        s.poke("regs.write", 0);
    }
    fn read(s: &mut FastSim, a: u64) -> u64 {
        s.poke("regs.addr", a);
        s.poke("regs.read", 1);
        let v = s.peek("regs.rdata");
        s.step();
        s.poke("regs.read", 0);
        v
    }
    let lines = 1 << 3 | 1 << 5 | 1 << 10;
    write(&mut s, 4 * 3, 2);
    write(&mut s, 4 * 5, 7);
    write(&mut s, 4 * 10, 7);
    write(&mut s, 0, 7);
    assert_eq!(read(&mut s, 0), 0); // source 0 does not exist
    write(&mut s, 0x2080, lines);
    s.poke("lines", lines);
    assert_eq!((s.peek("meip"), s.peek("seip")), (0, 1));
    assert_eq!(read(&mut s, 0x1000), lines);
    write(&mut s, 0x20_1000, 7); // the threshold masks the interrupt, not the claim
    assert_eq!(s.peek("seip"), 0);
    let claims: Vec<u64> = (0..4).map(|_| read(&mut s, 0x20_1004)).collect();
    assert_eq!(claims, [5, 10, 3, 0]);
    write(&mut s, 0x20_1000, 0);
    assert_eq!(s.peek("seip"), 0);
    write(&mut s, 0x20_1004, 5);
    assert_eq!(s.peek("seip"), 1); // line still high
    s.poke("lines", 0);
    assert_eq!(s.peek("seip"), 0); // no latch
    assert_eq!(read(&mut s, 0x20_1004), 0);
}
