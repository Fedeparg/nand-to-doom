//! The host's side of the NAT: ordinary non-blocking sockets. Only what std cannot do without
//! blocking (connecting, resolving names) runs in short-lived threads.
use super::tcp::Flow;
use super::{ip, GATEWAY};
use std::collections::HashMap;
use std::io::{ErrorKind, Read, Write};
use std::net::{Ipv4Addr, Shutdown, SocketAddr, SocketAddrV4, TcpStream, ToSocketAddrs, UdpSocket};
use std::sync::mpsc::{channel, Receiver, Sender, TryRecvError};
use std::sync::Arc;
use std::thread;
use std::time::{Duration, Instant};

type Addr = (u32, u16);

const CONNECT_TIMEOUT: Duration = Duration::from_secs(20);
const UDP_IDLE: Duration = Duration::from_secs(60);
/// How long an unanswered datagram keeps the guest's clock tied to the host's.
const UDP_WAIT: Duration = Duration::from_secs(3);
const UDP_FLOWS: usize = 64;
const DNS_THREADS: usize = 16;
/// Connections being opened. A guest that drops one leaves its thread waiting for the host.
const CONNECT_THREADS: usize = 64;

/// The gateway's own address stands for the host.
fn to_host((a, port): Addr) -> SocketAddr {
    let a = if a == GATEWAY { Ipv4Addr::LOCALHOST } else { Ipv4Addr::from(a) };
    SocketAddr::V4(SocketAddrV4::new(a, port))
}

/// Is it one of the host's own addresses (of its LAN, a bridge, a tunnel)? Such a connection starts
/// and ends at the same address. Connecting a UDP socket sends nothing.
fn is_own((a, port): Addr) -> bool {
    let to = Ipv4Addr::from(a);
    let from = UdpSocket::bind((Ipv4Addr::UNSPECIFIED, 0)).and_then(|s| {
        s.connect((to, port.max(1)))?;
        s.local_addr()
    });
    from.is_ok_and(|f| f.ip() == to)
}

fn blocked(e: &std::io::Error) -> bool {
    matches!(e.kind(), ErrorKind::WouldBlock | ErrorKind::Interrupted)
}

pub enum Reply {
    Udp { guest: Addr, from: Addr, data: Vec<u8> },
    Dns { guest: Addr, server: Addr, query: Vec<u8>, addr: Option<u32> },
}

struct UdpFlow {
    socket: UdpSocket,
    used: Instant,
    /// Whom the guest has written to: nobody else may answer.
    peers: Vec<SocketAddr>,
}

pub struct Host {
    udp: HashMap<Addr, UdpFlow>,
    answers: (Sender<Reply>, Receiver<Reply>),
    resolving: usize,
    /// One reference per running thread of each kind, and ours; they outlive a reset.
    dns_threads: Arc<()>,
    connect_threads: Arc<()>,
}

impl Host {
    pub fn new() -> Option<Host> {
        let (dns_threads, connect_threads) = Default::default();
        Some(Host { udp: HashMap::new(), answers: channel(), resolving: 0, dns_threads, connect_threads })
    }

    pub fn reset(&mut self) {
        self.udp.clear();
        self.answers = channel(); // late answers go nowhere
        self.resolving = 0;
    }

    pub fn busy(&self) -> bool {
        self.resolving > 0 || self.udp.values().any(|f| f.used.elapsed() < UDP_WAIT)
    }

    /// Everything that has arrived for the guest, except on TCP.
    pub fn replies(&mut self) -> Vec<Reply> {
        let mut out: Vec<Reply> = self.answers.1.try_iter().collect();
        self.resolving -= out.len();
        self.udp.retain(|_, f| f.used.elapsed() < UDP_IDLE);
        let mut buf = [0; 2048];
        for (guest, f) in &mut self.udp {
            for _ in 0..32 {
                match f.socket.recv_from(&mut buf) {
                    Ok((n, SocketAddr::V4(from))) if f.peers.contains(&SocketAddr::V4(from)) => {
                        let a = if from.ip().is_loopback() { GATEWAY } else { u32::from(*from.ip()) };
                        out.push(Reply::Udp { guest: *guest, from: (a, from.port()), data: buf[..n].to_vec() });
                    }
                    Ok(_) => {}
                    Err(_) => break,
                }
            }
        }
        out
    }

    pub fn resolve(&mut self, guest: Addr, server: Addr, query: Vec<u8>, name: String) {
        if Arc::strong_count(&self.dns_threads) > DNS_THREADS {
            return; // it will ask again
        }
        let tx = self.answers.0.clone();
        let running = self.dns_threads.clone();
        let started = thread::Builder::new().spawn(move || {
            let _running = running;
            let found = (name.as_str(), 0u16).to_socket_addrs().ok().and_then(|mut all| {
                all.find_map(|a| match a {
                    SocketAddr::V4(a) => Some(u32::from(*a.ip())),
                    SocketAddr::V6(_) => None,
                })
            });
            // "localhost" in the host's sense is the gateway for the guest
            let addr = found.map(|a| if a >> 24 == 127 { ip(10, 0, 2, 2) } else { a });
            let _ = tx.send(Reply::Dns { guest, server, query, addr });
        });
        self.resolving += started.is_ok() as usize;
    }

    /// False if the host cannot send it, or is itself the destination by an address of its own.
    pub fn send_udp(&mut self, guest: Addr, to: Addr, data: &[u8]) -> bool {
        let known = self.udp.get(&guest).is_some_and(|f| f.peers.contains(&to_host(to)));
        if !known && is_own(to) {
            return false;
        }
        if !self.udp.contains_key(&guest) {
            if self.udp.len() >= UDP_FLOWS {
                let oldest = self.udp.iter().min_by_key(|(_, f)| f.used).map(|(k, _)| *k);
                self.udp.remove(&oldest.unwrap());
            }
            let Ok(socket) = UdpSocket::bind((Ipv4Addr::UNSPECIFIED, 0)) else { return false };
            if socket.set_nonblocking(true).is_err() {
                return false;
            }
            self.udp.insert(guest, UdpFlow { socket, used: Instant::now(), peers: Vec::new() });
        }
        let f = self.udp.get_mut(&guest).unwrap();
        let to = to_host(to);
        f.used = Instant::now();
        if !f.peers.contains(&to) {
            if f.peers.len() >= 64 {
                f.peers.remove(0);
            }
            f.peers.push(to);
        }
        match f.socket.send_to(data, to) {
            Ok(_) => true,
            Err(e) => blocked(&e), // a full buffer just loses the datagram
        }
    }

    /// None (refused) also if the host is itself the destination by an address of its own.
    pub fn connect(&mut self, addr: u32, port: u16) -> Option<Stream> {
        if is_own((addr, port)) || Arc::strong_count(&self.connect_threads) > CONNECT_THREADS {
            return None; // refused
        }
        let (tx, rx) = channel();
        let to = to_host((addr, port));
        let running = self.connect_threads.clone();
        thread::Builder::new()
            .spawn(move || {
                let _running = running;
                let _ = tx.send(TcpStream::connect_timeout(&to, CONNECT_TIMEOUT));
            })
            .ok()?;
        Some(Stream::Connecting(rx))
    }
}

pub enum Stream {
    Connecting(Receiver<std::io::Result<TcpStream>>),
    Open { socket: TcpStream, read_end: bool, write_end: bool },
}

impl Stream {
    /// Move bytes between the guest's connection and the host's socket.
    pub fn pump(&mut self, flow: &mut Flow) {
        if let Stream::Connecting(rx) = self {
            match rx.try_recv() {
                Err(TryRecvError::Empty) => return,
                Ok(Ok(socket)) if socket.set_nonblocking(true).is_ok() => {
                    let _ = socket.set_nodelay(true);
                    flow.accept();
                    *self = Stream::Open { socket, read_end: false, write_end: false };
                }
                _ => return flow.abort(),
            }
        }
        let Stream::Open { socket, read_end, write_end } = self else { return };
        while !flow.input().is_empty() {
            match socket.write(flow.input().as_slices().0) {
                Ok(n) => drop(flow.input().drain(..n)),
                Err(e) if blocked(&e) => break,
                Err(_) => return flow.abort(),
            }
        }
        if flow.at_end() && !*write_end {
            *write_end = true;
            let _ = socket.shutdown(Shutdown::Write);
        }
        let mut buf = [0; 16384];
        while !*read_end && flow.space() > 0 {
            let n = flow.space().min(buf.len());
            match socket.read(&mut buf[..n]) {
                Ok(0) => {
                    *read_end = true;
                    flow.close();
                }
                Ok(n) => flow.send(&buf[..n]),
                Err(e) if blocked(&e) => break,
                Err(_) => return flow.abort(),
            }
        }
    }
}
