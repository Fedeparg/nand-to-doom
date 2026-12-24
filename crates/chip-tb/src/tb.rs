//! The pins of module `Machine` and what is connected to them.
use crate::checkpoint::{self, Reader, Writer};
use crate::elf::Elf;
use crate::events::Event;
use crate::lockstep::Golden;
use n2d_cosim::TraceRecord;
use n2d_hdl::design::Target;
use n2d_hdl::sim::SparseMem;
use n2d_hdl::{Design, FastSim, GateSim, Handle, Sim, Vcd};
use std::collections::VecDeque;
use std::io::{self, Read, Write};
use std::sync::Arc;

/// Parameters of module `Machine`.
#[derive(Clone, Copy, Debug)]
pub struct Config {
    pub ram_bytes: u32,
    pub timebase_hz: u32,
    /// RAM latency in clock cycles; above 0 the caches are built in.
    pub ram_latency: u32,
    /// Lines (of 32 bytes) in each cache.
    pub cache_lines: u32,
    /// Build the retirement port; needed for traces and lock-step.
    pub trace: bool,
}
impl Default for Config {
    fn default() -> Self {
        Config { ram_bytes: 128 << 20, timebase_hz: 100_000_000, ram_latency: 0, cache_lines: 128, trace: true }
    }
}

/// Elaborates the whole machine.
pub fn compile_machine(c: Config) -> Result<Arc<Design>, String> {
    let params = [
        ("RAM_SIZE", c.ram_bytes as i128),
        ("TIMEBASE_HZ", c.timebase_hz as i128),
        ("RAM_LATENCY", c.ram_latency as i128),
        ("CACHE_LINES", c.cache_lines as i128),
        ("TRACE", c.trace as i128),
    ];
    crate::compile("machine.nhdl", "Machine", &params)
}

const ROM_BASE: u32 = 0x1000;
const FB_BASE: u32 = 0x5000_0000;
const RAM_BASE: u32 = 0x8000_0000;
const SECTOR: usize = 512;
/// SYSINFO.RTC in deterministic mode.
const RTC: u64 = 0x6500_0000;

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Status {
    /// The cycle budget ran out.
    Budget,
    HaltOk,
    HaltFail(u16),
    Reset,
    /// `tohost` was written with this value (riscv-tests convention: 1 = pass).
    ToHost(u32),
    /// The trace departed from the golden model's; see `Tb::mismatch`.
    Mismatch,
}

/// Simulators that show whole memories; reading 128 MiB through `Sim` would take seconds.
pub trait Memories: Sim {
    /// None if the simulator does not keep this one (index as in `Design::mems`) as a memory.
    fn memory(&self, mem: u32) -> Option<&SparseMem>;
}
impl Memories for FastSim {
    fn memory(&self, mem: u32) -> Option<&SparseMem> {
        Some(self.mem(mem))
    }
}
impl Memories for GateSim {
    fn memory(&self, mem: u32) -> Option<&SparseMem> {
        self.macro_mem(mem, 0)
    }
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Compared {
    Equal,
    /// See `Tb::mismatch`.
    Different,
    /// The circuit did not catch up with the emulator in reasonable time (it sleeps in WFI, for example).
    NotReached,
}

macro_rules! pins {
    ($($field:ident = $name:literal,)*) => {
        #[derive(Clone, Copy)]
        struct Pins { $($field: Handle,)* }
        impl Pins {
            fn new(s: &dyn Sim) -> Pins { Pins { $($field: s.handle($name),)* } }
        }
    };
}
pins! {
    attention = "attention", mtime = "mtime",
    ev_valid = "ev_valid", ev_time = "ev_time", ev_kind = "ev_kind", ev_data = "ev_data", ev_ready = "ev_ready",
    halted = "halted", halt_status = "halt_status", halt_code = "halt_code",
    tx_valid = "uart_tx_valid", tx_data = "uart_tx_data",
    disk_req = "disk.req", disk_write = "disk.write", disk_flush = "disk.flush", disk_sector = "disk.sector",
    disk_index = "disk.index", disk_wdata = "disk.wdata", disk_ack = "disk.ack", disk_rdata = "disk.rdata",
    disk_capacity = "disk.capacity",
    fb_present = "fb_present", fb_width = "fb_width", fb_height = "fb_height",
    audio_valid = "audio_valid", audio_frame = "audio_frame",
    net_valid = "net_tx_valid", net_first = "net_tx_first", net_len = "net_tx_len", net_data = "net_tx_data",
    rtc = "rtc",
    t_valid = "trace.valid", t_trap = "trace.trap", t_prv = "trace.prv", t_pc = "trace.pc", t_insn = "trace.insn",
    t_rd = "trace.rd", t_rd_val = "trace.rd_val", t_st_size = "trace.st_size", t_st_addr = "trace.st_addr",
    t_st_val = "trace.st_val", t_cause = "trace.cause", t_tval = "trace.tval",
}

pub struct Frame {
    pub width: u32,
    pub height: u32,
    /// Little-endian 0x00RRGGBB words.
    pub pixels: Vec<u8>,
}

pub struct Tb<S: Sim> {
    pub sim: S,
    p: Pins,
    events: VecDeque<Event>,
    taken: u64,
    offered: bool,
    acked: bool,
    /// Clock cycles before the checkpoint this run started from.
    earlier: u64,
    pub uart: Vec<u8>,
    pub disk: Vec<u8>,
    /// Completed flush commands.
    pub flushes: u32,
    pub frame: Option<Frame>,
    pub frames: u32,
    pub audio: Vec<u32>,
    pub net_tx: Vec<Vec<u8>>,
    net_left: usize,
    /// Record the trace into `records`.
    pub tracing: bool,
    pub records: Vec<TraceRecord>,
    /// Compare every record with this model as it is produced.
    golden: Option<Golden>,
    pub mismatch: String,
    /// Word index in RAM of `tohost`.
    tohost: Option<u64>,
    pub vcd: Option<Vcd<Box<dyn std::io::Write>>>,
}

impl<S: Sim> Tb<S> {
    /// Takes a fresh simulation of `Machine` and resets it.
    pub fn new(sim: S) -> Tb<S> {
        let p = Pins::new(&sim);
        let mut tb = Tb {
            sim, p, events: VecDeque::new(), taken: 0, offered: false, acked: false, earlier: 0, uart: vec![], disk: vec![], flushes: 0,
            frame: None, frames: 0, audio: vec![], net_tx: vec![], net_left: 0, tracing: false, records: vec![],
            golden: None, mismatch: String::new(),
            tohost: None, vcd: None,
        };
        tb.sim.set(p.rtc, RTC);
        tb.sim.reset(2);
        tb
    }

    /// Copies bytes to a physical address in RAM, ROM or the framebuffer.
    pub fn load(&mut self, addr: u32, data: &[u8]) -> Result<(), String> {
        let (mem, base) = match addr {
            0x1000..=0x10fff => ("rom.words", ROM_BASE),
            0x5000_0000..=0x503f_ffff => ("fbmem.words", FB_BASE),
            RAM_BASE.. => ("ram.words", RAM_BASE),
            _ => return Err(format!("{addr:#x} is not memory")),
        };
        if data.is_empty() {
            return Ok(());
        }
        let off = (addr - base) as u64;
        let words = self.sim.design().lookup(mem).map(|t| match t {
            Target::Mem(m) => self.sim.design().mems[m as usize].depth,
            _ => 0,
        });
        if off + data.len() as u64 > words.unwrap_or(0) * 4 {
            return Err(format!("{} bytes at {addr:#x} do not fit", data.len()));
        }
        self.sim.mem_load(mem, off, data);
        Ok(())
    }

    /// Loads an ELF file at its physical addresses, or anything else as a flat image at the start of RAM.
    /// Memory starts zeroed, so .bss needs no work.
    pub fn load_image(&mut self, image: &[u8]) -> Result<(), String> {
        if !Elf::is_elf(image) {
            return self.load(RAM_BASE, image);
        }
        let elf = Elf::parse(image).ok_or("not a valid RV32 ELF file")?;
        for s in &elf.segments {
            self.load(s.paddr, s.data)?;
        }
        Ok(())
    }

    /// Stop when the word at the ELF symbol `tohost` becomes non-zero.
    pub fn watch_tohost(&mut self, image: &[u8]) -> bool {
        self.tohost = Elf::parse(image).and_then(|e| e.symbol("tohost")).map(|a| (a - RAM_BASE) as u64 / 4);
        self.tohost.is_some()
    }

    pub fn attach_disk(&mut self, image: Vec<u8>) {
        self.sim.set(self.p.disk_capacity, (image.len() / SECTOR) as u64);
        self.disk = image;
    }

    /// Adds events; they must not be earlier than those already queued.
    pub fn schedule(&mut self, events: impl IntoIterator<Item = Event>) {
        self.events.extend(events);
        self.offer();
    }

    fn offer(&mut self) {
        if let Some(&e) = self.events.front() {
            self.sim.set(self.p.ev_time, e.time);
            self.sim.set(self.p.ev_kind, e.kind as u64);
            self.sim.set(self.p.ev_data, e.data as u64);
        }
        if self.offered == self.events.is_empty() {
            self.offered = !self.offered;
            self.sim.set(self.p.ev_valid, self.offered as u64);
        }
    }

    pub fn mtime(&mut self) -> u64 {
        self.sim.get(self.p.mtime)
    }
    /// Clock cycles since reset, those before a checkpoint included.
    pub fn cycles(&self) -> u64 {
        self.earlier + self.sim.cycle()
    }
    pub fn uart_text(&self) -> String {
        String::from_utf8_lossy(&self.uart).into_owned()
    }

    /// Runs until the machine halts or `cycles` clock cycles have passed.
    pub fn run(&mut self, cycles: u64) -> Status {
        for i in 0..cycles {
            if (self.tracing || self.golden.is_some()) && !self.record() {
                return Status::Mismatch;
            }
            let took_event = self.sim.get(self.p.attention) != 0 && {
                if let Some(s) = self.serve() {
                    // The trace port is one cycle late: the store that halted the machine is still to come.
                    self.sim.step();
                    let agrees = !(self.tracing || self.golden.is_some()) || self.record();
                    return if agrees { s } else { Status::Mismatch };
                }
                self.sim.get(self.p.ev_ready) != 0
            };
            if let Some(mut v) = self.vcd.take() {
                if v.sample(&mut self.sim).is_ok() {
                    self.vcd = Some(v);
                }
            }
            self.sim.step();
            if self.acked {
                self.acked = false;
                self.sim.set(self.p.disk_ack, 0);
            }
            if took_event {
                self.events.pop_front();
                self.taken += 1;
                self.offer();
            }
            if i % 64 == 0 {
                if let Some(at) = self.tohost {
                    let v = self.sim.mem_read("ram.words", at) as u32;
                    if v != 0 {
                        return Status::ToHost(v);
                    }
                }
            }
        }
        Status::Budget
    }

    /// Looks after the outputs of this cycle.
    fn serve(&mut self) -> Option<Status> {
        let p = self.p;
        if self.sim.get(p.tx_valid) != 0 {
            let b = self.sim.get(p.tx_data) as u8;
            self.uart.push(b);
        }
        if self.sim.get(p.audio_valid) != 0 {
            let f = self.sim.get(p.audio_frame) as u32;
            self.audio.push(f);
        }
        if self.sim.get(p.fb_present) != 0 {
            let (width, height) = (self.sim.get(p.fb_width) as u32, self.sim.get(p.fb_height) as u32);
            let pixels = self.sim.mem_dump("fbmem.words", 0, (width * height * 4) as usize);
            self.frame = Some(Frame { width, height, pixels });
            self.frames += 1;
        }
        if self.sim.get(p.net_valid) != 0 {
            if self.sim.get(p.net_first) != 0 {
                self.net_left = self.sim.get(p.net_len) as usize;
                self.net_tx.push(vec![]);
            }
            let w = (self.sim.get(p.net_data) as u32).to_le_bytes();
            let n = self.net_left.min(4);
            self.net_left -= n;
            if let Some(f) = self.net_tx.last_mut() {
                f.extend(&w[..n]);
            }
        }
        if self.sim.get(p.disk_req) != 0 {
            self.disk_word();
        }
        if self.sim.get(p.halted) != 0 {
            return Some(match self.sim.get(p.halt_status) {
                2 => Status::HaltOk,
                3 => Status::HaltFail(self.sim.get(p.halt_code) as u16),
                _ => Status::Reset,
            });
        }
        None
    }

    /// Answers the disk request of this cycle in the same cycle.
    fn disk_word(&mut self) {
        let p = self.p;
        if self.sim.get(p.disk_flush) != 0 {
            self.flushes += 1;
        } else {
            let at = self.sim.get(p.disk_sector) as usize * SECTOR + self.sim.get(p.disk_index) as usize * 4;
            if self.sim.get(p.disk_write) != 0 {
                let w = self.sim.get(p.disk_wdata) as u32;
                self.disk[at..at + 4].copy_from_slice(&w.to_le_bytes());
            } else {
                let w = u32::from_le_bytes([self.disk[at], self.disk[at + 1], self.disk[at + 2], self.disk[at + 3]]);
                self.sim.set(p.disk_rdata, w as u64);
            }
        }
        self.sim.set(p.disk_ack, 1);
        self.acked = true;
    }

    /// Handles the trace port; false if the golden model disagrees.
    fn record(&mut self) -> bool {
        let p = self.p;
        if self.sim.get(p.t_valid) == 0 {
            return true;
        }
        let mut g = |h| self.sim.get(h) as u32;
        let r = if g(p.t_trap) != 0 {
            TraceRecord::trap(g(p.t_cause), g(p.t_pc), g(p.t_tval), g(p.t_prv) as u8)
        } else {
            let r = TraceRecord::retire(g(p.t_prv) as u8, g(p.t_pc), g(p.t_insn)).with_rd(g(p.t_rd) as u8, g(p.t_rd_val));
            match g(p.t_st_size) {
                0 => r,
                n => r.with_store(g(p.t_st_addr), n as u8, g(p.t_st_val)),
            }
        };
        if self.tracing {
            self.records.push(r);
        }
        match &mut self.golden {
            Some(m) => match m.check(r) {
                Ok(()) => true,
                Err(e) => {
                    self.mismatch = e;
                    false
                }
            },
            None => true,
        }
    }

    /// Writes the state of the circuit, the devices around it and the golden model's position. UART output,
    /// sound, sent frames and records already collected are not part of it.
    pub fn save<W: Write>(&mut self, w: &mut Writer<W>) -> io::Result<()> {
        checkpoint::save(&mut self.sim, w)?;
        w.u64(self.cycles())?;
        w.u64(self.taken)?;
        w.u64(self.acked as u64)?;
        w.u64(self.flushes as u64)?;
        w.u64(self.net_left as u64)?;
        w.u64(self.frames as u64)?;
        w.bytes(&self.disk)?;
        let none = Frame { width: 0, height: 0, pixels: vec![] };
        let f = self.frame.as_ref().unwrap_or(&none);
        w.u64(f.width as u64)?;
        w.u64(f.height as u64)?;
        w.bytes(&f.pixels)?;
        w.u64(self.golden.is_some() as u64)?;
        self.golden.as_mut().map_or(Ok(()), |g| g.save(w))
    }

    /// Continues from `save`. Call it when everything is set up as for a run from reset, with the same images,
    /// the same events and, if there was one, the golden model.
    pub fn restore<R: Read>(&mut self, r: &mut Reader<R>) -> io::Result<()> {
        checkpoint::restore(&mut self.sim, r)?;
        self.earlier = r.u64()?.saturating_sub(self.sim.cycle());
        self.taken = r.u64()?;
        self.acked = r.u64()? != 0;
        self.flushes = r.u64()? as u32;
        self.net_left = r.u64()? as usize;
        self.frames = r.u64()? as u32;
        self.disk = r.bytes()?;
        let (width, height, pixels) = (r.u64()? as u32, r.u64()? as u32, r.bytes()?);
        self.frame = (width != 0).then_some(Frame { width, height, pixels });
        if self.taken > self.events.len() as u64 {
            return Err(checkpoint::bad("the event script is another one"));
        }
        self.events.drain(..self.taken as usize);
        self.offered = !self.events.is_empty();
        match (r.u64()? != 0, &mut self.golden) {
            (true, Some(g)) => g.restore(r),
            (false, Some(_)) => Err(checkpoint::bad("the checkpoint was made without lock-step")),
            _ => Ok(()),
        }
    }

    /// Runs in lock-step with the emulator from here on. Call it after everything is loaded and scheduled,
    /// with the same images.
    pub fn follow(&mut self, golden: Golden) {
        self.golden = Some(golden);
    }
    pub fn golden(&self) -> Option<&Golden> {
        self.golden.as_ref()
    }
    pub fn golden_mut(&mut self) -> Option<&mut Golden> {
        self.golden.as_mut()
    }
}

impl<S: Memories> Tb<S> {
    /// Compares all of RAM and the framebuffer with the golden model's. Lock-step sees a store only as the core
    /// asked for it; this sees where it went. Call it when a run has ended, for whatever reason but a mismatch.
    ///
    /// The model is a little ahead, so the circuit first runs on, in lock-step, until it has caught up.
    pub fn compare_memories(&mut self) -> Compared {
        // A design with a write buffer shows here that accepted stores are still to be made (rtl/design).
        let pending = self.sim.design().lookup("ram.pending").map(|_| self.sim.handle("ram.pending"));
        let mut silence = 0;
        for _ in 0..5_000_000 {
            let halted = self.sim.get(self.p.halted) != 0;
            // The record on the trace port now is of an instruction that is complete, but `run` has not compared it
            // yet, except the last one before a halt. What the core does in this cycle has not reached the memories.
            let seen = !halted && self.sim.get(self.p.t_valid) != 0;
            let Some(ahead) = self.golden.as_ref().map(Golden::ahead) else { return Compared::NotReached };
            // With no record on either side the next store may be in RAM before its instruction retires, and the
            // model has not run it. Only if that lasts does it mean that the core sleeps in WFI.
            silence = if ahead == 0 && !seen { silence + 1 } else { 0 };
            let in_step = if seen { ahead == 1 } else { ahead == 0 && (halted || silence > 10_000) };
            if in_step && pending.is_none_or(|p| self.sim.get(p) == 0) {
                return self.same_memories();
            }
            if !halted {
                if self.run(1) == Status::Mismatch {
                    return Compared::Different;
                }
            } else if ahead != 0 {
                self.mismatch = "the circuit has halted, the emulator goes on".into();
                return Compared::Different;
            } else {
                self.sim.step();
            }
        }
        Compared::NotReached
    }

    fn same_memories(&mut self) -> Compared {
        let Some(golden) = &self.golden else { return Compared::NotReached };
        let design = self.sim.design();
        let mut wrong = vec![];
        for (name, base) in [("ram.words", RAM_BASE), ("fbmem.words", FB_BASE)] {
            let Some(Target::Mem(m)) = design.lookup(name) else { return Compared::NotReached };
            let Some(chip) = self.sim.memory(m) else { return Compared::NotReached };
            let Some(emu) = golden.memory(base, chip.depth() as usize * 4) else { return Compared::NotReached };
            let word = |i: u64| u32::from_le_bytes([0, 1, 2, 3].map(|k| emu[i as usize * 4 + k]));
            let mut next = 0;
            // Pages the circuit never wrote are zero.
            for (first, words) in chip.touched().chain([(chip.depth(), 0)]) {
                if emu[next as usize * 4..first as usize * 4].iter().any(|&b| b != 0) {
                    wrong.extend((next..first).filter(|&i| word(i) != 0).map(|i| (base + i as u32 * 4, 0, word(i))));
                }
                let differs = |&i: &u64| chip.read_limb(i, 0) as u32 != word(i);
                let here = (first..first + words).filter(differs);
                wrong.extend(here.map(|i| (base + i as u32 * 4, chip.read_limb(i, 0) as u32, word(i))));
                next = first + words;
            }
        }
        if wrong.is_empty() {
            return Compared::Equal;
        }
        let line = |(a, c, e): &(u32, u32, u32)| format!("\n    {a:08x}: chip {c:08x}, emu {e:08x}");
        let list: String = wrong.iter().take(8).map(line).collect();
        self.mismatch = format!("{} words of memory differ after {} equal records{list}", wrong.len(), golden.compared);
        Compared::Different
    }
}
