//! Fast emulator of the N2D machine (docs/contracts/MACHINE.md) and its C ABI (WASM.md).
//!
//! `Machine` is the whole computer. `Machine::run` executes a slice of guest time; everything the
//! guest can observe is a function of the program, the disk and the events stamped with `mtime`,
//! never of how the host slices its calls.
pub mod capi;
mod decode;
pub mod dev;
pub mod elf;
mod exec;
pub mod machine;
mod mmu;
pub mod net;
#[cfg(unix)]
pub mod user;

pub use machine::{Config, Machine, Status};
