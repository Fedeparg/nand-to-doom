//! Stand-in for `jit` on targets it does not support: the fast simulator then interprets its tape.

use crate::fast::Tape;
use crate::sim::SparseMem;

pub(crate) enum Code {}

impl Code {
    pub fn new(_: &Tape, _: &[SparseMem]) -> Option<Code> {
        None
    }
    /// # Safety
    /// Never called: there are no values of this type.
    pub unsafe fn run(&self, _: usize, _: *mut u64, _: *mut u64) {
        match *self {}
    }
    pub fn size(&self) -> usize {
        match *self {}
    }
}
