//! Runs a design on both simulators (the fast one with both of its back ends) at once and checks both against expected values.
#![allow(dead_code)]

use n2d_hdl::equiv::{equiv, Options};
use n2d_hdl::{compile_files, compile_str, Bits, Design, FastSim, GateSim, Sim};
use std::path::PathBuf;
use std::sync::Arc;

pub struct Both {
    pub gate: GateSim,
    pub fast: FastSim,
    pub interp: FastSim,
}

impl Both {
    pub fn new(d: &Arc<Design>) -> Both {
        Both { gate: GateSim::new(d.clone()), fast: FastSim::new(d.clone()), interp: FastSim::interpreted(d.clone()) }
    }
    pub fn src(text: &str, top: &str) -> Both {
        Both::new(&compile(text, top))
    }
    #[track_caller]
    pub fn set(&mut self, name: &str, v: u64) -> &mut Both {
        self.gate.poke(name, v);
        self.fast.poke(name, v);
        self.interp.poke(name, v);
        self
    }
    #[track_caller]
    pub fn is(&mut self, name: &str, v: u64) -> &mut Both {
        assert_eq!(self.gate.peek(name), v, "gate: {name}, cycle {}", self.gate.cycle());
        assert_eq!(self.fast.peek(name), v, "fast: {name}, cycle {}", self.fast.cycle());
        assert_eq!(self.interp.peek(name), v, "interpreter: {name}, cycle {}", self.interp.cycle());
        self
    }
    #[track_caller]
    pub fn is_bits(&mut self, name: &str, v: &Bits) -> &mut Both {
        assert_eq!(&self.gate.peek_bits(name), v, "gate: {name}");
        assert_eq!(&self.fast.peek_bits(name), v, "fast: {name}");
        assert_eq!(&self.interp.peek_bits(name), v, "interpreter: {name}");
        self
    }
    pub fn step(&mut self) -> &mut Both {
        self.gate.step();
        self.fast.step();
        self.interp.step();
        self
    }
    pub fn reset(&mut self) -> &mut Both {
        self.set("rst", 1).step().set("rst", 0)
    }
}

#[track_caller]
pub fn compile(text: &str, top: &str) -> Arc<Design> {
    match compile_str(text, top) {
        Ok(d) => Arc::new(d),
        Err(e) => panic!("{e}"),
    }
}

pub fn repo(path: &str) -> PathBuf {
    PathBuf::from(env!("CARGO_MANIFEST_DIR")).join("../..").join(path)
}

#[track_caller]
pub fn example(file: &str, top: &str, params: &[(&str, i128)]) -> Arc<Design> {
    let params: Vec<_> = params.iter().map(|(n, v)| (n.to_string(), *v)).collect();
    match compile_files(&[repo("rtl/examples").join(file)], top, &params) {
        Ok(c) => {
            assert_eq!(c.warnings, "");
            Arc::new(c.design)
        }
        Err(e) => panic!("{e}"),
    }
}

#[track_caller]
pub fn check_equiv(d: &Arc<Design>, cycles: u64, seed: u64) {
    if let Err(e) = equiv(d, Options { cycles, seed, ..Options::default() }) {
        panic!("{e}");
    }
}

/// `body` drives `y`; `inputs` are (name, type, value). Checks `y` on both simulators.
#[track_caller]
pub fn expr(body: &str, y_ty: &str, inputs: &[(&str, &str, u64)], want: u64) {
    let ports: String = inputs.iter().map(|(n, t, _)| format!("in {n}: {t}, ")).collect();
    let mut b = Both::src(&format!("module M({ports} out y: {y_ty}) {{ {body} }}"), "M");
    for (n, _, v) in inputs {
        b.set(n, *v);
    }
    b.is("y", want);
}
