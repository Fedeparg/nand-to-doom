//! Runs directories of self-checking or random programs on the circuit, in lock-step with the emulator.
//!
//!   riscv-tests DIR [--exclude FILE] [--gate] [--latency N] [--timebase HZ] [--every N] [--max-cycles N]
//!               [--halt] [--tally] [--unsettled] [-v]
//!
//! DIR/list names the ELF files (tests/riscv-tests/build.mk writes it); without a list, every *.elf in DIR
//! is run for the whole budget and only the comparison counts. FILE has lines `NAME REASON`; excluded tests
//! are run too, and one that passes is reported. `--every N` samples every Nth program.
//!
//! NAME.events next to NAME.elf is a script of external events. `--halt`: without a list, a program must also
//! run to its end and halt the machine with success. `--tally` prints which traps were compared, and how often
//! each PLIC source was claimed (at the symbols `claim_*`).
//!
//! A NET frame due in the instant of an interrupt is moved by a tick or so, see `Golden::settle`; how many is
//! printed. `--unsettled` leaves them where the script has them.
use chip_tb::elf::Elf;
use chip_tb::{compile_machine, events, Config, Event, Golden, Status, Tb};
use n2d_hdl::{Design, FastSim, GateSim, Sim};
use std::collections::BTreeMap;
use std::path::Path;
use std::process::exit;
use std::sync::Arc;

const RAM: u32 = 16 << 20;

struct Outcome {
    status: Status,
    detail: String,
    cycles: u64,
    records: u64,
    idle: u64,
    /// NET frames moved by `Golden::settle`: from, to.
    moved: Vec<(u64, u64)>,
    /// Traps by cause and mode entered; PLIC claims by symbol and source.
    traps: BTreeMap<(u32, u8), u64>,
    claims: BTreeMap<(String, u32), u64>,
}

struct Job<'a> {
    image: &'a [u8],
    events: Vec<Event>,
    tohost: bool,
    timebase: u32,
    cycles: u64,
    settle: bool,
}

fn die(m: impl std::fmt::Display) -> ! {
    eprintln!("riscv-tests: {m}");
    exit(2)
}

fn run<S: Sim>(sim: S, j: &Job) -> Result<Outcome, String> {
    let image = j.image;
    let mut tb = Tb::new(sim);
    tb.load_image(image)?;
    if j.tohost && !tb.watch_tohost(image) {
        return Err("no symbol `tohost`".into());
    }
    let fresh = || -> Result<Golden, String> {
        let mut g = Golden::new(RAM, j.timebase);
        g.load(None, Some(image), None)?;
        Ok(g)
    };
    let script = if j.settle { fresh()?.settle(j.events.clone()) } else { j.events.clone() };
    let arrivals = |s: &[Event]| -> Vec<u64> { s.iter().filter(|e| e.kind == events::NET_LEN).map(|e| e.time).collect() };
    let moved = arrivals(&j.events).into_iter().zip(arrivals(&script)).filter(|(a, b)| a != b).collect();
    let mut g = fresh()?;
    g.schedule(&script);
    let claims: BTreeMap<u32, String> = Elf::parse(image).map_or(BTreeMap::new(), |e| {
        e.symbols.iter().filter(|s| s.0.starts_with("claim_")).map(|s| (s.1, s.0.to_string())).collect()
    });
    g.watch = claims.keys().copied().collect();
    tb.follow(g);
    tb.schedule(script);
    let status = tb.run(j.cycles);
    let mut detail = std::mem::take(&mut tb.mismatch);
    if let Some((c, m)) = tb.sim.failures().first() {
        detail = format!("assertion failed in cycle {c}: {m}");
    }
    let cycles = tb.sim.cycle();
    let g = tb.golden().ok_or("no model")?;
    Ok(Outcome {
        status, detail, cycles, moved, records: g.compared, idle: g.idle_ticks(), traps: g.traps.clone(),
        claims: g.watched.iter().map(|(&(pc, src), n)| ((claims[&pc].clone(), src), *n)).collect(),
    })
}

fn main() {
    let (mut dir, mut exclude, mut gate, mut every, mut budget, mut verbose, mut latency) =
        (None, None, false, 1, 2_000_000, false, 0);
    let (mut timebase, mut halt, mut tally, mut settle) = (100_000_000, false, false, true);
    let mut args = std::env::args().skip(1);
    while let Some(a) = args.next() {
        let mut value = || args.next().unwrap_or_else(|| die(format!("{a} needs a value")));
        match a.as_str() {
            "--exclude" => exclude = Some(value()),
            "--gate" => gate = true,
            "--every" => every = value().parse().unwrap_or_else(|_| die("bad number")),
            "--max-cycles" => budget = value().parse().unwrap_or_else(|_| die("bad number")),
            "--latency" => latency = value().parse().unwrap_or_else(|_| die("bad number")),
            "--timebase" => timebase = value().parse().unwrap_or_else(|_| die("bad number")),
            "--halt" => halt = true,
            "--tally" => tally = true,
            "--unsettled" => settle = false,
            "-v" => verbose = true,
            _ if dir.is_none() && !a.starts_with('-') => dir = Some(a),
            _ => die(format!("unexpected argument `{a}`")),
        }
    }
    let dir = dir.unwrap_or_else(|| die("usage: riscv-tests DIR [--exclude FILE] [options]; see the source"));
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

    let design: Arc<Design> = compile_machine(Config { ram_bytes: RAM, timebase_hz: timebase, ram_latency: latency, cache_lines: 16, trace: true })
        .unwrap_or_else(|e| die(e));
    let mut table: BTreeMap<String, [u32; 3]> = BTreeMap::new();
    let (mut notes, mut failures) = (vec![], vec![]);
    let (mut cycles, mut records, mut cut, mut idle, mut moved) = (0, 0, 0, 0, 0);
    let mut traps: BTreeMap<(u32, u8), u64> = BTreeMap::new();
    let mut claims: BTreeMap<(String, u32), u64> = BTreeMap::new();
    for name in names.iter().step_by(every) {
        let image = read(&dir.join(name));
        let script = dir.join(name).with_extension("events");
        let events = if script.exists() {
            events::parse(&String::from_utf8_lossy(&read(&script))).unwrap_or_else(|e| die(format!("{name}: {e}")))
        } else {
            vec![]
        };
        let job = Job { image: &image, events, tohost: checked, timebase, cycles: budget, settle };
        let out = if gate {
            run(GateSim::new(design.clone()), &job)
        } else {
            run(FastSim::new(design.clone()), &job)
        }
        .unwrap_or_else(|e| die(format!("{name}: {e}")));
        cycles += out.cycles;
        records += out.records;
        idle += out.idle;
        moved += out.moved.len();
        out.traps.iter().for_each(|(k, n)| *traps.entry(*k).or_default() += n);
        out.claims.iter().for_each(|(k, n)| *claims.entry(k.clone()).or_default() += n);
        cut += (!checked && out.cycles >= budget) as u32;
        // Random programs have no verdict of their own: agreeing with the emulator (to the end, with --halt) is all.
        let agrees = out.status != Status::Mismatch && out.detail.is_empty();
        let pass = agrees && match out.status {
            Status::ToHost(1) => true,
            Status::HaltOk => !checked,
            _ => !checked && !halt,
        };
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
            println!("{name}  {verdict}  {} cycles, {} records, frames moved {:?}", out.cycles, out.records, out.moved);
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
    if tally {
        println!("idle in WFI: {idle} ticks");
        let t: Vec<String> = traps.iter().map(|((c, p), n)| {
            let int = if c >> 31 != 0 { "i" } else { "" };
            format!("{int}{}>{} {n}", c & 0x7fff_ffff, ["U", "S", "?", "M"][*p as usize & 3])
        }).collect();
        println!("traps, cause>mode: {}", t.join(", "));
        let c: Vec<String> = claims.iter().map(|((name, src), n)| format!("{name}:{src} {n}")).collect();
        println!("PLIC claims, by place and source: {}", c.join(", "));
    }
    if moved > 0 {
        println!("{moved} NET frames moved off the instant of another interrupt, which the emulator cannot reproduce");
    }
    if cut > 0 {
        println!("{cut} programs were still running at the end of the budget: compared only up to there");
    }
    notes.iter().chain(&failures).for_each(|l| println!("{l}"));
    exit((total[1] != 0 || total[0] == 0) as i32)
}
