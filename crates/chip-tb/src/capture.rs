//! Pictures of what the simulated circuit is drawing, taken from its own memories at regular clock cycles.
//!
//! A capture file is a sequence of records: a line of text, `cycle instructions mtime frames width height seconds`,
//! and width * height pixels of three bytes (red, green, blue). Cycles are counted from reset, through checkpoints;
//! seconds are those this process has spent simulating.
use crate::{Memories, Tb};
use std::io::{self, Write};

const RAM_BASE: u32 = 0x8000_0000;
const PAGE: u32 = 4096;

/// Where a virtual address is, by the page table (Sv32) that `satp_ppn` points to. For observers: permissions and
/// levels of privilege are not looked at.
pub fn translate(mut word: impl FnMut(u32) -> Option<u32>, satp_ppn: u32, va: u32) -> Option<u32> {
    let mut entry = |ppn: u32, index: u32| word((ppn << 12).checked_add(index * 4)?).filter(|e| e & 1 != 0);
    let first = entry(satp_ppn, va >> 22)?;
    if first & 0xe != 0 {
        return Some((first >> 20) << 22 | va & 0x3f_ffff);
    }
    let last = entry(first >> 10, va >> 12 & 0x3ff)?;
    Some((last >> 10) << 12 | va & 0xfff)
}

/// A picture of one byte per pixel in the memory of a user program, as large as the framebuffer's mode.
#[derive(Clone, Copy, Debug)]
pub struct Indexed {
    /// Virtual address of the pointer to its first pixel.
    pub pointer: u32,
    /// Virtual address of its 256 colours, words of the form 0x00RRGGBB.
    pub palette: u32,
}

impl Indexed {
    /// The physical pieces of the picture and of its palette: address and length.
    pub fn locate(&self, mut word: impl FnMut(u32) -> Option<u32>, satp_ppn: u32, pixels: u32) -> Option<[Vec<(u32, u32)>; 2]> {
        let at = translate(&mut word, satp_ppn, self.pointer)?;
        let picture = word(at)?;
        let mut pieces = |mut va: u32, mut left: u32| {
            let mut v = vec![];
            while left > 0 {
                let n = left.min(PAGE - va % PAGE);
                v.push((translate(&mut word, satp_ppn, va)?, n));
                va = va.checked_add(n)?;
                left -= n;
            }
            Some(v)
        };
        Some([pieces(picture, pixels)?, pieces(self.palette, 1024)?])
    }
}

/// Colours of a picture given as bytes and palette.
pub fn paint(bytes: &[u8], palette: &[u8]) -> Vec<u8> {
    bytes.iter().flat_map(|&i| rgb(&palette[i as usize * 4..])).collect()
}
fn rgb(c: &[u8]) -> [u8; 3] {
    [c[2], c[1], c[0]]
}

pub struct Capture<W: Write> {
    pub out: W,
    /// Clock cycles between two pictures.
    pub every: u64,
    /// What to show instead of the framebuffer.
    pub indexed: Option<Indexed>,
    /// Where that is, once found: the program that owns it does not run in every cycle.
    pieces: Option<[Vec<(u32, u32)>; 2]>,
}

impl<W: Write> Capture<W> {
    pub fn new(out: W, every: u64, indexed: Option<Indexed>) -> Self {
        Capture { out, every: every.max(1), indexed, pieces: None }
    }
    /// Cycles until the next picture; 0 = now.
    pub fn due(&self, cycle: u64) -> u64 {
        (self.every - cycle % self.every) % self.every
    }

    pub fn take<S: Memories>(&mut self, tb: &mut Tb<S>, seconds: f64) -> io::Result<()> {
        let (width, height) = (tb.sim.peek("fb_width") as u32, tb.sim.peek("fb_height") as u32);
        let pixels = match self.indexed {
            None => {
                let bytes = tb.sim.mem_dump("fbmem.words", 0, (width * height * 4) as usize);
                bytes.chunks_exact(4).flat_map(rgb).collect()
            }
            Some(what) => {
                if self.pieces.is_none() && tb.sim.peek("core.csr.satp_mode") != 0 {
                    let root = tb.sim.peek("core.csr.satp_ppn") as u32;
                    self.pieces = what.locate(|a| word(tb, a), root, width * height);
                }
                let Some([picture, palette]) = &self.pieces else {
                    return Err(io::Error::other("the picture is not in the address space of the running program"));
                };
                let mut read = |p: &[(u32, u32)]| -> Vec<u8> {
                    p.iter().flat_map(|&(a, n)| tb.sim.mem_dump("ram.words", (a - RAM_BASE) as u64, n as usize)).collect()
                };
                let bytes = read(picture);
                paint(&bytes, &read(palette))
            }
        };
        let retired = tb.sim.peek("core.csr.minstret");
        writeln!(self.out, "{} {retired} {} {} {width} {height} {seconds:.3}", tb.cycles(), tb.mtime(), tb.frames)?;
        self.out.write_all(&pixels)
    }
}

fn word<S: Memories>(tb: &mut Tb<S>, address: u32) -> Option<u32> {
    let at = address.checked_sub(RAM_BASE)? / 4;
    let ram = tb.sim.design().mems.iter().find(|m| m.name == "ram.words")?;
    ((at as u64) < ram.depth).then(|| tb.sim.mem_read("ram.words", at as u64) as u32)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::collections::HashMap;

    #[test]
    fn pages_and_superpages() {
        let v = 1;
        let leaf = 0xf;
        let m = HashMap::from([
            (0x8000_1000 + 4, 0x80002 << 10 | v),      // second level for 0x0040_0000
            (0x8000_1000 + 8, 0x80800 << 10 | leaf),   // superpage for 0x0080_0000
            (0x8000_2000 + 3 * 4, 0x81234 << 10 | leaf),
            (0x8123_4ffc, 0x0080_0ffe),                // the pointer
            (0x8000_2000 + 4 * 4, 0x82000 << 10 | leaf),
        ]);
        let word = |a: u32| m.get(&a).copied();
        assert_eq!(translate(word, 0x80001, 0x0040_3abc), Some(0x8123_4abc));
        assert_eq!(translate(word, 0x80001, 0x0092_3456), Some(0x8092_3456));
        assert_eq!(translate(word, 0x80001, 0x0040_5000), None);
        assert_eq!(translate(word, 0x80001, 0x0100_0000), None);
        let what = Indexed { pointer: 0x0040_3ffc, palette: 0x0040_3e00 };
        let [picture, palette] = what.locate(word, 0x80001, 10).unwrap();
        assert_eq!(picture, [(0x8080_0ffe, 2), (0x8080_1000, 8)]);
        assert_eq!(palette, [(0x8123_4e00, 512), (0x8200_0000, 512)]);
    }
}
