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
/// Ticks the emulator runs at a time. It is this far ahead of the circuit at most, which `Tb::compare_memories`
/// has to make up for.
const AHEAD: u32 = 512;

pub struct Golden {
    m: Machine,
    ahead: VecDeque<TraceRecord>,
    recent: VecDeque<TraceRecord>,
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
        Golden { m, ahead: VecDeque::new(), recent: VecDeque::new(), compared: 0,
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
        let mut events = script.iter();
        while let Some(e) = events.next() {
            match e.kind {
                events::INPUT => self.m.event_at(e.time, n2d_emu::machine::EVENT_INPUT, e.data),
                events::UART => self.m.event_at(e.time, n2d_emu::machine::EVENT_UART, e.data),
                events::NET_LEN => {
                    let n = e.data as usize;
                    let mut frame: Vec<u8> =
                        events.by_ref().take(n.div_ceil(4)).flat_map(|w| w.data.to_le_bytes()).collect();
                    frame.truncate(n);
                    self.m.net_receive_at(e.time, frame);
                }
                kind => panic!("event of kind {kind} outside a frame"),
            }
        }
    }

    /// Ticks spent idle in WFI so far (the emulator may be some records ahead).
    pub fn idle_ticks(&self) -> u64 {
        self.m.mtime() - self.m.retired()
    }

    /// Runs the emulator until it has produced something, or cannot.
    fn refill(&mut self) {
        for _ in 0..1_000_000 {
            let status = self.m.run(AHEAD);
            self.ahead.extend(self.m.take_trace(usize::MAX));
            if !self.ahead.is_empty() || status != Status::Budget {
                return;
            }
        }
    }

    /// Saves the position in the run, not the emulator: `restore` runs the program again, without a trace,
    /// which is some hundred times faster than the circuit.
    pub fn save<W: Write>(&mut self, w: &mut Writer<W>) -> io::Result<()> {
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

    /// Records of the emulator that the circuit has still to match.
    pub fn ahead(&self) -> usize {
        self.ahead.len()
    }
    /// Bytes of RAM or framebuffer, as they are after the last of those records.
    pub fn memory(&self, addr: u32, len: usize) -> Option<&[u8]> {
        self.m.peek(addr, len)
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
