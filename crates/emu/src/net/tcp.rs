//! The gateway's end of the guest's TCP connections (RFC 9293), always the passive side.
//!
//! The cable never loses or reorders frames by itself: only a guest that runs out of memory does.
//! So there is no congestion control, no queue for segments out of order and no TIME_WAIT, just a
//! timer and duplicate ACKs that go back to the first unacknowledged byte.
use super::{be16, be32, checksum, pseudo};
use std::collections::VecDeque;

const FIN: u8 = 1;
const SYN: u8 = 2;
const RST: u8 = 4;
const PSH: u8 = 8;
const ACK: u8 = 16;

const MSS: u32 = 1460;
/// Bytes the guest may have sent and the application not yet taken.
const RECEIVE_MAX: u32 = 65535;
/// Bytes waiting to be acknowledged by the guest.
const SEND_MAX: usize = 65536;
const TIMEOUT_MS: u64 = 500;
const RETRIES: u32 = 10;

fn before(a: u32, b: u32) -> bool {
    (a.wrapping_sub(b) as i32) < 0
}

#[derive(Default, Debug)]
pub struct Segment {
    seq: u32,
    ack: u32,
    flags: u8,
    window: u16,
    /// Of the MSS option; only looked at, and sent, together with SYN.
    mss: Option<u16>,
    data: Vec<u8>,
}

impl Segment {
    /// The checksum has already been verified. None if malformed.
    pub fn decode(b: &[u8]) -> Option<Segment> {
        let header = (b[12] >> 4) as usize * 4;
        if header < 20 || header > b.len() {
            return None;
        }
        let mut mss = None;
        let mut o = &b[20..header];
        while let [kind, rest @ ..] = o {
            match (*kind, rest) {
                (1, _) => o = rest,
                (0, _) | (_, []) => break,
                (kind, [len, ..]) => {
                    let len = *len as usize;
                    if len < 2 || len > o.len() {
                        break;
                    }
                    if kind == 2 && len == 4 {
                        mss = Some(be16(o, 2));
                    }
                    o = &o[len..];
                }
            }
        }
        Some(Segment {
            seq: be32(b, 4),
            ack: be32(b, 8),
            flags: b[13],
            window: be16(b, 14),
            mss,
            data: b[header..].to_vec(),
        })
    }

    pub fn encode(&self, src: u32, sport: u16, dst: u32, dport: u16) -> Vec<u8> {
        let header: usize = if self.mss.is_some() { 24 } else { 20 };
        let mut b = Vec::with_capacity(header + self.data.len());
        b.extend(sport.to_be_bytes());
        b.extend(dport.to_be_bytes());
        b.extend(self.seq.to_be_bytes());
        b.extend(self.ack.to_be_bytes());
        b.extend([(header as u8) << 2, self.flags]);
        b.extend(self.window.to_be_bytes());
        b.extend([0; 4]);
        if let Some(m) = self.mss {
            b.extend([2, 4]);
            b.extend(m.to_be_bytes());
        }
        b.extend(&self.data);
        let sum = checksum(pseudo(src, dst, 6, b.len()), &b);
        b[16..18].copy_from_slice(&sum.to_be_bytes());
        b
    }

    /// Is it the beginning of a connection?
    pub fn opens(&self) -> bool {
        self.flags & (SYN | ACK | RST) == SYN
    }

    /// The RST that answers a segment nobody wants; nothing answers a RST.
    pub fn refusal(&self) -> Option<Segment> {
        if self.flags & RST != 0 {
            None
        } else if self.flags & ACK != 0 {
            Some(Segment { seq: self.ack, flags: RST, ..Segment::default() })
        } else {
            let len = self.data.len() as u32 + (self.flags & SYN != 0) as u32 + (self.flags & FIN != 0) as u32;
            Some(Segment { ack: self.seq.wrapping_add(len), flags: RST | ACK, ..Segment::default() })
        }
    }
}

#[derive(PartialEq, Debug)]
enum State {
    /// Waiting for the application to accept or refuse.
    Pending,
    SynReceived,
    Open,
    /// The application wants a RST sent.
    Aborting,
    Dead,
}

pub struct Flow {
    state: State,
    /// Bytes from `una` on; the FIN, if any, comes after them.
    out: VecDeque<u8>,
    fin_queued: bool,
    fin_acked: bool,
    una: u32,
    next: u32,
    /// Highest sequence number sent.
    max: u32,
    window: u32,
    mss: u32,
    dup_acks: u32,
    retries: u32,
    timer: Option<u64>,

    /// Bytes for the application.
    input: VecDeque<u8>,
    rcv_next: u32,
    /// Right edge of the window last advertised.
    edge: u32,
    peer_fin: bool,
    ack_now: bool,
}

impl Flow {
    pub fn new(syn: &Segment, iss: u32, accepted: bool) -> Flow {
        let rcv_next = syn.seq.wrapping_add(1);
        Flow {
            state: if accepted { State::SynReceived } else { State::Pending },
            out: VecDeque::new(),
            fin_queued: false,
            fin_acked: false,
            una: iss,
            next: iss,
            max: iss,
            window: syn.window as u32,
            mss: (syn.mss.unwrap_or(536) as u32).clamp(64, MSS),
            dup_acks: 0,
            retries: 0,
            timer: None,
            input: VecDeque::new(),
            rcv_next,
            edge: rcv_next,
            peer_fin: false,
            ack_now: false,
        }
    }

    // ---- application side

    #[cfg_attr(target_arch = "wasm32", allow(dead_code))] // for relays only, like abort
    pub fn accept(&mut self) {
        if self.state == State::Pending {
            self.state = State::SynReceived;
        }
    }
    /// Refuse a pending connection or cut an open one.
    #[cfg_attr(target_arch = "wasm32", allow(dead_code))]
    pub fn abort(&mut self) {
        if self.state != State::Dead {
            self.state = State::Aborting;
        }
    }
    pub fn input(&mut self) -> &mut VecDeque<u8> {
        &mut self.input
    }
    /// The guest has finished sending and everything has been taken.
    pub fn at_end(&self) -> bool {
        self.peer_fin && self.input.is_empty()
    }
    pub fn space(&self) -> usize {
        if self.fin_queued || self.state != State::Open { 0 } else { SEND_MAX.saturating_sub(self.out.len()) }
    }
    /// The caller has looked at `space` (a little more does no harm).
    pub fn send(&mut self, data: &[u8]) {
        if !self.fin_queued {
            self.out.extend(data);
        }
    }
    /// Nothing more to send.
    pub fn close(&mut self) {
        self.fin_queued = true;
    }

    // ---- network side

    pub fn finished(&self) -> bool {
        self.state == State::Dead || (self.fin_acked && self.at_end())
    }
    pub fn deadline(&self) -> u64 {
        self.timer.unwrap_or(u64::MAX)
    }
    /// Is it a SYN for a new connection from a guest that has forgotten this one?
    pub fn restarts(&self, s: &Segment) -> bool {
        s.opens() && s.seq.wrapping_add(1) != self.rcv_next && self.state == State::Open
    }

    pub fn receive(&mut self, s: &Segment) {
        if s.flags & RST != 0 {
            if s.seq == self.rcv_next || (before(self.rcv_next, s.seq) && before(s.seq, self.edge)) {
                self.state = State::Dead;
            }
            return;
        }
        if s.flags & SYN != 0 {
            if self.state == State::SynReceived {
                self.next = self.una; // our SYN-ACK got lost
            } else {
                self.ack_now = self.state == State::Open;
            }
            return;
        }
        if s.flags & ACK == 0 || self.state == State::Pending {
            return;
        }
        if before(self.max, s.ack) {
            self.ack_now = self.state == State::Open;
            return;
        }
        self.acknowledged(s);
        if self.state == State::Open {
            self.take_data(s);
        }
    }

    fn acknowledged(&mut self, s: &Segment) {
        let was = std::mem::replace(&mut self.window, s.window as u32);
        if before(s.ack, self.una) {
            self.window = was;
            return;
        }
        if was == 0 && self.window != 0 {
            self.next = self.una; // what went out as a probe may have been refused
            self.timer = None;
        }
        let acked = s.ack.wrapping_sub(self.una);
        if acked == 0 {
            if self.window == 0 {
                self.retries = 0; // the guest is alive, it just does not read
            } else if s.data.is_empty() && s.flags & FIN == 0 && self.window == was && self.una != self.max {
                self.dup_acks += 1;
                if self.dup_acks == 3 {
                    self.next = self.una;
                }
            }
            return;
        }
        (self.dup_acks, self.retries, self.timer) = (0, 0, None);
        self.una = s.ack;
        if before(self.next, self.una) {
            self.next = self.una;
        }
        if self.state == State::SynReceived {
            self.state = State::Open;
            return;
        }
        let bytes = (acked as usize).min(self.out.len());
        self.out.drain(..bytes);
        self.fin_acked |= acked as usize > bytes;
    }

    fn take_data(&mut self, s: &Segment) {
        let (len, fin) = (s.data.len() as u32, s.flags & FIN != 0);
        if len == 0 && !fin && s.seq == self.rcv_next {
            return;
        }
        self.ack_now = true;
        let old = self.rcv_next.wrapping_sub(s.seq);
        if old as i32 > len as i32 || (old as i32) < 0 || self.peer_fin {
            return; // nothing new, or something missing before it
        }
        let new = &s.data[old as usize..];
        let room = self.edge.wrapping_sub(self.rcv_next) as usize;
        let take = new.len().min(room);
        self.input.extend(&new[..take]);
        self.rcv_next = self.rcv_next.wrapping_add(take as u32);
        if fin && take == new.len() {
            self.peer_fin = true;
            self.rcv_next = self.rcv_next.wrapping_add(1);
        }
    }

    fn segment(&mut self, seq: u32, flags: u8, data: Vec<u8>) -> Segment {
        if self.state != State::Aborting {
            let edge = self.rcv_next.wrapping_add(RECEIVE_MAX.saturating_sub(self.input.len() as u32));
            if before(self.edge, edge) {
                self.edge = edge;
            }
        }
        if before(self.edge, self.rcv_next) {
            self.edge = self.rcv_next;
        }
        self.ack_now = false;
        let window = self.edge.wrapping_sub(self.rcv_next) as u16;
        let mss = (flags & SYN != 0).then_some(MSS as u16);
        Segment { seq, ack: self.rcv_next, flags, window, mss, data }
    }

    /// Everything that can be sent now. `ms` = ticks per millisecond.
    pub fn output(&mut self, now: u64, ms: u64, to: &mut Vec<Segment>) {
        if self.state == State::Aborting {
            let s = self.segment(self.max, RST | ACK, Vec::new());
            to.push(s);
            self.state = State::Dead;
        }
        if matches!(self.state, State::Dead | State::Pending) {
            self.timer = None;
            return;
        }
        let mut probe = false;
        if self.timer.is_some_and(|t| t <= now) {
            self.timer = None;
            self.retries += 1;
            if self.retries > RETRIES {
                self.state = State::Aborting;
                return self.output(now, ms, to);
            }
            self.next = self.una;
            probe = true;
        }
        if self.state == State::SynReceived {
            if self.next == self.una {
                let s = self.segment(self.una, SYN | ACK, Vec::new());
                to.push(s);
                self.next = self.una.wrapping_add(1);
                self.max = self.next;
            }
        } else {
            self.send_data(probe, to);
            // The application has made room: tell a guest that may be waiting for it.
            let room = RECEIVE_MAX.saturating_sub(self.input.len() as u32);
            let known = self.edge.wrapping_sub(self.rcv_next);
            if !self.peer_fin && room >= known + RECEIVE_MAX / 2 {
                self.ack_now = true;
            }
            if self.ack_now {
                // inside the guest's window, or it would not look at it
                let edge = self.una.wrapping_add(self.window);
                let seq = if before(edge, self.max) { edge } else { self.max };
                let s = self.segment(seq, ACK, Vec::new());
                to.push(s);
            }
        }
        let waiting = self.una != self.max || !self.out.is_empty() || (self.fin_queued && !self.fin_acked);
        if !waiting {
            self.timer = None;
        } else if self.timer.is_none() {
            self.timer = Some(now + (TIMEOUT_MS * ms << self.retries.min(6)));
        }
    }

    fn send_data(&mut self, mut probe: bool, to: &mut Vec<Segment>) {
        loop {
            let sent = self.next.wrapping_sub(self.una) as usize;
            if self.fin_acked || sent > self.out.len() {
                return; // the FIN is out
            }
            let left = self.out.len() - sent;
            let mut n = left.min(self.mss as usize).min((self.window as usize).saturating_sub(sent));
            if n == 0 && left > 0 && std::mem::take(&mut probe) {
                n = 1;
            } else if n < left && n < self.mss as usize && sent > 0 {
                return; // not worth a small segment: an ACK will come
            }
            let fin = self.fin_queued && n == left;
            if n == 0 && !fin {
                return;
            }
            let data: Vec<u8> = self.out.range(sent..sent + n).copied().collect();
            let flags = ACK | if n == left { PSH } else { 0 } | if fin { FIN } else { 0 };
            let s = self.segment(self.next, flags, data);
            to.push(s);
            self.next = self.next.wrapping_add(n as u32 + fin as u32);
            if before(self.max, self.next) {
                self.max = self.next;
            }
        }
    }
}
