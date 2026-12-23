# n2net

A TCP/IP stack in N2D-C (C99, no extensions), written from the RFCs. It is a library: it runs in our kernel
(`kernel/n2net_glue.c`), and in ordinary host programs for its tests.

| File | Contents |
|---|---|
| `n2net_port.h` | the only things it asks for: `tx`, `now_ms`, `alloc`, `free`, `random`, `wakeup` |
| `n2net.h` | the interface: instance, interface configuration, ping, names, sockets |
| `core.c` | instance, Ethernet, checksums, byte order, timers |
| `arp.c` `ip.c` | neighbours (RFC 826); IPv4 and ICMP (791, 792, 1122) |
| `udp.c` `tcp.c` `sock.c` | UDP (768); TCP (9293, 5681, 6298, 6582, 5961); what sockets have in common |
| `dhcp.c` `dns.c` | DHCP client (2131, 2132); stub resolver (1035) |

## Rules

- **It never blocks.** What cannot be done now returns `N2NET_EAGAIN`, and `wakeup` says when to try again.
- **It never calls itself back.** `tx` and `wakeup` must not call into the stack; the embedder must not overlap calls.
- **Time** is a 32-bit millisecond counter that may wrap. `n2net_next_timeout` says when `n2net_poll` is next needed;
  with nothing pending it is `N2NET_NEVER`, so an idle machine stays idle.
- **No packed structures**: headers are read and written byte by byte, so any alignment and byte order will do.
- All state hangs from `struct n2net`. Running out of memory loses packets or fails one call, never more.

## TCP

- Send buffer: a ring that starts at the first unacknowledged byte. Receive buffer: a ring in which segments that arrive
  early are stored where they belong, plus a list of up to 16 ranges.
- Congestion control: slow start, congestion avoidance, fast retransmit and NewReno recovery. After a timeout it goes
  back to the first unacknowledged byte.
- RTO by RFC 6298 (200 ms to 60 s) with Karn's rule; Nagle (`TCP_NODELAY` turns it off); delayed ACK of 40 ms;
  zero-window probes; silly-window avoidance on both sides.
- RST, SYN and ACK outside the window are answered with a challenge ACK (RFC 5961) instead of being believed.
- TIME_WAIT lasts 30 s; a new SYN with a higher sequence number may reuse the pair earlier.
- Closing with unread data sends RST. Closing otherwise sends what is left, without the program.

Not there: window scaling, SACK, timestamps, urgent data (delivered in line), keep-alive, IPv6, IP reassembly
(fragments are dropped), IP options (skipped), multicast, more than one interface.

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
| `build/net/test random SEED COUNT` | more random scenarios; a failure prints its seed |

`test/sim.c` is a link between two stacks on a virtual clock, reproducible from its seed. In the running system:
`tests/kernel/net.py`.

## The other end of the cable

`n2d-emu --net` plugs the card into a gateway inside the emulator, 10.0.2.2: DHCP, DNS for its own names and a web
server on port 80. The guest reaches nothing else unless the user opens it:

| Option | What it opens |
|---|---|
| `--net-host PORT,...` | port PORT of 10.0.2.2 is port PORT of the host's 127.0.0.1, TCP and UDP; built-in services win |
| `--net-lan` | other machines, on the LAN or beyond, and names resolved by the host |

Both imply `--net` and are refused with `--deterministic`. Whatever is closed answers like a closed port: RST for TCP,
ICMP port unreachable for UDP. The host's own addresses (127.0.0.0/8, but also the one it has in the LAN), link-local
ones (169.254.0.0/16) and the metadata services of cloud providers are never reachable. In the browser there are
only the built-in services.
