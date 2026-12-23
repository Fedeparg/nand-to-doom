//! Is the circuit really made of NAND gates? The text that `nhdl elab` writes is read back by a separate small
//! evaluator that knows four things only: `nand`, `dff`, and reads and writes of memory macros.
//! It must behave like the simulators, and its lines are what `nhdl stats` counts.

mod common;
use common::*;
use n2d_hdl::{gates, rng::Rng, Bits, Design, Sim};
use std::collections::HashMap;
use std::sync::Arc;

enum Def {
    Free(bool),
    Nand(usize, usize),
    /// Memory, address nets, bit.
    Read(String, Vec<usize>, usize),
}

#[derive(Default)]
struct Circuit {
    nets: HashMap<usize, Def>,
    /// Name, nets from bit 0.
    inputs: Vec<(String, Vec<usize>)>,
    outputs: Vec<(String, Vec<usize>)>,
    dffs: Vec<(usize, usize)>,
    /// Memory, address, enable, first bit, data.
    writes: Vec<(String, Vec<usize>, usize, usize, Vec<usize>)>,
    nands: usize,
    mems: HashMap<String, HashMap<u64, Vec<bool>>>,
}

impl Circuit {
    fn parse(text: &str) -> Circuit {
        let mut c = Circuit::default();
        c.nets.insert(0, Def::Free(false));
        c.nets.insert(1, Def::Free(true));
        let list = |s: &str| s.split_whitespace().rev().map(|n| n.parse().unwrap()).collect::<Vec<usize>>();
        let mut define = |n: usize, d: Def| assert!(c.nets.insert(n, d).is_none(), "net {n} is driven twice");
        for l in text.lines().filter(|l| !l.starts_with('#')) {
            let (kind, rest) = l.split_once(' ').unwrap();
            let bracket = |s: &str| {
                let (name, s) = s.split_once(" [").unwrap();
                let (addr, s) = s.split_once("] ").unwrap();
                (name.to_string(), list(addr), s.to_string())
            };
            match kind {
                "input" => {
                    let (name, nets) = rest.split_once(" = ").unwrap();
                    list(nets).iter().for_each(|&n| define(n, Def::Free(false)));
                    c.inputs.push((name.into(), list(nets)));
                }
                "output" => {
                    let (name, nets) = rest.split_once(" = ").unwrap();
                    c.outputs.push((name.into(), list(nets)));
                }
                "dff" => {
                    let v: Vec<&str> = rest.split(' ').collect();
                    let (q, d) = (v[0].parse().unwrap(), v[2].parse().unwrap());
                    define(q, Def::Free(v[4] == "1"));
                    c.dffs.push((q, d));
                }
                "nand" => {
                    let v: Vec<&str> = rest.split(' ').collect();
                    define(v[0].parse().unwrap(), Def::Nand(v[2].parse().unwrap(), v[3].parse().unwrap()));
                    assert_eq!(v.len(), 4, "{l}");
                    c.nands += 1;
                }
                "read" => {
                    let (name, addr, s) = bracket(rest);
                    let (a, b) = s.strip_prefix("-> ").unwrap().split_once("..").unwrap();
                    let (a, b): (usize, usize) = (a.parse().unwrap(), b.parse().unwrap());
                    (a..b).for_each(|n| define(n, Def::Read(name.clone(), addr.clone(), n - a)));
                }
                "write" => {
                    let (name, addr, s) = bracket(rest);
                    let v: Vec<&str> = s.splitn(6, ' ').collect();
                    assert_eq!((v[0], v[2], v[4]), ("if", "bit", "<-"));
                    c.writes.push((name, addr, v[1].parse().unwrap(), v[3].parse().unwrap(), list(v[5])));
                }
                _ => panic!("unknown primitive: {l}"),
            }
        }
        c
    }
    fn net(&self, n: usize, memo: &mut HashMap<usize, bool>) -> bool {
        if let Some(&v) = memo.get(&n) {
            return v;
        }
        let v = match self.nets.get(&n).unwrap_or_else(|| panic!("net {n} is not driven")) {
            Def::Free(v) => *v,
            Def::Nand(a, b) => !(self.net(*a, memo) && self.net(*b, memo)),
            Def::Read(m, addr, bit) => {
                let a = self.number(addr, memo);
                self.mems.get(m).and_then(|m| m.get(&a)).is_some_and(|w| w[*bit])
            }
        };
        memo.insert(n, v);
        v
    }
    fn number(&self, v: &[usize], memo: &mut HashMap<usize, bool>) -> u64 {
        v.iter().enumerate().fold(0, |a, (i, &n)| a | (self.net(n, memo) as u64) << i)
    }
}

fn check(d: &Arc<Design>, cycles: u32) {
    let net = gates::lower(d);
    let mut c = Circuit::parse(&net.dump(d));
    let stats = net.stats(d);
    let stat = |k: &str| stats.lines().find_map(|l| l.strip_prefix(k)).unwrap().trim().parse::<usize>().unwrap();
    assert_eq!((stat("nand gates"), stat("flip-flops")), (c.nands, c.dffs.len()));
    let small: usize = d.mems.iter().filter(|m| m.depth * (m.width as u64) < 4096).map(|m| m.depth as usize * m.width as usize).sum();
    assert_eq!(c.dffs.len(), small + d.regs.iter().map(|r| r.at.w as usize).sum::<usize>());
    let mut r = Rng::new(11);
    let mut b = Both::new(d);
    for cycle in 0..cycles {
        for (name, nets) in c.inputs.iter() {
            let v = if name == "rst" { Bits::new(1, (cycle == 0 || r.chance(40)) as u64) } else { r.bits(nets.len() as u32) };
            nets.iter().enumerate().for_each(|(i, n)| drop(c.nets.insert(*n, Def::Free(v.bit(i as u32)))));
            b.gate.poke_bits(name, &v);
            b.fast.poke_bits(name, &v);
            b.interp.poke_bits(name, &v);
        }
        let mut memo = HashMap::new();
        for (name, nets) in &c.outputs {
            let mut v = Bits::zero(nets.len() as u32);
            nets.iter().enumerate().for_each(|(i, &n)| v.set_bit(i as u32, c.net(n, &mut memo)));
            b.is_bits(name, &v);
        }
        let next: Vec<bool> = c.dffs.iter().map(|f| c.net(f.1, &mut memo)).collect();
        let mut writes = vec![];
        for (m, addr, en, lo, data) in &c.writes {
            if c.net(*en, &mut memo) {
                writes.push((m.clone(), c.number(addr, &mut memo), *lo, data.iter().map(|&n| c.net(n, &mut memo)).collect::<Vec<_>>()));
            }
        }
        for (f, v) in c.dffs.iter().zip(next) {
            c.nets.insert(f.0, Def::Free(v));
        }
        for (m, a, lo, data) in writes {
            let x = d.mems.iter().find(|x| x.name == m).unwrap();
            if a < x.depth {
                let w = c.mems.entry(m).or_default().entry(a).or_insert(vec![false; x.width as usize]);
                w[lo..lo + data.len()].copy_from_slice(&data);
            }
        }
        b.step();
    }
}

#[test]
fn the_written_netlist_is_the_circuit() {
    check(&example("alu.nhdl", "Alu", &[]), 300);
    check(&example("fifo.nhdl", "Fifo", &[]), 300);
    check(&example("sync_ram.nhdl", "SyncRam", &[]), 300);
    check(&example("sync_ram.nhdl", "SyncRam", &[("WORDS", 20)]), 300);
    check(&example("muldiv.nhdl", "MulDiv", &[]), 100);
    check(&example("bundle_link.nhdl", "Soc", &[]), 300);
    check(&example("traffic_light.nhdl", "TrafficLight", &[]), 300);
}
