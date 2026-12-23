# Review of the reassembly and Limited Transmit change

Independent review of the 14 commits `d7ebfc8`..`a98f580` (on `75ea9e5`) by somebody who did not write them. Every fix is a commit of its
own, with a test that was seen failing first.

## Fixed
| Sev. | Finding | Test |
|---|---|---|
| MEDIUM | `do_recv` asked for a kernel block as large as the program's buffer before it knew how long the datagram was. With 64 KiB of buffer and no 16 contiguous free pages, `recvfrom` gave `ENOMEM` for a datagram of one byte, and also with an empty queue, where it should have slept. The datagram stayed at the head of the queue and `poll` went on saying `POLLIN`: a program that polls spins, and nothing behind that datagram can be read until memory is less fragmented. A regression: a page used to be enough. The block was also taken without asking `vm_available()`. Now it is copied by the page (new operation `peek`), and one free page is all it needs | `sockrecv`, memory in pieces of a page: 19 of 74 checks failed |
| LOW/MEDIUM, hostile peer | the resolver took answers in pieces. Port and query number (32 random bits) are only in the first piece: an attacker who plants the last one beforehand needs only the 16-bit identification, often a counter, and can try 32 at once. The answer must be cut on the way, which needs a path MTU below 540, or a server made to believe in one. New with reassembly | `dns_pieces`: `www.example` resolved to the forger's address |
| LOW, tests | `pattern(key, pos)` gave the same bytes for keys 0 to 9 (0 of 4000 differ), so the tests that identify a datagram by its key could not tell one from another. Nothing was hidden behind it: all pass with keys that count | all `frag_*` |
| LOW, tests | the change put its small MTUs into cases of the random test that existed, so five in sixteen of them no longer ran as before, and case 467 of seed 2, which `make -C net test` runs, failed. The old cases are back as they were, and traffic in pieces is a second transfer after them: see "Case 467" | `random 2 2000`: one failure as reviewed (case 467), none on `75ea9e5`, none now |

## Case 467
**What it asserts.** Two stacks over a link that loses 19.2 % of the packets, damages 6.0 %, doubles 7.6 % and reorders 4.9 %, with 2 % of all allocations
failing at both ends. One sends 117259 bytes, the other 294038, and both close. `transfer()` wants every byte, right, at both ends, both ends of file,
and no error. The change under review added a router with an MTU of 68 to it (467 mod 16 = 3).

**What is cut and what is lost.** Every full segment (1480 bytes with the TCP header) becomes 31 pieces of up to 48 bytes; an ACK is never cut.
The simulator loses or damages the packet before it is cut, so either all the pieces arrive or none. The receiver then needs 32 blocks: 31 for the
pieces and one for the whole while it is delivered (the table of slots is one more, once). One allocation that fails loses the segment, and a new copy has a new identification, so nothing of the old one helps. The stack at the end that gives up printed, for the segment at 240900 of 294038:

| The twelve retransmissions | |
|---|---|
| 3 | lost on the link: no piece arrived |
| 6 | all pieces arrived, one to three of them found no memory |
| 2 | all pieces stored, no memory for the whole |
| 1 | delivered to TCP, and the segment is in the receiver's count (242360 = 240900 + 1460); no ACK came back |

What became of the first copy was not recorded. `tcp_retries` was used up, and the connection ended with `ETIMEDOUT` (-110). The test was waiting for the other
51678 bytes. TCP did what it is configured to do.

**Before the change it passed**: `random 2 2000` on `75ea9e5` has no failures. It is the same case with the same draws, but nothing was cut there, and an uncut
segment needs no block at all: TCP copies it into a buffer it already has. The stack still passes it that way. 200 seeds of case 467 with the code as it is now:

| MTU | Allocations failing | Pieces lost on the way | `tcp_retries` | Transfers that fail |
|---|---|---|---|---|
| none | 2 % | 0 | 12 | 0 |
| 68 | 0 | 0 | 12 | 0 |
| 68 | 2 % | 0 | 12 | 69 |
| 68 | 0 | 2 % | 12 | 100 |
| 68 | 2 % | 0 | 51 (from the bound below) | 0 |

The fourth row has no failing allocation at all: any stack with thirteen copies would lose connections there. So the third is loss
in 31 parts, not an error in the path without memory.

**The bound.** With loss *l*, damage *c*, failing allocations *p* and *k* pieces, a copy counts with probability
*g* = (1-l)(1-c) (1-p)^(k+2) x (1-l)(1-c), the last two factors being the ACK's (k+2 counts the table every time, one too many); 1/g copies are expected. For case 467 *g* = 0.577 x 0.513 = 0.296, 3.4 copies.
A segment is lost for good after *n* copies with probability (1-g)^n, 1 % for thirteen. The test takes the smallest *n* for which that, times the
number of segments (counted as if they were of 512 bytes), is below 1 in 100000: 52 here, 60 at the worst rates the test can draw, within the 61 that `tcp_retries` allows.
The estimate is on the safe side: a later ACK also covers a segment whose own ACK was lost.

**What the test is now.** My first correction lowered the 2 % to 0.1 % for an MTU of 68. That made the test weaker and is withdrawn. Now:
- all 2000 cases run uncut, as on `75ea9e5`, with 2 % where they had it and the same limit for half-open connections;
- the five in sixteen that the change had turned into cut traffic (MTU 576 or 68) run a second time, in pieces, with the same loss and the same 2 %;
- only where MTU 68 and failing allocations meet is `tcp_retries` raised, to the bound. Every other cut case keeps the default of 12.

This follows from a design that takes a block per piece. A receiver that takes one buffer for the whole datagram would need fewer allocations and could pass
with 12, at the price of reserving up to 64 KiB for a datagram whose length is not known yet. I would not change that: no path has an MTU of 68, and in the
machine an allocation fails when memory is short, not one time in fifty.

## Reassembly: no memory error found
Read line by line, then compared with a second implementation that works byte by byte and shares no code (`t_frag_model`, new): random
offsets, lengths, contradictory contents, ends and IP options over few identifications, with the memory limit at 8 KiB and 192 KiB, time
running out and slots evicted: 240 000 pieces in the full run, 1012 datagrams made whole, no difference. After each piece both must agree on every slot (state, pieces, cost, end) and on what was delivered. Six deliberate errors in `ip.c` are all found by it.

- **Arithmetic**: all in 32 bits; an offset is at most 65528 and a length at most 1480, so nothing wraps. An end past 65515 is refused, and
  options that would make the whole longer than 65535 lose it. A piece without data, or not a multiple of 8 when more follow, takes no slot.
- **Header length** is that of each piece; the first one's is used for the whole. The rebuilt header is consistent, so ICMP errors that quote it are.
- **Consumers**: echo is cut to 1472; UDP, DNS, DHCP and TCP take their bounds from the length; TCP cuts to its window before it stores.
- **Memory**: 192 KiB charged is at most 384 KiB of blocks (worst ratio 1.92, a packet of 1005 bytes in the 2048 class). While one is
  delivered there are two more blocks of 64 KiB, not one: the whole and its copy in the socket's queue.
- **CPU per piece**: 32 slots, 128 pieces and one comparison of 1480 bytes at most. Evictions are paid for by the pieces that were stored.
- **Time**: 60 s of guest time (`time_now()`) from the first piece, in `n2net_next_timeout`. Ties go to the lowest slot. Nothing random.

## Limits accepted, with an opinion
- **One source can starve the rest.** The oldest slot goes, whoever owns it. Datagrams that survive, by junk pieces of 28 bytes per real one:

  | Datagram | x1 | x2 | x4 | x8 | x16 | x32 |
  |---|---|---|---|---|---|---|
  | 2000 bytes (2 pieces) | 100 % | 100 % | 100 % | 100 % | 100 % | 0 |
  | 4000 (3) | 100 % | 100 % | 100 % | 100 % | 50 % | 0 |
  | 9000 (7) | 100 % | 100 % | 100 % | 0 | 0 | 0 |
  | 20000 (14) | 100 % | 100 % | 0 | 0 | 0 | 0 |
  | 65507 (45) | 0 | 0 | 0 | 0 | 0 | 0 |

  Only what comes in pieces suffers. Taking the slot from the source that holds most would stop a flood with one address, not one with
  forged addresses. Not worth it while nobody sends the guest fragments; worth 25 lines if the machine is ever on a real network.
- **Overlaps** are treated as documented: an exact copy is ignored, anything else loses the datagram, in silence, and closes the slot for
  the rest of its minute. This is RFC 5722 applied to IPv4. Killing a datagram costs one forged piece with the right identification,
  as it would under any policy: letting the first or the last copy win only changes "lost" into "corrupted". The tombstone adds one thing
  for an attacker: an identification can be spoiled up to a minute before it is used, 32 at a time, with two small packets each. It
  holds no memory and is evicted like any other slot. I would keep it.
- 128 pieces: a datagram over 6144 bytes does not pass a path with an MTU of 68. Such paths do not exist.

## Limited Transmit: agrees with RFC 3042
Checked with assertions inside `output()` in a scratch copy (not committed): new data beyond `cwnd` leaves only with one or two duplicate ACKs, up to `cwnd` + 2 segments
and the peer's window, never during recovery nor while going back after a timeout.
A bare FIN may exceed `cwnd`; it did before this change too. `cwnd` does not change; `ssthresh` does not count the extra
segments when the third duplicate starts recovery, and `recover` does. The timer is not restarted by them. Two details, both allowed:
- If the first duplicate finds nothing to send, the second may release two segments, and so may a later `send()`. The bound is the same.
- After a *timeout* `ssthresh` is half of what is in flight, extra segments included. RFC 5681 excludes them only for fast retransmit.

## The tests of the change
- `t_fast_retransmit` is stricter than before. "Nothing leaves on two duplicates" had to go; now it says which segments leave, that they are new, and what
  `cwnd`, `ssthresh` and `recover` are.
- `frag_transfers`: the final bound, the full segments of the transfer, is right and tests something: every full segment must have been put together.
  It is 68 and 136 quick, 359 and 718 in full, so stricter than the first one (100) in the full run and lower only where 100 was impossible.
- Each of these, undone in a copy, makes its test fail: the cut of the echo reply (ASan), `nooo = 0` at the FIN, Limited Transmit, its limit of
  two, its respect for the peer's window, `ssthresh`, the queue that takes one long datagram, reassembly itself, the tombstone, the loss on overlap,
  the 65535 limit with options. The old `do_recv` fails 15 of the 44 checks of its
  test, as its commit message says.

## Seen, not changed
- Data that starts exactly at the peer's FIN and arrives before it merges with the stream, and the FIN is then never taken: the reader waits
  for ever. Only a broken peer does this, and it could as well send no FIN. Cutting the stream at the first FIN seen would be worse: one forged FIN
  inside the window would then end it.
- While a FIN waits for data that was lost, every bare ACK is answered. If both ends are in that state they answer each other once per round
  trip. Each answer counts as a duplicate ACK, so fast retransmit ends it after three (12 frames in the simulator), or else the timer. Not from this change.
- DHCP answers in pieces are still taken once there is an address; the number of the query is in the first piece only, as with DNS. Whoever can
  do this on the local network can also see the query, so refusing them would gain little.

## Read and run
Read: the whole diff, all of `net/*.c` and `net/*.h`, `kernel/socket.c`, `n2net_glue.c`, `page.c`, the fault and commit code of `vm.c`, the tests, the design.
SACK and window scaling are absent: nothing in `net/` names them, and the SYN carries only the MSS.

The first four on the tree merged with main at `0f849cd`.

| Run | Result |
|---|---|
| `make -C kernel check EMU=...`, built with ncc -O2 | 5 + 15 kernel, 1 + 6 network, `sockrecv` 74 checks: no failures |
| `make -C net check` | no failures |
| `make -C net test` | full suite 5342759 checks, `random 2 2000`, `fuzz 2 5000000`: no failures; `check-tap` 42 passed, 0 failed |
| `tests/selfhost/run gen0 hello gen1 gen2 compare` | 160 files (7605340 bytes) identical in the three generations |
| assertions of RFC 3042: `test quick`, `fuzz` 5 and 6, 300 000 frames each | none fires; 2414 of 46634 new segments left by Limited Transmit in `quick` |

Two tests of the author's changed meaning. `sockrecv` wanted `ENOMEM` for 9000 bytes without a block of 64 KiB; now it wants the 9000 bytes. And
`pattern()` gives other bytes, so the hash that `test bench` prints is no longer the one in the commit messages; the stack sends the same.

## Not covered
Reassembly inside the machine: the gateway makes no fragments (the author says so too). Time per packet on the target: the figures above are operations, not
measurements. Real card drivers and bursts longer than the receive ring. Behaviour against stacks other than Linux.
