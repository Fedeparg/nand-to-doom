//! The fast emulator as golden model: it runs the same program and its trace is compared with the circuit's,
//! record by record (MACHINE.md §2 makes the two comparable including interrupts and device time).
use crate::elf::Elf;
use crate::events::{self, Event};
use n2d_cosim::TraceRecord;
use n2d_emu::{Config, Machine, Status};
use std::collections::VecDeque;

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
}

impl Golden {
    pub fn new(ram_bytes: u32, timebase_hz: u32) -> Golden {
        let config = Config { ram_bytes, timebase_hz, deterministic: true };
        let mut m = Machine::new(config).expect("no memory for the emulator");
        m.set_trace(true);
        Golden { m, ahead: VecDeque::new(), recent: VecDeque::new(), frames: VecDeque::new(), missing: 0, compared: 0 }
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

    /// Compares one record of the circuit with the next of the emulator.
    pub fn check(&mut self, chip: TraceRecord) -> Result<(), String> {
        if self.ahead.is_empty() {
            self.refill();
        }
        let emu = self.ahead.pop_front();
        if emu == Some(chip) {
            self.compared += 1;
            if self.recent.len() == CONTEXT {
                self.recent.pop_front();
            }
            self.recent.push_back(chip);
            return Ok(());
        }
        let context: String = self.recent.iter().map(|r| format!("          {r}\n")).collect();
        let emu = emu.map_or("(nothing: halted or idle)".into(), |r| r.to_string());
        Err(format!("lock-step mismatch at record {}\n{context}    chip  {chip}\n    emu   {emu}", self.compared))
    }
}
