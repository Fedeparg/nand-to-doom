//! `n2d-chip`: runs programs on the simulated circuit.
use chip_tb::capture::{Capture, Indexed};
use chip_tb::checkpoint::{leaves, save, Reader, Writer};
use chip_tb::{compile_machine, events, Compared, Config, Golden, Memories, Status, Tb};
use n2d_hdl::design::Target;
use n2d_hdl::{FastSim, GateSim, Sim, Vcd};
use std::io::Write;
use std::process::exit;
use std::time::Instant;

const USAGE: &str = "\
usage: n2d-chip [options] IMAGE       run an ELF file (or a flat image, loaded at the start of RAM)

  --gate            simulate the NAND netlist instead of the word-level design
  --equiv           simulate both side by side and compare every register and output in every cycle, and all
                    memories at the end; exit status 124 = the budget was used up without a difference
  --ram KB          RAM size (default 131072)
  --timebase HZ     TIMEBASE_HZ (default 100000000)
  --latency N       RAM latency in cycles, with caches in front (default 0: none)
  --cache-lines N   lines of 32 bytes per cache (default 128)
  --rom FILE        boot ROM image (default: jump to RAM)
  --disk IMG        disk image (writes are not saved)
  --events SCRIPT   stamped external events (format: crates/chip-tb/src/events.rs)
  --max-cycles N    clock cycle budget (default 20000000)
  --max-seconds N   stop after this long, as if the budget were exhausted
  --max-time N      stop when mtime reaches N, as if the budget were exhausted: time does not depend on the design,
                    so two designs can be measured over the same stretch of a program
  --save FILE       when the budget is exhausted, write a checkpoint
  --resume FILE     continue from a checkpoint; all other options as in the run that wrote it
  --trace FILE      write the execution trace
  --lockstep        compare every retired instruction and trap with the emulator (crates/emu), and at the end
                    (before --save, too) all of RAM and the framebuffer
  --screenshot OUT  write the last presented frame as PPM; with --lockstep, also compare it with the emulator's
  --capture FILE    append a picture of the framebuffer to FILE at every multiple of --every clock cycles since reset
                    (format: crates/chip-tb/src/capture.rs)
  --every N         see --capture (default 1000000)
  --indexed P,C     capture another picture: one byte per pixel, in the memory of the running program; P = virtual
                    address of the pointer to it, C = of its 256 colours, both in hexadecimal
  --tohost          stop when the ELF's `tohost` symbol is written (riscv-tests convention)
  --vcd FILE        waveform of all signals
  --stats           cycles, instructions, cycles per instruction (CPI, without idle time), speed
  --activity N      before the run, count for N cycles (after --resume) how often each signal changes

IMAGE may be `-` to start from the ROM alone.
Exit status: 0 = halted OK (or tohost = 1); 1 = halted with failure; 2 = usage; 3 = lock-step mismatch;
4 = an assertion in the design failed, however the run ended otherwise (3 goes first); 124 = budget exhausted.";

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
    equiv: bool,
    config: Config,
    rom: Option<String>,
    disk: Option<String>,
    events: Option<String>,
    max_cycles: Option<u64>,
    max_seconds: Option<u64>,
    max_time: Option<u64>,
    save: Option<String>,
    resume: Option<String>,
    activity: u64,
    trace: Option<String>,
    lockstep: bool,
    screenshot: Option<String>,
    capture: Option<String>,
    every: Option<u64>,
    indexed: Option<Indexed>,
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
            "--equiv" => o.equiv = true,
            "--ram" => o.config.ram_bytes = (num(text()) * 1024) as u32,
            "--timebase" => o.config.timebase_hz = num(text()) as u32,
            "--latency" => o.config.ram_latency = num(text()) as u32,
            "--cache-lines" => o.config.cache_lines = num(text()) as u32,
            "--rom" => o.rom = text(),
            "--disk" => o.disk = text(),
            "--events" => o.events = text(),
            "--max-cycles" => o.max_cycles = Some(num(text())),
            "--max-seconds" => o.max_seconds = Some(num(text())),
            "--max-time" => o.max_time = Some(num(text())),
            "--save" => o.save = text(),
            "--resume" => o.resume = text(),
            "--activity" => o.activity = num(text()),
            "--trace" => o.trace = text(),
            "--lockstep" => o.lockstep = true,
            "--screenshot" => o.screenshot = text(),
            "--capture" => o.capture = text(),
            "--every" => o.every = Some(num(text())),
            "--indexed" => {
                let hex = |s: &str| u32::from_str_radix(s.trim_start_matches("0x"), 16).ok();
                let at = text().and_then(|t| t.split_once(',').and_then(|(p, c)| Some((hex(p)?, hex(c)?))));
                let (pointer, palette) = at.unwrap_or_else(|| die("--indexed needs two addresses"));
                o.indexed = Some(Indexed { pointer, palette });
            }
            "--tohost" => o.tohost = true,
            "--vcd" => o.vcd = text(),
            "--stats" => o.stats = true,
            "-h" | "--help" => return println!("{USAGE}"),
            _ if a.starts_with("--") || o.image.is_some() => die(format!("unexpected argument `{a}`\n{USAGE}")),
            _ => o.image = Some(a),
        }
    }
    let Some(image) = o.image.clone() else { die(USAGE) };
    // With --equiv the retirement port is compared too, and checkpoints of lock-step runs fit.
    o.config.trace = o.lockstep || o.trace.is_some() || o.equiv;
    let design = compile_machine(o.config).unwrap_or_else(|e| die(e));
    let code = if o.equiv {
        equivalent(design, &o, &image)
    } else if o.gate {
        run(GateSim::new(design), &o, &image, |_| "gate level".into())
    } else {
        run(FastSim::new(design), &o, &image, FastSim::profile)
    };
    exit(code)
}

fn run<S: Memories>(sim: S, o: &Options, image: &str, profile: impl Fn(&S) -> String) -> i32 {
    let mut tb = Tb::new(sim);
    let rom = o.rom.as_deref().map(read);
    let bytes = (image != "-").then(|| read(image));
    let disk = o.disk.as_deref().map(read);
    let script = o.events.as_ref().map_or(vec![], |p| {
        events::parse(&String::from_utf8_lossy(&read(p))).unwrap_or_else(|e| die(format!("{p}:{e}")))
    });
    let fresh = || {
        let mut g = Golden::new(o.config.ram_bytes, o.config.timebase_hz);
        g.load(rom.as_deref(), bytes.as_deref(), disk.clone()).unwrap_or_else(|e| die(e));
        g
    };
    if o.lockstep {
        let mut g = fresh();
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
    if let Some(d) = &disk {
        tb.attach_disk(d.clone());
    }
    let script_copy = script.clone();
    tb.schedule(script);
    if let Some(p) = &o.vcd {
        let out: Box<dyn Write> = Box::new(create(p));
        tb.vcd = Some(Vcd::new(out, tb.sim.design(), &[]).unwrap_or_else(|e| die(e)));
    }
    let mut trace = o.trace.as_deref().map(create);
    tb.tracing = trace.is_some();

    if let Some(p) = &o.resume {
        let f = std::fs::File::open(p).unwrap_or_else(|e| die(format!("{p}: {e}")));
        tb.restore(&mut Reader(std::io::BufReader::new(f))).unwrap_or_else(|e| die(format!("{p}: {e}")));
    }
    if o.activity > 0 {
        activity(&mut tb, o.activity);
    }

    let (first_retired, first_time) = (tb.sim.peek("core.csr.minstret"), tb.mtime());
    let mut capture = o.capture.as_ref().map(|p| {
        let f = std::fs::File::options().append(true).create(true).open(p).unwrap_or_else(|e| die(format!("{p}: {e}")));
        Capture::new(std::io::BufWriter::new(f), o.every.unwrap_or(1_000_000), o.indexed)
    });
    let start = Instant::now();
    let mut left = o.max_cycles.unwrap_or(20_000_000);
    let mut cycles = 0;
    let mut status = loop {
        // A clock cycle is at most one tick, so this never runs past the time asked for.
        let ticks = o.max_time.map_or(u64::MAX, |t| t.saturating_sub(tb.mtime()));
        let mut n = left.min(100_000).min(ticks);
        if let Some(c) = &mut capture {
            picture(c, &mut tb, start);
            n = n.min(c.due(tb.cycles() + 1) + 1);
        }
        let before = tb.sim.cycle();
        let s = tb.run(n);
        cycles += tb.sim.cycle() - before;
        left -= n;
        let _ = std::io::stdout().write_all(&std::mem::take(&mut tb.uart));
        let _ = std::io::stdout().flush();
        write_trace(&mut trace, &mut tb.records);
        let late = o.max_seconds.is_some_and(|m| start.elapsed().as_secs() >= m);
        if s != Status::Budget || left == 0 || ticks == 0 || late {
            break s;
        }
    };
    let seconds = start.elapsed().as_secs_f64();
    // The run after the checkpoint starts later than this cycle, because of the comparison of the memories.
    let ended = tb.cycles();
    if let Some(c) = &mut capture {
        picture(c, &mut tb, start);
    }
    if let Some(v) = tb.vcd.take() {
        v.finish().unwrap_or_else(|e| die(e));
    }
    if o.stats {
        let retired = tb.sim.peek("core.csr.minstret").wrapping_sub(first_retired);
        // Every tick that is not an instruction is a clock cycle asleep in WFI, which says nothing about the core.
        let time = tb.mtime();
        let idle = (time - first_time).saturating_sub(retired);
        eprintln!(
            "{cycles} cycles, {retired} instructions retired (minstret), mtime {first_time} to {time}, CPI {:.3} without {idle} cycles idle in WFI, {seconds:.2} s, {:.1} kHz",
            cycles.saturating_sub(idle) as f64 / retired.max(1) as f64, cycles as f64 / seconds / 1e3
        );
    }
    if o.stats {
        eprintln!("{}", profile(&tb.sim));
    }
    if o.stats && o.config.ram_latency > 0 {
        let (reads, misses) = (tb.sim.peek("ram.reads"), tb.sim.peek("ram.misses"));
        eprintln!("caches: {reads} reads, {misses} misses ({:.2} %)", misses as f64 * 100.0 / reads.max(1) as f64);
    }
    if o.lockstep && status != Status::Mismatch {
        match tb.compare_memories() {
            Compared::Equal => eprintln!("RAM and framebuffer equal to the emulator's"),
            Compared::Different => status = Status::Mismatch,
            Compared::NotReached => {
                tb.mismatch = "RAM and framebuffer NOT compared: the circuit did not catch up with the emulator".into();
                status = Status::Mismatch;
            }
        }
        // The circuit may have run on a little.
        let _ = std::io::stdout().write_all(&std::mem::take(&mut tb.uart));
        write_trace(&mut trace, &mut tb.records);
    }
    if capture.as_ref().is_some_and(|c| ended + c.due(ended + 1) + 1 < tb.cycles()) {
        eprintln!("--capture: a picture is missing, it was due while the circuit caught up with the emulator");
    }
    let broken = assertions(&tb.sim);
    if let (Status::Budget, Some(p)) = (status, &o.save) {
        // Never leave half a checkpoint under the final name.
        let tmp = format!("{p}.tmp");
        let mut w = Writer(create(&tmp));
        let done = tb.save(&mut w).and_then(|_| w.0.flush()).and_then(|_| std::fs::rename(&tmp, p));
        done.unwrap_or_else(|e| die(format!("{p}: {e}")));
    }
    let shot = tb.frame.take();
    if let (Some(p), Some(f)) = (&o.screenshot, &shot) {
        let mut out = create(p);
        let rgb: Vec<u8> = f.pixels.chunks_exact(4).flat_map(|c| [c[2], c[1], c[0]]).collect();
        write!(out, "P6\n{} {}\n255\n", f.width, f.height).and_then(|_| out.write_all(&rgb)).unwrap_or_else(|e| die(e));
    }
    let mut frame_differs = false;
    if let (Some(_), Some(f), n, Some(g)) = (&o.screenshot, &shot, tb.frames, tb.golden_mut()) {
        // The model is a little ahead of the circuit, so a second one runs up to the same frame.
        let mut again = fresh();
        again.schedule(&script_copy);
        let same = again.frame(n).is_some_and(|e| e == (&f.pixels[..], f.width, f.height));
        eprintln!("frame {n}, {}x{}: {} the emulator's ({} records compared)", f.width, f.height,
            if same { "equal to" } else { "DIFFERENT from" }, g.compared);
        frame_differs = !same;
    }
    if let Some(g) = tb.golden() {
        eprintln!("lock-step: {} records compared", g.compared);
    }
    if frame_differs {
        return 3;
    }
    let code = match status {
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
    };
    if broken && code != 3 { 4 } else { code }
}

/// Takes a picture if one is due in this cycle.
fn picture<S: Memories, W: Write>(c: &mut Capture<W>, tb: &mut Tb<S>, start: Instant) {
    if c.due(tb.cycles()) == 0 {
        let r = c.take(tb, start.elapsed().as_secs_f64()).and_then(|_| c.out.flush());
        r.unwrap_or_else(|e| die(format!("--capture: {e}")));
    }
}

fn write_trace(to: &mut Option<impl Write>, records: &mut Vec<n2d_cosim::TraceRecord>) {
    if let Some(t) = to {
        for r in records.drain(..) {
            writeln!(t, "{r}").unwrap_or_else(|e| die(e));
        }
    }
}

/// Prints the violated assertions; true if there are any.
fn assertions(sim: &impl Sim) -> bool {
    for (c, m) in sim.failures() {
        eprintln!("assertion failed in cycle {c}: {m}");
    }
    !sim.failures().is_empty()
}

/// The same run on both simulators.
fn equivalent(design: std::sync::Arc<n2d_hdl::Design>, o: &Options, image: &str) -> i32 {
    fn start<S: Sim>(sim: S, o: &Options, image: &str) -> Tb<S> {
        let mut tb = Tb::new(sim);
        if let Some(r) = &o.rom {
            tb.load(0x1000, &read(r)).unwrap_or_else(|e| die(e));
        }
        if image != "-" {
            tb.load_image(&read(image)).unwrap_or_else(|e| die(e));
        }
        if let Some(d) = &o.disk {
            tb.attach_disk(read(d));
        }
        if let Some(p) = &o.events {
            tb.schedule(events::parse(&String::from_utf8_lossy(&read(p))).unwrap_or_else(|e| die(e)));
        }
        if let Some(p) = &o.resume {
            let f = std::fs::File::open(p).unwrap_or_else(|e| die(format!("{p}: {e}")));
            tb.restore(&mut Reader(std::io::BufReader::new(f))).unwrap_or_else(|e| die(format!("{p}: {e}")));
        }
        tb
    }
    let mut fast = start(FastSim::new(design.clone()), o, image);
    let mut gate = start(GateSim::new(design.clone()), o, image);
    let mut state = leaves(&design);
    state.extend(design.outputs().map(|(sig, s)| Target::Sig { sig, lo: 0, w: s.ty.width() }));
    let (budget, clock) = (o.max_cycles.unwrap_or(20_000), Instant::now());
    let mut cycles = 0;
    let first = fast.mtime();
    let mut status = Status::Budget;
    while cycles < budget && status == Status::Budget && !o.max_seconds.is_some_and(|m| clock.elapsed().as_secs() >= m) {
        status = fast.run(1);
        let other = gate.run(1);
        cycles += 1;
        if status != other {
            eprintln!("cycle {cycles}: {status:?} on fast, {other:?} on gate");
            return 3;
        }
        for &t in &state {
            let (a, b) = (fast.sim.read(t), gate.sim.read(t));
            if a != b {
                let Target::Sig { sig, lo, .. } = t else { continue };
                eprintln!("cycle {cycles}: `{}` bit {lo}: {a} on fast, {b} on gate", design.signals[sig as usize].name);
                return 3;
            }
        }
    }
    let dump = |b: &mut Vec<u8>, r: std::io::Result<()>| r.map(|_| std::mem::take(b)).unwrap_or_else(|e| die(e));
    let mut buf = Writer(vec![]);
    let r = save(&mut fast.sim, &mut buf);
    let a = dump(&mut buf.0, r);
    let r = save(&mut gate.sim, &mut buf);
    let b = dump(&mut buf.0, r);
    if a != b || fast.uart != gate.uart || fast.disk != gate.disk {
        eprintln!("after {cycles} cycles: different memories, output or disk");
        return 3;
    }
    eprintln!("equal for {cycles} cycles (mtime {first} to {}), {} registers and outputs, {:.1} s: {status:?}",
        fast.mtime(), state.len(), clock.elapsed().as_secs_f64());
    if fast.sim.failures() != gate.sim.failures() {
        eprintln!("the simulators disagree about assertions; on fast:");
        assertions(&fast.sim);
        return 3;
    }
    if assertions(&fast.sim) {
        return 4;
    }
    match status {
        Status::HaltOk => 0,
        Status::Budget => 124,
        _ => 1,
    }
}

/// Which signals change, and how often. Speed of the fast simulator follows activity.
fn activity<S: Sim>(tb: &mut Tb<S>, cycles: u64) {
    let names: Vec<String> = tb.sim.design().signals.iter().map(|s| s.name.clone()).collect();
    let at: Vec<_> = names.iter().map(|n| tb.sim.handle(n).target).collect();
    let mut last: Vec<_> = at.iter().map(|&t| tb.sim.read(t)).collect();
    let mut changes = vec![0u64; at.len()];
    for _ in 0..cycles {
        if tb.run(1) != Status::Budget {
            break;
        }
        for (i, &t) in at.iter().enumerate() {
            let v = tb.sim.read(t);
            changes[i] += (v != last[i]) as u64;
            last[i] = v;
        }
    }
    let mut order: Vec<usize> = (0..at.len()).filter(|&i| changes[i] > 0).collect();
    order.sort_by_key(|&i| std::cmp::Reverse(changes[i]));
    for i in order {
        eprintln!("{:6.3} {}", changes[i] as f64 / cycles as f64, names[i]);
    }
}
