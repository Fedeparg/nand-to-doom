//! Checkpoints: the complete state of a run, circuit and testbench, in a file, so that a long simulation can be
//! made in several bounded runs.
//!
//! The circuit is saved by the generic means of `Sim`: every input and register leaf, every memory word. A file
//! only fits the design it was made with (parameters and sources), which `restore` checks by a fingerprint.
use n2d_hdl::bits::Bits;
use n2d_hdl::design::{Design, Target};
use n2d_hdl::Sim;
use std::io::{self, Read, Write};

const MAGIC: u64 = 0x3150_4b43_4432_4e00;
/// Memories are saved in blocks of this many words, all-zero ones left out.
const BLOCK: u64 = 1024;

pub struct Writer<W: Write>(pub W);
impl<W: Write> Writer<W> {
    pub fn u64(&mut self, x: u64) -> io::Result<()> {
        self.0.write_all(&x.to_le_bytes())
    }
    pub fn bytes(&mut self, b: &[u8]) -> io::Result<()> {
        self.u64(b.len() as u64)?;
        self.0.write_all(b)
    }
}

pub struct Reader<R: Read>(pub R);
impl<R: Read> Reader<R> {
    pub fn u64(&mut self) -> io::Result<u64> {
        let mut b = [0; 8];
        self.0.read_exact(&mut b)?;
        Ok(u64::from_le_bytes(b))
    }
    pub fn bytes(&mut self) -> io::Result<Vec<u8>> {
        let n = self.u64()?;
        let mut b = vec![];
        if (&mut self.0).take(n).read_to_end(&mut b)? as u64 != n {
            return Err(bad("the file ends too early"));
        }
        Ok(b)
    }
}

pub fn bad(m: &str) -> io::Error {
    io::Error::new(io::ErrorKind::InvalidData, m)
}

/// FNV-1a over the names, positions and widths of all state.
fn fingerprint(d: &Design) -> u64 {
    let mut h = 0xcbf2_9ce4_8422_2325u64;
    let mut add = |b: &[u8]| b.iter().for_each(|&b| h = (h ^ b as u64).wrapping_mul(0x100_0000_01b3));
    for l in d.inputs.iter().chain(d.regs.iter().map(|r| &r.at)) {
        add(d.signals[l.sig as usize].name.as_bytes());
        add(&(l.lo as u64 | (l.w as u64) << 32).to_le_bytes());
    }
    for m in &d.mems {
        add(m.name.as_bytes());
        add(&m.depth.to_le_bytes());
        add(&m.width.to_le_bytes());
    }
    h
}

/// Every input and register, in pieces of at most 64 bits.
pub fn leaves(d: &Design) -> Vec<Target> {
    let all = d.inputs.iter().chain(d.regs.iter().map(|r| &r.at));
    all.map(|l| Target::Sig { sig: l.sig, lo: l.lo, w: l.w }).collect()
}

pub fn save<S: Sim, W: Write>(sim: &mut S, w: &mut Writer<W>) -> io::Result<()> {
    w.u64(MAGIC)?;
    w.u64(fingerprint(sim.design()))?;
    for t in leaves(sim.design()) {
        let x = sim.read(t).low();
        w.u64(x)?;
    }
    let mems: Vec<(u64, u32)> = sim.design().mems.iter().map(|m| (m.depth, m.width)).collect();
    for (i, (depth, width)) in mems.into_iter().enumerate() {
        let n = width.div_ceil(8) as usize;
        for start in (0..depth).step_by(BLOCK as usize) {
            let mut block = vec![];
            for addr in start..depth.min(start + BLOCK) {
                let v = sim.read(Target::MemWord { mem: i as u32, addr, lo: 0, w: width });
                let word = v.limbs().iter().flat_map(|l| l.to_le_bytes());
                block.extend(word.take(n));
            }
            if block.iter().any(|&b| b != 0) {
                w.u64(start)?;
                w.bytes(&block)?;
            }
        }
        w.u64(u64::MAX)?;
    }
    Ok(())
}

/// Into a fresh simulation of the same design.
pub fn restore<S: Sim, R: Read>(sim: &mut S, r: &mut Reader<R>) -> io::Result<()> {
    if r.u64()? != MAGIC || r.u64()? != fingerprint(sim.design()) {
        return Err(bad("the checkpoint is of another design"));
    }
    let width = |t: &Target| if let Target::Sig { w, .. } = t { *w } else { 0 };
    for t in leaves(sim.design()) {
        let x = r.u64()?;
        sim.write(t, &Bits::new(width(&t), x));
    }
    let mems: Vec<(u64, u32, u64)> = sim.design().mems.iter().map(|m| (m.depth, m.width, m.init.len() as u64)).collect();
    for (i, (depth, width, init)) in mems.into_iter().enumerate() {
        let word = |addr| Target::MemWord { mem: i as u32, addr, lo: 0, w: width };
        // Whatever the design starts with may have been overwritten by zeros.
        for addr in 0..init {
            sim.write(word(addr), &Bits::zero(width));
        }
        loop {
            let start = r.u64()?;
            if start == u64::MAX {
                break;
            }
            for (k, b) in r.bytes()?.chunks(width.div_ceil(8) as usize).enumerate() {
                let limbs = b.chunks(8).map(|c| c.iter().rev().fold(0, |x, &b| x << 8 | b as u64)).collect();
                if start + k as u64 >= depth {
                    return Err(bad("damaged checkpoint"));
                }
                sim.write(word(start + k as u64), &Bits::from_limbs(width, limbs));
            }
        }
    }
    Ok(())
}
