//! `n2d-chip`: runs programs on the simulated circuit.
use chip_tb::{compile_machine, events, Config, Golden, Status, Tb};
use n2d_hdl::{FastSim, GateSim, Sim, Vcd};
use std::io::Write;
use std::process::exit;
use std::time::Instant;

const USAGE: &str = "\
usage: n2d-chip [options] IMAGE       run an ELF file (or a flat image, loaded at the start of RAM)

  --gate            simulate the NAND netlist instead of the word-level design
  --ram KB          RAM size (default 131072)
  --timebase HZ     TIMEBASE_HZ (default 100000000)
  --latency N       RAM latency in cycles, with caches in front (default 0: none)
  --cache-lines N   lines of 32 bytes per cache (default 128)
  --rom FILE        boot ROM image (default: jump to RAM)
  --disk IMG        disk image (writes are not saved)
  --events SCRIPT   stamped external events (format: crates/chip-tb/src/events.rs)
  --max-cycles N    clock cycle budget (default 20000000)
  --trace FILE      write the execution trace
  --lockstep        compare every retired instruction and trap with the emulator (crates/emu)
  --screenshot OUT  write the last presented frame as PPM
  --tohost          stop when the ELF's `tohost` symbol is written (riscv-tests convention)
  --vcd FILE        waveform of all signals
  --stats           cycles, instructions, speed

IMAGE may be `-` to start from the ROM alone.
Exit status: 0 = halted OK (or tohost = 1); 1 = halted with failure; 2 = usage; 3 = lock-step mismatch;
124 = budget exhausted.";

fn die(m: impl std::fmt::Display) -> ! {
    eprintln!("n2d-chip: {m}");
    exit(2)
}
fn read(p: &str) -> Vec<u8> {
    std::fs::read(p).unwrap_or_else(|e| die(format!("{p}: {e}")))
}
fn create(p: &str) -> std::io::BufWriter<std::fs::File> {
    std::io::BufWriter::new(std::fs::File::create(p).unwrap_or_else(|e| die(format!("{p}: {e}"))))
}

#[derive(Default)]
struct Options {
    gate: bool,
    config: Config,
    rom: Option<String>,
    disk: Option<String>,
    events: Option<String>,
    max_cycles: Option<u64>,
    trace: Option<String>,
    lockstep: bool,
    screenshot: Option<String>,
    tohost: bool,
    vcd: Option<String>,
    stats: bool,
    image: Option<String>,
}

fn main() {
    let mut o = Options::default();
    let mut args = std::env::args().skip(1);
    while let Some(a) = args.next() {
        let mut text = || Some(args.next().unwrap_or_else(|| die(format!("{a} needs an argument"))));
        let num = |t: Option<String>| t.and_then(|t| t.parse::<u64>().ok()).unwrap_or_else(|| die("bad number"));
        match a.as_str() {
            "--gate" => o.gate = true,
            "--ram" => o.config.ram_bytes = (num(text()) * 1024) as u32,
            "--timebase" => o.config.timebase_hz = num(text()) as u32,
            "--latency" => o.config.ram_latency = num(text()) as u32,
            "--cache-lines" => o.config.cache_lines = num(text()) as u32,
            "--rom" => o.rom = text(),
            "--disk" => o.disk = text(),
            "--events" => o.events = text(),
            "--max-cycles" => o.max_cycles = Some(num(text())),
            "--trace" => o.trace = text(),
            "--lockstep" => o.lockstep = true,
            "--screenshot" => o.screenshot = text(),
            "--tohost" => o.tohost = true,
            "--vcd" => o.vcd = text(),
            "--stats" => o.stats = true,
            "-h" | "--help" => return println!("{USAGE}"),
            _ if a.starts_with("--") || o.image.is_some() => die(format!("unexpected argument `{a}`\n{USAGE}")),
            _ => o.image = Some(a),
        }
    }
    let Some(image) = o.image.clone() else { die(USAGE) };
    o.config.trace = o.lockstep || o.trace.is_some();
    let design = compile_machine(o.config).unwrap_or_else(|e| die(e));
    let code = if o.gate { run(GateSim::new(design), &o, &image) } else { run(FastSim::new(design), &o, &image) };
    exit(code)
}

fn run<S: Sim>(sim: S, o: &Options, image: &str) -> i32 {
    let mut tb = Tb::new(sim);
    let rom = o.rom.as_deref().map(read);
    let bytes = (image != "-").then(|| read(image));
    let disk = o.disk.as_deref().map(read);
    let script = o.events.as_ref().map_or(vec![], |p| {
        events::parse(&String::from_utf8_lossy(&read(p))).unwrap_or_else(|e| die(format!("{p}:{e}")))
    });
    if o.lockstep {
        let mut g = Golden::new(o.config.ram_bytes, o.config.timebase_hz);
        g.load(rom.as_deref(), bytes.as_deref(), disk.clone()).unwrap_or_else(|e| die(e));
        g.schedule(&script);
        tb.follow(g);
    }
    if let Some(r) = &rom {
        tb.load(0x1000, r).unwrap_or_else(|e| die(e));
    }
    if let Some(b) = &bytes {
        tb.load_image(b).unwrap_or_else(|e| die(format!("{image}: {e}")));
        if o.tohost && !tb.watch_tohost(b) {
            die(format!("{image}: no symbol `tohost`"));
        }
    }
    if let Some(d) = disk {
        tb.attach_disk(d);
    }
    tb.schedule(script);
    if let Some(p) = &o.vcd {
        let out: Box<dyn Write> = Box::new(create(p));
        tb.vcd = Some(Vcd::new(out, tb.sim.design(), &[]).unwrap_or_else(|e| die(e)));
    }
    let mut trace = o.trace.as_deref().map(create);
    tb.tracing = trace.is_some();

    let start = Instant::now();
    let mut left = o.max_cycles.unwrap_or(20_000_000);
    let mut cycles = 0;
    let status = loop {
        let n = left.min(100_000);
        let before = tb.sim.cycle();
        let s = tb.run(n);
        cycles += tb.sim.cycle() - before;
        left -= n;
        let _ = std::io::stdout().write_all(&std::mem::take(&mut tb.uart));
        let _ = std::io::stdout().flush();
        if let Some(t) = &mut trace {
            for r in tb.records.drain(..) {
                writeln!(t, "{r}").unwrap_or_else(|e| die(e));
            }
        }
        if s != Status::Budget || left == 0 {
            break s;
        }
    };
    let seconds = start.elapsed().as_secs_f64();
    if let Some(v) = tb.vcd.take() {
        v.finish().unwrap_or_else(|e| die(e));
    }
    if let (Some(p), Some(f)) = (&o.screenshot, &tb.frame) {
        let mut out = create(p);
        let rgb: Vec<u8> = f.pixels.chunks_exact(4).flat_map(|c| [c[2], c[1], c[0]]).collect();
        write!(out, "P6\n{} {}\n255\n", f.width, f.height).and_then(|_| out.write_all(&rgb)).unwrap_or_else(|e| die(e));
    }
    for (c, m) in tb.sim.failures() {
        eprintln!("assertion failed in cycle {c}: {m}");
    }
    if o.stats {
        let retired = tb.sim.peek("core.csr.minstret");
        eprintln!(
            "{cycles} cycles, {retired} instructions retired (minstret), mtime {}, CPI {:.3}, {seconds:.2} s, {:.1} kHz",
            tb.mtime(), cycles as f64 / retired.max(1) as f64, cycles as f64 / seconds / 1e3
        );
    }
    if o.stats && o.config.ram_latency > 0 {
        let (reads, misses) = (tb.sim.peek("ram.reads"), tb.sim.peek("ram.misses"));
        eprintln!("caches: {reads} reads, {misses} misses ({:.2} %)", misses as f64 * 100.0 / reads.max(1) as f64);
    }
    if let Some(g) = tb.golden() {
        eprintln!("lock-step: {} records compared", g.compared);
    }
    match status {
        Status::HaltOk | Status::ToHost(1) => 0,
        Status::Budget => {
            eprintln!("n2d-chip: cycle budget exhausted at pc {:08x}", tb.sim.peek("core.pc"));
            124
        }
        Status::Mismatch => {
            eprintln!("n2d-chip: {}", tb.mismatch);
            3
        }
        s => {
            eprintln!("n2d-chip: {s:?}");
            1
        }
    }
}
