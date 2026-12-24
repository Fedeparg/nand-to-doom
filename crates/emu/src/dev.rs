//! Devices (MACHINE.md §3 and §4). Each one is plain state plus register reads and writes; time
//! arrives as an `mtime` argument and interrupt outputs are levels the machine samples.
use n2d_defs::*;
use std::collections::VecDeque;

/// Append to a bounded queue; when full the new item is dropped.
fn push_bounded<T>(q: &mut VecDeque<T>, item: T, max: usize) -> bool {
    let ok = q.len() < max;
    if ok {
        q.push_back(item);
    }
    ok
}

// ---------------------------------------------------------------- PLIC

/// Level-triggered PLIC: a source is pending while its line is high and it is not being serviced.
#[derive(Default)]
pub struct Plic {
    priority: [u8; 32],
    enable: [u32; 2],
    threshold: [u8; 2],
    /// Claimed and not yet completed.
    serving: u32,
    /// Input lines, bit per source.
    pub lines: u32,
}

impl Plic {
    fn pending(&self) -> u32 {
        self.lines & !self.serving & !1
    }

    /// Highest-priority pending enabled source with its priority; ties go to the lowest number.
    fn best(&self, ctx: usize) -> Option<(u8, u32)> {
        let mut best = None;
        let mut set = self.pending() & self.enable[ctx];
        while set != 0 {
            let src = set.trailing_zeros();
            set &= set - 1;
            let p = self.priority[src as usize];
            if p > best.map_or(0, |(bp, _)| bp) {
                best = Some((p, src));
            }
        }
        best
    }

    /// External interrupt output of a context.
    pub fn output(&self, ctx: usize) -> bool {
        self.best(ctx).is_some_and(|(p, _)| p > self.threshold[ctx])
    }

    pub fn read(&mut self, off: u32) -> u32 {
        match off {
            0..=0x7f => self.priority[(off / 4) as usize] as u32,
            0x1000 => self.pending(),
            0x2000 => self.enable[0],
            0x2080 => self.enable[1],
            0x20_0000 | 0x20_1000 => self.threshold[(off >> 12 & 1) as usize] as u32,
            0x20_0004 | 0x20_1004 => match self.best((off >> 12 & 1) as usize) {
                Some((_, src)) => {
                    self.serving |= 1 << src;
                    src
                }
                None => 0,
            },
            _ => 0,
        }
    }

    pub fn write(&mut self, off: u32, v: u32) {
        match off {
            4..=0x7f => self.priority[(off / 4) as usize] = (v & 7) as u8,
            0x2000 => self.enable[0] = v & !1,
            0x2080 => self.enable[1] = v & !1,
            0x20_0000 | 0x20_1000 => self.threshold[(off >> 12 & 1) as usize] = (v & 7) as u8,
            0x20_0004 | 0x20_1004 => {
                let ctx = (off >> 12 & 1) as usize;
                if v < 32 && self.enable[ctx] >> v & 1 != 0 {
                    self.serving &= !(1 << v);
                }
            }
            _ => {}
        }
    }
}

// ---------------------------------------------------------------- UART

pub const UART_RX_QUEUE: usize = 256;
/// Transmitted bytes kept for a host that does not drain them.
const UART_TX_KEEP: usize = 1 << 20;

#[derive(Default)]
pub struct Uart {
    ier: u8,
    lcr: u8,
    mcr: u8,
    scr: u8,
    divisor: [u8; 2],
    rx: VecDeque<u8>,
    pub tx: VecDeque<u8>,
}

impl Uart {
    /// Back to power-on state; bytes already transmitted still belong to the host.
    pub fn reset(&mut self) {
        *self = Uart { tx: std::mem::take(&mut self.tx), ..Uart::default() };
    }
    pub fn receive(&mut self, byte: u8) {
        push_bounded(&mut self.rx, byte, UART_RX_QUEUE);
    }
    pub fn rx_space(&self) -> usize {
        UART_RX_QUEUE - self.rx.len()
    }
    pub fn irq(&self) -> bool {
        self.ier & 1 != 0 && !self.rx.is_empty()
    }
    fn dlab(&self) -> bool {
        self.lcr & 0x80 != 0
    }
    pub fn read(&mut self, off: u32) -> u8 {
        match off {
            0 | 1 if self.dlab() => self.divisor[off as usize],
            0 => self.rx.pop_front().unwrap_or(0),
            1 => self.ier,
            2 => 0xc0 | if self.irq() { 4 } else { 1 },
            3 => self.lcr,
            4 => self.mcr,
            5 => 0x60 | !self.rx.is_empty() as u8,
            7 => self.scr,
            _ => 0,
        }
    }
    pub fn write(&mut self, off: u32, v: u8) {
        match off {
            0 | 1 if self.dlab() => self.divisor[off as usize] = v,
            0 => {
                if self.tx.len() == UART_TX_KEEP {
                    self.tx.pop_front();
                }
                self.tx.push_back(v);
            }
            1 => self.ier = v & 0x0f,
            3 => self.lcr = v,
            4 => self.mcr = v,
            7 => self.scr = v,
            _ => {}
        }
    }
}

// ---------------------------------------------------------------- BLK

#[derive(Default)]
pub struct Blk {
    pub image: Vec<u8>,
    sector: u32,
    failed: bool,
    buffer: Vec<u32>,
    /// Bumped by every sector written.
    pub dirty_seq: u32,
    /// Completed flush commands.
    pub flush_seq: u32,
    /// Sectors written since the host last took the list, one bit each.
    dirty: Vec<u64>,
}

const SECTOR: usize = N2D_SECTOR_SIZE as usize;

impl Blk {
    pub fn attach(&mut self, image: Vec<u8>) {
        self.dirty = vec![0; image.len().div_ceil(SECTOR * 64)];
        self.image = image;
    }
    /// Registers back to power-on values; the medium stays.
    pub fn reset(&mut self) {
        self.sector = 0;
        self.failed = false;
        self.buffer = vec![0; SECTOR / 4];
    }
    pub fn capacity(&self) -> u32 {
        (self.image.len() / SECTOR) as u32
    }
    /// Sectors written since they were last taken, ascending; those beyond `max` stay for the next call.
    pub fn take_dirty(&mut self, max: usize) -> Vec<u32> {
        let mut out = Vec::new();
        for (i, w) in self.dirty.iter_mut().enumerate() {
            while *w != 0 {
                if out.len() == max {
                    return out;
                }
                out.push(i as u32 * 64 + w.trailing_zeros());
                *w &= *w - 1;
            }
        }
        out
    }
    pub fn read(&self, off: u32) -> u32 {
        match off {
            N2D_BLK_CAPACITY => self.capacity(),
            N2D_BLK_SECTOR => self.sector,
            N2D_BLK_STATUS => self.failed as u32 * N2D_BLK_STATUS_ERROR,
            0x200..=0x3ff => self.buffer[(off - N2D_BLK_BUFFER) as usize / 4],
            _ => 0,
        }
    }
    pub fn write(&mut self, off: u32, v: u32) {
        match off {
            N2D_BLK_SECTOR => self.sector = v,
            N2D_BLK_CMD => self.failed = !self.command(v),
            0x200..=0x3ff => self.buffer[(off - N2D_BLK_BUFFER) as usize / 4] = v,
            _ => {}
        }
    }
    fn command(&mut self, cmd: u32) -> bool {
        let in_range = self.sector < self.capacity();
        let start = self.sector as usize * SECTOR;
        match cmd {
            N2D_BLK_CMD_READ if in_range => {
                for (w, b) in self.buffer.iter_mut().zip(self.image[start..].chunks_exact(4)) {
                    *w = u32::from_le_bytes(b.try_into().unwrap());
                }
                true
            }
            N2D_BLK_CMD_WRITE if in_range => {
                for (w, b) in self.buffer.iter().zip(self.image[start..].chunks_exact_mut(4)) {
                    b.copy_from_slice(&w.to_le_bytes());
                }
                self.dirty[self.sector as usize / 64] |= 1 << (self.sector % 64);
                self.dirty_seq = self.dirty_seq.wrapping_add(1);
                true
            }
            N2D_BLK_CMD_FLUSH => {
                self.flush_seq = self.flush_seq.wrapping_add(1);
                true
            }
            _ => false,
        }
    }
}

// ---------------------------------------------------------------- FB

pub struct Fb {
    pub width: u32,
    pub height: u32,
    pub seq: u32,
    pub vbl_enable: bool,
    vbl_pending: bool,
    /// `mtime / period` at the last synchronisation.
    vbl_count: u64,
    pub period: u64,
}

impl Fb {
    pub fn new(timebase: u32) -> Self {
        Fb {
            width: N2D_FB_DEFAULT_WIDTH,
            height: N2D_FB_DEFAULT_HEIGHT,
            seq: 0,
            vbl_enable: false,
            vbl_pending: false,
            vbl_count: 0,
            period: (timebase / N2D_FB_VBL_HZ).max(1) as u64,
        }
    }
    pub fn sync(&mut self, now: u64) {
        let count = now / self.period;
        if count != self.vbl_count {
            self.vbl_count = count;
            self.vbl_pending = true;
        }
    }
    pub fn next_event(&self) -> u64 {
        (self.vbl_count + 1) * self.period
    }
    pub fn irq(&self) -> bool {
        self.vbl_enable && self.vbl_pending
    }
    pub fn read(&self, off: u32) -> u32 {
        match off {
            N2D_FB_WIDTH => self.width,
            N2D_FB_HEIGHT => self.height,
            N2D_FB_SEQ => self.seq,
            N2D_FB_VBL_CTRL => self.vbl_enable as u32,
            N2D_FB_VBL_STATUS => self.vbl_pending as u32,
            _ => 0,
        }
    }
    /// Returns true when the write presents a frame.
    pub fn write(&mut self, off: u32, v: u32) -> bool {
        match off {
            N2D_FB_WIDTH if v != 0 && v <= N2D_FB_MAX_WIDTH && v % 8 == 0 => self.width = v,
            N2D_FB_HEIGHT if v != 0 && v <= N2D_FB_MAX_HEIGHT && v % 2 == 0 => self.height = v,
            N2D_FB_PRESENT => {
                self.seq = self.seq.wrapping_add(1);
                return true;
            }
            N2D_FB_VBL_CTRL => self.vbl_enable = v & 1 != 0,
            N2D_FB_VBL_STATUS if v & 1 != 0 => self.vbl_pending = false,
            _ => {}
        }
        false
    }
}

// ---------------------------------------------------------------- AUDIO

/// Consumed frames kept for a host that does not drain them.
const AUDIO_KEEP: usize = 65536;

pub struct Audio {
    pub rate: u32,
    watermark: u32,
    irq_enable: bool,
    fifo: VecDeque<u32>,
    timebase: u32,
    /// `mtime` up to which consumption has been accounted.
    synced: u64,
    /// Frames the device has played, waiting for the host.
    pub played: VecDeque<u32>,
}

impl Audio {
    pub fn new(timebase: u32) -> Self {
        Audio {
            rate: N2D_AUDIO_DEFAULT_RATE,
            watermark: 0,
            irq_enable: false,
            fifo: VecDeque::new(),
            timebase,
            synced: 0,
            played: VecDeque::new(),
        }
    }
    fn period(&self) -> u64 {
        (self.timebase / self.rate).max(1) as u64
    }
    /// One frame leaves the FIFO at every `mtime` that is a multiple of the period.
    pub fn sync(&mut self, now: u64) {
        let p = self.period();
        let due = now / p - self.synced / p;
        self.synced = now;
        let n = due.min(self.fifo.len() as u64) as usize;
        self.played.extend(self.fifo.drain(..n));
        let excess = self.played.len().saturating_sub(AUDIO_KEEP);
        self.played.drain(..excess);
    }
    /// When the interrupt line will rise by itself, if it will. Requires `sync(now)` done.
    pub fn next_event(&self) -> Option<u64> {
        let level = self.fifo.len() as u32;
        if !self.irq_enable || self.watermark == 0 || level < self.watermark {
            return None;
        }
        let p = self.period();
        Some((self.synced / p + (level - self.watermark + 1) as u64) * p)
    }
    pub fn irq(&self) -> bool {
        self.irq_enable && (self.fifo.len() as u32) < self.watermark
    }
    pub fn read(&self, off: u32) -> u32 {
        match off {
            N2D_AUDIO_RATE => self.rate,
            N2D_AUDIO_LEVEL => self.fifo.len() as u32,
            N2D_AUDIO_WATERMARK => self.watermark,
            N2D_AUDIO_CTRL => self.irq_enable as u32,
            _ => 0,
        }
    }
    pub fn write(&mut self, off: u32, v: u32) {
        match off {
            N2D_AUDIO_RATE if matches!(v, 11025 | 22050 | 44100) => self.rate = v,
            N2D_AUDIO_PUSH => {
                push_bounded(&mut self.fifo, v, N2D_AUDIO_FIFO_FRAMES as usize);
            }
            N2D_AUDIO_WATERMARK => self.watermark = v,
            N2D_AUDIO_CTRL => self.irq_enable = v & 1 != 0,
            _ => {}
        }
    }
}

// ---------------------------------------------------------------- INPUT

#[derive(Default)]
pub struct Input {
    queue: VecDeque<u32>,
    irq_enable: bool,
}

impl Input {
    pub fn push(&mut self, event: u32) {
        push_bounded(&mut self.queue, event, N2D_INPUT_QUEUE as usize);
    }
    pub fn irq(&self) -> bool {
        self.irq_enable && !self.queue.is_empty()
    }
    pub fn read(&mut self, off: u32) -> u32 {
        match off {
            N2D_INPUT_COUNT => self.queue.len() as u32,
            N2D_INPUT_POP => self.queue.pop_front().unwrap_or(0),
            N2D_INPUT_CTRL => self.irq_enable as u32,
            _ => 0,
        }
    }
    pub fn write(&mut self, off: u32, v: u32) {
        if off == N2D_INPUT_CTRL {
            self.irq_enable = v & 1 != 0;
        }
    }
}

// ---------------------------------------------------------------- NET

const NET_RX_QUEUE: usize = 64;
const NET_TX_QUEUE: usize = 256;
const NET_BUF: usize = 0x800;
const MAC: [u8; 6] = [0x52, 0x54, 0x00, 0x12, 0x34, 0x56];

pub struct Net {
    tx_buf: Vec<u8>,
    rx_buf: Vec<u8>,
    rx_len: u32,
    rx_queue: VecDeque<Vec<u8>>,
    pub tx_queue: VecDeque<Vec<u8>>,
    irq_enable: bool,
}

impl Default for Net {
    fn default() -> Self {
        Net {
            tx_buf: vec![0; NET_BUF],
            rx_buf: vec![0; NET_BUF],
            rx_len: 0,
            rx_queue: VecDeque::new(),
            tx_queue: VecDeque::new(),
            irq_enable: false,
        }
    }
}

fn word(b: &[u8], off: usize) -> u32 {
    b.get(off..off + 4).map_or(0, |w| u32::from_le_bytes(w.try_into().unwrap()))
}

impl Net {
    /// A frame from the host; false if it was dropped (queue full or bad length).
    pub fn receive(&mut self, frame: Vec<u8>) -> bool {
        if !(14..=N2D_NET_MTU_FRAME as usize).contains(&frame.len()) {
            return false;
        }
        let ok = push_bounded(&mut self.rx_queue, frame, NET_RX_QUEUE);
        if self.rx_len == 0 {
            self.load_next();
        }
        ok
    }
    fn load_next(&mut self) {
        self.rx_len = 0;
        if let Some(f) = self.rx_queue.pop_front() {
            self.rx_buf[..f.len()].copy_from_slice(&f);
            self.rx_len = f.len() as u32;
        }
    }
    /// Would another frame fit?
    pub fn has_room(&self) -> bool {
        self.rx_queue.len() < NET_RX_QUEUE
    }
    pub fn irq(&self) -> bool {
        self.irq_enable && self.rx_len > 0
    }
    /// `off` runs over both pages: registers and TX buffer, then the RX buffer.
    pub fn read(&self, off: u32) -> u32 {
        match off {
            N2D_NET_MAC_LO => word(&MAC, 0),
            N2D_NET_MAC_HI => MAC[4] as u32 | (MAC[5] as u32) << 8,
            N2D_NET_RX_LEN => self.rx_len,
            N2D_NET_CTRL => self.irq_enable as u32,
            0x800..=0xfff => word(&self.tx_buf, (off - N2D_NET_TX_BUF) as usize),
            0x1000.. => word(&self.rx_buf, (off - 0x1000) as usize),
            _ => 0,
        }
    }
    pub fn write(&mut self, off: u32, v: u32) {
        match off {
            N2D_NET_TX_LEN if (14..=N2D_NET_MTU_FRAME).contains(&v) => {
                push_bounded(&mut self.tx_queue, self.tx_buf[..v as usize].to_vec(), NET_TX_QUEUE);
            }
            N2D_NET_RX_ACK => self.load_next(),
            N2D_NET_CTRL => self.irq_enable = v & 1 != 0,
            0x800..=0xfff => {
                let o = (off - N2D_NET_TX_BUF) as usize;
                self.tx_buf[o..o + 4].copy_from_slice(&v.to_le_bytes());
            }
            _ => {}
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn plic_priority_claim_complete() {
        let mut p = Plic::default();
        p.write(4 * 3, 2);
        p.write(4 * 5, 7);
        p.write(4 * 10, 7);
        p.write(0x2080, 1 << 3 | 1 << 5 | 1 << 10);
        p.lines = 1 << 3 | 1 << 5 | 1 << 10;
        assert!(p.output(1) && !p.output(0));
        assert_eq!(p.read(0x1000), p.lines);
        assert_eq!(p.read(0x20_1004), 5); // tie with 10: lowest number
        assert_eq!(p.read(0x20_1004), 10);
        assert_eq!(p.read(0x20_1004), 3);
        assert_eq!(p.read(0x20_1004), 0);
        assert!(!p.output(1));
        p.write(0x20_1004, 5); // line still high: pending again
        assert!(p.output(1));
        p.lines = 0;
        assert!(!p.output(1));
        assert_eq!(p.read(0x20_1004), 0);
    }

    #[test]
    fn plic_threshold_masks_output_not_claim() {
        let mut p = Plic::default();
        p.write(8, 3);
        p.write(0x2000, 4);
        p.lines = 4;
        p.write(0x20_0000, 3);
        assert!(!p.output(0));
        p.write(0x20_0000, 2);
        assert!(p.output(0));
        p.write(0x20_0000, 7);
        assert_eq!(p.read(0x20_0004), 2);
        p.write(8, 0); // priority 0 never interrupts
        p.write(0x20_0004, 2);
        p.write(0x20_0000, 0);
        assert!(!p.output(0));
        p.write(0, 7);
        assert_eq!(p.read(0), 0); // source 0 does not exist
    }

    #[test]
    fn uart_registers() {
        let mut u = Uart::default();
        assert_eq!((u.read(5), u.read(2), u.read(6)), (0x60, 0xc1, 0));
        u.receive(b'a');
        assert!(!u.irq());
        u.write(1, 1);
        assert!(u.irq());
        assert_eq!((u.read(5), u.read(2)), (0x61, 0xc4));
        u.write(3, 0x83);
        u.write(0, 12);
        assert_eq!((u.read(0), u.read(3)), (12, 0x83));
        u.write(3, 3);
        assert_eq!(u.read(0), b'a');
        assert_eq!((u.read(0), u.read(2)), (0, 0xc1));
        u.write(0, b'x');
        assert_eq!(u.tx, [b'x']);
        u.write(7, 0x5a);
        assert_eq!(u.read(7), 0x5a);
        (0..300).for_each(|i| u.receive(i as u8));
        assert_eq!(u.rx_space(), 0);
        assert_eq!((0..256).filter(|_| u.read(5) & 1 != 0 && { u.read(0); true }).count(), 256);
        assert_eq!(u.read(5), 0x60);
    }

    #[test]
    fn blk_read_write_errors() {
        let mut b = Blk::default();
        b.reset();
        assert_eq!(b.read(N2D_BLK_CAPACITY), 0);
        b.write(N2D_BLK_CMD, N2D_BLK_CMD_READ);
        assert_eq!(b.read(N2D_BLK_STATUS), N2D_BLK_STATUS_ERROR);
        b.attach((0..1024).map(|i| (i / 512 + 1) as u8).collect());
        assert_eq!(b.read(N2D_BLK_CAPACITY), 2);
        b.write(N2D_BLK_SECTOR, 1);
        b.write(N2D_BLK_CMD, N2D_BLK_CMD_READ);
        assert_eq!((b.read(N2D_BLK_STATUS), b.read(0x200), b.read(0x3fc)), (0, 0x0202_0202, 0x0202_0202));
        b.write(0x3fc, 0xdead_beef);
        b.write(N2D_BLK_SECTOR, 0);
        b.write(N2D_BLK_CMD, N2D_BLK_CMD_WRITE);
        assert_eq!(b.image[508..512], 0xdead_beef_u32.to_le_bytes());
        assert_eq!((b.dirty_seq, b.take_dirty(0), b.take_dirty(9), b.take_dirty(9)), (1, vec![], vec![0], vec![]));
        b.write(N2D_BLK_SECTOR, 2);
        b.write(N2D_BLK_CMD, N2D_BLK_CMD_WRITE);
        assert_eq!((b.read(N2D_BLK_STATUS), b.dirty_seq), (2, 1));
        b.write(N2D_BLK_CMD, N2D_BLK_CMD_FLUSH);
        assert_eq!((b.read(N2D_BLK_STATUS), b.flush_seq), (0, 1));
    }

    #[test]
    fn fb_mode_and_vblank() {
        let mut f = Fb::new(600);
        assert_eq!((f.read(0), f.read(4)), (640, 480));
        for bad in [0, 1032, 321] {
            f.write(N2D_FB_WIDTH, bad);
        }
        f.write(N2D_FB_HEIGHT, 201);
        assert_eq!((f.read(0), f.read(4)), (640, 480));
        f.write(N2D_FB_WIDTH, 320);
        f.write(N2D_FB_HEIGHT, 200);
        assert_eq!((f.read(0), f.read(4)), (320, 200));
        assert!(f.write(N2D_FB_PRESENT, 0));
        assert_eq!(f.read(N2D_FB_SEQ), 1);
        f.sync(9);
        assert_eq!((f.read(N2D_FB_VBL_STATUS), f.next_event()), (0, 10));
        f.sync(10);
        assert_eq!((f.read(N2D_FB_VBL_STATUS), f.irq()), (1, false));
        f.write(N2D_FB_VBL_CTRL, 1);
        assert!(f.irq());
        f.write(N2D_FB_VBL_STATUS, 1);
        f.sync(19);
        assert!(!f.irq());
        f.sync(20);
        assert!(f.irq());
    }

    #[test]
    fn audio_consumption() {
        let mut a = Audio::new(22050 * 10); // one frame every 10 ticks
        a.write(N2D_AUDIO_RATE, 8000);
        assert_eq!(a.read(N2D_AUDIO_RATE), 22050);
        a.sync(5);
        (0..4).for_each(|i| a.write(N2D_AUDIO_PUSH, i));
        a.sync(9);
        assert_eq!(a.read(N2D_AUDIO_LEVEL), 4);
        a.sync(10);
        assert_eq!(a.read(N2D_AUDIO_LEVEL), 3);
        a.write(N2D_AUDIO_WATERMARK, 2);
        assert_eq!(a.next_event(), None);
        a.write(N2D_AUDIO_CTRL, 1);
        assert_eq!((a.irq(), a.next_event()), (false, Some(30)));
        a.sync(29);
        assert!(!a.irq());
        a.sync(30);
        assert!(a.irq());
        a.sync(1000);
        assert_eq!((a.read(N2D_AUDIO_LEVEL), a.played.make_contiguous().to_vec()), (0, vec![0, 1, 2, 3]));
        (0..9000).for_each(|i| a.write(N2D_AUDIO_PUSH, i));
        assert_eq!(a.read(N2D_AUDIO_LEVEL), 8192);
    }

    #[test]
    fn input_queue() {
        let mut i = Input::default();
        assert_eq!((i.read(N2D_INPUT_POP), i.irq()), (0, false));
        (0..300).for_each(|e| i.push(1 << 24 | e));
        assert_eq!(i.read(N2D_INPUT_COUNT), 256);
        i.write(N2D_INPUT_CTRL, 1);
        assert!(i.irq());
        assert_eq!(i.read(N2D_INPUT_POP), 1 << 24);
        (0..255).for_each(|_| { i.read(N2D_INPUT_POP); });
        assert!(!i.irq());
    }

    #[test]
    fn net_frames() {
        let mut n = Net::default();
        assert_eq!((n.read(N2D_NET_MAC_LO), n.read(N2D_NET_MAC_HI)), (0x1200_5452, 0x5634));
        n.write(0x800, 0x0403_0201);
        n.write(N2D_NET_TX_LEN, 13);
        n.write(N2D_NET_TX_LEN, 1515);
        assert!(n.tx_queue.is_empty());
        n.write(N2D_NET_TX_LEN, 14);
        assert_eq!(n.tx_queue[0][..5], [1, 2, 3, 4, 0]);
        assert!(!n.receive(vec![0; 13]));
        assert!(n.receive(vec![7; 60]));
        assert!(n.receive(vec![9; 61]));
        n.write(N2D_NET_CTRL, 1);
        assert!(n.irq());
        assert_eq!((n.read(N2D_NET_RX_LEN), n.read(0x1000)), (60, 0x0707_0707));
        n.write(N2D_NET_RX_ACK, 1);
        assert_eq!((n.read(N2D_NET_RX_LEN), n.read(0x1000)), (61, 0x0909_0909));
        n.write(N2D_NET_RX_ACK, 1);
        assert!(!n.irq());
        // 1 in the buffer + 64 queued, the rest dropped
        assert_eq!((0..70).filter(|_| n.receive(vec![1; 20])).count(), 65);
    }
}
