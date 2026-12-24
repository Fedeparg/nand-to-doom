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

/// A hit must give the last leaf entered for that page and half since the last flush; a page just entered must hit;
/// and each half holds 64 consecutive pages at once, wherever they start.
#[test]
fn tlb_against_a_model() {
    let mut s = sim("core/mmu.nhdl", "Tlb");
    let mut model = std::collections::HashMap::new(); // (fetch, page) -> leaf
    let mut r = Rng(0x7ab1_e5eb_1234_5677);
    let fill = |s: &mut FastSim, fetch: bool, page: u32, leaf: u64| {
        s.poke("fill", 1);
        s.poke("fill_fetch", fetch as u64);
        s.poke("fill_va", (page as u64) << 12);
        s.poke("fill_leaf", leaf);
        s.step();
        s.poke("fill", 0);
    };
    let look = |s: &mut FastSim, fetch: bool, page: u32| {
        s.poke("fetch", fetch as u64);
        s.poke("va", (page as u64) << 12);
        (s.peek("hit") == 1).then(|| s.peek("leaf"))
    };
    let (mut hits, mut other_page) = (0, 0);
    for i in 0..60_000u32 {
        // Pages that differ from a common one in one or two bits, so that every bit of the tag and the index counts.
        let mut near = || 0x9_5a3c ^ 1 << (r.next() % 20) ^ (r.next() % 2) << (r.next() % 20);
        let (page, asked) = (near(), near());
        let (fetch, ask_fetch) = (r.next() % 2 == 1, r.next() % 2 == 1);
        match r.next() % 64 {
            0 if i % 8 == 0 => {
                s.poke("flush", 1);
                fill(&mut s, fetch, page, 1); // a flush goes before a fill in the same cycle
                s.poke("flush", 0);
                model.clear();
                assert_eq!(look(&mut s, fetch, page), None);
            }
            0..=20 => {
                let leaf = r.next() as u64 & 0x7ff_ffff;
                fill(&mut s, fetch, page, leaf);
                model.insert((fetch, page), leaf);
                assert_eq!(look(&mut s, fetch, page), Some(leaf), "{page:#x} was just entered");
            }
            _ => {}
        }
        let found = look(&mut s, ask_fetch, asked);
        if let Some(leaf) = found {
            assert_eq!(Some(&leaf), model.get(&(ask_fetch, asked)), "page {asked:#x}, fetch {ask_fetch}");
            hits += 1;
        } else {
            other_page += model.contains_key(&(ask_fetch, asked)) as u32;
        }
    }
    assert!(hits > 1000 && other_page > 1000, "{hits} hits, {other_page} displaced");
    for base in [0u32, 0xc_0013, 0xf_ffc0] {
        for page in base..base + 64 {
            fill(&mut s, false, page, page as u64);
            fill(&mut s, true, page, 0x400_0000 | page as u64);
        }
        for page in base..base + 64 {
            assert_eq!(look(&mut s, false, page), Some(page as u64));
            assert_eq!(look(&mut s, true, page), Some(0x400_0000 | page as u64));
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

/// The numbers a program reads, from a machine built with the parameters written in the sources.
#[test]
fn sysinfo_reports_the_contract() {
    use n2d_defs::*;
    let design = chip_tb::compile("machine.nhdl", "Machine", &[]).unwrap_or_else(|e| panic!("{e}"));
    let mut tb = chip_tb::Tb::new(FastSim::new(design));
    // lui x1, 0x10010; lw x2, 0x0c(x1); lw x3, 0x08(x1); lw x4, 0(x1); lw x5, 0x10(x1); jal x0, 0
    let program: [u32; 6] = [0x1001_00b7, 0x00c0_a103, 0x0080_a183, 0x0000_a203, 0x0100_a283, 0x0000_006f];
    tb.load(N2D_RAM_BASE, &program.iter().flat_map(|w| w.to_le_bytes()).collect::<Vec<_>>()).unwrap();
    tb.run(200);
    let x = |tb: &mut chip_tb::Tb<FastSim>, i| tb.sim.mem_read("core.x", i) as u32;
    assert_eq!(x(&mut tb, 2), N2D_TIMEBASE_HZ_DEFAULT);
    assert_eq!(x(&mut tb, 2), 100_000_000);
    assert_eq!(x(&mut tb, 3), N2D_RAM_SIZE_DEFAULT);
    assert_eq!(x(&mut tb, 4), N2D_SYSINFO_MAGIC_VALUE);
    assert_eq!(x(&mut tb, 5), N2D_FEAT_BLK | N2D_FEAT_FB | N2D_FEAT_AUDIO | N2D_FEAT_INPUT | N2D_FEAT_NET);
}

/// A run cut in two by a checkpoint does what the whole run does, clock cycle by clock cycle.
#[test]
fn a_checkpoint_continues_the_same_run() {
    use chip_tb::checkpoint::{Reader, Writer};
    let config = chip_tb::Config { ram_bytes: 1 << 20, ram_latency: 3, cache_lines: 16, ..Default::default() };
    let design = chip_tb::compile_machine(config).unwrap_or_else(|e| panic!("{e}"));
    // x5 = LFSR-like mix stored over 64 KiB, console output, an input event in the middle:
    // auipc x1,0; lui x2,0x10; add x1,x1,x2; lui x7,0x10000; li x3,0; L: addi x5,x5,1; mul x5,x5,x5; addi x5,x5,3;
    // sw x5,0(x1); lw x6,0(x1); addi x1,x1,4; sb x6,0(x7); wfi-free loop back to L
    let program: [u32; 13] = [
        0x0000_0097, 0x0001_0137, 0x0020_80b3, 0x1000_03b7, 0x0000_0193, 0x0012_8293, 0x0252_82b3, 0x0032_8293,
        0x0050_a023, 0x0000_a303, 0x0040_8093, 0x0063_8023, 0xfe5f_f06f,
    ];
    let image: Vec<u8> = program.iter().flat_map(|w| w.to_le_bytes()).collect();
    let events = [
        chip_tb::Event { time: 300, kind: chip_tb::events::INPUT, data: 7 },
        chip_tb::Event { time: 2500, kind: chip_tb::events::INPUT, data: 9 },
    ];
    let fresh = || {
        let mut tb = chip_tb::Tb::new(FastSim::new(design.clone()));
        tb.load_image(&image).unwrap();
        tb.schedule(events);
        let mut g = chip_tb::Golden::new(config.ram_bytes, config.timebase_hz);
        g.load(None, Some(&image), None).unwrap();
        g.schedule(&events);
        tb.follow(g);
        tb.attach_disk(vec![1; 1024]);
        tb
    };
    let dump = |tb: &mut chip_tb::Tb<FastSim>| {
        let mut state = vec![];
        chip_tb::checkpoint::save(&mut tb.sim, &mut Writer(&mut state)).unwrap();
        state
    };
    let mut whole = fresh();
    // The model says the disk is absent, but nothing looks at it.
    assert_eq!(whole.run(30_000), chip_tb::Status::Budget, "{}", whole.mismatch);
    for cut in [1, 1234, 1235, 1236, 7777] {
        let mut first = fresh();
        first.run(cut);
        let mut file = vec![];
        first.save(&mut Writer(&mut file)).unwrap();
        let mut second = fresh();
        second.restore(&mut Reader(&file[..])).unwrap();
        assert_eq!(second.run(30_000 - cut), chip_tb::Status::Budget, "cut at {cut}: {}", second.mismatch);
        assert!(dump(&mut second) == dump(&mut whole), "cut at {cut}: another state");
        assert_eq!(second.cycles(), whole.cycles());
        assert_eq!(second.golden().unwrap().compared, whole.golden().unwrap().compared);
        assert_eq!([first.uart, second.uart].concat(), whole.uart);
    }
}

/// Wherever a run is cut the memories can be compared with the model's, and one wrong byte is noticed.
#[test]
fn memories_are_compared_at_any_cut() {
    use chip_tb::{Compared, Status};
    // lui x1,0x80010; L: sw x1,0(x1); addi x1,x1,4; jal x0,L. Three instructions, so that the model, which runs
    // a power of two of them at a time, stops at each in turn.
    let program: [u32; 4] = [0x8001_00b7, 0x0010_a023, 0x0040_8093, 0xff9f_f06f];
    let image: Vec<u8> = program.iter().flat_map(|w| w.to_le_bytes()).collect();
    for ram_latency in [0, 3] {
        let config = chip_tb::Config { ram_bytes: 1 << 20, ram_latency, cache_lines: 16, ..Default::default() };
        let mut tb = chip_tb::Tb::new(FastSim::new(chip_tb::compile_machine(config).unwrap_or_else(|e| panic!("{e}"))));
        tb.load_image(&image).unwrap();
        let mut g = chip_tb::Golden::new(config.ram_bytes, config.timebase_hz);
        g.load(None, Some(&image), None).unwrap();
        tb.follow(g);
        for cut in 0..200 {
            assert_eq!(tb.run(cut % 5), Status::Budget, "{}", tb.mismatch);
            assert_eq!(tb.compare_memories(), Compared::Equal, "latency {ram_latency}, cut {cut}: {}", tb.mismatch);
        }
        tb.sim.mem_load("ram.words", 0xf_fffd, &[1]);
        assert_eq!(tb.compare_memories(), Compared::Different);
        assert!(tb.mismatch.contains("800ffffc: chip 00000100, emu 00000000"), "{}", tb.mismatch);
    }
}
