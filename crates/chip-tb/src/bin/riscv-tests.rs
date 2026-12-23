//! Runs directories of self-checking or random programs on the circuit, in lock-step with the emulator.
//!
//!   riscv-tests DIR [--exclude FILE] [--gate] [--latency N] [--every N] [--max-cycles N] [-v]
//!
//! DIR/list names the ELF files (tests/riscv-tests/build.mk writes it); without a list, every *.elf in DIR
//! is run for the whole budget and only the comparison counts. FILE has lines `NAME REASON`; excluded tests
//! are run too, and one that passes is reported. `--every N` samples every Nth program.
use chip_tb::{compile_machine, Config, Golden, Status, Tb};
use n2d_hdl::{Design, FastSim, GateSim, Sim};
use std::collections::BTreeMap;
use std::path::Path;
use std::process::exit;
use std::sync::Arc;

const RAM: u32 = 16 << 20;
const TIMEBASE: u32 = 100_000_000;

struct Outcome {
    status: Status,
    detail: String,
    cycles: u64,
    records: u64,
}

fn die(m: impl std::fmt::Display) -> ! {
    eprintln!("riscv-tests: {m}");
    exit(2)
}

fn run<S: Sim>(sim: S, image: &[u8], tohost: bool, cycles: u64) -> Result<Outcome, String> {
    let mut tb = Tb::new(sim);
    tb.load_image(image)?;
    if tohost && !tb.watch_tohost(image) {
        return Err("no symbol `tohost`".into());
    }
    let mut g = Golden::new(RAM, TIMEBASE);
    g.load(None, Some(image), None)?;
    tb.follow(g);
    let status = tb.run(cycles);
    let mut detail = std::mem::take(&mut tb.mismatch);
    if let Some((c, m)) = tb.sim.failures().first() {
        detail = format!("assertion failed in cycle {c}: {m}");
    }
    Ok(Outcome { status, detail, cycles: tb.sim.cycle(), records: tb.golden().map_or(0, |g| g.compared) })
}

fn main() {
    let (mut dir, mut exclude, mut gate, mut every, mut budget, mut verbose, mut latency) =
        (None, None, false, 1, 2_000_000, false, 0);
    let mut args = std::env::args().skip(1);
    while let Some(a) = args.next() {
        let mut value = || args.next().unwrap_or_else(|| die(format!("{a} needs a value")));
        match a.as_str() {
            "--exclude" => exclude = Some(value()),
            "--gate" => gate = true,
            "--every" => every = value().parse().unwrap_or_else(|_| die("bad number")),
            "--max-cycles" => budget = value().parse().unwrap_or_else(|_| die("bad number")),
            "--latency" => latency = value().parse().unwrap_or_else(|_| die("bad number")),
            "-v" => verbose = true,
            _ if dir.is_none() && !a.starts_with('-') => dir = Some(a),
            _ => die(format!("unexpected argument `{a}`")),
        }
    }
    let dir = dir.unwrap_or_else(|| die("usage: riscv-tests DIR [--exclude FILE] [--gate] [--every N] [-v]"));
    let dir = Path::new(&dir);
    let read = |p: &Path| std::fs::read(p).unwrap_or_else(|e| die(format!("{}: {e}", p.display())));

    let mut reasons = BTreeMap::new();
    if let Some(f) = exclude {
        for l in String::from_utf8_lossy(&read(Path::new(&f))).lines().filter(|l| !l.starts_with('#')) {
            if let Some((name, why)) = l.split_once(' ') {
                reasons.insert(name.to_string(), why.trim().to_string());
            }
        }
    }
    let checked = dir.join("list").exists();
    let mut names: Vec<String> = if checked {
        String::from_utf8_lossy(&read(&dir.join("list"))).lines().map(String::from).collect()
    } else {
        let d = std::fs::read_dir(dir).unwrap_or_else(|e| die(format!("{}: {e}", dir.display())));
        d.filter_map(|e| e.ok()?.file_name().into_string().ok()).filter(|n| n.ends_with(".elf")).collect()
    };
    if !checked {
        names.sort();
    }

    let design: Arc<Design> = compile_machine(Config { ram_bytes: RAM, timebase_hz: TIMEBASE, ram_latency: latency, cache_lines: 16, trace: true }).unwrap_or_else(|e| die(e));
    let mut table: BTreeMap<String, [u32; 3]> = BTreeMap::new();
    let (mut notes, mut failures) = (vec![], vec![]);
    let (mut cycles, mut records, mut cut) = (0, 0, 0);
    for name in names.iter().step_by(every) {
        let image = read(&dir.join(name));
        let out = if gate {
            run(GateSim::new(design.clone()), &image, checked, budget)
        } else {
            run(FastSim::new(design.clone()), &image, checked, budget)
        }
        .unwrap_or_else(|e| die(format!("{name}: {e}")));
        cycles += out.cycles;
        records += out.records;
        cut += (!checked && out.cycles >= budget) as u32;
        // Random programs have no verdict of their own: agreeing with the emulator is all.
        let agrees = out.status != Status::Mismatch && out.detail.is_empty();
        let pass = agrees && (!checked || matches!(out.status, Status::ToHost(1)));
        let suite = name.match_indices('-').nth(1).map_or(name.as_str(), |(i, _)| &name[..i]);
        let row = if checked { suite } else { "random" };
        let row = table.entry(row.to_string()).or_default();
        let verdict = match (reasons.get(name), pass) {
            (Some(why), false) if agrees => {
                row[2] += 1;
                notes.push(format!("{name}  excluded: {why}"));
                "excluded".to_string()
            }
            (Some(_), true) => {
                row[2] += 1;
                notes.push(format!("{name}  excluded, but passes"));
                "passes though excluded".to_string()
            }
            (_, true) => {
                row[0] += 1;
                "pass".to_string()
            }
            _ => {
                row[1] += 1;
                failures.push(format!("{name}  {:?} {}", out.status, out.detail));
                format!("FAIL {:?}", out.status)
            }
        };
        if verbose {
            println!("{name}  {verdict}  {} cycles, {} records", out.cycles, out.records);
        }
    }

    println!("{:<12} {:>6} {:>6} {:>9}", "suite", "passed", "failed", "excluded");
    let mut total = [0; 3];
    for (row, n) in &table {
        println!("{row:<12} {:>6} {:>6} {:>9}", n[0], n[1], n[2]);
        (0..3).for_each(|i| total[i] += n[i]);
    }
    println!("{:<12} {:>6} {:>6} {:>9}", "total", total[0], total[1], total[2]);
    println!("{cycles} cycles, {records} trace records equal to the emulator's, CPI {:.3}", cycles as f64 / records.max(1) as f64);
    if cut > 0 {
        println!("{cut} programs were still running at the end of the budget: compared only up to there");
    }
    notes.iter().chain(&failures).for_each(|l| println!("{l}"));
    exit((total[1] != 0 || total[0] == 0) as i32)
}
