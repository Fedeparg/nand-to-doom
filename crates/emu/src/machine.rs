//! The machine: architectural state, traps, CSRs, the time model and the physical bus.
use crate::dev::{Audio, Blk, Fb, Input, Net, Plic, Uart};
use crate::elf::Elf;
use crate::exec::Trap;
use crate::mmu::{CodeCache, Mem, Tlbs, FB_OFF, RAM_OFF, ROM_OFF};
use crate::net::{Gateway, HostAccess};
use n2d_cosim::TraceRecord;
use n2d_defs::*;
use std::collections::BTreeMap;

pub const PRV_U: u8 = 0;
pub const PRV_S: u8 = 1;
pub const PRV_M: u8 = 3;

/// Unix time reported by SYSINFO when the host does not provide one.
pub const RTC_DETERMINISTIC: u64 = 0x6500_0000;

pub const EVENT_INPUT: u32 = 0;
pub const EVENT_UART: u32 = 1;

enum HostEvent {
    /// `EVENT_*` and its value.
    Word(u32, u32),
    Frame(Vec<u8>),
}

// mstatus fields
const SIE: u32 = 1 << 1;
const MIE: u32 = 1 << 3;
const SPIE: u32 = 1 << 5;
const MPIE: u32 = 1 << 7;
const SPP: u32 = 1 << 8;
const MPP_SHIFT: u32 = 11;
const MPP: u32 = 3 << MPP_SHIFT;
const MPRV: u32 = 1 << 17;
const SUM: u32 = 1 << 18;
pub(crate) const MXR: u32 = 1 << 19;
const TVM: u32 = 1 << 20;
const TW: u32 = 1 << 21;
const TSR: u32 = 1 << 22;
const MSTATUS_MASK: u32 = SIE | MIE | SPIE | MPIE | SPP | MPP | MPRV | SUM | MXR | TVM | TW | TSR;
const SSTATUS_MASK: u32 = SIE | SPIE | SPP | SUM | MXR;

// interrupt bits in mip/mie
const SSI: u32 = 1 << 1;
const MSI: u32 = 1 << 3;
const STI: u32 = 1 << 5;
const MTI: u32 = 1 << 7;
const SEI: u32 = 1 << 9;
const MEI: u32 = 1 << 11;
const S_INTS: u32 = SSI | STI | SEI;
const ALL_INTS: u32 = S_INTS | MSI | MTI | MEI;

/// Exceptions that can be delegated: every defined cause except ecall-from-M.
const MEDELEG_MASK: u32 = 0xb3ff;

const MISA: u32 = 1 << 30 | 1 << 0 | 1 << 8 | 1 << 12 | 1 << 18 | 1 << 20; // RV32 A I M S U
const MARCHID: u32 = 0x4e32_4431;

/// Records kept while the host does not drain the trace; `run` pauses when it is full.
const TRACE_MAX: usize = 1 << 20;

const NEVER: u64 = u64::MAX;

#[derive(Clone, Copy)]
pub struct Config {
    pub ram_bytes: u32,
    pub timebase_hz: u32,
    pub deterministic: bool,
}

impl Default for Config {
    fn default() -> Self {
        Config { ram_bytes: N2D_RAM_SIZE_DEFAULT, timebase_hz: N2D_TIMEBASE_HZ_DEFAULT, deterministic: true }
    }
}

/// Why `run` returned. The numbers are those of `n2d_run`.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Status {
    Budget = 0,
    /// In WFI and nothing scheduled can end it: only the host can (an event or `advance`).
    Idle = 1,
    HaltOk = 2,
    HaltFail = 3,
    Reset = 4,
}

pub(crate) struct Csrs {
    pub mstatus: u32,
    pub medeleg: u32,
    pub mideleg: u32,
    pub mie: u32,
    /// Software-writable pending bits (SSIP, SEIP, and STIP while STCE = 0).
    mip_sw: u32,
    /// Pending bits driven by timers and the PLIC; refreshed by `refresh`.
    mip_hw: u32,
    mtvec: u32,
    stvec: u32,
    mcounteren: u32,
    scounteren: u32,
    stce: bool,
    mscratch: u32,
    sscratch: u32,
    mepc: u32,
    sepc: u32,
    mcause: u32,
    scause: u32,
    mtval: u32,
    stval: u32,
    pub satp: u32,
    stimecmp: u64,
    /// `mcycle` / `minstret` minus the count of retired instructions.
    cycle_offset: u64,
    instret_offset: u64,
}

impl Csrs {
    fn new() -> Self {
        Csrs {
            mstatus: 0, medeleg: 0, mideleg: 0, mie: 0, mip_sw: 0, mip_hw: 0, mtvec: 0, stvec: 0,
            mcounteren: 0, scounteren: 0, stce: false, mscratch: 0, sscratch: 0, mepc: 0, sepc: 0,
            mcause: 0, scause: 0, mtval: 0, stval: 0, satp: 0, stimecmp: 0, cycle_offset: 0,
            instret_offset: 0,
        }
    }
    fn mip(&self) -> u32 {
        self.mip_hw | self.mip_sw & if self.stce { SSI | SEI } else { S_INTS }
    }
}

pub struct Machine {
    /// Index 32 is the write sink that stands in for x0 as a destination.
    pub(crate) x: [u32; 64],
    pub(crate) pc: u32,
    pub(crate) prv: u8,
    pub(crate) csr: Csrs,
    /// Retired instructions plus idle ticks.
    pub(crate) mtime: u64,
    idle_ticks: u64,
    /// Physical (host offset) address of the LR reservation.
    pub(crate) reservation: Option<usize>,
    /// Waiting in WFI.
    idle: bool,
    halt: Option<Status>,
    exit_code: u32,
    /// Traps taken; `run` charges them to the budget so that a trap loop cannot hang the host.
    traps: u64,
    /// Interrupt lines or timers may have changed: `refresh` before the next instruction.
    pub(crate) dirty: bool,
    /// Earliest `mtime` at which a device changes state by itself.
    next_event: u64,

    pub(crate) mem: Mem,
    pub(crate) tlb: Box<Tlbs>,
    pub(crate) code: CodeCache,

    msip: bool,
    mtimecmp: u64,
    pub plic: Plic,
    pub uart: Uart,
    pub blk: Blk,
    pub fb: Fb,
    pub audio: Audio,
    pub input: Input,
    pub net: Net,
    /// What the network cable is plugged into; without it the host exchanges frames itself.
    pub gateway: Option<Gateway>,
    timebase: u32,
    deterministic: bool,
    rtc: u64,
    /// Frame as of the last present: pixels, width, height.
    shown: (Vec<u8>, u32, u32),

    /// Scheduled host events, keyed by (mtime, arrival order).
    events: BTreeMap<(u64, u64), HostEvent>,
    event_serial: u64,

    trace: Option<Vec<TraceRecord>>,
    /// Store made by the instruction being traced: address, size, value.
    pub(crate) traced_store: Option<(u32, u8, u32)>,

    /// Set in user mode (`n2d-emu --user`): traps are left here for the host instead of being taken.
    pub(crate) user: Option<UserSpace>,
}

/// Address-space limits of user mode, where RAM is mapped without page tables.
#[derive(Default)]
pub(crate) struct UserSpace {
    pub low_end: u32,
    pub stack_base: u32,
    pub trap: Option<Trap>,
}

impl Machine {
    /// None if the host cannot provide the memory.
    pub fn new(config: Config) -> Option<Machine> {
        let ram = match config.ram_bytes {
            0 => N2D_RAM_SIZE_DEFAULT,
            n => n.min(0x7fff_f000).next_multiple_of(N2D_PAGE_SIZE),
        };
        let timebase = if config.timebase_hz == 0 { N2D_TIMEBASE_HZ_DEFAULT } else { config.timebase_hz };
        let mem = Mem::new(ram as usize)?;
        let mut m = Machine {
            x: [0; 64],
            pc: 0,
            prv: PRV_M,
            csr: Csrs::new(),
            mtime: 0,
            idle_ticks: 0,
            reservation: None,
            idle: false,
            halt: None,
            exit_code: 0,
            traps: 0,
            dirty: true,
            next_event: 0,
            code: CodeCache::new(mem.pages()),
            mem,
            tlb: Tlbs::new(),
            msip: false,
            mtimecmp: NEVER,
            plic: Plic::default(),
            uart: Uart::default(),
            blk: Blk::default(),
            fb: Fb::new(timebase),
            audio: Audio::new(timebase),
            input: Input::default(),
            net: Net::default(),
            gateway: None,
            timebase,
            deterministic: config.deterministic,
            rtc: RTC_DETERMINISTIC,
            shown: (Vec::new(), 0, 0),
            events: BTreeMap::new(),
            event_serial: 0,
            trace: None,
            traced_store: None,
            user: None,
        };
        // Stand-in for the boot ROM until one is loaded: lui t0, 0x80000; jr t0.
        m.load(N2D_ROM_BASE, &[0xb7, 0x02, 0x00, 0x80, 0x67, 0x80, 0x02, 0x00]).unwrap();
        m.reset();
        Some(m)
    }

    /// Hardware reset. Memory contents, the ROM and the disk survive; scheduled events do not.
    pub fn reset(&mut self) {
        self.x = [0; 64];
        self.pc = N2D_ROM_BASE;
        self.prv = PRV_M;
        self.csr = Csrs::new();
        self.mtime = 0;
        self.idle_ticks = 0;
        self.reservation = None;
        self.idle = false;
        self.halt = None;
        self.exit_code = 0;
        self.msip = false;
        self.mtimecmp = NEVER;
        self.plic = Plic::default();
        self.uart.reset();
        self.blk.reset();
        self.fb = Fb::new(self.timebase);
        self.audio = Audio::new(self.timebase);
        self.input = Input::default();
        self.net = Net::default();
        if let Some(g) = &mut self.gateway {
            g.reset();
        }
        self.events.clear();
        self.tlb.flush_all();
        self.dirty = true;
    }

    // ------------------------------------------------------------ host side

    pub fn mtime(&self) -> u64 {
        self.mtime
    }
    /// Instructions retired since reset.
    pub fn retired(&self) -> u64 {
        self.mtime - self.idle_ticks
    }
    pub fn timebase(&self) -> u32 {
        self.timebase
    }
    pub fn exit_code(&self) -> u32 {
        self.exit_code
    }
    pub fn pc(&self) -> u32 {
        self.pc
    }
    pub fn prv(&self) -> u8 {
        self.prv
    }
    pub fn reg(&self, i: u32) -> u32 {
        if i < 32 { self.x[i as usize] } else { 0 }
    }
    /// CSR value for debugging; 0 if it does not exist.
    pub fn csr(&self, n: u32) -> u32 {
        self.csr_read(n).unwrap_or(0)
    }
    /// Unix time at reset, as SYSINFO will report it. Ignored in deterministic mode.
    pub fn set_rtc(&mut self, seconds: u64) {
        if !self.deterministic {
            self.rtc = seconds;
        }
    }

    /// Copy bytes to a physical address inside RAM, the ROM or the framebuffer.
    pub fn load(&mut self, addr: u32, data: &[u8]) -> Result<(), &'static str> {
        let end = addr as u64 + data.len() as u64;
        let off = self.mem.offset(addr as u64).ok_or("address outside memory")?;
        if !data.is_empty() && self.mem.offset(end - 1) != Some(off + data.len() - 1) {
            return Err("does not fit in memory");
        }
        self.host_bytes(off, data.len()).copy_from_slice(data);
        Ok(())
    }

    pub fn load_rom(&mut self, data: &[u8]) -> Result<(), &'static str> {
        if data.len() > N2D_ROM_SIZE as usize {
            return Err("ROM image larger than the ROM");
        }
        self.host_bytes(ROM_OFF, N2D_ROM_SIZE as usize).fill(0);
        self.load(N2D_ROM_BASE, data)
    }

    /// Load the PT_LOAD segments of an ELF file at their physical addresses.
    pub fn load_elf(&mut self, image: &[u8]) -> Result<(), &'static str> {
        for s in Elf::parse(image)?.segments {
            self.load(s.paddr, s.data)?;
            let bss = (s.memsz as usize) - s.data.len();
            if bss > 0 {
                let start = s.paddr as u64 + s.data.len() as u64;
                let off = self.mem.offset(start).ok_or("segment outside memory")?;
                if self.mem.offset(start + bss as u64 - 1) != Some(off + bss - 1) {
                    return Err("segment does not fit in memory");
                }
                self.host_bytes(off, bss).fill(0);
            }
        }
        Ok(())
    }

    /// Physical memory for the host; None if the range is not all memory.
    pub fn peek(&self, addr: u32, len: usize) -> Option<&[u8]> {
        let off = self.mem.offset(addr as u64)?;
        if len > 0 && self.mem.offset(addr as u64 + len as u64 - 1)? != off + len - 1 {
            return None;
        }
        self.mem.bytes().get(off..off + len)
    }

    /// Frame as of the last present, as (pixels, width, height); the live framebuffer before that.
    pub fn frame(&self) -> (&[u8], u32, u32) {
        if self.fb.seq == 0 || self.shown.0.is_empty() {
            let len = (self.fb.width * self.fb.height * 4) as usize;
            (&self.mem.bytes()[FB_OFF..FB_OFF + len], self.fb.width, self.fb.height)
        } else {
            (&self.shown.0, self.shown.1, self.shown.2)
        }
    }

    /// Schedule a host event (`EVENT_INPUT` or `EVENT_UART`) for when `mtime` reaches `at`.
    pub fn event_at(&mut self, at: u64, kind: u32, value: u32) {
        self.schedule(at, HostEvent::Word(kind, value));
    }
    /// Schedule the arrival of an Ethernet frame for when `mtime` reaches `at`. Unlike `net_receive` between
    /// two runs, the frame also competes with the other interrupts of that very instant.
    pub fn net_receive_at(&mut self, at: u64, frame: Vec<u8>) {
        self.schedule(at, HostEvent::Frame(frame));
    }
    fn schedule(&mut self, at: u64, event: HostEvent) {
        self.events.insert((at, self.event_serial), event);
        self.event_serial += 1;
        self.dirty = true;
    }
    pub fn event_now(&mut self, kind: u32, value: u32) {
        self.event_at(self.mtime, kind, value);
    }
    pub fn events_pending(&self) -> bool {
        !self.events.is_empty()
    }
    pub fn net_receive(&mut self, frame: Vec<u8>) -> bool {
        self.dirty = true;
        self.net.receive(frame)
    }
    /// Plug in the built-in gateway (`crate::net`). `access` opens parts of the host's network,
    /// which is not possible in deterministic mode nor in WebAssembly.
    pub fn plug_gateway(&mut self, access: HostAccess) {
        let access = if self.deterministic { HostAccess::default() } else { access };
        self.gateway = Some(Gateway::new(self.timebase, access));
        self.dirty = true;
    }
    /// Let the gateway look at the host's sockets; for the host program, between runs.
    pub fn poll_gateway(&mut self) {
        if let Some(g) = &mut self.gateway {
            g.poll_host(self.mtime);
            self.dirty = true;
        }
    }
    /// Next moment the gateway does something. A frame that does not fit in the receive queue
    /// waits until the guest makes room, which is not a moment known in advance.
    fn gateway_event(&self) -> Option<u64> {
        let g = self.gateway.as_ref()?;
        Some(if self.net.has_room() { g.next_event() } else { g.next_timer() })
    }
    fn run_gateway(&mut self, now: u64) {
        let Some(g) = &mut self.gateway else { return };
        while let Some(f) = self.net.tx_queue.pop_front() {
            g.receive(now, &f);
        }
        g.run(now);
        while self.net.has_room() {
            let Some(f) = g.take_frame(now) else { break };
            self.net.receive(f);
        }
    }
    /// Bring the audio device up to date so that `audio.played` can be read.
    pub fn audio_sync(&mut self) {
        self.audio.sync(self.mtime);
    }

    pub fn set_trace(&mut self, on: bool) {
        self.trace = on.then(Vec::new);
    }
    pub(crate) fn trace_on(&self) -> bool {
        self.trace.is_some()
    }
    /// Take up to `max` of the oldest trace records.
    pub fn take_trace(&mut self, max: usize) -> Vec<TraceRecord> {
        match &mut self.trace {
            Some(t) if t.len() <= max => std::mem::take(t),
            Some(t) => t.drain(..max).collect(),
            None => Vec::new(),
        }
    }

    // ------------------------------------------------------------ running

    /// Run for at most `budget` ticks of `mtime` (instructions plus idle time; a trap also uses
    /// one unit). How a run is sliced into calls has no effect the guest can observe.
    pub fn run(&mut self, budget: u32) -> Status {
        let mut left = budget as u64;
        loop {
            if let Some(status) = self.halt {
                return status;
            }
            if self.dirty || self.mtime >= self.next_event {
                self.refresh();
            }
            let pending = self.csr.mip() & self.csr.mie;
            if pending != 0 {
                self.idle = false;
                self.interrupt(pending);
            }
            if left == 0 || self.trace.as_ref().is_some_and(|t| t.len() >= TRACE_MAX) {
                return Status::Budget;
            }
            if self.idle {
                let Some(wake) = self.wake_time() else { return Status::Idle };
                left -= self.skip_to(wake.min(self.mtime + left));
                continue;
            }
            let slice = left.min(self.next_event - self.mtime).min(u32::MAX as u64) as u32;
            let (time, traps) = (self.mtime, self.traps);
            if self.trace.is_some() {
                self.step_traced();
            } else {
                // SAFETY: see `exec`.
                unsafe { self.exec::<false>(slice) };
            }
            left = left.saturating_sub(self.mtime - time + self.traps - traps);
            if self.user.as_ref().is_some_and(|u| u.trap.is_some()) {
                return Status::Budget;
            }
        }
    }

    /// Host-driven idle time: up to `ticks`, bounded by the next event. No effect unless in WFI.
    pub fn advance(&mut self, ticks: u32) {
        if self.halt.is_some() {
            return;
        }
        let end = self.mtime + ticks as u64;
        loop {
            self.refresh();
            if !self.idle || self.mtime == end || self.csr.mip() & self.csr.mie != 0 {
                return;
            }
            self.skip_to(end);
        }
    }

    /// Let idle time pass until `t` or the next device event; returns the ticks skipped.
    fn skip_to(&mut self, t: u64) -> u64 {
        let ticks = t.min(self.next_event) - self.mtime;
        self.mtime += ticks;
        self.idle_ticks += ticks;
        ticks
    }

    /// Earliest time at which something armed could end a WFI.
    fn wake_time(&self) -> Option<u64> {
        let c = &self.csr;
        [
            (c.mie & MTI != 0).then_some(self.mtimecmp),
            (c.mie & STI != 0 && c.stce).then_some(c.stimecmp),
            self.fb.vbl_enable.then(|| self.fb.next_event()),
            self.audio.next_event(),
            self.gateway_event(),
            self.events.first_key_value().map(|(k, _)| k.0),
        ]
        .into_iter()
        .flatten()
        .min()
        .filter(|&t| t != NEVER)
    }

    /// Bring devices, interrupt lines and `next_event` up to date with `mtime`.
    fn refresh(&mut self) {
        let now = self.mtime;
        while let Some(e) = self.events.first_entry() {
            if e.key().0 > now {
                break;
            }
            match e.remove() {
                HostEvent::Word(EVENT_INPUT, v) => self.input.push(v),
                HostEvent::Word(EVENT_UART, v) => self.uart.receive(v as u8),
                HostEvent::Word(..) => {}
                HostEvent::Frame(f) => {
                    self.net.receive(f);
                }
            }
        }
        self.fb.sync(now);
        self.audio.sync(now);
        self.run_gateway(now);
        let line = |on: bool, irq: u32| (on as u32) << irq;
        self.plic.lines = line(self.net.irq(), N2D_IRQ_NET)
            | line(self.input.irq(), N2D_IRQ_INPUT)
            | line(self.audio.irq(), N2D_IRQ_AUDIO)
            | line(self.fb.irq(), N2D_IRQ_FB)
            | line(self.uart.irq(), N2D_IRQ_UART);
        let bit = |on: bool, mask: u32| if on { mask } else { 0 };
        self.csr.mip_hw = bit(self.msip, MSI)
            | bit(now >= self.mtimecmp, MTI)
            | bit(self.csr.stce && now >= self.csr.stimecmp, STI)
            | bit(self.plic.output(0), MEI)
            | bit(self.plic.output(1), SEI);
        let mut next = self.fb.next_event();
        for t in [self.mtimecmp, if self.csr.stce { self.csr.stimecmp } else { NEVER }] {
            if t > now {
                next = next.min(t);
            }
        }
        if let Some(t) = self.audio.next_event() {
            next = next.min(t);
        }
        if let Some((k, _)) = self.events.first_key_value() {
            next = next.min(k.0);
        }
        if let Some(t) = self.gateway_event() {
            next = next.min(t);
        }
        self.next_event = next;
        self.dirty = false;
    }

    fn step_traced(&mut self) {
        let (pc, prv, time) = (self.pc, self.prv, self.mtime);
        let insn = self.peek_insn(pc);
        self.traced_store = None;
        // SAFETY: see `exec`.
        unsafe { self.exec::<true>(1) };
        if self.mtime == time {
            return; // trapped: `take_trap` made the record
        }
        let rd = crate::decode::dest_reg(insn);
        let mut r = TraceRecord::retire(prv, pc, insn).with_rd(rd, self.x[rd as usize]);
        if let Some((addr, size, val)) = self.traced_store {
            r = r.with_store(addr, size, val);
        }
        if let Some(t) = &mut self.trace {
            t.push(r);
        }
    }

    // ------------------------------------------------------------ traps

    fn interrupt(&mut self, pending: u32) {
        let c = &self.csr;
        let m_on = self.prv < PRV_M || c.mstatus & MIE != 0;
        let s_on = self.prv < PRV_S || self.prv == PRV_S && c.mstatus & SIE != 0;
        let for_m = if m_on { pending & !c.mideleg } else { 0 };
        let for_s = if s_on { pending & c.mideleg } else { 0 };
        let set = if for_m != 0 { for_m } else { for_s };
        for bit in [MEI, MSI, MTI, SEI, SSI, STI] {
            if set & bit != 0 {
                self.take_trap(Trap { cause: 1 << 31 | bit.trailing_zeros(), tval: 0 });
                return;
            }
        }
    }

    /// Enter the handler for `trap`; `self.pc` is the instruction it is reported on.
    pub(crate) fn take_trap(&mut self, trap: Trap) {
        self.traps += 1;
        self.reservation = None;
        if let Some(u) = &mut self.user {
            u.trap = Some(trap);
            return;
        }
        let Trap { cause, tval } = trap;
        let is_int = cause >> 31 != 0;
        let c = &mut self.csr;
        let deleg = if is_int { c.mideleg } else { c.medeleg };
        let to_s = self.prv <= PRV_S && deleg >> (cause & 31) & 1 != 0;
        let epc = self.pc;
        let st = c.mstatus;
        let tvec;
        if to_s {
            c.sepc = epc;
            c.scause = cause;
            c.stval = tval;
            tvec = c.stvec;
            c.mstatus = st & !(SIE | SPIE | SPP)
                | if st & SIE != 0 { SPIE } else { 0 }
                | if self.prv == PRV_S { SPP } else { 0 };
            self.prv = PRV_S;
        } else {
            c.mepc = epc;
            c.mcause = cause;
            c.mtval = tval;
            tvec = c.mtvec;
            c.mstatus = st & !(MIE | MPIE | MPP)
                | if st & MIE != 0 { MPIE } else { 0 }
                | (self.prv as u32) << MPP_SHIFT;
            self.prv = PRV_M;
        }
        self.pc = (tvec & !3).wrapping_add(if is_int && tvec & 1 != 0 { 4 * (cause & 31) } else { 0 });
        if let Some(t) = &mut self.trace {
            t.push(TraceRecord::trap(cause, epc, tval, self.prv));
        }
    }

    /// Execute a SYSTEM instruction. `self.pc` already points to the next instruction.
    pub(crate) fn system(&mut self, insn: u32) -> Result<(), Trap> {
        let illegal = Err(Trap { cause: 2, tval: insn });
        if insn >> 12 & 7 != 0 {
            return self.csr_instruction(insn).ok_or(Trap { cause: 2, tval: insn });
        }
        let st = self.csr.mstatus;
        match insn {
            0x0000_0073 => return Err(Trap { cause: 8 + self.prv as u32, tval: 0 }),
            0x0010_0073 => return Err(Trap { cause: 3, tval: 0 }),
            0x1020_0073 => {
                if self.prv < PRV_S || self.prv == PRV_S && st & TSR != 0 {
                    return illegal;
                }
                self.prv = if st & SPP != 0 { PRV_S } else { PRV_U };
                self.csr.mstatus = st & !(SIE | SPP | MPRV) | SPIE | if st & SPIE != 0 { SIE } else { 0 };
                self.pc = self.csr.sepc;
                self.reservation = None;
            }
            0x3020_0073 => {
                if self.prv < PRV_M {
                    return illegal;
                }
                self.prv = (st >> MPP_SHIFT & 3) as u8;
                self.csr.mstatus = st & !(MIE | MPP) | MPIE | if st & MPIE != 0 { MIE } else { 0 };
                if self.prv != PRV_M {
                    self.csr.mstatus &= !MPRV;
                }
                self.pc = self.csr.mepc;
                self.reservation = None;
            }
            0x1050_0073 => {
                if self.prv == PRV_U || self.prv == PRV_S && st & TW != 0 {
                    return illegal;
                }
                self.idle = true;
            }
            _ if insn & 0xfe00_7fff == 0x1200_0073 => {
                if self.prv == PRV_U || self.prv == PRV_S && st & TVM != 0 {
                    return illegal;
                }
                match insn >> 15 & 0x1f {
                    0 => self.tlb.flush_virtual(),
                    rs1 => self.tlb.flush_address(self.x[rs1 as usize]),
                }
                return Ok(()); // cannot affect interrupts
            }
            _ => return illegal,
        }
        self.dirty = true;
        Ok(())
    }

    // ------------------------------------------------------------ CSRs

    /// None = illegal instruction.
    fn csr_instruction(&mut self, insn: u32) -> Option<()> {
        let n = insn >> 20;
        let f3 = insn >> 12 & 7;
        let rs1 = insn >> 15 & 0x1f;
        let rd = insn >> 7 & 0x1f;
        let src = if f3 & 4 != 0 { rs1 } else { self.x[rs1 as usize] };
        let writes = f3 & 3 == 1 || rs1 != 0;
        if f3 == 4 || n >> 8 & 3 > self.prv as u32 || writes && n >> 10 == 3 || !self.csr_allowed(n) {
            return None;
        }
        let old = self.csr_read(n)?;
        if writes {
            // Set/clear on mip/sip work on the software bits, not on the lines OR-ed into them.
            let base = if n == 0x344 { self.csr.mip_sw } else { old };
            let new = match f3 & 3 {
                1 => src,
                2 => base | src,
                _ => base & !src,
            };
            self.csr_write(n, new);
            self.dirty = true;
        }
        if rd != 0 {
            self.x[rd as usize] = old;
        }
        Some(())
    }

    /// Access rules beyond the privilege encoded in the CSR number.
    fn csr_allowed(&self, n: u32) -> bool {
        let c = &self.csr;
        match n {
            0x180 => !(self.prv == PRV_S && c.mstatus & TVM != 0),
            0x14d | 0x15d => self.prv == PRV_M || c.stce && c.mcounteren & 2 != 0,
            0xc00..=0xc02 | 0xc80..=0xc82 => {
                let bit = 1 << (n & 3);
                (self.prv == PRV_M || c.mcounteren & bit != 0) && (self.prv != PRV_U || c.scounteren & bit != 0)
            }
            _ => true,
        }
    }

    fn csr_read(&self, n: u32) -> Option<u32> {
        let c = &self.csr;
        let cycle = self.retired().wrapping_add(c.cycle_offset);
        let instret = self.retired().wrapping_add(c.instret_offset);
        Some(match n {
            0x100 => c.mstatus & SSTATUS_MASK,
            0x104 => c.mie & c.mideleg,
            0x105 => c.stvec,
            0x106 => c.scounteren,
            0x10a => 0,
            0x140 => c.sscratch,
            0x141 => c.sepc,
            0x142 => c.scause,
            0x143 => c.stval,
            0x144 => c.mip() & c.mideleg,
            0x14d => c.stimecmp as u32,
            0x15d => (c.stimecmp >> 32) as u32,
            0x180 => c.satp,
            0x300 => c.mstatus,
            0x301 => MISA,
            0x302 => c.medeleg,
            0x303 => c.mideleg,
            0x304 => c.mie,
            0x305 => c.mtvec,
            0x306 => c.mcounteren,
            0x30a | 0x310 => 0,
            0x31a => (c.stce as u32) << 31,
            0x340 => c.mscratch,
            0x341 => c.mepc,
            0x342 => c.mcause,
            0x343 => c.mtval,
            0x344 => c.mip(),
            0xb00 | 0xc00 => cycle as u32,
            0xb80 | 0xc80 => (cycle >> 32) as u32,
            0xb02 | 0xc02 => instret as u32,
            0xb82 | 0xc82 => (instret >> 32) as u32,
            0xc01 => self.mtime as u32,
            0xc81 => (self.mtime >> 32) as u32,
            0xf11 | 0xf14 | 0xf15 => 0,
            0xf12 => MARCHID,
            0xf13 => 1,
            _ => return None,
        })
    }

    fn csr_write(&mut self, n: u32, v: u32) {
        // A counter write replaces the increment of the writing instruction.
        let retired_after = self.retired() + 1;
        let retired = self.retired();
        let set_half = |offset: &mut u64, high: bool| {
            let mut value = retired.wrapping_add(*offset);
            set_word(&mut value, high, v);
            *offset = value.wrapping_sub(retired_after);
        };
        let c = &mut self.csr;
        match n {
            0x100 => {
                let v = c.mstatus & !SSTATUS_MASK | v & SSTATUS_MASK;
                self.write_mstatus(v);
            }
            0x104 => c.mie = c.mie & !c.mideleg | v & c.mideleg,
            0x105 => c.stvec = v & !2,
            0x106 => c.scounteren = v & 7,
            0x140 => c.sscratch = v,
            0x141 => c.sepc = v & !3,
            0x142 => c.scause = v,
            0x143 => c.stval = v,
            0x144 => {
                let mask = SSI & c.mideleg;
                c.mip_sw = c.mip_sw & !mask | v & mask;
            }
            0x14d => set_word(&mut c.stimecmp, false, v),
            0x15d => set_word(&mut c.stimecmp, true, v),
            0x180 => {
                let v = v & 0x803f_ffff; // no ASIDs
                if v != c.satp {
                    c.satp = v;
                    self.tlb.flush_virtual();
                }
            }
            0x300 => self.write_mstatus(v & MSTATUS_MASK),
            0x302 => c.medeleg = v & MEDELEG_MASK,
            0x303 => c.mideleg = v & S_INTS,
            0x304 => c.mie = v & ALL_INTS,
            0x305 => c.mtvec = v & !2,
            0x306 => c.mcounteren = v & 7,
            0x31a => c.stce = v >> 31 != 0,
            0x340 => c.mscratch = v,
            0x341 => c.mepc = v & !3,
            0x342 => c.mcause = v,
            0x343 => c.mtval = v,
            0x344 => {
                let mask = if c.stce { SSI | SEI } else { S_INTS };
                c.mip_sw = c.mip_sw & !mask | v & mask;
            }
            0xb00 => set_half(&mut c.cycle_offset, false),
            0xb80 => set_half(&mut c.cycle_offset, true),
            0xb02 => set_half(&mut c.instret_offset, false),
            0xb82 => set_half(&mut c.instret_offset, true),
            _ => {} // hardwired
        }
    }

    fn write_mstatus(&mut self, mut v: u32) {
        let old = self.csr.mstatus;
        if v & MPP == 2 << MPP_SHIFT {
            v = v & !MPP | old & MPP; // reserved mode: keep the old one
        }
        if (v ^ old) & MXR != 0 {
            self.tlb.flush_virtual();
        }
        self.csr.mstatus = v;
    }

    // ------------------------------------------------------------ translation contexts

    /// TLB context of instruction fetches: 0 physical, 1 S, 3 U.
    pub(crate) fn fetch_ctx(&self) -> usize {
        self.context(self.prv, false)
    }
    /// TLB context of loads and stores: as above, plus 2 for S with SUM.
    pub(crate) fn data_ctx(&self) -> usize {
        let st = self.csr.mstatus;
        let prv = if self.prv == PRV_M && st & MPRV != 0 { (st >> MPP_SHIFT & 3) as u8 } else { self.prv };
        self.context(prv, st & SUM != 0)
    }
    fn context(&self, prv: u8, sum: bool) -> usize {
        match prv {
            PRV_U if self.user.is_some() => 3,
            PRV_M => 0,
            _ if self.csr.satp >> 31 == 0 => 0,
            PRV_S => 1 + sum as usize,
            _ => 3,
        }
    }

    // ------------------------------------------------------------ device bus

    /// Device register read; None = access fault.
    pub(crate) fn mmio_read(&mut self, pa: u64, size: u32) -> Option<u32> {
        let pa = u32::try_from(pa).ok()?;
        let (base, off) = (pa & !0xfff, pa & 0xfff);
        if (N2D_UART_BASE..N2D_UART_BASE + 8).contains(&pa) {
            self.dirty = true;
            return (size == 1).then(|| self.uart.read(off) as u32);
        }
        if size != 4 {
            return None;
        }
        let v = match base {
            N2D_TEST_BASE => 0,
            N2D_SYSINFO_BASE => match off {
                N2D_SYSINFO_MAGIC => N2D_SYSINFO_MAGIC_VALUE,
                N2D_SYSINFO_VERSION => 1,
                N2D_SYSINFO_RAM_SIZE => (self.mem.bytes().len() - RAM_OFF) as u32,
                N2D_SYSINFO_TIMEBASE_HZ => self.timebase,
                N2D_SYSINFO_FEATURES => {
                    N2D_FEAT_BLK | N2D_FEAT_FB | N2D_FEAT_AUDIO | N2D_FEAT_INPUT | N2D_FEAT_NET
                }
                N2D_SYSINFO_RTC_LO => self.rtc as u32,
                N2D_SYSINFO_RTC_HI => (self.rtc >> 32) as u32,
                _ => 0,
            },
            N2D_BLK_BASE => self.blk.read(off),
            N2D_FB_BASE => self.fb.read(off),
            N2D_AUDIO_BASE => {
                self.audio.sync(self.mtime);
                self.audio.read(off)
            }
            N2D_INPUT_BASE => {
                self.dirty = true;
                self.input.read(off)
            }
            N2D_NET_BASE => self.net.read(off),
            N2D_NET_RX_BASE => self.net.read(0x1000 + off),
            _ if pa >> 16 == N2D_CLINT_BASE >> 16 => match pa {
                N2D_CLINT_MSIP => self.msip as u32,
                N2D_CLINT_MTIMECMP => self.mtimecmp as u32,
                _ if pa == N2D_CLINT_MTIMECMP + 4 => (self.mtimecmp >> 32) as u32,
                N2D_CLINT_MTIME => self.mtime as u32,
                _ if pa == N2D_CLINT_MTIME + 4 => (self.mtime >> 32) as u32,
                _ => 0,
            },
            _ if (N2D_PLIC_BASE..N2D_PLIC_BASE + N2D_PLIC_SIZE).contains(&pa) => {
                self.dirty = true;
                self.plic.read(pa - N2D_PLIC_BASE)
            }
            _ => return None,
        };
        Some(v)
    }

    /// Device register write; None = access fault.
    pub(crate) fn mmio_write(&mut self, pa: u64, size: u32, v: u32) -> Option<()> {
        let pa = u32::try_from(pa).ok()?;
        let (base, off) = (pa & !0xfff, pa & 0xfff);
        if (N2D_UART_BASE..N2D_UART_BASE + 8).contains(&pa) {
            self.dirty |= off != 0;
            return (size == 1).then(|| self.uart.write(off, v as u8));
        }
        if size != 4 {
            return None;
        }
        match base {
            N2D_TEST_BASE if off == 0 => self.finish(v),
            N2D_TEST_BASE | N2D_SYSINFO_BASE | N2D_NET_RX_BASE => {}
            N2D_BLK_BASE => self.blk.write(off, v),
            N2D_FB_BASE => {
                self.dirty = true;
                if self.fb.write(off, v) {
                    self.present();
                }
            }
            N2D_AUDIO_BASE => {
                self.dirty = true;
                self.audio.sync(self.mtime);
                self.audio.write(off, v);
            }
            N2D_INPUT_BASE => {
                self.dirty = true;
                self.input.write(off, v);
            }
            N2D_NET_BASE => {
                self.dirty |= off < N2D_NET_TX_BUF;
                self.net.write(off, v);
            }
            _ if pa >> 16 == N2D_CLINT_BASE >> 16 => {
                self.dirty = true;
                match pa {
                    N2D_CLINT_MSIP => self.msip = v & 1 != 0,
                    N2D_CLINT_MTIMECMP => set_word(&mut self.mtimecmp, false, v),
                    _ if pa == N2D_CLINT_MTIMECMP + 4 => set_word(&mut self.mtimecmp, true, v),
                    _ => {}
                }
            }
            _ if (N2D_PLIC_BASE..N2D_PLIC_BASE + N2D_PLIC_SIZE).contains(&pa) => {
                self.dirty = true;
                self.plic.write(pa - N2D_PLIC_BASE, v);
            }
            _ => return None,
        }
        Some(())
    }

    fn finish(&mut self, v: u32) {
        let status = match v & 0xffff {
            N2D_TEST_PASS => Status::HaltOk,
            N2D_TEST_FAIL => Status::HaltFail,
            N2D_TEST_RESET => Status::Reset,
            _ => return,
        };
        self.halt = Some(status);
        self.exit_code = if status == Status::HaltFail { v >> 16 } else { 0 };
        self.dirty = true; // leave the interpreter loop
    }

    fn present(&mut self) {
        let len = (self.fb.width * self.fb.height * 4) as usize;
        self.shown.0.clear();
        self.shown.0.extend_from_slice(&self.mem.bytes()[FB_OFF..FB_OFF + len]);
        self.shown.1 = self.fb.width;
        self.shown.2 = self.fb.height;
    }
}

fn set_word(value: &mut u64, high: bool, word: u32) {
    *value = if high {
        *value & 0xffff_ffff | (word as u64) << 32
    } else {
        *value & !0xffff_ffff | word as u64
    };
}
