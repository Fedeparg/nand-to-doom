//! The fast emulator as golden model: it runs the same program and its trace is compared with the circuit's,
//! record by record (MACHINE.md §2 makes the two comparable including interrupts and device time).
use crate::checkpoint::{bad, Reader, Writer};
use crate::elf::Elf;
use crate::events::{self, Event};
use n2d_cosim::TraceRecord;
use n2d_emu::{Config, Machine, Status};
use std::collections::{BTreeMap, VecDeque};
use std::io::{self, Read, Write};

const RAM_BASE: u32 = 0x8000_0000;
/// Records shown before a mismatch.
const CONTEXT: usize = 8;

pub struct Golden {
    m: Machine,
    ahead: VecDeque<TraceRecord>,
    recent: VecDeque<TraceRecord>,
    /// Network frames by arrival time; the emulator takes other events with their stamps.
    frames: VecDeque<(u64, Vec<u8>)>,
    /// Bytes still missing from the last of them.
    missing: usize,
    pub compared: u64,
    /// Traps compared, by cause and mode entered.
    pub traps: BTreeMap<(u32, u8), u64>,
    /// Instructions whose results are counted in `watched`: address, and the values loaded.
    pub watch: Vec<u32>,
    pub watched: BTreeMap<(u32, u32), u64>,
}

impl Golden {
    pub fn new(ram_bytes: u32, timebase_hz: u32) -> Golden {
        let config = Config { ram_bytes, timebase_hz, deterministic: true };
        let mut m = Machine::new(config).expect("no memory for the emulator");
        m.set_trace(true);
        Golden { m, ahead: VecDeque::new(), recent: VecDeque::new(), frames: VecDeque::new(), missing: 0, compared: 0,
            traps: BTreeMap::new(), watch: vec![], watched: BTreeMap::new() }
    }

    pub fn load(&mut self, rom: Option<&[u8]>, image: Option<&[u8]>, disk: Option<Vec<u8>>) -> Result<(), String> {
        if let Some(r) = rom {
            self.m.load_rom(r)?;
        }
        match image {
            Some(i) if Elf::is_elf(i) => self.m.load_elf(i)?,
            Some(i) => self.m.load(RAM_BASE, i)?,
            None => {}
        }
        if let Some(d) = disk {
            self.m.blk.attach(d);
        }
        Ok(())
    }

    pub fn schedule(&mut self, script: &[Event]) {
        for e in script {
            match e.kind {
                events::INPUT => self.m.event_at(e.time, n2d_emu::machine::EVENT_INPUT, e.data),
                events::UART => self.m.event_at(e.time, n2d_emu::machine::EVENT_UART, e.data),
                events::NET_LEN => {
                    self.missing = e.data as usize;
                    self.frames.push_back((e.time, vec![]));
                }
                _ => {
                    if let Some((_, f)) = self.frames.back_mut() {
                        let n = self.missing.min(4);
                        self.missing -= n;
                        f.extend(&e.data.to_le_bytes()[..n]);
                    }
                }
            }
        }
    }

    /// Moves network frames to where the emulator can receive them, on a model loaded like the one for the run.
    ///
    /// The emulator takes key and UART events with their stamps, but a frame only from the host, between two calls
    /// of `run`; and `run` returns after having taken an interrupt that is pending then. A frame that arrives in
    /// the very instant in which another interrupt is taken would come too late to win against it, unlike in the
    /// circuit. Such frames get the next free instant, for both sides.
    pub fn settle(mut self, script: Vec<Event>) -> Vec<Event> {
        if !script.iter().any(|e| e.kind == events::NET_LEN) {
            return script;
        }
        self.schedule(&script);
        let mut times: Vec<u64> = vec![];
        let mut interrupted = false;
        while let Some(f) = self.frames.front_mut() {
            let now = self.m.mtime();
            if f.0 <= now {
                if interrupted {
                    f.0 = now + 1;
                    continue;
                }
                let f = self.frames.pop_front().expect("checked");
                times.push(f.0.max(times.last().copied().unwrap_or(0)));
                self.m.net_receive(f.1);
                continue;
            }
            let wait = f.0 - now;
            let status = self.m.run(wait.min(1 << 16) as u32);
            if let Some(r) = self.m.take_trace(usize::MAX).last() {
                interrupted = r.kind == n2d_cosim::KIND_TRAP && r.cause >> 31 != 0;
            }
            match status {
                Status::Budget => {}
                Status::Idle => self.m.advance(wait.min(1 << 30) as u32),
                _ => break, // the program has ended
            }
        }
        let mut n = 0;
        let mut out = script;
        for e in out.iter_mut().filter(|e| e.kind == events::NET_LEN || e.kind == events::NET_DATA) {
            n += (e.kind == events::NET_LEN) as usize;
            if let Some(&t) = times.get(n - 1) {
                e.time = t;
            }
        }
        out.sort_by_key(|e| e.time);
        out
    }

    /// Ticks spent idle in WFI so far (the emulator may be some records ahead).
    pub fn idle_ticks(&self) -> u64 {
        self.m.mtime() - self.m.retired()
    }

    /// Runs the emulator until it has produced something, or cannot.
    fn refill(&mut self) {
        for _ in 0..100_000 {
            while self.frames.front().is_some_and(|f| f.0 <= self.m.mtime()) {
                let f = self.frames.pop_front().expect("checked").1;
                self.m.net_receive(f);
            }
            // Stop exactly at the arrival of the next frame.
            let budget = self.frames.front().map_or(4096, |f| (f.0 - self.m.mtime()).min(4096));
            let status = self.m.run(budget as u32);
            self.ahead.extend(self.m.take_trace(usize::MAX));
            if !self.ahead.is_empty() || matches!(status, Status::HaltOk | Status::HaltFail | Status::Reset) {
                return;
            }
            if status == Status::Idle {
                match self.frames.front() {
                    // Idle time passes until the frame arrives.
                    Some(f) => self.m.advance((f.0 - self.m.mtime()).min(1 << 30) as u32),
                    None => return,
                }
            }
        }
    }

    /// Saves the position in the run, not the emulator: `restore` runs the program again, without a trace,
    /// which is some hundred times faster than the circuit.
    pub fn save<W: Write>(&mut self, w: &mut Writer<W>) -> io::Result<()> {
        if !self.frames.is_empty() {
            return Err(bad("network frames are still scheduled: not supported"));
        }
        // A run that ends because its budget is used up ends in a state that depends on `mtime` alone.
        let at = self.m.mtime() + 1;
        self.run_to(at);
        self.ahead.extend(self.m.take_trace(usize::MAX));
        w.u64(self.m.mtime())?;
        w.u64(self.compared)?;
        for q in [&self.recent, &self.ahead] {
            w.u64(q.len() as u64)?;
            for r in q {
                w.bytes(r.to_string().as_bytes())?;
            }
        }
        Ok(())
    }

    fn run_to(&mut self, mtime: u64) {
        while self.m.mtime() < mtime {
            let n = (mtime - self.m.mtime()).min(1 << 30);
            if self.m.run(n as u32) != Status::Budget {
                return;
            }
        }
    }

    /// Continues from `save`, on a model that was loaded and scheduled like the original one.
    pub fn restore<R: Read>(&mut self, r: &mut Reader<R>) -> io::Result<()> {
        let at = r.u64()?;
        self.compared = r.u64()?;
        self.m.set_trace(false);
        self.run_to(at);
        self.m.set_trace(true);
        for q in [&mut self.recent, &mut self.ahead] {
            for _ in 0..r.u64()? {
                let line = String::from_utf8(r.bytes()?).map_err(|_| bad("damaged checkpoint"))?;
                q.push_back(line.parse().map_err(|_| bad("damaged checkpoint"))?);
            }
        }
        if self.m.mtime() == at { Ok(()) } else { Err(bad("the emulator does not reach the time of the checkpoint")) }
    }

    /// Runs on, without comparing, until `n` frames have been presented: pixels, width, height.
    pub fn frame(&mut self, n: u32) -> Option<(&[u8], u32, u32)> {
        self.m.set_trace(false);
        while self.m.fb.seq < n {
            if self.m.run(1000) != Status::Budget {
                break;
            }
        }
        (self.m.fb.seq == n).then(|| self.m.frame())
    }

    /// Compares one record of the circuit with the next of the emulator.
    pub fn check(&mut self, chip: TraceRecord) -> Result<(), String> {
        if self.ahead.is_empty() {
            self.refill();
        }
        let emu = self.ahead.pop_front();
        if emu == Some(chip) {
            self.compared += 1;
            if chip.kind == n2d_cosim::KIND_TRAP {
                *self.traps.entry((chip.cause, chip.prv)).or_default() += 1;
            } else if self.watch.contains(&chip.pc) {
                *self.watched.entry((chip.pc, chip.rd_val)).or_default() += 1;
            }
            if self.recent.len() == CONTEXT {
                self.recent.pop_front();
            }
            self.recent.push_back(chip);
            return Ok(());
        }
        let context: String = self.recent.iter().map(|r| format!("          {r}\n")).collect();
        let emu = emu.map_or("(nothing: halted or idle)".into(), |r| r.to_string());
        Err(format!("lock-step mismatch at record {}\n{context}    chip  {chip}\n    emu   {emu}\n    the emulator has run to mtime {}", self.compared, self.m.mtime()))
    }
}
