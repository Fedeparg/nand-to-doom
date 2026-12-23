//! NHDL: parser, elaborator, NAND-level lowering and two simulators.
//! The language is documented in `docs/hdl/LANGUAGE.md`, this crate in `docs/hdl/TOOLS.md`.

mod aig;
pub mod ast;
pub mod bits;
pub mod design;
pub mod diag;
pub mod elab;
mod elab_expr;
mod elab_match;
mod elab_stmt;
pub mod equiv;
pub mod fast;
pub mod gates;
pub mod gatesim;
pub mod ir;
#[cfg(all(target_arch = "x86_64", target_os = "linux"))]
mod jit;
#[cfg(not(all(target_arch = "x86_64", target_os = "linux")))]
#[path = "nojit.rs"]
mod jit;
pub mod lexer;
mod narrow;
pub mod parser;
pub mod prove;
pub mod resolve;
pub mod rng;
mod sat;
pub mod script;
pub mod sim;
pub mod types;

pub use bits::Bits;
pub use design::Design;
pub use fast::FastSim;
pub use gatesim::GateSim;
pub use sim::{Handle, Sim, Vcd};

use parser::Program;
use std::path::PathBuf;
use std::rc::Rc;

/// Result of elaborating one top module.
pub struct Compiled {
    pub design: Design,
    /// Rendered warnings, possibly empty.
    pub warnings: String,
}

/// Elaborates `top` from an already loaded program. Errors come back rendered for humans.
pub fn elaborate(prog: &Rc<Program>, top: &str, params: &[(String, i128)]) -> Result<Compiled, String> {
    let mut e = elab::Elab::new(prog.clone());
    if !prog.errors.is_empty() {
        return Err(prog.sources.render_all(&e.diags));
    }
    e.elaborate_top(top, params);
    match resolve::resolve(e, top) {
        Ok((design, warnings)) => Ok(Compiled { design, warnings: prog.sources.render_all(&warnings) }),
        Err(ds) => Err(prog.sources.render_all(&ds)),
    }
}

/// Loads source files and elaborates `top`.
pub fn compile_files(files: &[PathBuf], top: &str, params: &[(String, i128)]) -> Result<Compiled, String> {
    elaborate(&Rc::new(Program::load(files)?), top, params)
}

/// Elaborates `top` from source text.
pub fn compile_str(text: &str, top: &str) -> Result<Design, String> {
    elaborate(&Rc::new(Program::from_source("input.nhdl", text)), top, &[]).map(|c| c.design)
}
