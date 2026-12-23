use super::*;

const GMAC: [u8; 6] = [0x52, 0x54, 0, 0x12, 0x34, 0x56];
const HZ: u32 = 50_000_000;
const MS: u64 = 50_000;

/// A gateway and a hand-made guest on a virtual clock.
struct Lan {
    g: Gateway,
    now: u64,
    /// Lose every n-th frame in either direction (0 = none).
    lose: u32,
    count: u32,
}

impl Lan {
    fn new() -> Lan {
        Lan::with(HostAccess::default())
    }
    fn with(access: HostAccess) -> Lan {
        Lan { g: Gateway::new(HZ, access), now: 1000, lose: 0, count: 0 }
    }
    fn lost(&mut self) -> bool {
        self.count += 1;
        self.lose != 0 && self.count % self.lose == 0
    }
    fn send(&mut self, ethertype: u16, payload: &[u8]) {
        let mut f = MAC.to_vec();
        f.extend(GMAC);
        f.extend(ethertype.to_be_bytes());
        f.extend(payload);
        if !self.lost() {
            self.g.receive(self.now, &f);
        }
    }
    fn send_ip(&mut self, src: u32, dst: u32, proto: u8, payload: &[u8]) {
        let mut link = Link { guest_mac: MAC, out: VecDeque::new(), delay: 0, ident: 7 };
        link.ip(0, src, dst, proto, payload);
        self.send(0x0800, &link.out[0].1[14..]);
    }
    fn send_udp(&mut self, src: (u32, u16), dst: (u32, u16), data: &[u8]) {
        let mut link = Link { guest_mac: MAC, out: VecDeque::new(), delay: 0, ident: 7 };
        link.udp(0, src, dst, data);
        self.send(0x0800, &link.out[0].1[14..]);
    }
    /// Next frame for the guest within `ms`, without the Ethernet header.
    fn next(&mut self, ms: u64) -> Option<Vec<u8>> {
        let end = self.now + ms * MS;
        loop {
            if self.g.host.is_some() {
                self.g.poll_host(self.now);
            }
            self.g.run(self.now);
            if let Some(f) = self.g.take_frame(self.now) {
                assert_eq!(f[6..12], MAC);
                if self.lost() {
                    continue;
                }
                return Some(f[14..].to_vec());
            }
            let step = if self.g.host.is_some() { MS / 2 } else { u64::MAX - self.now };
            let t = self.g.next_event().min(self.now + step).min(end);
            assert!(t > self.now || self.now == end);
            if t == end {
                self.now = end;
                return None;
            }
            if self.g.host.is_some() {
                std::thread::sleep(std::time::Duration::from_micros(200));
            }
            self.now = t;
        }
    }
    /// Next IPv4 payload: protocol, source, data.
    fn next_ip(&mut self, ms: u64) -> Option<(u8, u32, Vec<u8>)> {
        let p = self.next(ms)?;
        assert_eq!((p[0], checksum(0, &p[..20])), (0x45, 0));
        assert_eq!(be16(&p, 2) as usize, p.len());
        Some((p[9], be32(&p, 12), p[20..].to_vec()))
    }
    fn next_udp(&mut self, ms: u64) -> Option<(u32, u16, Vec<u8>)> {
        let (proto, src, u) = self.next_ip(ms)?;
        assert_eq!(proto, 17);
        Some((src, be16(&u, 0), u[8..].to_vec()))
    }
}

/// A minimal TCP client: sends `request`, reads to the end. Err = reset or no answer.
fn fetch(lan: &mut Lan, port: u16, to: (u32, u16), request: &[u8], slow: bool) -> Result<Vec<u8>, &'static str> {
    const FIN: u8 = 1;
    const SYN: u8 = 2;
    const RST: u8 = 4;
    const ACK: u8 = 16;
    let raw = |seq: u32, ack: u32, flags: u8, window: u16, data: &[u8]| {
        let mut t = Vec::new();
        t.extend(port.to_be_bytes());
        t.extend(to.1.to_be_bytes());
        t.extend(seq.to_be_bytes());
        t.extend(ack.to_be_bytes());
        t.extend([0x50, flags]);
        t.extend(window.to_be_bytes());
        t.extend([0; 4]);
        t.extend(data);
        let sum = checksum(pseudo(GUEST, to.0, 6, t.len()), &t);
        t[16..18].copy_from_slice(&sum.to_be_bytes());
        t
    };
    let (iss, mut una, mut rcv, mut open, mut got) = (0xffff_fff0u32, 0usize, 0u32, false, Vec::new());
    let (mut idle, mut peer_done, mut window) = (0, false, 60000u16);
    loop {
        let sent_fin = una > request.len();
        if !open {
            let s = raw(iss, 0, SYN, window, &[]);
            lan.send_ip(GUEST, to.0, 6, &s);
        } else if !sent_fin {
            let chunk = &request[una..request.len().min(una + 1000)];
            let fin = if una + chunk.len() == request.len() { FIN } else { 0 };
            let s = raw(iss.wrapping_add(1 + una as u32), rcv, ACK | fin, window, chunk);
            lan.send_ip(GUEST, to.0, 6, &s);
        } else {
            let s = raw(iss.wrapping_add(1 + una as u32), rcv, ACK, window, &[]);
            lan.send_ip(GUEST, to.0, 6, &s);
        }
        if sent_fin && peer_done {
            return Ok(got);
        }
        // take what comes, then speak again
        let mut wait = 700;
        let mut any = false;
        while let Some((proto, src, t)) = lan.next_ip(wait) {
            assert_eq!((proto, src), (6, to.0));
            assert_eq!(checksum(pseudo(to.0, GUEST, 6, t.len()), &t), 0);
            if be16(&t, 2) != port {
                continue; // of an earlier connection, whose last ACK got lost
            }
            any = true;
            wait = 0;
            let (seq, ack, flags) = (be32(&t, 4), be32(&t, 8), t[13]);
            let data = &t[(t[12] >> 4) as usize * 4..];
            if flags & RST != 0 {
                return Err("reset");
            }
            if flags & SYN != 0 {
                assert_eq!((flags, ack), (SYN | ACK, iss.wrapping_add(1)));
                rcv = seq.wrapping_add(1);
                open = true;
                continue;
            }
            una = una.max(ack.wrapping_sub(iss.wrapping_add(1)) as usize);
            if seq == rcv && !peer_done {
                assert!(data.len() <= window as usize || data.len() == 1);
                let take = data.len().min(window as usize);
                got.extend(&data[..take]);
                rcv = rcv.wrapping_add(take as u32);
                if flags & FIN != 0 && take == data.len() {
                    peer_done = true;
                    rcv = rcv.wrapping_add(1);
                }
            }
        }
        if slow {
            window = if window == 0 { 3000 } else { 0 };
        }
        idle = if any { 0 } else { idle + 1 };
        if idle > 30 {
            return Err("silence");
        }
    }
}

#[test]
fn arp_and_ping() {
    let mut l = Lan::new();
    let mut q = vec![0, 1, 8, 0, 6, 4, 0, 1];
    q.extend(GMAC);
    q.extend(GUEST.to_be_bytes());
    q.extend([0; 6]);
    q.extend(GATEWAY.to_be_bytes());
    l.send(0x0806, &q);
    let r = l.next(10).unwrap();
    assert_eq!((r[7], &r[8..14], be32(&r, 14)), (2, &MAC[..], GATEWAY));
    assert_eq!((&r[18..24], be32(&r, 24)), (&GMAC[..], GUEST));
    q[27] = 9; // nobody else is there
    l.send(0x0806, &q);
    assert!(l.next(10).is_none());

    let mut e = vec![8, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7];
    let sum = checksum(0, &e);
    e[2..4].copy_from_slice(&sum.to_be_bytes());
    l.send_ip(GUEST, GATEWAY, 1, &e);
    let (proto, src, r) = l.next_ip(10).unwrap();
    assert_eq!((proto, src, r[0], &r[4..], checksum(0, &r)), (1, GATEWAY, 0, &e[4..], 0));
}

#[test]
fn dhcp_leases_the_address() {
    let mut l = Lan::new();
    let mut m = vec![0; 240];
    m[..3].copy_from_slice(&[1, 1, 6]);
    m[4..8].copy_from_slice(&[9, 8, 7, 6]);
    m[28..34].copy_from_slice(&GMAC);
    m[236..240].copy_from_slice(&[0x63, 0x82, 0x53, 0x63]);
    let mut ask = |options: &[u8]| {
        let mut m = m.clone();
        m.extend(options);
        l.send_udp((0, 68), (u32::MAX, 67), &m);
        l.next_udp(10).map(|(_, _, r)| r)
    };
    let r = ask(&[53, 1, 1, 255]).unwrap();
    assert_eq!((r[0], &r[4..8], be32(&r, 16), &r[240..243]), (2, &[9, 8, 7, 6][..], GUEST, &[53, 1, 2][..]));
    let r = ask(&[53, 1, 3, 50, 4, 10, 0, 2, 15, 54, 4, 10, 0, 2, 2, 255]).unwrap();
    assert_eq!(r[242], 5);
    let r = ask(&[53, 1, 3, 50, 4, 10, 0, 2, 16, 54, 4, 10, 0, 2, 2, 255]).unwrap();
    assert_eq!(r[242], 6);
    assert!(ask(&[53, 1, 3, 50, 4, 10, 0, 2, 15, 54, 4, 10, 0, 2, 3, 255]).is_none());
    assert!(ask(&[53, 9]).is_none());
}

#[test]
fn dns_names() {
    let mut l = Lan::new();
    let mut ask = |name: &[u8], kind: u8| {
        let mut q = vec![1, 2, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0];
        q.extend(name);
        q.extend([0, 0, kind, 0, 1]);
        l.send_udp((GUEST, 5000), (GATEWAY, 53), &q);
        l.next_udp(10).map(|r| r.2)
    };
    let r = ask(b"\x03WWW\x03n2d", 1).unwrap();
    assert_eq!((r[3] & 15, r[7], be32(&r, r.len() - 4)), (0, 1, GATEWAY));
    let r = ask(b"\x03www\x03n2d", 28).unwrap();
    assert_eq!((r[3] & 15, r[7]), (0, 0));
    assert_eq!(ask(b"\x04none\x03n2d", 1).unwrap()[3] & 15, 3);
    assert!(ask(b"\x40x", 1).is_none());
}

#[test]
fn web_server() {
    let mut l = Lan::new();
    for lose in [0, 7, 3] {
        l.lose = lose;
        let mut port = 1000 + lose as u16 * 100;
        let mut get = |r: &str| {
            port += 1;
            let r = fetch(&mut l, port, (GATEWAY, 80), r.as_bytes(), false).unwrap();
            String::from_utf8_lossy(&r).into_owned()
        };
        let index = include_str!("www/index.html");
        let r = get("GET / HTTP/1.1\r\nHost: n2d\r\n\r\n");
        assert!(r.starts_with("HTTP/1.1 200 OK\r\n") && r.ends_with(index), "{r}");
        assert!(r.contains(&format!("Content-Length: {}\r\n", index.len())));
        assert!(get("GET http://www.n2d/hello.txt?x HTTP/1.0\n\n").ends_with("\r\n\r\nHello from the gateway.\n"));
        assert!(get("HEAD / HTTP/1.0\r\n\r\n").ends_with("\r\n\r\n"));
        assert!(get("GET /nope HTTP/1.0\r\n\r\n").starts_with("HTTP/1.1 404 "));
        assert!(get("POST / HTTP/1.0\r\n\r\nabc").starts_with("HTTP/1.1 405 "));
        assert!(get("nonsense").starts_with("HTTP/1.1 400 "));
        assert!(get("").starts_with("HTTP/1.1 400 "));
        assert!(get(&"x".repeat(9000)).starts_with("HTTP/1.1 400 "));
    }
    // the ones whose last ACK got lost give up in the end
    l.lose = 0;
    while l.next(100_000).is_some() {}
    assert!(l.g.flows.is_empty());
}

#[test]
fn big_answers_survive_loss_and_slow_readers() {
    for (i, (lose, slow)) in [(0, false), (10, false), (4, false), (0, true), (9, true)].into_iter().enumerate() {
        let mut l = Lan::new();
        l.lose = lose;
        let n = if slow { 50_000 } else { 400_000 };
        let r = fetch(&mut l, 2000 + i as u16, (GATEWAY, 80), format!("GET /pattern/{n} HTTP/1.0\r\n\r\n").as_bytes(), slow);
        let r = r.unwrap();
        let body = r.windows(4).position(|w| w == b"\r\n\r\n").unwrap() + 4;
        assert_eq!(r.len() - body, n);
        assert!(r[body..].iter().enumerate().all(|(i, &b)| b == http::pattern(i as u32)));
        assert!(l.g.flows.is_empty() || lose != 0);
    }
}

#[test]
fn the_rest_is_refused() {
    let mut l = Lan::new();
    assert_eq!(fetch(&mut l, 1, (GATEWAY, 81), b"", false), Err("reset"));
    assert_eq!(fetch(&mut l, 1, (ip(1, 2, 3, 4), 80), b"", false), Err("reset"));
    l.send_udp((GUEST, 9), (GATEWAY, 9), b"x");
    let (proto, _, r) = l.next_ip(10).unwrap();
    assert_eq!((proto, r[0], r[1], r[8]), (1, 3, 3, 0x45));
}

/// Frames of noise and damaged frames must not panic.
#[test]
fn garbage() {
    let mut l = Lan::new();
    let mut x = 1u32;
    let mut rnd = |n: u32| {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        x % n
    };
    let mut samples: Vec<Vec<u8>> = Vec::new();
    let mut link = Link { guest_mac: MAC, out: VecDeque::new(), delay: 0, ident: 7 };
    let mut q = vec![1, 2, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0];
    q.extend(b"\x03www\x03n2d\0\0\x01\0\x01");
    link.udp(0, (GUEST, 5000), (GATEWAY, 53), &q);
    let mut m = vec![1; 300];
    m[236..243].copy_from_slice(&[0x63, 0x82, 0x53, 0x63, 53, 1, 1]);
    link.udp(0, (0, 68), (u32::MAX, 67), &m);
    for flags in [2u8, 16, 17, 24, 4] {
        let mut t = vec![0x10, 0, 0, 80, 0, 0, 0, 1, 0, 0, 0, 0, 0x50, flags, 0x10, 0, 0, 0, 0, 0, 65, 66];
        let sum = checksum(pseudo(GUEST, GATEWAY, 6, t.len()), &t);
        t[16..18].copy_from_slice(&sum.to_be_bytes());
        link.ip(0, GUEST, GATEWAY, 6, &t);
    }
    samples.extend(link.out.into_iter().map(|f| f.1));
    for _ in 0..200_000 {
        let mut f = samples[rnd(samples.len() as u32) as usize].clone();
        for _ in 0..rnd(4) {
            let at = 12 + rnd(f.len() as u32 - 12) as usize;
            f[at] = rnd(256) as u8;
        }
        if rnd(4) == 0 {
            f.truncate(rnd(f.len() as u32 + 1) as usize);
        }
        if f.len() >= 34 && f[14] & 15 == 5 && rnd(4) != 0 {
            f[24..26].fill(0);
            let sum = checksum(0, &f[14..34]);
            f[24..26].copy_from_slice(&sum.to_be_bytes());
            // and the one of the transport, where there is one
            let (total, at) = (be16(&f, 16) as usize, match f[23] { 6 => 16, 17 => 6, _ => 0 });
            if at != 0 && total >= 40 && total + 14 <= f.len() {
                f[34 + at..36 + at].fill(0);
                let sum = checksum(pseudo(be32(&f, 26), be32(&f, 30), f[23], total - 20), &f[34..14 + total]);
                f[34 + at..36 + at].copy_from_slice(&sum.to_be_bytes());
            }
        }
        l.g.receive(l.now, &f);
        l.now += rnd(100_000) as u64;
        l.g.run(l.now);
        while l.g.take_frame(l.now).is_some() {}
    }
}

#[test]
fn relay_to_the_host() {
    use std::io::{Read, Write};
    let server = std::net::TcpListener::bind("127.0.0.1:0").unwrap();
    let port = server.local_addr().unwrap().port();
    let u = std::net::UdpSocket::bind("127.0.0.1:0").unwrap();
    let to = (GATEWAY, u.local_addr().unwrap().port());
    let mut l = Lan::with(HostAccess { ports: vec![port, to.1], lan: true });
    let echo = std::thread::spawn(move || {
        let (mut c, _) = server.accept().unwrap();
        let mut all = Vec::new();
        c.read_to_end(&mut all).unwrap();
        c.write_all(&all).unwrap();
    });
    let data: Vec<u8> = (0..300_000).map(http::pattern).collect();
    assert!(fetch(&mut l, 7000, (GATEWAY, port), &data, false).unwrap() == data);
    echo.join().unwrap();
    // the listener is gone
    assert_eq!(fetch(&mut l, 7001, (GATEWAY, port), b"", false), Err("reset"));
    assert!(!l.g.host_busy());

    l.send_udp((GUEST, 8000), to, b"question");
    let mut b = [0; 100];
    let (n, from) = u.recv_from(&mut b).unwrap();
    assert_eq!(&b[..n], b"question");
    u.send_to(b"answer", from).unwrap();
    assert_eq!(l.next_udp(2000).unwrap(), (GATEWAY, to.1, b"answer".to_vec()));
    assert!(l.g.host_busy());
    // the host's own names
    l.send_udp((GUEST, 8001), (GATEWAY, 53), b"\x01\x02\x01\0\0\x01\0\0\0\0\0\0\x09localhost\0\0\x01\0\x01");
    let r = l.next_udp(5000).unwrap().2;
    assert_eq!((r[3] & 15, be32(&r, r.len() - 4)), (0, GATEWAY));
}

/// The guest is told no at once, by RST and by ICMP, and no socket or thread was used.
fn assert_refused(l: &mut Lan, to: (u32, u16)) {
    let start = l.now;
    assert_eq!(fetch(l, 7100, to, b"x", false), Err("reset"), "{to:x?}");
    l.send_udp((GUEST, 8100), to, b"x");
    let (proto, from, icmp) = l.next_ip(100).unwrap();
    assert_eq!((proto, from, &icmp[..2]), (1, GATEWAY, &[3, 3][..]), "{to:x?}");
    assert_eq!(be32(&icmp, 8 + 16), to.0);
    assert!(l.now - start < 100 * MS);
    assert!(!l.g.host_busy() && l.g.flows.is_empty());
}

#[test]
fn the_host_is_closed_unless_opened() {
    let tcp = std::net::TcpListener::bind("127.0.0.1:0").unwrap();
    let port = tcp.local_addr().unwrap().port();
    let udp = std::net::UdpSocket::bind(("127.0.0.1", port)).ok();
    tcp.set_nonblocking(true).unwrap();
    let lan = (ip(192, 168, 1, 1), 80);
    let internet = (ip(93, 184, 216, 34), 80);
    let other = if port == 9 { 10 } else { 9 };
    let access = |ports: &[u16], lan: bool| HostAccess { ports: ports.to_vec(), lan };

    for a in [access(&[], false), access(&[other], false), access(&[], true), access(&[other], true)] {
        assert_refused(&mut Lan::with(a), (GATEWAY, port));
    }
    // Naming a port opens it on 10.0.2.2 only.
    for a in [access(&[], false), access(&[80, port], false)] {
        for to in [lan, internet] {
            assert_refused(&mut Lan::with(a.clone()), to);
        }
    }
    // The host itself, link-local and metadata addresses: never, not even for a listed port.
    for a in [ip(127, 0, 0, 1), ip(127, 9, 9, 9), 0, ip(0, 1, 2, 3), ip(169, 254, 169, 254), ip(169, 254, 0, 1),
              ip(100, 100, 100, 200), ip(168, 63, 129, 16), ip(192, 0, 0, 192), ip(10, 0, 2, 3), ip(224, 0, 0, 1),
              ip(255, 255, 255, 254)] {
        assert_refused(&mut Lan::with(access(&[port], true)), (a, port));
    }
    // Nor the host by its address in the LAN (if it has one), where most services listen too.
    let probe = std::net::UdpSocket::bind("0.0.0.0:0").unwrap();
    if probe.connect("192.0.2.1:9").is_ok() {
        let std::net::IpAddr::V4(own) = probe.local_addr().unwrap().ip() else { unreachable!() };
        let all = std::net::TcpListener::bind("0.0.0.0:0").unwrap();
        let p = all.local_addr().unwrap().port();
        assert_refused(&mut Lan::with(access(&[p], true)), (own.into(), p));
    }
    assert!(tcp.accept().is_err(), "somebody connected");
    if let Some(u) = udp {
        u.set_nonblocking(true).unwrap();
        assert!(u.recv(&mut [0; 10]).is_err(), "somebody wrote");
    }
    // The other side of the rules.
    assert!(access(&[port], false).allows(GATEWAY, port));
    assert!(access(&[], true).allows(lan.0, lan.1) && access(&[], true).allows(internet.0, internet.1));
}

#[test]
fn names_leave_the_machine_only_with_lan() {
    let mut l = Lan::with(HostAccess { ports: vec![9], lan: false });
    l.send_udp((GUEST, 8001), (GATEWAY, 53), b"\x01\x02\x01\0\0\x01\0\0\0\0\0\0\x09localhost\0\0\x01\0\x01");
    assert!(!l.g.host_busy());
    assert_eq!(l.next_udp(100).unwrap().2[3] & 15, 3); // no such name
}

#[test]
fn a_guest_that_never_receives_does_not_fill_the_host() {
    let mut lan = Lan::new();
    let mut ping = vec![8, 0, 0, 0, 0, 1, 0, 1];
    ping.resize(1400, 0x55);
    let sum = checksum(0, &ping);
    ping[2..4].copy_from_slice(&sum.to_be_bytes());
    for _ in 0..20_000 {
        lan.send_ip(GUEST, GATEWAY, 1, &ping); // and nobody takes the answers
    }
    let held: usize = lan.g.link.out.iter().map(|f| f.1.len()).sum();
    assert!(held <= 2 << 20, "{held} bytes held");
    lan.now += MS;
    assert!(lan.g.take_frame(lan.now).is_some());
}

#[test]
#[cfg(target_os = "linux")]
fn abandoned_connections_do_not_pile_up_threads() {
    let threads = || std::fs::read_dir("/proc/self/task").unwrap().count();
    let mut lan = Lan::with(HostAccess { ports: vec![], lan: true });
    let before = threads();
    for i in 0..600u32 {
        // SYN to an address where nothing answers (TEST-NET-1), and RST at once.
        for (seq, flags) in [(100u32, 2u8), (101, 4)] {
            let mut t = Vec::new();
            t.extend((2000 + i as u16).to_be_bytes());
            t.extend(9u16.to_be_bytes());
            t.extend(seq.to_be_bytes());
            t.extend([0; 4]);
            t.extend([0x50, flags, 0xff, 0xff, 0, 0, 0, 0]);
            let sum = checksum(pseudo(GUEST, ip(192, 0, 2, 1), 6, t.len()), &t);
            t[16..18].copy_from_slice(&sum.to_be_bytes());
            lan.send_ip(GUEST, ip(192, 0, 2, 1), 6, &t);
        }
        if i % 50 == 0 {
            lan.g.reset(); // a guest can also reset the machine
        }
    }
    let now = threads();
    assert!(now < before + 100, "{before} threads before, {now} after");
}

#[test]
fn malformed_packets_do_no_harm() {
    let mut seed = 7u64;
    let mut rnd = |n: usize| {
        seed = seed.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407);
        (seed >> 33) as usize % n
    };
    let mut lan = Lan::new();
    let query = [0, 1, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 3, b'n', b'2', b'd', 0, 0, 1, 0, 1];
    let mut lease = vec![0u8; 240];
    lease[0] = 1;
    lease[236..].copy_from_slice(&[0x63, 0x82, 0x53, 0x63]);
    lease.extend([53, 1, 3, 50, 4, 10, 0, 2, 15, 54, 4, 10, 0, 2, 2, 255]);
    for _ in 0..200_000 {
        // Damage a plausible payload, then give it correct checksums so that it gets through.
        let damage = |b: &mut Vec<u8>, rnd: &mut dyn FnMut(usize) -> usize| {
            for _ in 0..rnd(4) {
                let at = rnd(b.len());
                b[at] = [0, 1, 0xff, 0x80, rnd(256) as u8][rnd(5)];
            }
            if rnd(4) == 0 {
                b.truncate(rnd(b.len() + 1));
            }
        };
        match rnd(4) {
            0 => {
                let mut q = query.to_vec();
                damage(&mut q, &mut rnd);
                lan.send_udp((GUEST, 1000), (GATEWAY, 53), &q);
            }
            1 => {
                let mut d = lease.clone();
                damage(&mut d, &mut rnd);
                lan.send_udp((0, 68), (u32::MAX, 67), &d);
            }
            2 => {
                let mut t = vec![0u8; 20 + 4 * rnd(11) + rnd(40)];
                t[..4].copy_from_slice(&[4, rnd(3) as u8, 0, 80]);
                t[4..12].fill_with(|| [0, 0xff, rnd(256) as u8][rnd(3)]);
                t[12] = (rnd(16) as u8) << 4;
                t[13] = rnd(64) as u8;
                t[14..16].fill_with(|| rnd(256) as u8);
                t[20..].fill_with(|| [0, 1, 2, 4, rnd(256) as u8][rnd(5)]);
                t[16..18].fill(0);
                let sum = checksum(pseudo(GUEST, GATEWAY, 6, t.len()), &t);
                t[16..18].copy_from_slice(&sum.to_be_bytes());
                lan.send_ip(GUEST, GATEWAY, 6, &t);
            }
            _ => {
                let mut f = MAC.to_vec();
                f.extend(GMAC);
                f.extend([8, [0, 6][rnd(2)]]);
                f.extend((0..rnd(80)).map(|_| rnd(256) as u8));
                if f.len() > 14 {
                    f[14] = 0x40 | rnd(16) as u8;
                }
                lan.g.receive(lan.now, &f);
            }
        }
        lan.now += rnd(20) as u64 * MS;
        lan.g.run(lan.now);
        while let Some(f) = lan.g.take_frame(lan.now) {
            assert!((14..=1514).contains(&f.len()));
        }
        assert!(lan.g.next_event() > lan.now && lan.g.flows.len() <= MAX_FLOWS);
    }
}
