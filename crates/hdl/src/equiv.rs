//! Checks that the gate-level and fast simulators agree on a design, cycle by cycle.
//!
//! Several independent stimuli run at once: they are lanes of one gate-level simulation, each paired with
//! its own fast simulation. Outputs, every register bit and every memory word are compared after every clock
//! edge; all named internal signals and assertions every few cycles.
//!
//! This is testing: it can only show differences, and `Report::exercised` tells how much of the circuit took part.
//! `prove` shows that there are none.

use crate::design::{Design, SigKind, Target};
use crate::fast::FastSim;
use crate::gatesim::GateSim;
use crate::rng::Rng;
use crate::sim::Sim;
use std::sync::Arc;

#[derive(Clone, Copy, Debug)]
pub struct Options {
    pub cycles: u64,
    /// Parallel stimuli, 1 to 64.
    pub lanes: usize,
    pub seed: u64,
    /// Let half of the lanes start from (and occasionally jump to) random register and memory contents.
    pub scramble: bool,
}

impl Default for Options {
    fn default() -> Options {
        Options { cycles: 1000, lanes: 8, seed: 1, scramble: true }
    }
}

/// What was compared, for the record.
#[derive(Clone, Copy, Debug)]
pub struct Report {
    pub cycles: u64,
    pub lanes: usize,
    pub gates: usize,
    pub flops: usize,
    /// Gates whose output was seen both at 0 and at 1.
    pub exercised: usize,
}

const PROBE_EVERY: u64 = 16;

pub fn equiv(d: &Arc<Design>, o: Options) -> Result<Report, String> {
    equiv_with(d, o, |_, _, _| {})
}

/// `drive(cycle, lane, pokes)` may append directed stimulus, applied after the random one.
pub fn equiv_with(d: &Arc<Design>, o: Options, drive: impl FnMut(u64, usize, &mut Vec<(String, u64)>)) -> Result<Report, String> {
    equiv_from(d, GateSim::with_lanes(d.clone(), o.lanes.clamp(1, 64)), o, drive)
}

/// Like `equiv_with`, with a gate-level simulation prepared by the caller. It must have `o.lanes` lanes.
pub fn equiv_from(d: &Arc<Design>, mut gate: GateSim, o: Options, mut drive: impl FnMut(u64, usize, &mut Vec<(String, u64)>)) -> Result<Report, String> {
    if o.cycles == 0 {
        return Err("no cycles to simulate: nothing would be compared".into());
    }
    if !(1..=64).contains(&o.lanes) {
        return Err(format!("{} stimuli; 1 to 64 can run at once", o.lanes));
    }
    gate.watch();
    let mut fast: Vec<FastSim> = (0..o.lanes).map(|_| FastSim::new(d.clone())).collect();
    let mut rngs: Vec<Rng> = (0..o.lanes).map(|l| Rng::new(o.seed.wrapping_mul(1000).wrapping_add(l as u64))).collect();
    let rst = Target::Sig { sig: 0, lo: 0, w: 1 };
    let mut pokes = vec![];
    for cycle in 0..o.cycles {
        for l in 0..o.lanes {
            let r = &mut rngs[l];
            let mut writes: Vec<(Target, crate::Bits)> = vec![];
            if o.scramble && l % 2 == 1 && (cycle == 1 || r.chance(500)) {
                scramble(d, r, &mut writes);
            }
            let reset = cycle == 0 || r.chance(300);
            writes.push((rst, crate::Bits::new(1, reset as u64)));
            // Lanes differ in how often inputs change: every cycle, or held for a while.
            let hold = 1 + (l as u64 / 2) % 4;
            for i in &d.inputs[1..] {
                if r.chance(hold) {
                    writes.push((Target::Sig { sig: i.sig, lo: i.lo, w: i.w }, r.bits(i.w)));
                }
            }
            pokes.clear();
            drive(cycle, l, &mut pokes);
            for (name, v) in &pokes {
                let t = crate::sim::resolve(d, name);
                writes.push((t, crate::Bits::new(crate::sim::target_width(d, t), *v)));
            }
            for (t, v) in writes {
                gate.write_lanes(t, &v, 1 << l);
                fast[l].write(t, &v);
            }
        }
        for (l, f) in fast.iter_mut().enumerate() {
            let ctx = |what: &str, a: String, b: String| {
                format!("mismatch in `{}` at cycle {cycle}, lane {l}, seed {}: {what}: gate {a}, fast {b}", d.top, o.seed)
            };
            let all = cycle % PROBE_EVERY == PROBE_EVERY - 1 || cycle < 4;
            for (i, s) in d.signals.iter().enumerate() {
                if s.kind != SigKind::Output && !all {
                    continue;
                }
                let t = Target::Sig { sig: i as u32, lo: 0, w: s.ty.width() };
                let (a, b) = (gate.read_lane(t, l), f.read(t));
                if a != b {
                    return Err(ctx(&s.name, s.ty.show(&a), s.ty.show(&b)));
                }
            }
            for (i, a) in d.asserts.iter().enumerate().filter(|_| all) {
                let (x, y) = (gate.violated(i, l), f.violated(i));
                if x != y {
                    return Err(ctx(&format!("violation of {}", a.msg), x.to_string(), y.to_string()));
                }
            }
        }
        // Memory words that this edge may write, according to either simulator.
        let mut touched: Vec<(usize, u32, u64)> = vec![];
        for (l, f) in fast.iter_mut().enumerate() {
            touched.extend(f.write_addresses().map(|(m, a)| (l, m, a)));
            touched.extend(gate.write_addresses(l).map(|(m, a)| (l, m, a)));
        }
        gate.step();
        fast.iter_mut().for_each(|f| f.step());
        for (l, f) in fast.iter().enumerate() {
            for (i, r) in d.regs.iter().enumerate() {
                let (a, b) = (gate.reg_lane(i, l), f.reg(i));
                if a != b {
                    let s = &d.signals[r.at.sig as usize];
                    let name = format!("{}{}", s.name, s.ty.describe(r.at.lo, r.at.w));
                    return Err(format!("mismatch in `{}` after cycle {cycle}, lane {l}, seed {}: register {name}: gate {a:#x}, fast {b:#x}", d.top, o.seed));
                }
            }
        }
        touched.sort_unstable();
        touched.dedup();
        for (l, m, a) in touched {
            if a < d.mems[m as usize].depth {
                compare_word(d, &mut gate, &fast[l], l, m, a, cycle)?;
            }
        }
    }
    // Contents that no write port reported must not have changed either.
    for (l, f) in fast.iter().enumerate() {
        for (m, mem) in d.mems.iter().enumerate() {
            let m = m as u32;
            match gate.macro_mem(m, l) {
                Some(g) => {
                    if let Some(a) = g.first_difference(f.mem(m)) {
                        compare_word(d, &mut gate, f, l, m, a, o.cycles)?;
                    }
                }
                None => (0..mem.depth).try_for_each(|a| compare_word(d, &mut gate, f, l, m, a, o.cycles))?,
            }
        }
    }
    Ok(Report { cycles: o.cycles, lanes: o.lanes, gates: gate.net.gate_count(), flops: gate.net.dffs.len(), exercised: gate.exercised() })
}

fn compare_word(d: &Design, gate: &mut GateSim, f: &FastSim, lane: usize, mem: u32, addr: u64, cycle: u64) -> Result<(), String> {
    let m = &d.mems[mem as usize];
    let (a, b) = (gate.read_lane(Target::MemWord { mem, addr, lo: 0, w: m.width }, lane), f.mem(mem).read(addr));
    if a != b {
        return Err(format!("mismatch in `{}` after cycle {cycle}, lane {lane}: memory {}[{addr}]: gate {a}, fast {b}", d.top, m.name));
    }
    Ok(())
}

/// Random contents for all registers and some memory words.
fn scramble(d: &Design, r: &mut Rng, out: &mut Vec<(Target, crate::Bits)>) {
    for x in &d.regs {
        out.push((Target::Sig { sig: x.at.sig, lo: x.at.lo, w: x.at.w }, r.bits(x.at.w)));
    }
    for (i, m) in d.mems.iter().enumerate() {
        for k in 0..m.depth.min(64) {
            let addr = if m.depth <= 64 { k } else { r.bits(64).low() % m.depth };
            out.push((Target::MemWord { mem: i as u32, addr, lo: 0, w: m.width }, r.bits(m.width)));
        }
    }
}
