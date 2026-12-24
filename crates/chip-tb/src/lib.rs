//! Testbench for the N2D chip (`rtl/`): everything that lies outside the pins of module `Machine`.
//!
//! `Tb` drives either simulator through the `Sim` interface: it preloads RAM and ROM, backs the disk
//! port with an image, feeds stamped external events, and collects UART output, frames, sound,
//! network frames and the retirement trace.
pub mod capture;
pub mod checkpoint;
pub mod elf;
pub mod events;
pub mod lockstep;
pub mod tb;

pub use events::Event;
pub use lockstep::Golden;
pub use tb::{compile_machine, Compared, Config, Memories, Status, Tb};

use n2d_hdl::Design;
use std::path::PathBuf;
use std::sync::Arc;

/// Directory with the chip sources.
pub fn rtl_dir() -> PathBuf {
    std::env::var_os("N2D_RTL").map_or_else(
        || PathBuf::from(concat!(env!("CARGO_MANIFEST_DIR"), "/../../rtl")),
        PathBuf::from,
    )
}

/// Elaborates module `top` of `rtl/<file>`. Diagnostics come back as text.
pub fn compile(file: &str, top: &str, params: &[(&str, i128)]) -> Result<Arc<Design>, String> {
    let params: Vec<_> = params.iter().map(|&(n, v)| (n.to_string(), v)).collect();
    n2d_hdl::compile_files(&[rtl_dir().join(file)], top, &params).map(|c| Arc::new(c.design))
}
