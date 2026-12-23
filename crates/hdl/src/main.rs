//! Command-line front end.

use n2d_hdl::ast::TopItem;
use n2d_hdl::equiv::{equiv, Options};
use n2d_hdl::parser::Program;
use n2d_hdl::prove::prove;
use n2d_hdl::{elaborate, gates, rng::Rng, script, Design, FastSim, GateSim, Sim, Vcd};
use std::fs::File;
use std::io::BufWriter;
use std::path::{Path, PathBuf};
use std::process::ExitCode;
use std::rc::Rc;
use std::sync::Arc;
use std::time::Instant;

const USAGE: &str = "\
usage: nhdl <command> FILE... [options]

  check   parse and elaborate; without --top, every module whose parameters all have defaults
  elab    write the flat NAND/DFF/macro netlist              [-o FILE]
  stats   print gate, flip-flop and memory counts
  sim     simulate                [--engine fast|gate] [--script FILE] [--cycles N] [--vcd FILE] [--dump PREFIX]...
  equiv   prove that both simulators agree, then simulate [--no-prove] [--no-sim] [--conflicts N]
          [--cycles N] [--lanes N] [--seed N] [--script FILE] [--no-scramble]
  bench   measure the speed of both simulators under random input [--cycles N] [--script FILE to run first]

common options: --top MODULE, -P NAME=INTEGER (parameter of the top module)
script commands: reset poke step expect print load until (see docs/hdl/TOOLS.md)";

#[derive(Default)]
struct Args {
    files: Vec<PathBuf>,
    top: Option<String>,
    params: Vec<(String, i128)>,
    engine: Option<String>,
    script: Option<PathBuf>,
    cycles: Option<u64>,
    lanes: Option<usize>,
    seed: Option<u64>,
    vcd: Option<PathBuf>,
    dump: Vec<String>,
    out: Option<PathBuf>,
    no_scramble: bool,
    no_prove: bool,
    no_sim: bool,
    conflicts: Option<u64>,
}

fn parse_args(mut it: impl Iterator<Item = String>) -> Result<Args, String> {
    let mut a = Args::default();
    while let Some(x) = it.next() {
        let mut val = || it.next().ok_or(format!("{x} needs a value"));
        fn num<T: std::str::FromStr>(s: String) -> Result<T, String> {
            s.replace('_', "").parse().map_err(|_| format!("bad number `{s}`"))
        }
        match x.as_str() {
            "--top" => a.top = Some(val()?),
            "-P" => {
                let v = val()?;
                let (n, v) = v.split_once('=').ok_or("-P needs NAME=INTEGER")?;
                a.params.push((n.into(), num(v.into())?));
            }
            "--engine" => a.engine = Some(val()?),
            "--script" => a.script = Some(val()?.into()),
            "--cycles" => a.cycles = Some(num(val()?)?),
            "--lanes" => a.lanes = Some(num(val()?)?),
            "--seed" => a.seed = Some(num(val()?)?),
            "--vcd" => a.vcd = Some(val()?.into()),
            "--dump" => a.dump.push(val()?),
            "-o" => a.out = Some(val()?.into()),
            "--no-scramble" => a.no_scramble = true,
            "--no-prove" => a.no_prove = true,
            "--no-sim" => a.no_sim = true,
            "--conflicts" => a.conflicts = Some(num(val()?)?),
            _ if x.starts_with('-') => return Err(format!("unknown option `{x}`")),
            _ => a.files.push(x.into()),
        }
    }
    if a.files.is_empty() {
        return Err("no source files given".into());
    }
    Ok(a)
}

fn main() -> ExitCode {
    // Deeply nested expressions recurse; a large stack costs nothing until used.
    let t = std::thread::Builder::new().stack_size(256 << 20).spawn(run);
    match t.map(|t| t.join()) {
        Ok(Ok(Ok(()))) => ExitCode::SUCCESS,
        Ok(Ok(Err(e))) => {
            eprintln!("{}", e.trim_end());
            ExitCode::FAILURE
        }
        _ => ExitCode::FAILURE,
    }
}

fn run() -> Result<(), String> {
    let mut argv = std::env::args().skip(1);
    let cmd = argv.next().ok_or(USAGE)?;
    if matches!(cmd.as_str(), "help" | "--help" | "-h") {
        println!("{USAGE}");
        return Ok(());
    }
    if !["check", "elab", "stats", "sim", "equiv", "bench"].contains(&cmd.as_str()) {
        return Err(format!("unknown command `{cmd}`\n{USAGE}"));
    }
    let a = parse_args(argv)?;
    let prog = Rc::new(Program::load(&a.files)?);
    if cmd == "check" {
        return check(&prog, &a);
    }
    let d = Arc::new(build(&prog, &a)?);
    match cmd.as_str() {
        "elab" => {
            let text = gates::lower(&d).dump(&d);
            match &a.out {
                Some(p) => std::fs::write(p, text).map_err(|e| format!("{}: {e}", p.display())),
                None => {
                    print!("{text}");
                    Ok(())
                }
            }
        }
        "stats" => {
            print!("{}", gates::lower(&d).stats(&d));
            Ok(())
        }
        "sim" => sim(d, &a),
        "equiv" => {
            if let Some(p) = &a.script {
                let (mut g, mut f) = (GateSim::new(d.clone()), FastSim::new(d.clone()));
                run_script(p, &mut [&mut g, &mut f], &mut None)?;
                println!("equiv: script {} agrees on both simulators ({} cycles)", p.display(), g.cycle());
            }
            let o = Options {
                cycles: a.cycles.unwrap_or(1000),
                lanes: a.lanes.unwrap_or(8),
                seed: a.seed.unwrap_or(1),
                scramble: !a.no_scramble,
            };
            equivalence(d, o, &a)?;
            Ok(())
        }
        _ => bench(d, &a),
    }
}

/// Says exactly what has been established, and by which means.
fn equivalence(d: Arc<Design>, o: Options, a: &Args) -> Result<(), String> {
    if o.cycles == 0 {
        return Err("equiv: zero cycles would compare nothing; use --no-sim to have the proof only".into());
    }
    if a.no_prove && a.no_sim {
        return Err("equiv: --no-prove and --no-sim leave nothing to compare".into());
    }
    let mut open = vec![];
    if a.no_prove {
        println!("equiv: {}: no proof attempted", d.top);
    } else {
        let p = prove(&d, a.conflicts.unwrap_or(50_000))?;
        println!(
            "equiv: {}: {} of {} bits proven equal on the netlist and the fast simulator's program, for every state and input ({} nodes, {} SAT calls)",
            d.top, p.proved, p.points, p.effort.0, p.effort.1
        );
        open = p.unknown;
        let blocks = FastSim::new(d.clone()).check_code(200, &mut Rng::new(o.seed)).map_err(|e| format!("`{}`: {e}", d.top))?;
        println!("equiv: {}: machine code of {blocks} blocks agrees with that program on 200 random inputs each", d.top);
    }
    let mut tested = String::from("not simulated");
    if a.no_sim {
        println!("equiv: {}: not simulated", d.top);
    } else {
        let r = equiv(&d, o)?;
        tested = format!("{} cycles x {} stimuli", r.cycles, r.lanes);
        println!(
            "equiv: {}: no difference in {} cycles x {} stimuli (random); {} gates, {} of them seen at both 0 and 1, {} flip-flops",
            d.top, r.cycles, r.lanes, r.gates, r.exercised, r.flops
        );
    }
    if !open.is_empty() {
        let more = if open.len() > 10 { ", ..." } else { "" };
        return Err(format!("equiv: {}: UNKNOWN: {} bits neither proven equal nor shown to differ: {}{more}", d.top, open.len(), open[..open.len().min(10)].join(", ")));
    }
    // "ok" is reserved for a complete proof; `tests/suites` counts these lines.
    if !a.no_prove {
        println!("equiv: {} ok: proven for every state and input; {tested}", d.top);
    }
    Ok(())
}

fn modules(p: &Program) -> Vec<(String, bool)> {
    let f = |i: &TopItem| match i {
        TopItem::Module(m) => Some((m.name.s.to_string(), m.params.iter().all(|p| p.default.is_some()))),
        _ => None,
    };
    p.items.iter().filter_map(f).collect()
}

fn build(prog: &Rc<Program>, a: &Args) -> Result<Design, String> {
    let top = match &a.top {
        Some(t) => t.clone(),
        None => match &modules(prog)[..] {
            [(m, _)] => m.clone(),
            ms => return Err(format!("choose a top module with --top; there are: {}", ms.iter().map(|m| &*m.0).collect::<Vec<_>>().join(", "))),
        },
    };
    let c = elaborate(prog, &top, &a.params)?;
    eprint!("{}", c.warnings);
    Ok(c.design)
}

fn check(prog: &Rc<Program>, a: &Args) -> Result<(), String> {
    if !prog.errors.is_empty() || a.top.is_some() {
        build(prog, a)?;
        println!("ok");
        return Ok(());
    }
    let (mut failed, mut ok) = (0, 0);
    let mut seen = std::collections::HashSet::new();
    for (m, complete) in modules(prog) {
        if !complete {
            println!("skipped {m}: it has parameters without defaults");
            continue;
        }
        match elaborate(prog, &m, &[]) {
            Ok(c) => {
                ok += 1;
                if seen.insert(c.warnings.clone()) {
                    eprint!("{}", c.warnings);
                }
            }
            Err(e) => {
                failed += 1;
                if seen.insert(e.clone()) {
                    eprint!("{e}");
                }
            }
        }
    }
    if failed > 0 {
        return Err(format!("{failed} module(s) failed, {ok} ok"));
    }
    println!("ok: {ok} module(s)");
    Ok(())
}

type VcdFile = Option<Vcd<BufWriter<File>>>;

fn run_script(p: &Path, sims: &mut [&mut dyn Sim], vcd: &mut VcdFile) -> Result<(), String> {
    let text = std::fs::read_to_string(p).map_err(|e| format!("{}: {e}", p.display()))?;
    let dir = p.parent().unwrap_or(Path::new(""));
    script::run(&text, dir, sims, vcd, &mut std::io::stdout()).map_err(|e| format!("{}: {e}", p.display()))
}

fn sim(d: Arc<Design>, a: &Args) -> Result<(), String> {
    let mut s: Box<dyn Sim> = match a.engine.as_deref() {
        None | Some("fast") => Box::new(FastSim::new(d.clone())),
        Some("interpreter") => Box::new(FastSim::interpreted(d.clone())),
        Some("gate") => Box::new(GateSim::new(d.clone())),
        Some(e) => return Err(format!("unknown engine `{e}` (fast, interpreter or gate)")),
    };
    let mut vcd: VcdFile = None;
    if let Some(p) = &a.vcd {
        let f = File::create(p).map_err(|e| format!("{}: {e}", p.display()))?;
        vcd = Some(Vcd::new(BufWriter::new(f), &d, &a.dump).map_err(|e| e.to_string())?);
    }
    let mut r = Ok(());
    if let Some(p) = &a.script {
        r = run_script(p, &mut [&mut *s], &mut vcd);
    } else {
        s.reset(1);
    }
    for _ in 0..a.cycles.unwrap_or(0) {
        r = r.and_then(|_| script::step(&mut [&mut *s], &mut vcd));
    }
    if let Some(v) = vcd {
        v.finish().map_err(|e| e.to_string())?;
    }
    r?;
    println!("after {} cycles:", s.cycle());
    let outs: Vec<String> = d.outputs().map(|(_, s)| s.name.clone()).collect();
    for (o, (_, sig)) in outs.iter().zip(d.outputs()) {
        let v = s.peek_bits(o);
        println!("  {o} = {}", sig.ty.show(&v));
    }
    Ok(())
}

fn bench(d: Arc<Design>, a: &Args) -> Result<(), String> {
    let n = a.cycles.unwrap_or(200_000);
    let net = gates::lower(&d);
    println!("{}: {} gates, {} flip-flops", d.top, net.gate_count(), net.dffs.len());
    let run = |s: &mut dyn Sim, n: u64| -> Result<f64, String> {
        let mut r = Rng::new(a.seed.unwrap_or(1));
        let ins: Vec<_> = d.inputs[1..].iter().filter(|i| i.lo == 0).map(|i| (s.handle(&d.signals[i.sig as usize].name), i.w)).collect();
        s.reset(2);
        if let Some(p) = &a.script {
            run_script(p, &mut [&mut *s], &mut None)?;
        }
        let t = Instant::now();
        for _ in 0..n {
            for &(h, w) in &ins {
                s.set(h, r.next() & n2d_hdl::bits::mask(w));
            }
            s.step();
        }
        Ok(n as f64 / t.elapsed().as_secs_f64())
    };
    for (name, mut f) in [("fast", FastSim::new(d.clone())), ("fast, interpreted", FastSim::interpreted(d.clone()))] {
        let hz = run(&mut f, n)?;
        println!("{name}: {:.0} kHz; {}", hz / 1e3, f.profile());
    }
    let mut g = GateSim::new(d.clone());
    println!("gate: {:.2} kHz", run(&mut g, (n / 100).max(100))? / 1e3);
    Ok(())
}
