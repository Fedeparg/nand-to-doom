//! Two-valued bit vectors of any width, and the reference semantics of every word-level operator.

use std::fmt;

/// A constant of `w` bits, little-endian 64-bit limbs, unused high bits always zero.
#[derive(Clone, PartialEq, Eq, Hash)]
pub struct Bits {
    w: u32,
    v: Vec<u64>,
}

pub fn limbs(w: u32) -> usize {
    (w as usize).div_ceil(64)
}

/// Mask with the low `w` bits set (`w` ≤ 64).
#[inline(always)]
pub fn mask(w: u32) -> u64 {
    if w >= 64 { !0 } else { (1u64 << w) - 1 }
}

impl Bits {
    pub fn zero(w: u32) -> Bits {
        Bits { w, v: vec![0; limbs(w)] }
    }
    pub fn ones(w: u32) -> Bits {
        Bits::from_limbs(w, vec![!0; limbs(w)])
    }
    /// Low `w` bits of `x`.
    pub fn new(w: u32, x: u64) -> Bits {
        let mut v = vec![0; limbs(w)];
        if let Some(l) = v.first_mut() {
            *l = x;
        }
        Bits::from_limbs(w, v)
    }
    pub fn from_u128(w: u32, x: u128) -> Bits {
        let mut v = vec![0; limbs(w)];
        for (i, l) in v.iter_mut().take(2).enumerate() {
            *l = (x >> (64 * i)) as u64;
        }
        Bits::from_limbs(w, v)
    }
    pub fn from_i128(w: u32, x: i128) -> Bits {
        let mut v = vec![if x < 0 { !0 } else { 0 }; limbs(w)];
        for (i, l) in v.iter_mut().take(2).enumerate() {
            *l = (x >> (64 * i)) as u64;
        }
        Bits::from_limbs(w, v)
    }
    pub fn from_limbs(w: u32, mut v: Vec<u64>) -> Bits {
        v.resize(limbs(w), 0);
        if w % 64 != 0 {
            if let Some(l) = v.last_mut() {
                *l &= mask(w % 64);
            }
        }
        Bits { w, v }
    }
    pub fn width(&self) -> u32 {
        self.w
    }
    pub fn limbs(&self) -> &[u64] {
        &self.v
    }
    /// Low 64 bits.
    pub fn low(&self) -> u64 {
        self.v.first().copied().unwrap_or(0)
    }
    pub fn to_u128(&self) -> u128 {
        self.low() as u128 | (self.v.get(1).copied().unwrap_or(0) as u128) << 64
    }
    /// The value if it fits in 64 bits.
    pub fn to_u64(&self) -> Option<u64> {
        if self.v.iter().skip(1).all(|&l| l == 0) { Some(self.low()) } else { None }
    }
    pub fn bit(&self, i: u32) -> bool {
        i < self.w && self.v[(i / 64) as usize] >> (i % 64) & 1 != 0
    }
    pub fn set_bit(&mut self, i: u32, b: bool) {
        assert!(i < self.w);
        let m = 1u64 << (i % 64);
        if b {
            self.v[(i / 64) as usize] |= m
        } else {
            self.v[(i / 64) as usize] &= !m
        }
    }
    pub fn is_zero(&self) -> bool {
        self.v.iter().all(|&l| l == 0)
    }
    pub fn is_ones(&self) -> bool {
        *self == Bits::ones(self.w)
    }
    fn map2(&self, o: &Bits, f: impl Fn(u64, u64) -> u64) -> Bits {
        debug_assert_eq!(self.w, o.w);
        Bits::from_limbs(self.w, self.v.iter().zip(&o.v).map(|(&a, &b)| f(a, b)).collect())
    }
    pub fn not(&self) -> Bits {
        Bits::from_limbs(self.w, self.v.iter().map(|&a| !a).collect())
    }
    pub fn and(&self, o: &Bits) -> Bits {
        self.map2(o, |a, b| a & b)
    }
    pub fn or(&self, o: &Bits) -> Bits {
        self.map2(o, |a, b| a | b)
    }
    pub fn xor(&self, o: &Bits) -> Bits {
        self.map2(o, |a, b| a ^ b)
    }
    /// Bits `lo .. lo+w`; bits past the end read as zero.
    pub fn slice(&self, lo: u32, w: u32) -> Bits {
        let mut r = Vec::with_capacity(limbs(w));
        let (q, s) = ((lo / 64) as usize, lo % 64);
        let at = |i: usize| self.v.get(i).copied().unwrap_or(0);
        for i in 0..limbs(w) {
            r.push(if s == 0 { at(q + i) } else { at(q + i) >> s | at(q + i + 1) << (64 - s) });
        }
        Bits::from_limbs(w, r)
    }
    /// Overwrites bits starting at `lo` with `x`.
    pub fn insert(&mut self, lo: u32, x: &Bits) {
        for i in 0..x.w {
            self.set_bit(lo + i, x.bit(i));
        }
    }
    /// `parts[0]` is least significant.
    pub fn concat(parts: &[Bits]) -> Bits {
        let mut r = Bits::zero(parts.iter().map(|p| p.w).sum());
        let mut lo = 0;
        for p in parts {
            r.insert(lo, p);
            lo += p.w;
        }
        r
    }
    pub fn sext(&self, w: u32) -> Bits {
        let mut r = if self.w > 0 && self.bit(self.w - 1) { Bits::ones(w) } else { Bits::zero(w) };
        r.insert(0, self);
        r
    }
    pub fn parity(&self) -> bool {
        self.v.iter().fold(0, |a, &b| a ^ b).count_ones() & 1 != 0
    }
    /// Value as a signed 64-bit integer (width ≤ 64).
    pub fn signed(&self) -> i64 {
        sign(self.low(), self.w)
    }
}

/// Sign-extends the low `w` bits of `x` (1 ≤ `w` ≤ 64).
#[inline(always)]
pub fn sign(x: u64, w: u32) -> i64 {
    let s = 64 - w;
    ((x << s) as i64) >> s
}

impl fmt::Debug for Bits {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "{}u{}", self, self.w)
    }
}
impl fmt::Display for Bits {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "0x")?;
        let digits = self.w.div_ceil(4).max(1);
        for i in (0..digits).rev() {
            write!(f, "{:x}", self.slice(i * 4, 4).low())?;
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn slices_and_concat() {
        let a = Bits::from_u128(100, 0x1_2345_6789_abcd_ef01_2345);
        assert_eq!(a.slice(60, 12).low(), (0x1_2345_6789_abcd_ef01_2345u128 >> 60) as u64 & 0xfff);
        let c = Bits::concat(&[a.slice(0, 33), a.slice(33, 67)]);
        assert_eq!(c, a);
        assert_eq!(Bits::new(4, 0b1010).sext(70).slice(64, 6).low(), 0x3f);
        assert_eq!(Bits::from_i128(130, -1), Bits::ones(130));
        assert_eq!(format!("{}", Bits::new(9, 0x1ab)), "0x1ab");
        assert!(Bits::new(7, 0x7f).is_ones());
    }
}
