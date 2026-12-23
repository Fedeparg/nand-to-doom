//! The built-in web server: a few pages for the guest's browser, one request per connection.
use super::tcp::Flow;

const PAGES: [(&str, &str, &[u8]); 8] = [
    ("/", "text/html", include_bytes!("www/index.html")),
    ("/index.html", "text/html", include_bytes!("www/index.html")),
    ("/machine.html", "text/html", include_bytes!("www/machine.html")),
    ("/network.html", "text/html", include_bytes!("www/network.html")),
    ("/elements.html", "text/html", include_bytes!("www/elements.html")),
    ("/pictures.html", "text/html", include_bytes!("www/pictures.html")),
    ("/nand.png", "image/png", include_bytes!("www/nand.png")),
    ("/hello.txt", "text/plain", include_bytes!("www/hello.txt")),
];

const REQUEST_MAX: usize = 8192;
const PATTERN_MAX: u32 = 1 << 26;

#[derive(Default)]
pub struct Server {
    request: Vec<u8>,
    answered: bool,
    /// Rest of the answer: fixed bytes, then a range of pattern bytes.
    body: &'static [u8],
    pattern: std::ops::Range<u32>,
    closed: bool,
}

/// Byte `i` of /pattern/N, a test resource of any size.
pub fn pattern(i: u32) -> u8 {
    (i.wrapping_mul(2_654_435_761) >> 23) as u8
}

impl Server {
    pub fn pump(&mut self, flow: &mut Flow) {
        if self.answered {
            flow.input().clear(); // whatever else it says
        } else {
            self.request.extend(flow.input().drain(..));
            let end = self.request.windows(2).any(|w| w == b"\n\n") || self.request.windows(4).any(|w| w == b"\r\n\r\n");
            if !end && self.request.len() <= REQUEST_MAX && !flow.at_end() {
                return;
            }
            self.answered = true;
            let head = self.answer(end);
            flow.send(head.as_bytes());
        }
        let n = flow.space().min(self.body.len());
        flow.send(&self.body[..n]);
        self.body = &self.body[n..];
        if self.body.is_empty() && !self.pattern.is_empty() {
            let n = (flow.space() as u32).min(self.pattern.len() as u32);
            let bytes: Vec<u8> = self.pattern.by_ref().take(n as usize).map(pattern).collect();
            flow.send(&bytes);
        }
        if self.body.is_empty() && self.pattern.is_empty() && !self.closed {
            self.closed = true;
            flow.close();
        }
    }

    /// Prepares the body and returns the header.
    fn answer(&mut self, complete: bool) -> String {
        let request = String::from_utf8_lossy(&self.request).into_owned();
        let mut words = request.lines().next().unwrap_or("").split_whitespace();
        let (method, target) = (words.next().unwrap_or(""), words.next().unwrap_or(""));
        // "http://host/path" is what a client of a proxy would send
        let path = match target.strip_prefix("http://") {
            Some(rest) => rest.find('/').map_or("/", |i| &rest[i..]),
            None => target,
        };
        let path = path.split(['?', '#']).next().unwrap_or("");
        let (status, kind, body): (_, _, &'static [u8]) = if !complete || !path.starts_with('/') {
            ("400 Bad Request", "text/plain", b"I do not understand.\n")
        } else if method != "GET" && method != "HEAD" {
            ("405 Method Not Allowed", "text/plain", b"This server can only be read.\n")
        } else if let Some(p) = PAGES.iter().find(|p| p.0 == path) {
            ("200 OK", p.1, p.2)
        } else if let Some(n) = path.strip_prefix("/pattern/").and_then(|n| n.parse().ok()).filter(|&n| n <= PATTERN_MAX) {
            self.pattern = 0..n;
            ("200 OK", "application/octet-stream", b"")
        } else {
            ("404 Not Found", "text/html", include_bytes!("www/404.html"))
        };
        let length = body.len() + self.pattern.len();
        if method == "HEAD" {
            self.pattern = 0..0;
        } else {
            self.body = body;
        }
        let allow = if status.starts_with("405") { "Allow: GET, HEAD\r\n" } else { "" };
        format!(
            "HTTP/1.1 {status}\r\nServer: n2d-gateway\r\nContent-Type: {kind}\r\nContent-Length: {length}\r\n{allow}Connection: close\r\n\r\n"
        )
    }
}
