# n2net: IPv4 reassembly, SACK, window scaling — design

Status: B1, R1 to R5 and S1 are implemented (reassembly and Limited Transmit; `net/docs/N2NET.md` says how they behave). SACK
and window scaling are design only (DECISIONS 23). Differences from the plan: `do_recv` fails with `ENOMEM` instead of
falling back to a page, so that nothing is cut in silence; the switches for SACK and scaling do not exist; memory pressure
does not evict tombstones, which hold none.

Written against `main` at `b32b3ba`, which contains the TCP fixes of
`docs/reviews/fs-net-userland.md` (merge `22c3b48`). Function names and line numbers are those of that `net/`.

Labels used below: **measured** = I ran it; **derived** = arithmetic from measured or specified values; **predicted** =
a model, to be replaced by the benchmark of step B1. Nothing here was run in the emulator or against Linux.

## 1. Summary

| | Reassembly | SACK (with Limited Transmit) | Window scaling |
|---|---|---|---|
| Visible in the product today | no: nobody sends the guest fragments | no: the gateway's cable does not lose frames | no: round trip of 0.1 ms, 32 KiB is plenty |
| Visible elsewhere | any datagram > 1472 bytes, on TAP and simulator | loss ≥ 1 %, on TAP and simulator | round trip × rate > 32 KiB, on TAP and simulator |
| Obligation | MUST (RFC 1122 §3.3.2) | optional | optional |
| Library code (estimate) | 210 lines, ~3 KB | 15 + 250 lines, ~4 KB | 75 lines, ~1 KB |
| Tests (estimate) | 380 lines | 470 lines | 150 lines |
| Risk | low: separate from everything else | **high**: rewrites loss recovery | medium: small, but touches every window comparison |
| Verdict | **do it, first** | **Limited Transmit yes; SACK if TCP quality is a goal of its own** | **not now**; if a long path ever appears, first raise the buffers to 65535 |

Order: benchmark (B1) → reassembly (R1–R5) → Limited Transmit (S1) → decide with B1's numbers → SACK (S2–S6) → window
scaling (W1–W3) only when somebody has a path that needs it. Timestamps and PAWS: **no** (§5.6).

**Why nothing shows in the product.** `crates/emu/src/net` terminates every TCP connection of the guest itself, with
`--net-lan` too: the guest never speaks TCP with a remote machine, only with `net/tcp.rs`, 0.1 ms away, over a link that
waits for room in the guest's RX queue instead of dropping. Loss and latency of the real network are handled by the
host's TCP. In the browser there are only the built-in services. So SACK and window scaling improve the *stack*, which
can be shown in the simulator, against Linux, and in the emulator only after adding an impairment option (§7).

Size estimates use this library's own density, 14 bytes of x86-64 `-O2` text per source line (2520 lines, 35 KB,
measured).

## 2. What exists today

### 2.1 Facts the design rests on

- **Memory** comes only from `port.alloc`; failure means "packet lost" or "one call fails". In the kernel that is
  `kmalloc`: classes 16, 32 … 2048, then whole blocks of 2^k pages up to 8 MiB, refused if the memory has been promised
  to processes (`port_alloc`). Packets are `struct pkt` + bytes (`n2n_pkt`). Rings are allocated on first use at full
  size and freed in `finish`, `enter_time_wait`, `n2n_tcp_close`, `n2n_sock_reap`. `struct n2net` and `struct
  n2net_sock` measure 3540 and 360 bytes on ILP32 (measured), i.e. one page and the 512 class.
- **Context**: received frames are processed in the interrupt handler, on a 16 KiB stack. No buffers on the stack.
- **Buffers**: `tcp_sndbuf`, `tcp_rcvbuf` 32768, clamped to 2048..65535 in `n2net_create`. No `SO_RCVBUF`.
- **Congestion control**: slow start, congestion avoidance, fast retransmit at the third duplicate ACK (`bare &&
  same_wnd && flight`), NewReno partial ACKs, initial window 2–4 segments, `ssthresh = flight/2`. After a timeout: cwnd
  = 1 segment, `snd_nxt = snd_una` (go-back-N), `recover = snd_max`. **No Limited Transmit**, no tail-loss probe.
- **Retransmission**: one timer `rexmt`; RTO 200 ms..60 s; one timed segment, Karn; 12 retries.
- **Zero window**: `rexmt_timeout` probes when `snd_wnd == 0 || snd_max == snd_una`, with backoff; `retries` is reset
  while the peer answers.
- **Receiver**: early segments are written at their final place in the ring; `ooo[16]` holds sorted, disjoint ranges. A
  segment that would need a 17th range is dropped *before* it is stored. Stored data is discarded only when the
  connection ends. **So the receiver already never reneges**, with one exception: `n2n_tcp_close` frees the receive ring
  and sets `nooo = 0` while the connection lives on as an orphan.
- **Fragments**: `n2n_ip_input` drops them (`get16(p + 6) & 0x3fff`), before looking at the addresses.

### 2.2 The review's fixes, and what each one means here

| Fix (in `main`) | Consequence for this design |
|---|---|
| `answer_empty()`: at most 4 answers/s to empty unacceptable segments (ACK war) | No new path may answer an unacceptable empty segment without asking it. None of the three features adds one. SACK blocks in such segments are not looked at |
| ACK field of segments older than any window ignored (`old > 65535` in `conn_input`) | The constant is "the largest window we can have offered". Window scaling must change it (§5.4). SACK blocks of those segments are ignored too, because the function returns first |
| `drop_half_open()`: full listener evicts the longest-waiting half-open connection | Half-open sockets must stay cheap: no scoreboard and no big ring before `established()` |
| `limit_time_wait()`: 256 at most | Same: `enter_time_wait` frees the scoreboard |

Conflict points if anything else lands in `net/` meanwhile: the fields of `struct n2net_sock`, `ack_input`,
`conn_input`, the `tests[]` table of `net/test/test.c`.

### 2.3 Baseline (measured)

`build/net/test quick`, at `3f9617c`, before the review's fixes; **not re-run on `main`**, B1 does that. 32 KiB buffers, one
seed per row, simulated time. `transfer()` reports the counters of host 0 only: in the 1+1 MiB rows that is one of the
two senders, in the first row the receiver:

| Scenario | Time | Retransmits (fast) | Timeouts |
|---|---|---|---|
| one way 8 MiB, RTT 40 ms, no loss | 10.7 s = 784 KB/s (window/RTT = 819) | — | — |
| 1+1 MiB, RTT 10 ms, loss 0 % | 0.4 s | 0 | 0 |
| 1 % | 1.1 s | 8 (7) | 0 |
| 3 % | 5.3 s | 38 (16) | 12 |
| 5 % | 7.0 s | 49 (18) | 22 |
| 10 % | 18.0 s | 96 (13) | 63 |
| 20 % | 43.7 s | 196 (2) | 147 |

Reading: without loss the window is the limit; from 3 % on, **timeouts** are. At 5 % the average window is about 4
segments (0.87/√p, derived), so three duplicate ACKs often cannot exist. That is what Limited Transmit addresses.

With 20 % of the frames reordered by up to 30 ms and *no* loss, 17 fast retransmits are needless. SACK does not cure
that (three later segments still mean "lost"); it only avoids sending more than the hole.

## 3. Decisions that apply to all three

1. **Switches in `struct n2net_config`**, so that one binary can measure before and after, and `random_mode` can mix
   ends:

   ```c
   uint32_t ip_frag_bytes;     /* memory for incomplete datagrams; 0 = fragments are dropped (196608) */
   uint8_t tcp_sack;           /* offer and use SACK (1) */
   uint8_t tcp_wscale;         /* offer and use window scaling (1) */
   ```

   Each TCP switch defaults to 0 until the commit that passes interop (S6, W3) turns it on. For the kernel, which passes
   a NULL config, `n2net_default_config` takes its values from macros that `make -C kernel OPT='-O2 -DN2NET_SACK=0'` can
   override.
2. **Determinism.** Every decision depends only on the frames received, `n->now` and calls of the application. The three
   features take **nothing from `port.random`**; tables are scanned by index, ties go to the lowest index, and no
   decision compares pointers. All deadlines are `struct timer` and appear in `n2net_next_timeout`, or the kernel's
   tickless timer would never run them. With nothing pending it must still return `N2NET_NEVER`. Checked by test D1
   (§8.3).
3. **N2D-C**, no recursion, no array over 64 bytes on the stack.
4. `net/docs/N2NET.md`: every phase updates its "Not there" list and the RFC list in the file header.

## 4. IPv4 reassembly

### 4.1 Behaviour

| Rule | Source | Here |
|---|---|---|
| Datagram = (source, destination, protocol, identification) | 791 §3.2 | same |
| Every fragment but the last carries a multiple of 8 bytes | 791 §3.1 | otherwise that fragment is dropped, as if lost |
| Must reassemble 576 bytes, should reassemble the interface MTU; reporting the limit to upper layers | 1122 §3.3.2 | up to 65535 in total |
| Fixed timeout, 60–120 s, not derived from TTL | 1122 §3.3.2 | 60 s from the first fragment that arrives, never extended |
| On expiry, ICMP Time Exceeded code 1, if fragment zero arrived | 1122 §3.3.2, 792 | same, through the existing limiter |
| Any overlap: drop the whole datagram, including fragments still to come, silently | 5722 §4 (IPv6), carried to IPv4 | same; see tombstone |
| Exact duplicates may be ignored instead | 8200 §4.5 | ignored; "exact" defined below |
| TCP: no first fragment shorter than the header, no fragment at offset 8 | 1858 §3, 3128 §3 | same |
| ID of whole datagrams with DF=1 has no meaning, MUST be ignored | 6864 §4 | so **a whole datagram does not flush** a partial one with its key, unlike the example procedure of RFC 791 |
| Echo reply that would need fragmenting | 1122 §3.2.2.6 | truncated to 1472 data bytes |

RFC 791 lets the later copy of overlapping bytes win. We do not: that ambiguity is what overlap attacks use, and no
correct sender produces overlaps. RFC 815's hole list is not needed: once overlaps are forbidden, a datagram is complete
exactly when its end is known and the bytes received add up to it.

**Output fragmentation stays out.** Nothing needs it: TCP keeps to the MSS and UDP answers `EMSGSIZE` over 1472, which
`nettest` checks.

### 4.2 Data structures (`n2net_int.h`)

```c
struct pkt { ...; uint32_t off; };      /* new field; reassembly: offset in the datagram */

#define FRAG_SLOTS 32
#define FRAG_PIECES 128                 /* 64 KiB over a path with an MTU of 576 takes 119 */
#define FRAG_TIMEOUT_MS 60000u
enum { FRAG_FREE, FRAG_OPEN, FRAG_DEAD };
struct frag {
    uint32_t src, dst;
    uint16_t id;
    uint8_t proto, state;
    uint32_t end;               /* length of the whole, 0 until the last piece is here */
    uint32_t have, count, cost; /* payload bytes, pieces, memory charged */
    struct timer timer;
    struct pkt *pieces;         /* by offset, apart; each a whole IP packet, so pkt.len counts its header too */
};
/* struct n2net: */ struct frag *frag; uint32_t frag_cost;     /* the table comes with the first fragment */
/* struct n2net_stats: */ uint32_t ip_frags, ip_reassembled, ip_frag_dropped, ip_frag_overlaps, ip_frag_timeouts;
```

- 40 bytes per slot on ILP32, 1280 for the table (computed with `gcc -m32`). It is allocated once, by the first
  acceptable fragment, and freed in `n2net_destroy`: a machine that never sees one pays a pointer, and `struct n2net`
  (3584 bytes) still fits one page.
- Why 32 and not 8: a window of 22 segments cut in three, with a fifth of the pieces delayed, has about 11 datagrams
  incomplete at once.
- A piece keeps its IP header. That gives the header for the rebuilt datagram and for the ICMP error at no extra code.
- A piece is charged `len + PKT_COST`, like the UDP queue. A 1500-byte fragment really occupies a 2048 block, and the
  worst ratio is 2, so the cap of 192 KiB means **at most 384 KiB of RAM, 0.3 %**, plus one block of 64 KiB while a
  datagram is delivered.
- 192 KiB holds two datagrams of 64 KiB at once, at MTU 1500 (69 KB each) or 576 (76 KB each). At MTU 68, 128 pieces are
  6144 bytes: the limit there. Clamp: 0, or 8192..1 MiB.
- Pieces and not one contiguous buffer: the length is unknown until the last fragment, and a single 28-byte packet must
  not reserve 64 KiB.

### 4.3 Changes in `ip.c`

`n2n_ip_input` is split in two (commit R1, no change in behaviour):

- `ip_deliver(n, ip, hl, total)`: the `switch (proto)` at the end. Takes a contiguous datagram with a consistent header.
- `n2n_ip_input`: the checks. The fragment test **moves below the `!looped` address checks**, because reassembly must
  not spend memory on packets that are not ours, and becomes:

```c
if (get16(p + 6) & 0x3fff) {
    if (looped || !n->ifc.ip || !n->cfg.ip_frag_bytes) goto bad;    /* we send none; DHCP fits a frame */
    frag_input(n, p, hl, total);
    return;
}
```

`frag_input(n, ip, hl, total)`, with `off`, `len = total - hl`, `mf`, `end = off + len`:

1. Drop (count `ip_frag_dropped` and `rx_dropped`), without touching any slot: `len == 0`; `mf && len % 8`; `end >
   65515` ("ping of death"); TCP with `off == 8`, or `off == 0 && len < 20`; TCP to a broadcast address.
2. Protocol other than ICMP, UDP, TCP: never stored. If `off == 0`, `n2n_icmp_error(3, 2)`; nothing otherwise.
3. Find the slot by key. If there is none, take a free one, or else **evict the one with the earliest deadline** (the
   oldest). Set the timer, once.
4. Slot `FRAG_DEAD`: drop the fragment.
5. Walk to the first piece `q` that ends after `off`. If `q->off < end` they overlap:
   - same `off`, same `len`, same MF bit and equal **payload** (`memcmp`; the IP headers may differ, in the TTL for
     example): an exact duplicate. Ignore it.
   - anything else: `frag_poison`: free the pieces, state `FRAG_DEAD`, keep the key and the timer (the tombstone); count
     `ip_frag_overlaps`. No ICMP, now or at expiry.
6. Contradictory ends poison too: `!mf` with a piece beyond `end`, or `end` known and this piece passes it.
7. The 129th piece poisons. If `frag_cost + cost > cfg.ip_frag_bytes`, evict the oldest *other* slot until it fits; if
   only this one is left, poison it.
8. `n2n_pkt(n, ip, total)`; on failure drop the fragment and keep the slot (another copy may come). Insert in order. If
   `!mf`, set `end`.
9. If `end && have == end`, `frag_deliver`.

`frag_deliver`: `hl0` = header length of the first piece. If `hl0 + end > 65535`, free and drop. Allocate **exactly**
`hl0 + end` with `port.alloc`, not `n2n_pkt`: its 20-byte header would push a full datagram from a 64 KiB to a 128 KiB
block. Copy the first piece's header (options included), then every payload; set total length, clear the flags and
offset, recompute the checksum. **Free the slot before** calling `ip_deliver`, then free the buffer.

`n2n_icmp_unreachable(n, code, ...)` becomes `n2n_icmp_error(n, type, code, ip, len)`, with the same limit of 50/s and
the same exclusions. The callers today are `n2n_ip_input` (protocol) and `n2n_udp_input` (port).

`n2n_frag_timers(n)`: on expiry, if `FRAG_OPEN` and the first piece has `off == 0`, `n2n_icmp_error(n, 11, 1, first)`.
Then free. `n2n_frag_flush(n)`: frees everything.

In `core.c`: `n2net_poll` calls `n2n_frag_timers`; `n2net_next_timeout` looks at the slots' timers; `n2net_destroy` and
`n2n_config_changed` call `n2n_frag_flush`. All of them do nothing while there is no table.

### 4.4 What is above assumed one frame

Until now no transport payload exceeded 1480 bytes. Each consumer, audited:

| Consumer | Problem | Change |
|---|---|---|
| `icmp_input`, echo | copies `len - 8` bytes into `txbuf` (1516 bytes): **memory corruption** with a reassembled ping | cut to `IP_MTU - IP_HLEN - ICMP_HLEN` = 1472. In R1, before anything can trigger it |
| `icmp_input`, reply and errors | lengths are checked, contiguous | none |
| `n2n_udp_input`, queue | `RXQ_MAX` 65536 counts `PKT_COST`, so more than 65464 bytes never fit | an empty queue takes one datagram of any size: `s->rxq && s->rxq_bytes + ...` |
| `n2n_udp_input`, port unreachable | quotes `get16(ip + 2)` bytes from `ip` | none: the rebuilt header is consistent |
| `n2n_dhcp_input`, `n2n_dns_input` | bounds come from `len` | none; the fuzzer gets lengths over 1480. The resolver sends no EDNS0, so its answers never need fragments |
| `n2n_tcp_input` | `parse` and the trimming in `conn_input` work with 32-bit lengths | none |
| `kernel/socket.c: do_recv` | one page per call and `udp_recv` discards the rest: **a program gets 4096 bytes at most, silently** | buffer of `min(n, 65536)`; if that allocation fails, a page as today. Kernel team |

### 4.5 Hostile input

| Attack | Result |
|---|---|
| Flood of first fragments with new IDs | 32 slots and 192 KiB, whatever the rate. A real datagram survives if its fragments arrive before 32 newer ones start |
| Tiny fragments | at most 128 pieces per datagram, so the walk is bounded; TCP rules above |
| Overlap, two last fragments, data beyond the end | tombstone until the timer |
| Duplicates | `memcmp` of one fragment; no memory; the timer is not extended. One that arrives after its datagram was delivered opens a slot that never completes: it leaves by timeout or, being the oldest, by the first eviction |
| Ping of death | rejected in step 1 |
| Poisoning somebody else's datagram by guessing its ID | possible, as in every IPv4 stack (RFC 4963, 6864). Loses that datagram |
| Making us send Time Exceeded | at most 32 per minute by construction, and the limiter |

Cost of delivering 64 KiB in the interrupt handler: a checksum and two copies, some hundred thousand instructions, a few
milliseconds at the nominal 100 MHz (derived, not measured). Acceptable for something this rare.

## 5. Window scaling (RFC 7323 §2)

### 5.1 Behaviour

- Option kind 3, length 3, **only in SYN segments**; ignored in others. A SYN-ACK carries it only if the SYN did. It is
  in force only if both SYNs had it; otherwise both shifts are 0. It is offered with shift 0 too, which allows the peer
  to scale its own window.
- The window field of any segment with SYN set is **never** scaled. In all others, sent `>> rcv_shift` and received `<<
  snd_shift`.
- A received shift over 14 counts as 14.
- A retransmitted SYN or SYN-ACK carries the same options as the first.

### 5.2 State

```c
uint8_t ws_ok, snd_shift, rcv_shift;    /* struct n2net_sock */
uint32_t rcv_cap;                       /* what the receive ring has or will have */
```

`rcv_shift` is the smallest R with `cfg.tcp_rcvbuf >> R <= 65535`: 0 up to 65535, 2 for 128 KiB (131072 >> 1 is 65536,
one too many), 3 for 256 KiB, 4 for 512 KiB. The clamps in `n2net_create` rise to 524288 for both buffers when
`tcp_wscale` is on, and stay at 65535 when it is off.

### 5.3 Memory: a window is promised only when the ring exists

A 256 KiB ring is a contiguous block of 64 pages, which can fail in a running system. Today a ring that cannot be
allocated makes data "as if lost", which is fine for 32 KiB but would stall a connection that promised 256 KiB. So:

- until `established()`, `rcv_cap = min(cfg.tcp_rcvbuf, 65535)`: SYN floods still cost no buffers;
- in `established()`, if `ws_ok && cfg.tcp_rcvbuf > 65535`, allocate the ring at once; on success `rcv_cap =
  cfg.tcp_rcvbuf`, on failure `rcv_cap` stays and the ring is allocated on demand, as now;
- the send ring needs no promise: `n2n_tcp_send` tries `cfg.tcp_sndbuf`, then 32768, then `ENOBUFS`.

A connection with 256 KiB buffers costs 512 KiB; 32 of them, 16 MiB. That is why it is opt-in: no commit of this plan
changes the default of 32 KiB, in the library or in the kernel.

### 5.4 Functions

| Function | Change |
|---|---|
| `parse` | `seg.wscale` = −1 or the shift (option of length 3) |
| `transmit` | on SYN: MSS, then NOP + WSopt; in a SYN-ACK only if `ws_ok`. Passes `window(s) >> rcv_shift`; on SYN, unshifted |
| `set_peer` | sets `ws_ok`, `snd_shift`, `rcv_shift`; it sees only SYNs, so `g->wnd` is taken as it is |
| `conn_input` | first line: `if (!(g->flags & F_SYN)) g->wnd <<= s->snd_shift;`. From there on **every window is in bytes**: `same_wnd`, `max_wnd`, the SYN_RCVD path and `bare_seq` need no change |
| `conn_input` | `old > 65535` becomes `old > max32(65535, s->rcv_cap)` |
| `window`, `n2n_tcp_recv`, `data_input` | `cfg.tcp_rcvbuf` becomes `s->rcv_cap`; in a SYN the edge uses at most 65535 |
| `net/test/fuzz.c: check` | compares with `t->rcv_cap` |

Rounding: the field is rounded **down**, and `rcv_adv` keeps the unrounded edge. The peer may see the edge move back by
up to 2^R − 1 bytes (15 at most); RFC 7323 §2.4 requires senders to cope, and requires us to accept what fits any window
we gave, which testing against `rcv_adv` does. Our own sender already tolerates a shrinking window (`wnd > off ? wnd -
off : 0` in `output`). A window under 2^R bytes reads as zero and reopens with the update that `n2n_tcp_recv` sends
after `min(2·mss, cap/2)` bytes.

Zero-window probing, silly-window avoidance and Nagle work in bytes and do not change. `CWND_MAX` (1000000) is above the
clamp.

### 5.5 Hostile input

Shift over 14 → 14. Option in a non-SYN → ignored. Wrong length → skipped like any unknown option. A SYN-ACK with the
option when we did not offer it → ignored. A larger window makes blind injection easier in proportion: with 512 KiB, an
attacker needs 8 times fewer guesses than with 64 KiB, and the checks of RFC 5961 stay.

### 5.6 Timestamps and PAWS: no

- **PAWS** protects against sequence numbers wrapping within the life of a segment. That takes 2^31 bytes in 120 s, 17.9
  MB/s (derived). At 100 million instructions per second that leaves 5.6 instructions per byte, and the checksum loop
  alone needs about 4. The machine cannot get there.
- **Round-trip measurement**: one sample per round trip is enough for windows of up to a few hundred segments.
- Cost: 12 bytes in every segment, one SACK block fewer (3 instead of 4), a rule for each segment that lacks them, and a
  clock that reveals uptime.
- They are a MAY, and a peer that offers them and gets no answer goes on without them, as Linux does with us today.

`parse` keeps skipping the option. Reconsider only together with a buffer clamp above 1 MiB.

### 5.7 The cheaper alternative

Raising the buffers from 32768 to 65535, which the configuration already allows, doubles the throughput of every long
path with **no protocol change**: 784 → about 1600 KB/s at 40 ms (derived). It costs a 64 KiB block per ring in use
instead of 32 KiB. **Not worth it today**: at the gateway's 0.1 ms, 32 KiB is more than the machine can fill. If a path
of 10 ms or more ever reaches the guest, do that first (one line in `n2net_glue.c`: a config instead of NULL). Window
scaling only pays beyond it, and only on nearly clean paths: with the usual 1/√p law a window of W segments is reached
if p < (0.87/W)², which is 0.15 % for 32 KiB, 0.04 % for 64 KiB and 0.002 % for 256 KiB.

## 6. Limited Transmit and SACK

### 6.1 Limited Transmit (RFC 3042, 5681 §3.2) — commit S1, useful alone

On the first and second duplicate ACK, up to one *new* segment each may leave beyond cwnd, if the peer's window allows.

- In `output`: `cw = s->cwnd + (lt ? s->dupacks * s->mss : 0)`, with `lt = !s->in_recovery && s->dupacks && s->dupacks <
  3 && s->snd_nxt == s->snd_max`; `wnd = min32(s->snd_wnd, cw)`. cwnd itself does not change.
- New field `lt_from`: `snd_max` at the first duplicate ACK. At the third, `ssthresh = max((lt_from - snd_una) / 2,
  2·mss)`: RFC 5681 forbids counting the extra segments.

### 6.2 SACK: negotiation and options

- SACK-permitted (kind 4, length 2) in SYN; in SYN-ACK only if the SYN had it. `sack_ok` = `cfg.tcp_sack` and the peer's
  SYN had it. Layout of a SYN: MSS (4) · SACK-permitted, NOP, NOP (4) · NOP, WSopt (4).
- SACK (kind 5, length 8n + 2, n = 1..4): NOP, NOP, 5, length, blocks. `parse` stores up to 4 blocks in `struct seg`;
  another length: ignored.
- **The options take room from the payload** (RFC 6691: MSS does not count them). Today `transmit` copies up to `mss`
  bytes after `hlen`; with 36 bytes of options that would exceed both the MTU and `txbuf`. New helper, used wherever
  `s->mss` means "size of a segment to send" (`output`, `resend_first`, both branches of `rexmt_timeout`,
  `sack_output`):

  ```c
  static uint32_t sack_room(const struct n2net_sock *s) { return s->sack_ok && s->nooo ? 4 + 8 * min32(s->nooo, 4) : 0; }
  static uint32_t segment_max(const struct n2net_sock *s) { return s->mss - sack_room(s); }
  ```

  In `output` that is **two** places: the `min32(..., s->mss)` that sizes the segment and the `len < s->mss` of Nagle
  and silly-window avoidance. If only the first changes, every full segment counts as short while `nooo > 0`, and new
  data waits for no reason. `mss` is at least 64 and the room at most 36, so it stays positive. Congestion arithmetic
  keeps using `s->mss`.

### 6.3 SACK: receiver — commit S2

- Every segment with ACK, without SYN or RST, carries blocks while `nooo > 0`. Data segments too: they satisfy
  `ack_now`, so a bidirectional transfer would otherwise report nothing.
- Order (RFC 2018 §4): first the block with the segment that caused this ACK, then the most recently reported. `struct
  range` gets `uint32_t stamp`; whoever adds or extends a range sets `stamp = ++s->ooo_clock`; `transmit` picks up to 4
  by descending stamp. A duplicate inside a known range renews its stamp, as the RFC wants.
- Only ranges in `ooo[]` are reported, so data that did not fit is never claimed. A FIN that arrives early is not
  reported; the peer sends it again.
- **Never renege** is now a promise, not an accident: comment it at `ooo_add`, and test it (P5). After `n2n_tcp_close`
  the blocks disappear from the wire although the orphan still sends. That is harmless and stays: any data that arrives
  for an orphan is answered with RST (`conn_input`), so nobody can rely on the blocks.
- D-SACK (RFC 2883) is not sent. It would let Linux undo needless window reductions; about 25 lines, later, if ever.
- `struct n2net_sock` grows from 360 to 444 bytes with the fields of all sections (computed), **still in the 512
  class**, so half-open and TIME_WAIT sockets cost what they cost now.

### 6.4 SACK: sender — commits S3, S4

```c
#define BOARD_MAX 32
struct board {                      /* what the peer holds above snd_una */
    struct range r[BOARD_MAX];      /* sorted, disjoint */
    uint32_t n;
    uint32_t high_rxt, rescue_rxt;  /* RFC 6675 HighRxt and RescueRxt, as exclusive ends */
};
struct board *board;    uint8_t sack_ok;    /* struct n2net_sock */
```

396 bytes (computed), the 512 class, allocated at the **first valid block received**, never for half-open sockets. If
that fails, `sack_ok = 0` and the connection goes on with NewReno. Freed in `finish`, `enter_time_wait` and
`n2n_sock_reap`.

`ooo_add` becomes `range_add(r, &n, max, from, to)`, shared by both lists; it returns the index plus one, or 0 if there
is no room. On the board, "no room" ignores the block: at worst something is sent twice.

**Pure functions**, unit-tested alone (S3). RFC 6675 speaks of octets; with sorted ranges it becomes arithmetic:

| RFC 6675 | Here |
|---|---|
| `IsLost(seq)` | `seq < lost_edge(s)`: the `from` of the highest range such that it and those above are ≥ 3 ranges, or add up to more than 2·mss; `snd_una` if there is none. All octets of a hole share the answer, and it is monotonic |
| `SetPipe()` | `unsacked(max(lost_edge, snd_una), snd_max) + unsacked(snd_una, high_rxt)`, where `unsacked(a, b)` = octets of [a, b) not on the board |
| `Update()` | `board_update(s, g)`, below |
| `NextSeg()` | `next_hole` and the loop of `sack_output`, below |

`board_update(s, g)`, called from `ack_input` after the window update, with `ack >= snd_una` already certain:

1. For each block [l, r): valid if `l < r`, `l >= g->ack` and `r <= snd_max`. `r <= g->ack` is a D-SACK: count
   `tcp_dsacks`, ignore. Anything else: count `tcp_sack_bad`, ignore. Blocks may cover the sequence number of our FIN.
2. Add the valid ones; cut everything below `g->ack`; `high_rxt = max(high_rxt, g->ack)`.
3. Return the number of octets that were not on the board before ("new information").

**`ack_input`.** For a `sack_ok` connection a duplicate ACK is one that **brings new information** (RFC 6675 §2),
whether or not it also advances `snd_una`, whether or not it carries data, whatever its window. The rule `bare &&
same_wnd` stays for the others only. New order: window update → `board_update` → cumulative part (as now, but in SACK
recovery the whole branch "partial: the next hole" is skipped, **`resend_first` as well as the cwnd deflation**:
`sack_output` sends the hole, and it would go out twice) → `sack_dupack` if there was new information and `snd_wnd !=
0`:

```c
static void sack_dupack(struct n2net_sock *s)
{
    if (s->in_recovery) return;                             /* output() works from the new pipe */
    if (s->dupacks++ == 0) s->lt_from = s->snd_max;         /* saturating, as now */
    if (s->dupacks < 3 && !seq_lt(s->snd_una, lost_edge(s))) return;
    if (seq_lt(s->snd_una, s->recover)) return;             /* still repairing after a timeout */
    s->ssthresh = s->cwnd = max32((s->lt_from - s->snd_una) / 2, 2 * s->mss);
    s->recover = s->snd_nxt = s->snd_max;
    s->in_recovery = 1;
    /* resend the first hole, up to segment_max and the peer's window */
    s->board->high_rxt = s->board->rescue_rxt = s->snd_una + send_from(s, s->snd_una, ...);
    arm(s);
}
```

`snd_nxt = snd_max` on entry matters: go-back-N and the board never work at the same time.

**`output`.** With `in_recovery && sack_ok` it calls `sack_output` instead of its loop; the timer and `ack_now` parts at
the end are common. Its test for new data (Nagle, silly window, FIN) moves to a helper `next_new`, so both use the same
rules.

`sack_output`: `pipe = SetPipe()`; while `cwnd >= pipe + mss`, send one segment and add its length to `pipe`:

1. the first hole at or after `high_rxt` that is below `lost_edge`: up to `segment_max`, cut at the end of the hole.
   `high_rxt` = its end;
2. else new data, if `next_new` allows;
3. else the first hole at or after `high_rxt` below the highest range, though not known to be lost. `high_rxt` = its
   end;
4. else, if `snd_una > rescue_rxt`: one segment that ends at the highest octet not on the board; `rescue_rxt = recover`,
   `high_rxt` unchanged;
5. else stop.

No retransmission goes beyond `snd_una + snd_wnd`. Each turn advances `high_rxt`, `snd_nxt` or `rescue_rxt`, so the loop
ends.

Outside recovery, with ranges on the board, `output` uses `cw = cwnd + (octets on the board below snd_nxt)`. That is RFC
6675's version of Limited Transmit (§5 step 3), and replaces the `lt` of §6.1 for these connections.

Recovery ends when `ack >= recover`, with the present line for cwnd. What is on the board above the ACK stays.

**Timeout** (`rexmt_timeout`): as today, plus: **empty the board** (RFC 2018 §5: SHOULD; the peer may have reneged) and
`rescue_rxt = high_rxt = snd_una`. `recover = snd_max` already prevents a new recovery until everything sent has been
acknowledged (RFC 6675 §5.1). Blocks that arrive later fill the board again, and go-back-N uses them: before each
segment `output` skips `snd_nxt` over a range that contains it, and cuts the segment where the next one starts.

**Zero window**: with `snd_wnd == 0` no recovery starts, and the persist branch also clears `in_recovery`, keeping
`recover`. Probes are unchanged.

RTO management stays as in RFC 6298: re-armed by cumulative ACKs and at entry, not at each retransmission.

### 6.5 Hostile and broken peers

| Case | Result |
|---|---|
| Blocks beyond `snd_max`, below the ACK, empty or reversed | ignored, counted |
| Claims data that it does not have | the ring frees bytes only on the cumulative ACK. The first timeout empties the board and sends everything again: the liar delays itself |
| Reneging | the ACK stops at the start of a range; nothing below `lost_edge` is left to send; the timeout solves it. One RTO; no special detection |
| Many small blocks, to make us work | 4 per segment, 32 on the board, O(32) per ACK |
| SACK to inflate the window | in recovery cwnd is fixed; the pipe shrinks by at most what was sent |
| Forged segments from a third party | must first pass `conn_input` like today's ACKs. A duplicate ACK now also needs a valid new block, so blind provocation gets harder |
| Peer that agrees to SACK and never sends blocks | no duplicate ACKs by definition: only timeouts. RFC 6675 implies it. Linux always sends them; ours too |

## 7. What the emulator's gateway must learn

Owner: `crates/emu`. None of it is needed to develop or judge `net/`: the simulator and Linux do that. It gives numbers
*in the machine*, where CPU time counts. Everything must work with `--deterministic`.

| Commit | What | For |
|---|---|---|
| G1 | `--net-impair loss=N,dup=N,reorder=N,delay=MS,seed=S` (N per 1000). Frame number *i* of each direction draws from `mix(seed, direction, i)`, not from a shared generator: a pure function of the frame's position. Loss towards the gateway at the entry of `receive`; everything else, with the whole delay, on `Link::frame`, whose queue becomes ordered by (time, number). ARP and DHCP exempt. ~90 lines | any measurement |
| G2 | `Link::udp` fragments what does not fit in the MTU (today it silently drops it); `host.rs` reads datagrams of up to 65535 bytes (today 2048); a built-in service on UDP port 9 of 10.0.2.2: request "N ORDER", answer N pattern bytes in fragments, in order, reversed or duplicated. ~80 lines | reassembly; `--net-host` with big datagrams |
| G3 | `POST /sink`: takes the body, answers its length and sum. A list of early segments in `Flow::take_data`, which today discards them: without it every loss costs the rest of the window and the guest's sender cannot be judged. ~90 lines | the guest as sender |
| G4 | SACK-permitted and SACK blocks from that list. ~60 lines | SACK in the machine |
| G5 | WSopt, 32-bit windows, buffers of 512 KiB. ~40 lines. Only with W1–W3 | window scaling |

The gateway as *sender* stays go-back-N: how well a peer uses our blocks is judged by Linux.

The guest's network card holds 65 frames, 94900 bytes of full segments. The gateway waits for room, so no window can
overflow it. A host that pushes frames by itself through the wasm interface could, with windows above that (CONTRACT
note, §10).

## 8. Test plan

Names: F, T, V = unit tests of reassembly, SACK and window scaling; P, D = properties; I = interop. B, R, S, W, G are
commits (§10).

### 8.1 Harness changes

- `test.c`: `raw_ip` gets a variant with id, flags and offset (`raw_frag`); `raw_tcp` one with option bytes; `struct
  tseg` gets `opt`, `optlen`; `peer_connect` takes the options of the crafted SYN.
- `sim.c`: `link_cfg.mtu` (0 or ≥ 68): the link cuts larger IPv4 frames, like a router. **`loss` and `corrupt` are drawn
  once per original frame, before cutting**; `dup`, `reorder` and jitter per piece. Otherwise the loss of a segment
  would be 1 − (1 − p)^k with k = 3 pieces at MTU 576 and 31 at 68: 10 % per piece becomes 27 % and 96 %, where
  connections rightly give up. A separate `piece_loss` drops pieces, for the cells named in §8.3.
- `sim.c`: an observer that sees every frame sent, for P5, P6 and D1.
- `test.c`: `bench` mode (B1): the matrix of §9 over 20 seeds, median and quartiles, one line per cell.

### 8.2 Unit tests with crafted packets

Reassembly:

| # | Sequence | Expected |
|---|---|---|
| F1 | UDP of 4000 bytes: 3 fragments in all 6 orders | delivered once, right bytes, no memory left |
| F2 | 65507 bytes, in 45 and in 119 pieces | delivered |
| F3 | each fragment twice | delivered once |
| F4 | same range, one byte different | nothing delivered, not even when the rest arrives; no ICMP; a new ID works |
| F5 | overlap by 8 bytes at the front, at the back, inside, around | as F4 |
| F6 | two last fragments with different ends; a piece beyond the end, before and after it | as F4 |
| F7 | first fragment, 59.9 s, 60.1 s | Time Exceeded code 1 once, quoting it; `n2net_next_timeout` announced it, and gives `N2NET_NEVER` afterwards |
| F8 | second fragment only, 60.1 s | silence, memory freed |
| F9 | fragments every 20 s | the timer is not extended |
| F10 | zero length; length not a multiple of 8 with MF; end at 65536 | dropped, no slot taken |
| F11 | TCP SYN with first fragment of 16 bytes; TCP fragment at offset 8 | dropped, no answer |
| F12 | TCP segment with data in 2 fragments | received |
| F13 | 33 datagrams begun | the first is gone, the other 32 complete |
| F14 | 10000 first fragments, each with a new ID | `frag_cost` never above the cap |
| F15 | cap of 8192 and a datagram of 9000 | lost; other traffic not affected |
| F16 | echo request of 4000 bytes | reply of 1472 (ASan judges the copy) |
| F17 | same ID, different source, destination or protocol | not mixed |
| F18 | whole datagram with the key of a partial one | both delivered |
| F19 | IP options in the first fragment | removed correctly |
| F20 | big datagram to a closed port; unknown protocol | port unreachable quoting a valid header; protocol unreachable once |
| F21 | allocation failure at each step | at most that datagram is lost |
| F22 | address change; `n2net_destroy` with partial datagrams | no leaks |

Limited Transmit and SACK (crafted peer, segments numbered in units of the MSS):

| # | Sequence | Expected |
|---|---|---|
| T1 | 1, 2, 3 duplicate ACKs | one new segment, another, fast retransmit; ssthresh without the extras |
| T2 | SYN with and without the option; option in a non-SYN | `sack_ok` only when both agreed |
| T3 | receive 1, 3, 5, 7, 9, 11 | blocks, latest first; never more than 4 |
| T4 | the hole at 2 is filled | ACK advances, block [3,4) gone |
| T5 | data in both directions with 4 holes, cwnd and window open | no frame over 1514 bytes; payload = mss − 36; **all segments that fit leave at once**, without waiting for an ACK or the timer |
| T6 | a 17th range | not stored, not reported |
| T7 | board functions: tables of ranges with expected `lost_edge`, `pipe`, next hole, also across sequence number 0 | equal |
| T8 | lose 2, 4, 6 of 10 | exactly these three are sent again, in one round trip, no timeout |
| T9 | lose the retransmission | timeout; board empty; all repaired |
| T10 | lose the last two of the window | rescue retransmission once |
| T11 | D-SACK; blocks beyond `snd_max`, below the ACK, reversed, length 9 | ignored, counted, state unchanged |
| T12 | renege: SACK, then a timeout and ACKs without blocks | everything is sent again; data intact |
| T13 | window closes during recovery | probes, no retransmission beyond the window, resumes |
| T14 | allocation of the board fails | NewReno, transfer correct |
| T15 | 40 disjoint ranges | 32 kept, transfer correct |
| T16 | FIN lost; FIN covered by a block | closed correctly |
| T17 | `ack_war` and `blind_ack` of the review, with SACK options in the segments | same limits as without |

Window scaling:

| # | Sequence | Expected |
|---|---|---|
| V1 | both offer; only we; only the peer; simultaneous open | shifts in force only when both |
| V2 | shift 15 | 14 |
| V3 | windows of SYN, SYN-ACK and the third segment | only the third scaled |
| V4 | `rcvbuf` 65535, 65536, 131072, 524288 | R = 0, 1, 2, 4 |
| V5 | reads of 1 byte with R = 4 | data up to every edge ever offered is accepted |
| V6 | peer window 1 << 20, then 0, then open | probes, resumes |
| V7 | big ring cannot be allocated | works with 65535 |
| V8 | `blind_ack` with a 512 KiB buffer | segments older than 512 KiB ignored; newer ones not |

### 8.3 Properties, under loss, reordering and duplication

Rates per 1000 frames: loss {0, 1, 10, 30, 50, 100, 200} × (clean | dup 50, reorder 200, jitter 30 ms, corrupt = loss/2)
— the present matrix — × MTU {1500, 576, 68} × SACK {neither, one end, both} × window scaling {neither, one end, both}.
Loss is per segment (§8.1), so every cell asks of TCP what the present matrix asks. Besides, with `loss` 0: `piece_loss`
{1, 10, 30} at MTU 576 (0.3, 3.0, 8.7 % of the segments) and {1} at MTU 68 (3.1 %). These are the only cells with
incomplete datagrams from loss. In `quick`, a fixed subset below one minute; all of it in `test`; `random_mode` picks at
random, each end with its own config.

- P1 every byte arrives, once, in order; both ends close; no memory left (existing).
- P2 `fuzz.c: check()`: `frag_cost` = sum of the pieces, below the cap; pieces sorted and disjoint; no `FRAG_OPEN` or
  `FRAG_DEAD` without a timer.
- P3 `check()`: board sorted, disjoint, within [snd_una, snd_max]; `high_rxt` too; in SACK recovery `snd_nxt ==
  snd_max`; no board in SYN_RCVD, TIME_WAIT or CLOSED.
- P4 `check()`: `rcv.len + (rcv_adv - rcv_nxt) <= rcv_cap`.
- P5 observer: a block, once sent, stays covered by blocks held or by the ACK until the connection ends **or the
  application closes it** (no reneging); no block claims a byte that did not arrive.
- P6 observer: no octet that the sender knew to be SACKed is sent again, unless there was a timeout since.
- D1 the same seed twice gives the same sequence of (time, frame), for every combination of switches. And with both TCP
  switches off, a run without loss, duplication or reordering gives **exactly the frames of today's stack** (duplicate
  ACKs trigger Limited Transmit, which has no switch).
- The fuzzer learns to build fragments of seen frames, SACK options near the valid range, and WSopt. 200000 in `check`,
  5 million in `test`.

### 8.4 Linux as judge (`net/test/interop.py`, TAP)

`tap.c` gets `--delay MS` (a queue next to `lose()`, both directions), `--no-sack`, `--no-wscale`, `--buf N`. The
existing 37 checks remain, and run also with each switch off.

| # | Check |
|---|---|
| I1 | Linux sends UDP of 1473, 4000, 65507 bytes to `udpecho`-like service that answers length and sum: right. `/proc/net/snmp`: `FragCreates` grew |
| I2 | echo request of 4000 bytes from a raw socket: reply of 1472 bytes with the right content |
| I3 | first fragment only: Linux receives Time Exceeded code 1 |
| I4 | `getsockopt(TCP_INFO)`: options bit for SACK (2) and scaling (4) set exactly when they should; timestamps (1) never |
| I5 | 8 MiB from us to Linux with loss 1, 3, 5 %: content right; `TCPSACKReorder` and the like are informative |
| I6 | 8 MiB from Linux to us, same: `/proc/net/netstat` `TCPSackRecovery` > 0: Linux used our blocks. **`TCPSACKDiscard` = 0** (it found none invalid) and **`TCPSACKReneging` = 0** |
| I7 | 256 KiB buffers, delay 20 ms: faster than with 32 KiB |

The container has its own network namespace, so the counters start at zero. Not verified: whether `docker run --sysctl
net.ipv4.tcp_sack=0` works with `--network none`; the plan does not depend on it, since our own switches cover the
negotiation.

### 8.5 In the machine

- `nettest gateway` gains: UDP answers of 1473, 4000 and 65000 bytes, in the three orders (needs G2 and the change to
  `do_recv`).
- `nettest bench`: GET of `/pattern/1000000` and, after G3, POST of as much to `/sink`; prints `# down N KB/s, up N
  KB/s`.
- `tests/kernel/net.py --gateway`: the deterministic run is repeated with `--net-impair
  loss=30,dup=10,reorder=50,delay=20,seed=1`; as now, two runs, equal logs.

## 9. Expected effect and how to measure it

**In the simulator** (`build/net/test bench`, B1): 1 MiB one way, RTT 10, 40 and 100 ms, loss 0, 0.1, 1, 3, 5, 10 %; per
cell the median of 20 seeds, retransmits, timeouts. B1 records the "before" in its commit message; every later phase
adds its column.

| Case | Before (measured) | After | Basis |
|---|---|---|---|
| 1+1 MiB, RTT 10 ms, 1 % loss | 1.1 s | 0.8 s with SACK | predicted |
| 3 % | 5.3 s, 12 timeouts per sender | 2.8 s | predicted |
| 5 % | 7.0 s, 22 timeouts | 3.3 s | predicted |
| 10 % | 18.0 s, 63 timeouts | 8 s | predicted |
| 3 % at RTT 40 ms, 100 ms | not measured | gain of 1.3×, 1.1× | predicted |
| 8 MiB, RTT 40 ms, no loss, buffers of 65535 | 10.7 s | 5.4 s | derived |
| the same, 256 KiB and scaling | 10.7 s | ~2 s, slow start included | derived |
| the same with 0.1 % loss | not measured | little over 65535 | derived (§5.7) |

Basis of the SACK rows: the usual model for TCP under loss (time per loss = recovery + probability of a timeout × RTO),
for 1 MiB one way. With RTO 200 ms it gives 1.2, 3.4, 6.4 and 18.2 s where the simulator gives 1.1, 5.3, 7.0 and 18.0,
so it describes the present stack fairly, 3 % aside. The "after" **assumes** that timeouts follow 2, 8, 15 and 30 % of
the losses at those four rates. That assumption is mine, not measured. The gain fades with the round trip because the
model's timeout stays near 200 ms while everything else grows.

**In the machine**, after G1 and G3:

```
tools/heavy timeout 600 tools/dk make -C kernel clean all OPT='-O2 -DN2NET_SACK=0'      # clean: make does not notice other flags
tools/heavy timeout 300 target/release/n2d-emu --kernel build/target/kernel.elf --net --deterministic --fast \
    --net-impair loss=30,delay=20,seed=1 --events FILE      # FILE types "nettest bench; poweroff", as in tests/kernel/net.py
```

The same with `-DN2NET_SACK=1`; seeds 1 to 10. `mtime` counts instructions, so the figures are exactly repeatable and
include the cost of our own code. With `loss=0,delay=0` it gives the CPU-bound rate, which nobody has recorded yet, and
which **must not fall by more than 2 %** with any of the features.

Expect the *upload* to improve, once G3 and G4 are in. The *download* should stay as it is: there the gateway is the
sender, and it goes back N whatever our blocks say.

**Criteria for acceptance.** Not the predictions, but: SACK at least halves the timeouts at 3 % and 5 % loss, no cell of
the matrix gets worse by more than 5 %, and without loss, duplication or reordering the frames are the same as before
but for the options of the SYN. If S1 alone gets most of it, stop there.

## 10. Implementation plan

Each line is a commit that passes `make -C net check`.

| # | Commit | Lines, code + tests |
|---|---|---|
| B1 | `test bench`; the baseline in the message | 0 + 80 |
| R1 | `ip_deliver`, `n2n_icmp_error`, echo reply cut to 1472. No other change | 30 + 20 |
| R2 | Reassembly: slots, timers, statistics; the UDP queue takes one datagram of any size; F1–F3, F7–F9, F12, F16–F22 | 155 + 130 |
| R3 | Hostile input: F4–F6, F10–F15; `link_cfg.mtu`; fuzzer and `check()` | 20 + 150 |
| R4 | `do_recv` up to 64 KiB (kernel team); `N2NET.md` | 5 + 20 |
| R5 | I1–I3 | 0 + 60 |
| S1 | Limited Transmit; T1; bench | 15 + 30 |
| — | **Decision point**: B1's table after S1 | |
| S2 | Options in `parse` and `transmit`, `segment_max`, `stamp`, blocks sent; T2–T6, P5 | 80 + 110 |
| S3 | `range_add`, board and its pure functions; T7 | 70 + 80 |
| S4 | `board_update`, `sack_dupack`, `sack_output`, timeout, persist; T8–T17, P3, P6 | 100 + 180 |
| S5 | `tap.c --delay`, switches; I4–I6 | 0 + 70 |
| S6 | `tcp_sack` on by default; bench; `N2NET.md` | 5 |

| W1 | Negotiation and shifts with the clamps unchanged; V1–V3 | 40 + 60 |
| W2 | `rcv_cap`, clamps to 512 KiB, `conn_input` limit; V4–V8, P4 | 30 + 70 |
| W3 | I7; `tcp_wscale` on by default | 5 + 20 |
| G1–G5 | Gateway (§7), any time; G2 before the `nettest` cases of §8.5 | 360 |

### Risks

| Feature | What can go wrong | What catches it |
|---|---|---|
| Reassembly | Consumers with old assumptions about length (§4.4); leaks in the many ways out | F16, F21, F22, ASan, `sim_free`, MTU 68 under everything |
| Limited Transmit | Extra segments counted in ssthresh | T1 |
| SACK, receiver | Frame over the MTU; wrong order of blocks | T5; `TCPSACKDiscard` |
| SACK, sender | Endless loop or stall in recovery; two mechanisms moving `snd_nxt`; a pipe that never drains | P3, P6, `dead_peer`, random mode, T9–T13. The switch allows going back in one line |
| Window scaling | One comparison left in units of the wire; a window promised without memory | `<<` in a single place; V3, V7, P4 |

### CONTRACT and other teams

- `docs/contracts/MACHINE.md`: the RX queue holds 65 frames. A window above 94900 bytes can overflow it if the host does
  not wait for room. Say so there if W2 lands.
- `include/n2d/abi.h` has no `SO_RCVBUF` or `SO_SNDBUF`. Not needed here. If added, `SO_RCVBUF` must act before
  `connect` or `listen`, because the shift is fixed in the SYN.
- `kernel/socket.c`: `do_recv` limits datagrams to one page (§4.4). Today harmless, as they cannot exceed 1472 bytes;
  with R2 it silently truncates. R4 must land with R2 or right after it.
- `crates/emu`: G1–G5.

### Left out on purpose

Output fragmentation, path MTU discovery, timestamps, PAWS, D-SACK generation, RACK and tail-loss probes, PRR, CUBIC,
ECN, automatic buffer sizing, per-source quotas for fragments. Of these, a tail-loss probe would be the next useful one:
with SACK in place, most of the remaining timeouts come from lost retransmissions and lost tails.

## 11. References

RFC 791, 792, 815, 1122 (IP, ICMP, reassembly, hosts) · 1858, 3128, 4963, 5722, 6864, 8200 §4.5 (fragment attacks,
identification, overlaps, duplicates) · 7323 (window scale, timestamps) · 2018, 2883, 6675 (SACK, D-SACK, recovery) ·
3042, 5681, 6298, 6582 (Limited Transmit, congestion control, RTO, NewReno) · 5961 (blind attacks) · 6691 (MSS and
options).
