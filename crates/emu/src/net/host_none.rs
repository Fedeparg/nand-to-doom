//! Builds without a host network: the gateway only has its built-in services.
use super::tcp::Flow;

pub enum Host {}
pub enum Stream {}

pub enum Reply {
    #[allow(dead_code)]
    Udp { guest: (u32, u16), from: (u32, u16), data: Vec<u8> },
    #[allow(dead_code)]
    Dns { guest: (u32, u16), server: (u32, u16), query: Vec<u8>, addr: Option<u32> },
}

impl Host {
    pub fn new() -> Option<Host> {
        None
    }
    pub fn reset(&mut self) {}
    pub fn busy(&self) -> bool {
        false
    }
    pub fn replies(&mut self) -> Vec<Reply> {
        Vec::new()
    }
    pub fn resolve(&mut self, _: (u32, u16), _: (u32, u16), _: Vec<u8>, _: String) {}
    pub fn send_udp(&mut self, _: (u32, u16), _: (u32, u16), _: &[u8]) -> bool {
        false
    }
    pub fn connect(&mut self, _: u32, _: u16) -> Option<Stream> {
        None
    }
}

impl Stream {
    pub fn pump(&mut self, _: &mut Flow) {}
}
