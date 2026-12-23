//! The other end of the network cable: a gateway that lives inside the emulator.
//!
//! The guest sees the LAN 10.0.2.0/24 with one neighbour, 10.0.2.2, which answers ARP and ping,
//! leases 10.0.2.15 over DHCP, resolves names and serves a few web pages on port 80. These
//! built-in services are pure functions of the frames received and of `mtime`: replies leave a
//! fixed delay after the frame that caused them, so they are as reproducible as the CPU.
//!
//! With a `Host` (native builds, not in deterministic mode) the gateway is also a user-mode NAT:
//! it terminates the guest's TCP connections itself and relays the bytes through ordinary host
//! sockets, and forwards UDP. It only goes where `HostAccess` says, by default nowhere: a listed
//! port P of 10.0.2.2 is port P of the host's loopback interface, except for the built-in services.
mod http;
mod tcp;
#[cfg(not(target_arch = "wasm32"))]
mod host;
#[cfg(target_arch = "wasm32")]
#[path = "host_none.rs"]
mod host;

use host::Host;
use std::collections::{BTreeMap, VecDeque};
use tcp::{Flow, Segment};

pub const GATEWAY: u32 = ip(10, 0, 2, 2);
pub const GUEST: u32 = ip(10, 0, 2, 15);
const NETMASK: u32 = 0xffff_ff00;
const MAC: [u8; 6] = [0x52, 0x55, 10, 0, 2, 2];
const MTU: usize = 1500;

/// Names that always exist, with or without a real network.
const NAMES: [&str; 4] = ["n2d", "www.n2d", "gateway.n2d", "home.n2d"];

pub const fn ip(a: u8, b: u8, c: u8, d: u8) -> u32 {
    u32::from_be_bytes([a, b, c, d])
}

fn be16(b: &[u8], at: usize) -> u16 {
    u16::from_be_bytes([b[at], b[at + 1]])
}
fn be32(b: &[u8], at: usize) -> u32 {
    u32::from_be_bytes(b[at..at + 4].try_into().unwrap())
}

/// Internet checksum of the concatenation of a pseudo-header sum and `b`.
fn checksum(start: u32, b: &[u8]) -> u16 {
    let mut sum = start as u64;
    for w in b.chunks(2) {
        sum += (w[0] as u64) << 8 | *w.get(1).unwrap_or(&0) as u64;
    }
    while sum > 0xffff {
        sum = (sum >> 16) + (sum & 0xffff);
    }
    !(sum as u16)
}

fn pseudo(src: u32, dst: u32, proto: u8, len: usize) -> u32 {
    (src >> 16) + (src & 0xffff) + (dst >> 16) + (dst & 0xffff) + proto as u32 + len as u32
}

/// One TCP connection of the guest: its port, and where it believes to be connected to.
#[derive(Clone, Copy, PartialEq, Eq, PartialOrd, Ord, Debug)]
struct FlowId {
    guest: u32,
    guest_port: u16,
    addr: u32,
    port: u16,
}

/// Frames on their way to the guest.
struct Link {
    guest_mac: [u8; 6],
    out: VecDeque<(u64, Vec<u8>)>,
    delay: u64,
    ident: u16,
}

impl Link {
    /// Dropped if the guest is not taking the ones before, as on any full link.
    fn frame(&mut self, now: u64, dst: [u8; 6], ethertype: u16, payload: &[u8]) {
        if self.out.len() >= MAX_FRAMES {
            return;
        }
        let mut f = Vec::with_capacity(14 + payload.len());
        f.extend(dst);
        f.extend(MAC);
        f.extend(ethertype.to_be_bytes());
        f.extend(payload);
        self.out.push_back((now + self.delay, f));
    }

    fn ip(&mut self, now: u64, src: u32, dst: u32, proto: u8, payload: &[u8]) {
        let mut p = Vec::with_capacity(20 + payload.len());
        p.extend([0x45, 0]);
        p.extend((20 + payload.len() as u16).to_be_bytes());
        p.extend(self.ident.to_be_bytes());
        p.extend([0, 0, 64, proto, 0, 0]);
        p.extend(src.to_be_bytes());
        p.extend(dst.to_be_bytes());
        let sum = checksum(0, &p);
        p[10..12].copy_from_slice(&sum.to_be_bytes());
        p.extend(payload);
        self.ident = self.ident.wrapping_add(1);
        let mac = if dst == u32::MAX { [0xff; 6] } else { self.guest_mac };
        self.frame(now, mac, 0x0800, &p);
    }

    fn udp(&mut self, now: u64, src: (u32, u16), dst: (u32, u16), data: &[u8]) {
        if data.len() > MTU - 28 {
            return; // we do not make fragments
        }
        let len = 8 + data.len();
        let mut u = Vec::with_capacity(len);
        u.extend(src.1.to_be_bytes());
        u.extend(dst.1.to_be_bytes());
        u.extend((len as u16).to_be_bytes());
        u.extend([0, 0]);
        u.extend(data);
        let sum = match checksum(pseudo(src.0, dst.0, 17, len), &u) {
            0 => 0xffff,
            s => s,
        };
        u[6..8].copy_from_slice(&sum.to_be_bytes());
        self.ip(now, src.0, dst.0, 17, &u);
    }

    fn tcp(&mut self, now: u64, id: &FlowId, s: &Segment) {
        let t = s.encode(id.addr, id.port, id.guest, id.guest_port);
        self.ip(now, id.addr, id.guest, 6, &t);
    }

    /// Destination unreachable, quoting the header and 8 bytes of the culprit.
    fn unreachable(&mut self, now: u64, code: u8, packet: &[u8], header: usize) {
        let mut m = vec![3, code, 0, 0, 0, 0, 0, 0];
        m.extend(&packet[..packet.len().min(header + 8)]);
        let sum = checksum(0, &m);
        m[2..4].copy_from_slice(&sum.to_be_bytes());
        self.ip(now, GATEWAY, be32(packet, 12), 1, &m);
    }
}

/// What the application side of a connection is.
enum App {
    Http(http::Server),
    Relay(host::Stream),
}

pub struct Gateway {
    link: Link,
    flows: BTreeMap<FlowId, (Flow, App)>,
    host: Option<Host>,
    access: HostAccess,
    /// Ticks of `mtime` per millisecond.
    ms: u64,
    /// Earliest time at which `run` has something to do without new frames.
    next: u64,
}

const NEVER: u64 = u64::MAX;
/// A guest that opens connections without end does not exhaust the host.
const MAX_FLOWS: usize = 256;
/// Nor does one that provokes answers and never receives them.
const MAX_FRAMES: usize = 1024;

/// What the guest may reach through the host's sockets.
#[derive(Clone, Default, Debug)]
pub struct HostAccess {
    /// Ports of the host's 127.0.0.1, TCP and UDP, that 10.0.2.2 forwards.
    pub ports: Vec<u16>,
    /// Everything the host can reach by its network, and names resolved by the host.
    pub lan: bool,
}

impl HostAccess {
    fn any(&self) -> bool {
        self.lan || !self.ports.is_empty()
    }
    fn allows(&self, addr: u32, port: u16) -> bool {
        if addr == GATEWAY { self.ports.contains(&port) } else { self.lan && routable(addr) }
    }
}

impl Gateway {
    /// `access` is ignored in builds without a host network.
    pub fn new(timebase: u32, access: HostAccess) -> Gateway {
        let ms = (timebase as u64 / 1000).max(1);
        let link = Link { guest_mac: [0xff; 6], out: VecDeque::new(), delay: ms / 10 + 1, ident: 1 };
        Gateway { link, flows: BTreeMap::new(), host: if access.any() { Host::new() } else { None }, access, ms, next: NEVER }
    }

    /// Back to the state after `new`: connections and frames in flight are lost.
    pub fn reset(&mut self) {
        self.flows.clear();
        self.link.out.clear();
        self.next = NEVER;
        if let Some(h) = &mut self.host {
            h.reset();
        }
    }

    /// Something outside the machine may still wake the guest up.
    pub fn host_busy(&self) -> bool {
        self.host.as_ref().is_some_and(|h| h.busy())
            || self.flows.values().any(|(_, app)| matches!(app, App::Relay(_)))
    }
    pub fn has_host(&self) -> bool {
        self.host.is_some()
    }

    /// When the next frame is due or a timer expires.
    pub fn next_event(&self) -> u64 {
        self.next.min(self.link.out.front().map_or(NEVER, |f| f.0))
    }

    /// The timer part of `next_event`.
    pub fn next_timer(&self) -> u64 {
        self.next
    }

    /// Next frame for the guest whose time has come.
    pub fn take_frame(&mut self, now: u64) -> Option<Vec<u8>> {
        if self.link.out.front()?.0 > now {
            return None;
        }
        self.link.out.pop_front().map(|f| f.1)
    }

    /// Look at the host's sockets. Called by the host program between slices, never by the
    /// machine, so deterministic runs (which have no `Host`) do not depend on it.
    pub fn poll_host(&mut self, now: u64) {
        let Some(h) = &mut self.host else { return };
        for r in h.replies() {
            match r {
                host::Reply::Udp { guest, from, data } => self.link.udp(now, from, guest, &data),
                host::Reply::Dns { guest, server, query, addr } => {
                    let a = dns_answer(&query, addr);
                    self.link.udp(now, server, guest, &a);
                }
            }
        }
        self.service(now, true);
    }

    /// Run timers that are due.
    pub fn run(&mut self, now: u64) {
        if self.next <= now {
            self.service(now, false);
        }
    }

    fn service(&mut self, now: u64, host_side: bool) {
        let (link, ms) = (&mut self.link, self.ms);
        self.next = NEVER;
        self.flows.retain(|id, (flow, app)| {
            match app {
                App::Relay(s) if host_side => s.pump(flow),
                App::Relay(_) => {}
                App::Http(s) => s.pump(flow),
            }
            let mut segments = Vec::new();
            flow.output(now, ms, &mut segments);
            segments.iter().for_each(|s| link.tcp(now, id, s));
            !flow.finished()
        });
        self.next = self.flows.values().map(|(f, _)| f.deadline()).min().unwrap_or(NEVER);
    }

    /// A frame sent by the guest.
    pub fn receive(&mut self, now: u64, f: &[u8]) {
        if f.len() < 14 || (f[..6] != MAC && f[..6] != [0xff; 6]) {
            return;
        }
        match be16(f, 12) {
            0x0806 => self.arp(now, &f[14..]),
            0x0800 => self.ipv4(now, f[6..12].try_into().unwrap(), &f[14..]),
            _ => {}
        }
    }

    fn arp(&mut self, now: u64, p: &[u8]) {
        if p.len() < 28 || p[..8] != [0, 1, 8, 0, 6, 4, 0, 1] || be32(p, 24) != GATEWAY {
            return;
        }
        let who: [u8; 6] = p[8..14].try_into().unwrap();
        let mut r = vec![0, 1, 8, 0, 6, 4, 0, 2];
        r.extend(MAC);
        r.extend(GATEWAY.to_be_bytes());
        r.extend(&p[8..18]);
        self.link.frame(now, who, 0x0806, &r);
    }

    fn ipv4(&mut self, now: u64, mac: [u8; 6], p: &[u8]) {
        if p.len() < 20 || p[0] >> 4 != 4 {
            return;
        }
        let (header, total) = ((p[0] & 15) as usize * 4, be16(p, 2) as usize);
        if header < 20 || total < header || total > p.len() || checksum(0, &p[..header]) != 0 {
            return;
        }
        if be16(p, 6) & 0x3fff != 0 {
            return; // a fragment
        }
        let p = &p[..total];
        let (src, dst, data) = (be32(p, 12), be32(p, 16), &p[header..]);
        if src != 0 && (src ^ GATEWAY) & NETMASK != 0 {
            return; // not from our network
        }
        self.link.guest_mac = mac;
        let len = data.len();
        match p[9] {
            1 if len >= 8 && dst == GATEWAY && data[0] == 8 && checksum(0, data) == 0 => {
                let mut r = data.to_vec();
                r[0] = 0;
                r[2..4].fill(0);
                let sum = checksum(0, &r);
                r[2..4].copy_from_slice(&sum.to_be_bytes());
                self.link.ip(now, GATEWAY, src, 1, &r);
            }
            17 if len >= 8 => {
                let ulen = be16(data, 4) as usize;
                let sum = be16(data, 6);
                if ulen < 8 || ulen > len || (sum != 0 && checksum(pseudo(src, dst, 17, ulen), &data[..ulen]) != 0) {
                    return;
                }
                self.udp(now, p, header, (src, be16(data, 0)), (dst, be16(data, 2)), &data[8..ulen]);
            }
            6 if src != 0 && len >= 20 && checksum(pseudo(src, dst, 6, len), data) == 0 => {
                self.tcp(now, src, dst, data);
            }
            _ => {}
        }
    }

    fn udp(&mut self, now: u64, packet: &[u8], header: usize, src: (u32, u16), dst: (u32, u16), data: &[u8]) {
        if dst.1 == 67 {
            if let Some((to, reply)) = dhcp(data) {
                self.link.udp(now, (GATEWAY, 67), (to, 68), &reply);
            }
            return;
        }
        if src.0 == 0 || dst.0 == u32::MAX || dst.0 == GATEWAY | !NETMASK {
            return;
        }
        if dst == (GATEWAY, 53) {
            let Some((name, kind)) = dns_question(data) else { return };
            let known = NAMES.contains(&name.as_str());
            match self.host.as_mut().filter(|_| self.access.lan) {
                Some(h) if !known && kind == 1 && !name.ends_with(".n2d") => {
                    h.resolve(src, dst, data.to_vec(), name);
                }
                h => {
                    // Without a host nothing else exists; with one, it has addresses only.
                    let exists = known || (h.is_some() && kind != 1 && !name.ends_with(".n2d"));
                    let a = dns_answer(data, exists.then_some(GATEWAY));
                    self.link.udp(now, dst, src, &a);
                }
            }
            return;
        }
        let sent = match &mut self.host {
            Some(h) if self.access.allows(dst.0, dst.1) => h.send_udp(src, dst, data),
            _ => false,
        };
        if !sent {
            self.link.unreachable(now, 3, packet, header);
        }
    }

    fn tcp(&mut self, now: u64, src: u32, dst: u32, data: &[u8]) {
        let id = FlowId { guest: src, guest_port: be16(data, 0), addr: dst, port: be16(data, 2) };
        let Some(seg) = Segment::decode(data) else { return };
        if let Some((flow, _)) = self.flows.get_mut(&id) {
            if !flow.restarts(&seg) {
                flow.receive(&seg);
                self.service(now, false);
                return;
            }
            self.flows.remove(&id); // a new connection from a port whose old one is over
        }
        let app = if !seg.opens() || self.flows.len() >= MAX_FLOWS {
            None
        } else if (dst, id.port) == (GATEWAY, 80) {
            Some(App::Http(http::Server::default()))
        } else {
            match &mut self.host {
                Some(h) if self.access.allows(dst, id.port) => h.connect(dst, id.port).map(App::Relay),
                _ => None,
            }
        };
        let Some(app) = app else {
            if let Some(r) = seg.refusal() {
                self.link.tcp(now, &id, &r);
            }
            return;
        };
        // Any initial number will do; this one is reproducible and differs between connections.
        let iss = (now as u32).wrapping_mul(0x9e37_79b1) ^ (id.guest_port as u32) << 16;
        let accepted = matches!(app, App::Http(_)); // a relay waits for the host's answer
        self.flows.insert(id, (Flow::new(&seg, iss, accepted), app));
        self.service(now, false);
    }
}

/// Addresses outside 169.254.0.0/16 where cloud providers serve credentials to their machines.
const METADATA: [u32; 3] = [ip(100, 100, 100, 200), ip(168, 63, 129, 16), ip(192, 0, 0, 192)];

/// Is it an address of some other machine that the guest may know about? Not our own network, the
/// host itself (0/8, 127/8), link-local, metadata, multicast or reserved addresses.
fn routable(a: u32) -> bool {
    (a ^ GATEWAY) & NETMASK != 0
        && !matches!(a >> 24, 0 | 127 | 224..)
        && a >> 16 != ip(0, 0, 169, 254)
        && !METADATA.contains(&a)
}

// ---------------------------------------------------------------- DHCP (RFC 2131)

/// Reply to a client message and the address to send it to.
fn dhcp(m: &[u8]) -> Option<(u32, Vec<u8>)> {
    if m.len() < 240 || m[0] != 1 || be32(m, 236) != 0x6382_5363 {
        return None;
    }
    let (mut kind, mut wanted, mut server) = (0, be32(m, 12), GATEWAY);
    let mut o = &m[240..];
    while let [code, rest @ ..] = o {
        match (code, rest) {
            (0, _) => o = rest,
            (255, _) | (_, []) => break,
            (code, [len, rest @ ..]) => {
                let v = rest.get(..*len as usize)?;
                match (code, v.len()) {
                    (53, 1) => kind = v[0],
                    (50, 4) => wanted = be32(v, 0),
                    (54, 4) => server = be32(v, 0),
                    _ => {}
                }
                o = &rest[v.len()..];
            }
        }
    }
    let reply = match kind {
        1 => 2,                                         // DISCOVER: OFFER
        3 if server != GATEWAY => return None,          // it chose somebody else
        3 if wanted != GUEST => 6,                      // NAK
        3 => 5,                                         // REQUEST: ACK
        8 => 5,                                         // INFORM
        _ => return None,
    };
    let mut r = vec![0; 240];
    r[..3].copy_from_slice(&[2, 1, 6]);
    r[4..8].copy_from_slice(&m[4..8]);
    r[10..12].copy_from_slice(&m[10..12]);
    r[28..44].copy_from_slice(&m[28..44]);
    r[236..240].copy_from_slice(&m[236..240]);
    if reply != 6 && kind != 8 {
        r[16..20].copy_from_slice(&GUEST.to_be_bytes());
    }
    let mut option = |code: u8, v: &[u8]| {
        r.extend([code, v.len() as u8]);
        r.extend(v);
    };
    option(53, &[reply]);
    option(54, &GATEWAY.to_be_bytes());
    if reply != 6 {
        if kind != 8 {
            option(51, &[0xff; 4]); // for ever
        }
        option(1, &NETMASK.to_be_bytes());
        option(3, &GATEWAY.to_be_bytes());
        option(6, &GATEWAY.to_be_bytes());
        option(15, b"n2d");
    }
    r.push(255);
    r.resize(r.len().max(300), 0);
    let client = be32(m, 12);
    Some((if client != 0 && reply != 6 { client } else { u32::MAX }, r))
}

// ---------------------------------------------------------------- DNS (RFC 1035)

/// Name (lower case, no final dot) and type of the only question.
fn dns_question(m: &[u8]) -> Option<(String, u16)> {
    if m.len() < 12 || m[2] & 0xf8 != 0 || be16(m, 4) != 1 {
        return None;
    }
    let mut name = String::new();
    let mut at = 12;
    loop {
        let len = *m.get(at)? as usize;
        at += 1;
        if len == 0 {
            break;
        }
        if len > 63 || name.len() + len > 253 {
            return None;
        }
        if !name.is_empty() {
            name.push('.');
        }
        for &b in m.get(at..at + len)? {
            if !(b.is_ascii_alphanumeric() || b == b'-' || b == b'_') {
                return None;
            }
            name.push(b.to_ascii_lowercase() as char);
        }
        at += len;
    }
    (m.get(at + 2..at + 4)? == [0, 1]).then(|| (name, be16(m, at)))
}

/// Answer to a query that `dns_question` accepted; no address = no such name.
fn dns_answer(query: &[u8], addr: Option<u32>) -> Vec<u8> {
    let end = 12 + query[12..].iter().position(|&b| b == 0).unwrap_or(0) + 5;
    let kind = be16(query, end - 4);
    let give = addr.filter(|_| kind == 1);
    let mut r = query[..end].to_vec();
    r[2] = 0x80 | query[2] & 1;
    r[3] = 0x80 | if addr.is_none() { 3 } else { 0 };
    r[6..12].fill(0);
    if let Some(a) = give {
        r[7] = 1;
        r.extend([0xc0, 12, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4]);
        r.extend(a.to_be_bytes());
    }
    r
}

#[cfg(test)]
mod tests;
