//! Small deterministic random generator for stimulus (splitmix64).

use crate::bits::Bits;

#[derive(Clone)]
pub struct Rng(u64);

impl Rng {
    pub fn new(seed: u64) -> Rng {
        Rng(seed.wrapping_mul(0x9e37_79b9_7f4a_7c15) ^ 0x5851_f42d_4c95_7f2d)
    }
    pub fn next(&mut self) -> u64 {
        self.0 = self.0.wrapping_add(0x9e37_79b9_7f4a_7c15);
        let mut z = self.0;
        z = (z ^ (z >> 30)).wrapping_mul(0xbf58_476d_1ce4_e5b9);
        z = (z ^ (z >> 27)).wrapping_mul(0x94d0_49bb_1331_11eb);
        z ^ (z >> 31)
    }
    /// Uniform in `0..n`.
    pub fn below(&mut self, n: u64) -> u64 {
        ((self.next() as u128 * n as u128) >> 64) as u64
    }
    pub fn chance(&mut self, one_in: u64) -> bool {
        self.below(one_in) == 0
    }
    /// A `w`-bit value biased towards corner cases.
    pub fn bits(&mut self, w: u32) -> Bits {
        let raw = Bits::from_limbs(w, (0..w.div_ceil(64)).map(|_| self.next()).collect());
        match self.below(8) {
            0 => Bits::zero(w),
            1 => Bits::ones(w),
            2 => Bits::new(w, self.below(16)),
            3 => {
                let mut b = Bits::zero(w);
                b.set_bit(self.below(w as u64) as u32, true);
                b
            }
            // Random length of leading zeros.
            4 => raw.slice(self.below(w as u64) as u32, w),
            _ => raw,
        }
    }
}
