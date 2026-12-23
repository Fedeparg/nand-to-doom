//! The elaborated design: a flat word-level netlist without hierarchy, plus the name table.

use crate::bits::Bits;
use crate::ir::{Graph, Node};
use crate::types::Ty;
use std::collections::HashMap;

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum SigKind {
    Wire,
    Reg,
    Input,
    Output,
}

/// A named signal. `node` is its settled value (for registers: the current value).
#[derive(Clone)]
pub struct Signal {
    pub name: String,
    pub ty: Ty,
    pub kind: SigKind,
    pub node: Node,
}

/// A scalar part of an input or register, at most 64 bits wide.
#[derive(Clone, Copy, Debug)]
pub struct Leaf {
    pub sig: u32,
    pub lo: u32,
    pub w: u32,
}

#[derive(Clone, Debug)]
pub struct RegLeaf {
    pub at: Leaf,
    /// Next value when `rst` is 0 (and also when it is 1, if there is no reset value).
    pub next: Node,
    pub reset: Option<Bits>,
}

/// One independently enabled part of a memory write.
#[derive(Clone, Debug)]
pub struct WritePart {
    pub lo: u32,
    pub en: Node,
    pub data: Node,
}

/// Writes to one address; parts apply in order. Suppressed while `rst` is 1.
#[derive(Clone, Debug)]
pub struct WritePort {
    pub addr: Node,
    pub parts: Vec<WritePart>,
}

#[derive(Clone)]
pub struct Memory {
    pub name: String,
    pub ty: Ty,
    pub width: u32,
    pub depth: u64,
    /// Initial contents; missing words are 0.
    pub init: Vec<Bits>,
    pub writes: Vec<WritePort>,
}

#[derive(Clone, Debug)]
pub struct Assertion {
    /// 1 when violated.
    pub fail: Node,
    pub msg: String,
}

#[derive(Clone, Default)]
pub struct Design {
    pub top: String,
    pub g: Graph,
    /// `signals[0]` is `rst` and `inputs[0]` its only leaf.
    pub inputs: Vec<Leaf>,
    pub regs: Vec<RegLeaf>,
    pub mems: Vec<Memory>,
    pub signals: Vec<Signal>,
    pub asserts: Vec<Assertion>,
    pub names: HashMap<String, NameRef>,
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum NameRef {
    Sig(u32),
    Mem(u32),
}

/// A resolved textual name.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Target {
    Sig { sig: u32, lo: u32, w: u32 },
    Mem(u32),
    MemWord { mem: u32, addr: u64, lo: u32, w: u32 },
}

impl Design {
    pub fn outputs(&self) -> impl Iterator<Item = (u32, &Signal)> {
        self.signals.iter().enumerate().filter(|(_, s)| s.kind == SigKind::Output).map(|(i, s)| (i as u32, s))
    }
    /// Resolves names such as `core.d.rd`, `regs[3]` or `core.rf[5]`.
    pub fn lookup(&self, name: &str) -> Option<Target> {
        let mut cut = name.len();
        loop {
            let rest = &name[cut..];
            match self.names.get(&name[..cut]) {
                Some(&NameRef::Sig(sig)) => {
                    if let Some((lo, w)) = self.signals[sig as usize].ty.locate(rest) {
                        return Some(Target::Sig { sig, lo, w });
                    }
                }
                Some(&NameRef::Mem(mem)) => {
                    if rest.is_empty() {
                        return Some(Target::Mem(mem));
                    }
                    let m = &self.mems[mem as usize];
                    let (addr, tail) = rest.strip_prefix('[')?.split_once(']')?;
                    let addr: u64 = addr.parse().ok()?;
                    let (lo, w) = m.ty.locate(tail)?;
                    return (addr < m.depth).then_some(Target::MemWord { mem, addr, lo, w });
                }
                None => {}
            }
            cut = name[..cut].rfind(['.', '['])?;
        }
    }
}
