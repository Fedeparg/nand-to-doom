//! Reference simulator: evaluates the NAND netlist itself, gate by gate, in topological order.
//!
//! Every net holds 64 independent one-bit lanes. The `Sim` interface drives all lanes alike and reads
//! lane 0; `equiv` uses the lanes to run up to 64 different stimuli at once.

use crate::bits::Bits;
use crate::design::{Design, Target};
use crate::gates::{lower, MemImpl, Net, Netlist, Step};
use crate::sim::{assert_writable, Sim, SparseMem};
use std::sync::Arc;

pub struct GateSim {
    d: Arc<Design>,
    pub net: Netlist,
    v: Vec<u64>,
    /// Active lanes, 1 to 64.
    lanes: usize,
    /// Macro contents, `lanes` per memory; empty for memories made of flip-flops.
    mems: Vec<Vec<SparseMem>>,
    dirty: bool,
    probes_dirty: bool,
    cycle: u64,
    failures: Vec<(u64, String)>,
    /// Per circuit gate, lanes in which its output was once 0 and once 1. Empty unless `watch` was called.
    seen: Vec<(u64, u64)>,
}

impl GateSim {
    pub fn new(d: Arc<Design>) -> GateSim {
        GateSim::with_lanes(d, 1)
    }

    pub fn with_lanes(d: Arc<Design>, lanes: usize) -> GateSim {
        let net = lower(&d);
        GateSim::with_netlist(d, net, lanes)
    }

    /// Simulates a given netlist of `d`, for example a damaged one.
    pub fn with_netlist(d: Arc<Design>, net: Netlist, lanes: usize) -> GateSim {
        assert!((1..=64).contains(&lanes));
        let mut v = vec![0; net.nets as usize];
        v[1] = !0;
        for f in &net.dffs {
            v[f.q as usize] = if f.init { !0 } else { 0 };
        }
        let mems = d
            .mems
            .iter()
            .zip(&net.mems)
            .map(|(m, i)| match i {
                MemImpl::Macro => vec![SparseMem::with_contents(m.width, m.depth, &m.init); lanes],
                MemImpl::Flops(_) => vec![],
            })
            .collect();
        GateSim { d, net, v, lanes, mems, dirty: true, probes_dirty: true, cycle: 0, failures: vec![], seen: vec![] }
    }

    fn eval_steps(&mut self, probes: bool) {
        let steps = if probes { &self.net.probe_steps } else { &self.net.steps };
        for s in steps {
            match *s {
                Step::Gates(a, b) => {
                    let first = self.net.first_gate as usize;
                    // Gate inputs always have lower net numbers than their output.
                    for i in a as usize..b as usize {
                        let (x, y) = self.net.gates[i];
                        self.v[first + i] = !(self.v[x as usize] & self.v[y as usize]);
                    }
                }
                Step::Read(r) => {
                    let p = &self.net.reads[r as usize];
                    let w = self.d.mems[p.mem as usize].width as usize;
                    let mut data = vec![0u64; w];
                    for lane in 0..self.lanes {
                        let addr = lane_value(&self.v, &p.addr, lane);
                        let word = self.mems[p.mem as usize][lane].read(addr);
                        for (i, x) in data.iter_mut().enumerate() {
                            *x |= (word.bit(i as u32) as u64) << lane;
                        }
                    }
                    self.v[p.data as usize..p.data as usize + w].copy_from_slice(&data);
                }
            }
        }
    }

    fn settle(&mut self) {
        if self.dirty {
            self.eval_steps(false);
            self.dirty = false;
            self.probes_dirty = true;
            for (s, v) in self.seen.iter_mut().zip(&self.v[self.net.first_gate as usize..]) {
                *s = (s.0 | !v, s.1 | v);
            }
        }
    }

    fn settle_probes(&mut self) {
        self.settle();
        if self.probes_dirty {
            self.eval_steps(true);
            self.probes_dirty = false;
        }
    }

    /// Starts recording which gates take both values.
    pub fn watch(&mut self) {
        self.seen = vec![(0, 0); self.net.gate_count()];
        self.dirty = true;
    }

    /// Gates of the circuit that were both 0 and 1 since `watch`.
    pub fn exercised(&self) -> usize {
        let lanes = !0 >> (64 - self.lanes);
        self.seen.iter().filter(|s| s.0 & lanes != 0 && s.1 & lanes != 0).count()
    }

    /// Whether assertion `i` does not hold in one lane, reset or not.
    pub fn violated(&mut self, i: usize, lane: usize) -> bool {
        self.settle_probes();
        self.v[self.net.fails[i] as usize] >> lane & 1 != 0
    }

    /// Value of a signal or memory word in one lane.
    pub fn read_lane(&mut self, t: Target, lane: usize) -> Bits {
        match t {
            Target::Sig { sig, lo, w } => {
                self.settle_probes();
                lane_bits(&self.v, &self.net.signals[sig as usize][lo as usize..(lo + w) as usize], lane)
            }
            Target::MemWord { mem, addr, lo, w } => match self.net.mems[mem as usize] {
                MemImpl::Macro => self.mems[mem as usize][lane].read(addr).slice(lo, w),
                MemImpl::Flops(first) => {
                    let at = first as usize + addr as usize * self.d.mems[mem as usize].width as usize + lo as usize;
                    let q: Vec<Net> = self.net.dffs[at..at + w as usize].iter().map(|f| f.q).collect();
                    lane_bits(&self.v, &q, lane)
                }
            },
            Target::Mem(_) => panic!("cannot read a whole memory at once"),
        }
    }

    /// Sets an input, register or memory word in the lanes selected by `lanes`.
    pub fn write_lanes(&mut self, t: Target, v: &Bits, lanes: u64) {
        let nets: Vec<Net> = match t {
            Target::Sig { sig, lo, w } => {
                assert_writable(&self.d, sig);
                assert_eq!(v.width(), w);
                self.net.signals[sig as usize][lo as usize..(lo + w) as usize].to_vec()
            }
            Target::MemWord { mem, addr, lo, w } => {
                assert_eq!(v.width(), w);
                match self.net.mems[mem as usize] {
                    MemImpl::Macro => {
                        for l in (0..self.lanes).filter(|l| lanes >> l & 1 != 0) {
                            let m = &mut self.mems[mem as usize][l];
                            let mut word = m.read(addr);
                            word.insert(lo, v);
                            m.write(addr, &word);
                        }
                        vec![]
                    }
                    MemImpl::Flops(first) => {
                        let at = first as usize + addr as usize * self.d.mems[mem as usize].width as usize + lo as usize;
                        self.net.dffs[at..at + w as usize].iter().map(|f| f.q).collect()
                    }
                }
            }
            Target::Mem(_) => panic!("cannot write a whole memory at once"),
        };
        for (i, n) in nets.into_iter().enumerate() {
            let x = &mut self.v[n as usize];
            *x = if v.bit(i as u32) { *x | lanes } else { *x & !lanes };
        }
        self.dirty = true;
    }

    /// Macro contents of one lane, if the memory is a macro.
    pub fn macro_mem(&self, mem: u32, lane: usize) -> Option<&SparseMem> {
        self.mems[mem as usize].get(lane)
    }

    /// (memory, address) of every macro write port with some enable set for the coming clock edge, in one lane.
    pub fn write_addresses(&mut self, lane: usize) -> impl Iterator<Item = (u32, u64)> + '_ {
        self.settle();
        let v = &self.v;
        let on = move |w: &&crate::gates::MacroWrite| w.parts.iter().any(|p| v[p.en as usize] >> lane & 1 != 0);
        self.net.writes.iter().filter(on).map(move |w| (w.mem, lane_value(v, &w.addr, lane)))
    }

    /// Value of register leaf `leaf` in one lane.
    pub fn reg_lane(&self, leaf: usize, lane: usize) -> u64 {
        let first = self.net.reg_dffs[leaf] as usize;
        let w = self.d.regs[leaf].at.w as usize;
        self.net.dffs[first..first + w].iter().enumerate().fold(0, |a, (i, f)| a | (self.v[f.q as usize] >> lane & 1) << i)
    }
}

fn lane_value(v: &[u64], nets: &[Net], lane: usize) -> u64 {
    nets.iter().enumerate().fold(0, |a, (i, &n)| a | (v[n as usize] >> lane & 1) << i)
}
fn lane_bits(v: &[u64], nets: &[Net], lane: usize) -> Bits {
    Bits::from_limbs(nets.len() as u32, nets.chunks(64).map(|c| lane_value(v, c, lane)).collect())
}

impl Sim for GateSim {
    fn design(&self) -> &Design {
        &self.d
    }
    fn read(&mut self, t: Target) -> Bits {
        self.read_lane(t, 0)
    }
    fn write(&mut self, t: Target, v: &Bits) {
        self.write_lanes(t, v, !0);
    }
    fn step(&mut self) {
        self.settle();
        if !self.net.fails.is_empty() && self.failures.len() < 100 {
            // Assertions are testbench code, not circuit: they live among the probes.
            self.settle_probes();
            let rst = self.v[self.net.inputs[0][0] as usize];
            for (i, &n) in self.net.fails.iter().enumerate() {
                if self.v[n as usize] & !rst & 1 != 0 {
                    self.failures.push((self.cycle, self.d.asserts[i].msg.clone()));
                }
            }
        }
        for w in &self.net.writes {
            for lane in 0..self.lanes {
                if !w.parts.iter().any(|p| self.v[p.en as usize] >> lane & 1 != 0) {
                    continue;
                }
                let addr = lane_value(&self.v, &w.addr, lane);
                let m = &mut self.mems[w.mem as usize][lane];
                let mut word = m.read(addr);
                for p in &w.parts {
                    if self.v[p.en as usize] >> lane & 1 != 0 {
                        word.insert(p.lo, &lane_bits(&self.v, &p.data, lane));
                    }
                }
                m.write(addr, &word);
            }
        }
        let next: Vec<u64> = self.net.dffs.iter().map(|f| self.v[f.d as usize]).collect();
        for (f, x) in self.net.dffs.iter().zip(next) {
            self.v[f.q as usize] = x;
        }
        self.dirty = true;
        self.cycle += 1;
    }
    fn cycle(&self) -> u64 {
        self.cycle
    }
    fn failures(&self) -> &[(u64, String)] {
        &self.failures
    }
}
