# n2net

A TCP/IP stack in N2D-C (C99, no extensions), written from the RFCs. It is a library: it runs in our kernel
(`kernel/n2net_glue.c`), and in ordinary host programs for its tests.

| File | Contents |
|---|---|
| `n2net_port.h` | the only things it asks for: `tx`, `now_ms`, `alloc`, `free`, `random`, `wakeup` |
| `n2net.h` | the interface: instance, interface configuration, ping, names, sockets |
| `core.c` | instance, Ethernet, checksums, byte order, timers |
| `arp.c` `ip.c` | neighbours (RFC 826); IPv4 with reassembly, and ICMP (791, 792, 1122) |
| `udp.c` `tcp.c` `sock.c` | UDP (768); TCP (9293, 5681, 6298, 6582, 3042, 5961); what sockets have in common |
| `dhcp.c` `dns.c` | DHCP client (2131, 2132); stub resolver (1035) |

## Rules

- **It never blocks.** What cannot be done now returns `N2NET_EAGAIN`, and `wakeup` says when to try again.
- **It never calls itself back.** `tx` and `wakeup` must not call into the stack; the embedder must not overlap calls.
- **Time** is a 32-bit millisecond counter that may wrap. `n2net_next_timeout` says when `n2net_poll` is next needed;
  with nothing pending it is `N2NET_NEVER`, so an idle machine stays idle.
- **No packed structures**: headers are read and written byte by byte, so any alignment and byte order will do.
- All state hangs from `struct n2net`. Running out of memory loses packets or fails one call, never more.

## Fragments

IPv4 datagrams that arrive in fragments are put together, up to the longest there is (65535 bytes). Nothing is ever sent in
fragments: TCP keeps to the MSS, UDP answers `EMSGSIZE` over 1472 bytes, and of a longer echo request only 1472 bytes return.

| Limit | Value | What happens beyond it |
|---|---|---|
| datagrams at once | 32 | the one that began first is dropped |
| memory for all of them | 192 KiB (`ip_frag_bytes`: 8 KiB to 1 MiB, or 0 = drop all fragments) | the oldest others are dropped, or this one if it is alone |
| fragments of one | 128 | it is lost |
| time | 60 s from the first to arrive; the others do not extend it | dropped; ICMP Time Exceeded (code 1) to the sender if fragment zero is here |

- Memory is charged at the length of each packet plus 64 bytes. A kernel block may be up to twice that, so 384 KiB is
  the most that can be taken, and two blocks of 64 KiB while a datagram is delivered (the whole, and its copy in a socket's queue). The table (1280 bytes) comes with the first
  fragment. A datagram for which there is no memory is lost, and nothing else is.
- **Overlaps**: an exact copy of a fragment (same place, length, More Fragments bit and data) is ignored. Anything else that
  overlaps, a second end, or data beyond the end loses the whole datagram (RFC 5722, 8200 4.5), without an answer; its slot stays
  closed until its time ends, so that the rest of it is not taken for a new one.
- Dropped at once, without a slot or an answer: no data; a length that is not a multiple of 8 in any but the last; an end beyond 65515;
  a TCP header in two pieces (RFC 1858, 3128); packets that are not for us. An unknown protocol gets the usual ICMP error, once.
- Answers to the resolver in pieces are dropped: whoever guesses the 16 bits of the identification could write the end of one,
  address included, without knowing the port or the query's number. Answers without EDNS0 have 512 bytes at most, so no
  path with an MTU above 540 cuts them.
- The errors share the limit of 50 a second, and are never about broadcasts or ICMP errors.
- A UDP socket with an empty queue takes one datagram of any length; otherwise the limit is 64 KiB, overhead included.
- Fragments over loopback, or before the interface has an address, are dropped.
- Counters: `ip_frags`, `ip_reassembled`, `ip_frag_dropped`, `ip_frag_overlaps`, `ip_frag_timeouts`, `ip_frag_evicted`.

Whoever can send us packets can still make a given datagram fail, by guessing its identification or by starting 32 others
before it is complete: IPv4 has no defence against that (RFC 4963).

## TCP

- Send buffer: a ring that starts at the first unacknowledged byte. Receive buffer: a ring in which segments that arrive
  early are stored where they belong, plus a list of up to 16 ranges.
- Congestion control: slow start, congestion avoidance, fast retransmit and NewReno recovery. After a timeout it goes
  back to the first unacknowledged byte.
- Limited Transmit (RFC 3042): the first two duplicate ACKs let one new segment each out beyond the congestion window, which
  gives small windows the third duplicate that fast retransmit needs. `ssthresh` does not count them.
- RTO by RFC 6298 (200 ms to 60 s) with Karn's rule; Nagle (`TCP_NODELAY` turns it off); delayed ACK of 40 ms;
  zero-window probes; silly-window avoidance on both sides.
- RST, SYN and ACK outside the window are answered with a challenge ACK (RFC 5961) instead of being believed.
- TIME_WAIT lasts 30 s; a new SYN with a higher sequence number may reuse the pair earlier.
- Closing with unread data sends RST. Closing otherwise sends what is left, without the program.

Not there: window scaling, SACK, timestamps, urgent data (delivered in line), keep-alive, IPv6, sending
fragments, IP options (skipped), multicast, more than one interface. Why, and a design for the first two:
`docs/design/net-reassembly-wscale-sack.md`.

## In the kernel

`n2net_start` (called before the root is mounted) creates the stack, registers it with the socket layer and starts DHCP.
Without a network card, or with nobody answering for 30 s, the interface is down and `127.0.0.1` still works.

`/dev/net` does what sockets cannot. Reading a fresh descriptor gives the configuration, one `name value` per line:
`state` (`down`, `dhcp`, `up`), `ip`, `mask`, `gateway`, `dns`, `mac`. Or write one request, then read its answer,
`ok ...` or `error ERRNO`; the read waits for it:

| Request | Answer |
|---|---|
| `wait` | the address, once DHCP is done |
| `ping A.B.C.D` | round trip in ms |
| `resolve NAME` | the address |
| `static IP MASK GATEWAY DNS` | nothing more |

## Tests

| Command | What |
|---|---|
| `make check` | `test quick` and a short fuzz run: ASan and UBSan, below 2 minutes |
| `make test` | everything: bulk transfers with loss, duplication, reordering and corruption; random scenarios; long fuzz; `check-tap` |
| `make check-tap` | against the Linux stack, over a TAP device in a container without network |
| `make bench` | transfer times against loss and round trip, and how many fragmented datagrams arrive; judges nothing. `build/net/test bench 300` for less noise |
| `build/net/test random SEED COUNT` | more random scenarios; a failure prints its seed |

`test/sim.c` is a link between two stacks on a virtual clock, reproducible from its seed; with `mtu` it cuts packets on the way. In the running system:
`tests/kernel/net.py`. The gateway below makes no fragments, so no test in the repository exercises reassembly inside the machine yet; `recvfrom` of long
datagrams is tested on the host (`tests/kernel/sockrecv.c`).

## The other end of the cable

`n2d-emu --net` plugs the card into a gateway inside the emulator, 10.0.2.2: DHCP, DNS for its own names and a web
server on port 80. The guest reaches nothing else unless the user opens it:

| Option | What it opens |
|---|---|
| `--net-host PORT,...` | port PORT of 10.0.2.2 is port PORT of the host's 127.0.0.1, TCP and UDP; built-in services win |
| `--net-lan` | other machines, on the LAN or beyond, and names resolved by the host |

Both imply `--net` and are refused with `--deterministic`. Whatever is closed answers like a closed port: RST for TCP,
ICMP port unreachable for UDP. The host's own addresses (127.0.0.0/8, but also the one it has in the LAN), link-local
ones (169.254.0.0/16) and the metadata services of cloud providers are never reachable. In a web page there can
only be the built-in services, and today not even those: the page does not call `n2d_net_gateway`, and drops what the guest sends.
