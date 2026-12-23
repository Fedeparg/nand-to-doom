//! Line-oriented simulation scripts, run on one or more simulators in lock step.
//!
//! ```text
//! reset [n]                 hold rst for n cycles (default 1)
//! poke NAME VALUE           set an input, register or memory word
//! step [n]                  clock edges (default 1)
//! expect NAME VALUE         fail unless equal
//! print NAME                show a value
//! load MEM FILE             fill a memory from a hex file (format of `file("...")`)
//! until NAME VALUE LIMIT    step until equal; fail after LIMIT cycles
//! ```
//! Values are decimal, `0x` or `0b`. `#` starts a comment.

use crate::bits::Bits;
use crate::design::Target;
use crate::sim::{target_width, Sim, Vcd};
use std::io::Write;
use std::path::Path;

pub fn parse_value(s: &str, w: u32) -> Result<Bits, String> {
    let t = s.replace('_', "");
    let (digits, radix) = match (t.strip_prefix("0x"), t.strip_prefix("0b")) {
        (Some(d), _) => (d, 16),
        (_, Some(d)) => (d, 2),
        _ => (&t[..], 10),
    };
    let bad = || format!("bad value `{s}`");
    let v = if radix == 10 {
        Bits::from_u128(w.max(128), digits.parse::<u128>().map_err(|_| bad())?)
    } else {
        let k = if radix == 16 { 4 } else { 1 };
        let mut v = Bits::zero(w.max(digits.len() as u32 * k));
        for (i, c) in digits.chars().rev().enumerate() {
            v.insert(i as u32 * k, &Bits::new(k, c.to_digit(radix).ok_or_else(bad)? as u64));
        }
        v
    };
    if v.width() > w && !v.slice(w, v.width() - w).is_zero() {
        return Err(format!("value `{s}` does not fit in {w} bits"));
    }
    Ok(v.slice(0, w))
}

/// Checks that all simulators show the same outputs.
fn agree(sims: &mut [&mut dyn Sim]) -> Result<(), String> {
    let Some((first, rest)) = sims.split_first_mut() else { return Ok(()) };
    if rest.is_empty() {
        return Ok(());
    }
    let outs: Vec<_> = first.design().outputs().map(|(i, s)| (i, s.name.clone(), s.ty.width())).collect();
    for (sig, name, w) in outs {
        let t = Target::Sig { sig, lo: 0, w };
        let a = first.read(t);
        for s in rest.iter_mut() {
            let b = s.read(t);
            if a != b {
                return Err(format!("simulators disagree on `{name}` at cycle {}: {a} and {b}", first.cycle()));
            }
        }
    }
    Ok(())
}

pub fn step<W: Write>(sims: &mut [&mut dyn Sim], vcd: &mut Option<Vcd<W>>) -> Result<(), String> {
    agree(sims)?;
    if let Some(v) = vcd {
        v.sample(sims[0]).map_err(|e| e.to_string())?;
    }
    sims.iter_mut().for_each(|s| s.step());
    for s in sims.iter() {
        if let Some((c, m)) = s.failures().first() {
            return Err(format!("cycle {c}: {m}"));
        }
    }
    Ok(())
}

pub fn run<W: Write>(text: &str, dir: &Path, sims: &mut [&mut dyn Sim], vcd: &mut Option<Vcd<W>>, out: &mut dyn Write) -> Result<(), String> {
    for (n, line) in text.lines().enumerate() {
        let words: Vec<&str> = line.split('#').next().unwrap_or("").split_whitespace().collect();
        if words.is_empty() {
            continue;
        }
        command(&words, dir, sims, vcd, out).map_err(|e| format!("line {}: {e}", n + 1))?;
    }
    Ok(())
}

fn command<W: Write>(words: &[&str], dir: &Path, sims: &mut [&mut dyn Sim], vcd: &mut Option<Vcd<W>>, out: &mut dyn Write) -> Result<(), String> {
    let find = |sims: &[&mut dyn Sim], name: &str| -> Result<(Target, u32), String> {
        let d = sims[0].design();
        let t = d.lookup(name).ok_or_else(|| format!("no signal named `{name}`"))?;
        Ok((t, target_width(d, t)))
    };
    let count = |i: usize| words.get(i).map_or(Ok(1), |s| s.parse::<u64>().map_err(|_| format!("bad count `{s}`")));
    match *words {
        ["reset", ..] if words.len() <= 2 => {
            let n = count(1)?;
            sims.iter_mut().for_each(|s| s.poke("rst", 1));
            (0..n).try_for_each(|_| step(sims, vcd))?;
            sims.iter_mut().for_each(|s| s.poke("rst", 0));
        }
        ["step", ..] if words.len() <= 2 => (0..count(1)?).try_for_each(|_| step(sims, vcd))?,
        ["poke", name, value] => {
            let (t, w) = find(sims, name)?;
            let v = parse_value(value, w)?;
            sims.iter_mut().for_each(|s| s.write(t, &v));
        }
        ["expect", name, value] => {
            let (t, w) = find(sims, name)?;
            let v = parse_value(value, w)?;
            for s in sims.iter_mut() {
                let x = s.read(t);
                if x != v {
                    return Err(format!("cycle {}: expected {name} = {v}, found {x}", s.cycle()));
                }
            }
        }
        ["print", name] => {
            let (t, _) = find(sims, name)?;
            let x = sims[0].read(t);
            writeln!(out, "{:>8} {name} = {x}", sims[0].cycle()).map_err(|e| e.to_string())?;
        }
        ["load", name, file] => {
            let (t, w) = find(sims, name)?;
            let Target::Mem(mem) = t else { return Err(format!("`{name}` is not a memory")) };
            let depth = sims[0].design().mems[mem as usize].depth;
            let path = dir.join(file);
            let text = std::fs::read_to_string(&path).map_err(|e| format!("{}: {e}", path.display()))?;
            for (a, v) in crate::elab::parse_hex(&text, w, depth)?.iter().enumerate() {
                sims.iter_mut().for_each(|s| s.write(Target::MemWord { mem, addr: a as u64, lo: 0, w }, v));
            }
        }
        ["until", name, value, limit] => {
            let (t, w) = find(sims, name)?;
            let v = parse_value(value, w)?;
            let limit: u64 = limit.parse().map_err(|_| format!("bad limit `{limit}`"))?;
            for _ in 0..limit {
                if sims[0].read(t) == v {
                    return Ok(());
                }
                step(sims, vcd)?;
            }
            if sims[0].read(t) != v {
                return Err(format!("{name} did not reach {v} within {limit} cycles"));
            }
        }
        _ => return Err(format!("unknown or malformed command `{}`", words.join(" "))),
    }
    Ok(())
}
