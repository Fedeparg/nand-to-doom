# A write buffer for the chip

Design study, December 2026, for `rtl/` at `3f9617c`. "Today" and the line numbers are those of that commit. Since then the TLB of
64 + 64 entries has been built; section 7 has what it does on the circuit. The write buffer and the store port have not.

## Summary

- **In the configuration we run, no store waits for RAM, so a write buffer in front of the RAM gains nothing.** The figure
  "1.55 MHz, CPI 1.583" comes from `RAM_LATENCY = 0`: it is the default of `n2d-chip`, and neither `rtl/tests/long` nor the command in
  STATUS.md changes it. The CPI agrees with that (section 1). There `ready` is the constant 1 (`memory.nhdl:79`) and there are no caches.
  A store takes two cycles because the only bus carries the store in one cycle and the next instruction in the other.
- **Better first step: a larger TLB.** In a Doom level the page-table walks of the data TLB (16 entries) cost 0.25 cycles per
  instruction, as much as all loads together and twice as much as all stores. 64 + 64 entries bring CPI from 1.706 to 1.472.
  That is 14 % fewer cycles and, because a walk is cheap to simulate, about 9 % less simulator work per instruction (an estimate).
  It is a change of one constant and a register's shape. **Done**, and measured over a longer stretch: CPI 1.683 → 1.480, 8 % less work (section 7).
- **Second step: a port of their own for stores.** They then take one cycle: CPI −0.125 in Doom (about 7 % less work), −0.186 in the kernel's boot,
  where a scratch prototype needed 16 % less time for the same instructions (two short runs each, on a busy machine).
- **With a slow RAM (`RAM_LATENCY > 0`) a write buffer does help**: at latency 10, CPI 3.30 → 3.04 in Doom and 2.86 → 2.77 in the
  boot. Only tests use that configuration. The buffer is still worth building *together with* the store port, which needs
  somewhere to put a store while the slow RAM is busy. Sections 2 and 3 specify it: four words, first in first out, behind
  the write-through caches, no forwarding.

## 1. Where the cycles go today

### How the numbers were obtained

Each number below is marked with its source.

- **[chip]** measured with `n2d-chip --stats`, runs of a few seconds. The machine was busy: speeds vary by ±10 %, cycle counts do not.
- **[model]** a trace-driven model: the emulator runs the real system, and a C program adds up the cost of every retired
  instruction from the tables below, with the chip's own TLBs and caches simulated: `rtl/design/cpi-model.c`.
  It agrees with the circuit:

  | first instructions of the demo image's boot | circuit | model |
  |---|---|---|
  | latency 0, 4,697,037 instructions | 6,665,798 cycles without idle time | 6,665,635 |
  | latency 10, 2,815,695 instructions | 6,000,000 cycles | 6,000,759 (305 instructions more) |

- **[scratch]** measured on modified copies of `rtl/`: the patches in `rtl/design`, whose README says how to use them.
- **[RTL]** read from the state machines.

Two windows are used. *Boot*: ROM, disk, kernel and shell prompt, 4.70 M instructions. *Doom*: 12 M instructions of
`doom -timedemo demo1` from the 60th frame on. A second one from the 250th frame gives nearly the same (CPI 1.706 at latency 0,
3.199 at 10). The window behind the team's 1.583 is not recorded; at latency 0 it lies between these two, at latency 10 neither comes near it.

When this was measured `--stats` divided all cycles by retired instructions. A cycle spent idle in WFI counted, so a run that waited at a prompt
showed a CPI that said nothing about the core: 12 M cycles of boot printed 2.555, of which 5.33 M cycles were idle; without them it is 1.419, which is what `--stats` prints now.

### Cost of each instruction [RTL]

An instruction whose successor can be fetched in its last cycle ("chain", `core.nhdl:197`) costs, with `RAM_LATENCY = 0`:

| Instruction | States | Cycles |
|---|---|---|
| ALU, jump, branch (taken or not), `fence`, `fence.i` | Exec | 1 |
| Load, LR | Exec (request), Mem (data, next fetch) | 2 |
| Store, successful SC | Exec (request), Mem (next fetch) | 2 |
| AMO | Exec, Mem, AmoWrite, Mem | 4 |
| `mul*` / `div*`, `rem*` | Exec, Mul … | 2 / 18 |
| CSR, `mret`, `sret`, `sfence.vma`, `wfi`, failed SC | Exec, Fetch | 2 |
| Trap or interrupt (nothing retires) | Exec, Trap, Fetch | 3 |
| Data TLB miss | 2 per level, DataReq | +5 (superpage +3) |
| Fetch TLB miss | Fetch twice, 2 per level | +6 (superpage +4) |
| BLK command | bus held | +128 per sector |

With `RAM_LATENCY = L > 0` (`memory.nhdl:80-150`):

| Event | Extra cycles |
|---|---|
| Fetch, load or PTE read that hits its cache | 0 |
| The same, missing | `L` + 10, plus the rest of a write in progress |
| Store while the RAM is idle | 0: the RAM takes it and the core goes on |
| Store while the RAM is still busy with an earlier store | until it is idle, + 1 (`storing`) |

So "every store waits for a slow RAM" (`rtl/README.md`) is not accurate: there already is a buffer of one. A store waits only if it
follows another by fewer than `L` + 1 cycles. That is 46 % of the stores in Doom and 80 % in the boot [model].

### Breakdown [model]

Cycles per instruction:

| | Boot, L = 0 | Doom, L = 0 | Boot, L = 10 | Doom, L = 10 |
|---|---|---|---|---|
| One cycle each (includes branches) | 1.000 | 1.000 | 1.000 | 1.000 |
| Fetch: TLB walks | 0.004 | 0.023 | 0.012 | 0.033 |
| Fetch: cache misses | – | – | 0.158 | 0.547 |
| Load: second cycle | 0.162 | 0.255 | 0.162 | 0.255 |
| Load: cache misses | – | – | 0.185 | 0.495 |
| Data TLB walks | 0.027 | **0.246** | 0.038 | 0.339 |
| Store: second cycle | 0.186 | 0.125 | 0.186 | 0.125 |
| Store: **waiting for RAM** | **0** | **0** | **1.075** | **0.449** |
| Multiply / divide | 0.000 / 0.001 | 0.020 / 0.038 | 0.000 / 0.001 | 0.020 / 0.038 |
| Branches | 0 | 0 | 0 | 0 |
| Traps, CSR and `xret` | 0.000 | 0.000 | 0.000 | 0.000 |
| BLK commands | 0.039 | 0.000 | 0.039 | 0.000 |
| **CPI** | **1.419** | **1.706** | **2.856** | **3.301** |

Mix in Doom: 47.7 % ALU, 25.5 % loads, 12.5 % stores, 9.5 % branches, 2.6 % jumps, 2.0 % multiplications, 0.2 % divisions.
14 % of the stores go to the framebuffer, which is never slow. Neither window contains AMOs.

## 2. The design

### Place

Inside `MainMemory`, in the `LATENCY > 0` branch, behind the caches and in front of `words`:

```
core ── MemBus ── select ─┬─ devices, ROM, framebuffer        (never buffered)
                          └─ MainMemory: ─ I-cache, D-cache ──────── hit: data next cycle
                                              │ store: both caches updated at once, as today
                                              ▼
                                        write buffer (FIFO) ── words (slow)
                                              ▲                  │
                                              └─ line compare ── line fill
```

It generalises the `storing` slot. This place settles most hazards without logic:

- Only requests with `sel == Sel.Ram` get there (`machine.nhdl:94`): devices cannot be buffered by mistake.
- All readers of RAM (fetch, load, LR, AMO, page-table walk) pass the same point.
- `words` has **one** reader, the line fill. One rule there covers all of them.
- With `LATENCY == 0` nothing is instantiated, so the default machine keeps its gates, registers and checkpoints.

A buffer in the core, in front of the bus, was considered for `L = 0`. It could empty itself only in cycles without a request
(walks, divisions). At best it saves 0.008 CPI in the boot and 0.062 in Doom [model], half as much as a store port, and most of
the latter disappears with a larger TLB, which removes the walks. It would also have to tell devices from memory and forward to loads. Rejected.

### Entry and depth

One entry is one store: line address (22 bits with 128 MiB), word in the line (3), byte enables (4), data (32), `live` (1): 62 bits.
`WBUF = 4` entries, a power of two, with head and tail pointers. CPI at L = 10 [model], by `WBUF`:

| | Today | 2 | **4** | 8 | 16 | 4, merging stores to one word | 4 lines, burst writes |
|---|---|---|---|---|---|---|---|
| Doom | 3.301 | 3.146 | **3.042** | 3.005 | 2.996 | 3.037 | 2.891 |
| Boot | 2.856 | 2.800 | **2.771** | 2.746 | 2.732 | 2.765 | 1.824 |

Four entries get 85 % of what sixteen do in Doom. Merging stores to the same word is not worth a comparator per entry.

The last column is a different thing. In `memset` and `memcpy` stores arrive faster than one per `L` + 1 cycles, and
no depth helps: the buffer is always full. What helps is writing a line in one burst (`L` + *n* cycles for *n* words, like the fills).
That needs entries of 8 words with 32 byte enables (about 290 bits each) and a new promise from the RAM. It is
the only extension worth considering, and only if the slow machine starts to matter.

### Accepting and `ready`

A store is always accepted, as the bus contract demands (`defs.nhdl`, `MemBus`), and takes the slot at `tail`. Both caches are
updated in the same cycle, as today. Then:

```
ready = !missing && !full        // full: all WBUF slots live
```

The store that takes the last slot is accepted, but it retires only when a slot is free again: its Mem state waits for `ready`. `ready` may fall only in the cycle after a request,
never on its own, because `WalkReq` and `AmoWrite` issue requests without looking at it (`core.nhdl:256-263`). Draining
only frees slots, so this holds. It gets an assertion.

### Store to load: no forwarding; a fill waits for its line

- **Hit**: the cache already has the new bytes, whatever the overlap of sizes. Nothing to forward.
- **Miss**: the fill compares its line address with all live entries. While one matches, the fill waits and the buffer drains from
  its head. Then `words` is up to date and the fill starts.

Matching whole lines, not bytes, needs no case for partial overlap, and a fill needs the whole line anyway. It is rare: 0.09
times per 1000 instructions in Doom, 0.26 in the boot. Forwarding buffered bytes into the fill instead would gain 0.001 CPI [model].

### Draining

Whenever the RAM is idle: a fill, if one is waiting and has no conflict; otherwise the head of the buffer. No threshold and
no timer. Stores cannot starve: `missing` is 0 in the cycle in which a fill ends and the RAM is idle, so the head goes then. A fill waits
at most `WBUF` × (`L` + 1) cycles for conflicts.

### Core of the RTL [scratch]

In lock-step with the emulator it ran `hello` and `devices` at latency 1 and 6, and the nine programs of `emu-diff-quick` at latency 7,
at most 600,000 cycles each, without a difference. That is a sign of life, not a verification (see the end of section 3).

```nhdl
    let r_line = if missing { r_addr[clog2(WORDS) - 1:3] } else { 0 };
    for i in 0..WBUF { same[i] = live[i] && b_line[i] == r_line; }
    let conflict  = missing && any(raw(same));

    let idle      = wait_count == 0 && !bursting;
    let burst_now = idle && missing && !conflict;
    let store_now = idle && any(raw(live)) && !burst_now;      // write b_*[head], then head + 1

    logic {
      if en && write {                                         // the caches see it in this cycle too
        b_line[tail] <- addr[clog2(WORDS) - 1:3];
        b_rest[tail] <- addr[2:0] ++ be ++ wdata;
        live[tail] <- 1;
        tail <- tail + 1;
      }
    }
    ready   = !missing && !all(raw(live));
    pending = any(raw(live));                                  // for the testbench
```

`r_addr` then belongs to reads alone, and `r_wdata`, `r_be` and `storing` go away.

## 3. Hazards

| # | Hazard | Rule | Why it is enough |
|---|---|---|---|
| 1 | A load after a store to the same word, any sizes | Caches are updated when the store is accepted; a fill waits for its line | Section 2 |
| 2 | The line is evicted while a store to it is still buffered, then read again | The same comparison | It is made when the fill starts, not when the store arrives |
| 3 | Two stores to the same word | First in, first out; no merging | Order is kept by construction |
| 4 | Device registers: side effects, no reordering, no forwarding | They never enter the buffer | `ram.en` requires `Sel.Ram`; the decision is made on the physical address, after translation |
| 5 | A device access, load or store, overtakes earlier RAM stores | Allowed | No device reads RAM: BLK, NET and audio have memories of their own, filled by the core through registers. **If a DMA device is ever added, its command must wait for `!pending`** |
| 6 | Framebuffer: `PRESENT` with pixels still buffered | Framebuffer stores are not buffered | `fbmem` is another macro (`machine.nhdl:102`), written at the end of the request cycle |
| 7 | `fence` | Nothing to do, 1 cycle | One hart and no other master: nobody can see the order. DMA or a second hart would make it wait for `!pending` |
| 8 | `fence.i`, self-modifying code | Nothing to do | Stores update the I-cache as well, and an I-cache fill obeys the line rule. New code is visible at once, as today, even without the fence |
| 9 | LR/SC | Nothing to do | The reservation lives in the core, on the physical address, and SC decides when it issues (`core.nhdl:165-169`). No other master can break it afterwards |
| 10 | AMO | The read obeys rule 1; the write enters the buffer | No interrupt fits in between: `boundary` needs state Fetch or Exec. `AmoWrite` does not look at `ready`, hence the rule that `ready` never falls on its own |
| 11 | A walk reads a PTE that is still buffered | Rule 1 | PTE reads are ordinary D-cache reads (`bus.fetch` = 0) |
| 12 | `sfence.vma`, writes to `satp` | Flush the TLB, as today; do not drain | The next walk obeys rule 1. The buffer holds physical addresses |
| 13 | **Can a buffered store still fault?** | No. Nothing that can fail may enter the buffer | Alignment, translation, permissions and `pma` (which knows `RAM_SIZE`) are checked before `bus.valid`, and the bus has no error response. The fault is taken by the store itself, before it is issued: precise |
| 14 | Exception or interrupt with stores in the buffer | Never flush it | Every entry belongs to an instruction that has retired, or is in Mem and will retire unconditionally. The handler reads them by rule 1 |
| 15 | Time at which an interrupt is taken | Unchanged | `boundary` waits for `ready`, but `mtime` stands still meanwhile, so the instruction boundary is the same |
| 16 | `wfi` | Drains while idle; idle time does not wait for the buffer | `idle` (`core.nhdl:290`) looks neither at `ready` nor at `pending`, so the ticks spent idle do not change |
| 17 | Halt through the finisher with stores pending | The hardware does nothing. The testbench clocks until `ram.pending` = 0 **before anyone reads `ram.words`** | `Tb::run` stops one step after `halted`. Nothing reads RAM after a halt today. `halted` drives `hold`, so nothing retires during the extra cycles |
| 18 | `tohost`, read from `ram.words` every 64 cycles (`tb.rs:241`) | Nothing to do | The store lands a little later while the program spins. Cycle counts shift, results do not |
| 19 | Checkpoints with stores pending | Nothing to do | Entries are registers and memories, which `checkpoint.rs` saves. Old checkpoints with L > 0 are refused by the fingerprint; those with L = 0 stay valid |
| 20 | The testbench loads an image into `ram.words` | Only while the caches and the buffer are empty (before the first cycle), as today | |

**Lock-step.** The trace port must not change. Address, size and value of a store come from the core when it retires
(`core.nhdl:384-397`), not from the RAM. So the testbench sees every store at its instruction, long before it reaches `words`.
The other side of that: **lock-step does not see what the buffer does.** A store that is lost, misplaced or
reordered shows only if a later load, fetch or walk misses the cache and reads that word. Two bugs seeded in the prototype show how much that leaves to luck [scratch]:

| Seeded bug | Seen by | Not seen by |
|---|---|---|
| Fills do not wait for their line | `devices`, `directed/code.S`, the boot | `hello`, the eight random programs |
| Stores do not update the I-cache | `directed/code.S` only | `hello`, `devices`, the eight random programs, 2.59 M instructions of the boot |

The programs are those of `emu-diff-quick`, cut at 600,000 cycles, with latency 7. `make check` never runs `directed/code.S` with caches, so the second bug would pass it today. Section 5 therefore compares memories as well.

## 4. Effect, cost and alternatives

### The buffer at L = 10

| | Today | Four entries | |
|---|---|---|---|
| CPI, Doom [model] | 3.301 | 3.042 | −7.8 % |
| CPI, boot [model] | 2.856 | 2.771 | −3.0 % |
| CPI, first 2.79 M instructions of the boot | 2.124 [model] | 2.116 [scratch], 2.116 [model] | −0.4 % |
| Whole machine, NAND / flip-flops | 140,323 / 11,774 | 141,976 / 11,990 [scratch] | +1.2 % / +1.8 % |
| Simulator work per cycle ("instructions" of `--stats`), first 6.0 and 5.9 M cycles of the boot | 919 [chip] | 903 [scratch] | |
| … per retired instruction | 919 × 2.131 = 1958 | 903 × 2.116 = 1911 | about −2 % |

In Doom: 0.449 cycles of waiting per instruction become 0.137, which is −0.312. Fills wait a little more behind
the writes: fetch misses +0.024, load misses +0.022, walks +0.007. The balance is −0.259.

The gain in speed is smaller than in CPI. A cycle in which the core waits is cheap to simulate, because the `fast` simulator evaluates
only what changes. The removed cycles are of that kind, so kHz goes *down* while instructions per second go up a little. In the boot,
latency 10 adds 0.80 cycles per instruction and about 490 units of simulator work (1958 against 1113 × 1.320), so an added cycle costs
at most 610 units, two thirds of the average 919. In Doom the buffer then saves at most 0.259 × 610 = 158 of 3.301 × 919 = 3034 units:
**up to 5 % more instructions per second at latency 10** (an estimate; the runs above are too short and noisy to measure it).
**At the default latency 0 the effect is exactly zero.**

The buffer is cheap to simulate because its comparators see zero unless a fill waits, and it no longer latches the write data of
every fetch.

### What a removed cycle is worth at L = 0

Not every cycle costs the simulator the same, so CPI alone does not give the speed. "Work" below is the number of simulator instructions per cycle that `--stats`
prints, times CPI. It does not depend on how busy the machine is.

| | CPI | Work per retired instruction | A removed cycle is worth |
|---|---|---|---|
| Boot, 4.65 M instructions, today [chip] | 1.417 | 1113 × 1.417 = 1577 | |
| … stores through their own port [scratch] | 1.233 | 1132 × 1.233 = 1396 | **about 990**: a cycle like any other |
| … TLB of 64 + 64 [scratch] | 1.398 | 1125 × 1.398 = 1573 | too few walks to tell |
| Loop with a load to one of 8 pages every 20 instructions, no TLB misses, today [chip] | 1.250 | 1050 × 1.250 = 1312 | |
| … one of 64 pages, each a TLB miss, today [chip] | 1.499 | 997 × 1.499 = 1495 | **about 730**: a walk is cheaper than the average |
| … one of 64 pages, TLB of 64 + 64 [scratch] | 1.250 | 1056 × 1.250 = 1320 | |

The larger TLB also costs about 6 units in *every* cycle, because its table is now a memory macro. In the boot that eats most of the gain: it has few walks.
In Doom, taking 1050 units per cycle (not measured there):

| Doom [estimate] | Cycles | Work per instruction |
|---|---|---|
| Today | 1.706 | about 1790 |
| TLB of 64 + 64 | −0.234 | −0.234 × 730 + 6 × 1.472 = −162: **−9 %** |
| Store port | −0.125 | −0.125 × 990 = −124: **−7 %** |

Time was compared for the store port only, alternating it with today's design in the boot: 4.26 and 4.16 s against 5.24 and 4.75 s, that is −16 % for −13 % of the cycles and
−11.5 % of the work. The number to quote from now on is instructions per second, not kHz.

The store-port prototype also ran `hello`, `devices`, the nine `emu-diff-quick` programs and 2.55 M instructions of the boot in lock-step without a difference.

### Alternatives for the machine we run (L = 0)

Ranked by gain against risk. CPI [model]; gates [scratch]. In Doom the TLB is the larger gain, in the boot the store port.

| | Change | Doom | Boot | Gates | Risk |
|---|---|---|---|---|---|
| **1** | **TLB of 64 + 64 entries** instead of 16 + 16 | −0.234 | −0.021 | −6,601 NAND, −1,280 flip-flops: at this size the table becomes a memory macro of 128 × 41 bits, which these counts leave out | Low. The size is not architectural (MACHINE.md §8); the text there names 16 + 16. Stale entries live longer, so a missing `sfence.vma` is more likely to show; the emulator's TLB is larger still |
| 2 | Divider with 4 quotient bits per cycle (`STEP = 4`) | −0.018 | 0.000 | not measured | Very low: a parameter that exists |
| **3** | **Store port**: a store to RAM or framebuffer retires in Exec while the next instruction is fetched | −0.125 | −0.186 | +731 NAND | Medium, see below |
| 4 | Loads in one cycle | −0.254 | −0.124 | not measured: second register write port, bypass | High: two instructions overlap |
| 5 | Multiplication in Exec | −0.020 | 0.000 | not measured | Low, but the multiplier would switch in the longest path |
| – | Write buffer in front of the RAM | 0 | 0 | 0 | – |

The TLB in detail, misses per 1000 instructions [model]:

| Entries per half | **16 (today)** | 32 | **64** | 128 | 256 | 16 × 2 ways |
|---|---|---|---|---|---|---|
| Data, Doom | 49.2 | 34.7 | 6.8 | 4.4 | 1.6 | 8.8 |
| Fetch, Doom | 3.80 | 2.61 | 0.02 | 0.01 | 0.01 | 0.03 |
| Data, boot | 6.1 | 2.3 | 1.6 | 1.4 | 0.9 | 0.7 |

A scratch prototype with 64 passed the same nine programs in lock-step and ran the boot with CPI 1.398 instead of 1.417, as the model says.
Doom had not been run on it then; it has now, see section 7.

Changes 1 to 3 together: Doom 1.706 → 1.33. The TLB and the store port save about 16 % of the work, which would make the 0.91 M instructions per second of today
(1.55 MHz / 1.706) about 1.08 M. The divider's part is not in that figure: its cycles have not been priced.

**Store port, rules.** It is not free of hazards, only of queues:

- It needs two translations in one cycle. The TLB is already split in halves for fetch and data; each gets its own read port.
- A fetch in the same cycle as a store to the same word would read the old word (LANGUAGE.md §7). Then the next instruction does not chain and goes
  through Fetch. So "FENCE.I has nothing to do" stays true.
- **Stores to devices keep their two cycles.** An audio `PUSH` takes effect at the end of Exec and the instruction's tick at the
  end of Mem. In one cycle the tick's consumption would see the queue without the new frame, and `LEVEL` would differ from the emulator's.
- With L > 0 a store and a fetch arrive together, and the store needs a place while the RAM is busy: the write buffer. The caches need a second lookup. At L = 10 it brings Doom from 3.042 to 2.962 [model].

**One-cycle loads** would retire in Exec, with the value arriving in the next cycle and bypassed to the instruction then in Exec. `retire` stays
at most one per cycle. The trace port, being registered, can still show the value. Loads from devices must keep two cycles. It is the largest gain left after the TLB and deserves a design of its own.

### Alternatives for the slow machine (L = 10)

| Change | Doom | Boot | Remark |
|---|---|---|---|
| Caches of 512 lines (`--cache-lines 512`) | 3.301 → 2.604 | 2.856 → 2.694 | An option that exists: better than any buffer in Doom |
| 512 lines and the buffer | 2.305 | 2.607 | |
| Write-back D-cache | 3.188 | 2.449 | Dirty lines, evictions, and real work for `fence.i`: worse than line bursts in both, at more risk |
| Four line entries with burst writes | 2.891 | 1.824 | Section 2 |

## 5. Verification

**Done since this was written**: the comparison of memories at the end of a run (it already understands `ram.pending`),
two of the assertions and the exit status, `emu-diff-quick` with latency 7 and the equivalence of the machine with caches in
`make check`, all of `emu-diff` with latency 1 and 30 in `make test`, and `rtl/tests/seeded.py`, which repeats the seeded bugs
of section 3 on today's design. Still to do with the buffer: the module test, `wbuf.S` and the additions to the torture generator.
One thing to change then: a run cut by its budget is compared only in a cycle with `ram.pending` = 0, and a loop that does
nothing but store may never have one. The comparison must then apply the entries of the buffer itself.
The rest of this section describes the state before that.

What existed helped less than it seems: of the programs in `make check` only `hello` and `devices` ran with caches. The random programs and `directed/code.S`
(self-modifying code, changed PTEs) ran there with L = 0. In `make test`, a fifth of riscv-tests and a quarter of the torture programs ran with L > 0.

**Against a model** (`crates/chip-tb/tests/modules.rs`), the main defence: `main_memory_against_a_model`. Random requests that respect
`ready`, on 6 lines of which 3 share a cache index, all byte enables, fetches and loads mixed, with random gaps. Every read is compared with an array;
at the end the test clocks until `pending` = 0 and compares `words`. For `LATENCY` 1, 2, 5, 10 and `WBUF` 2, 4, 8 (2 is the smallest), with 16 lines.

**Memories at the end of a lock-step run** (`Tb`, `Golden`): after a halt, clock until `ram.pending` = 0, then compare all of `ram.words` with the emulator's RAM
(`Machine::peek`). This closes the blind spot of section 3 for every program that halts. It is worth having today, buffer or not.

**Assertions in the RTL**: `ready` never falls without a request; no request while `ready` = 0; no push into a live slot. `n2d-chip` prints
failed assertions but its exit status ignores them: that must change. `nhdl equiv` does not report them, which suits its random inputs, because they do not respect the protocol.

**Directed program** `rtl/tests/wbuf.S`, M and S mode, halting with the number of the failing case. Run with 16 cache lines, so that addresses 512 bytes apart share a line of the cache:

| Case | Hazards |
|---|---|
| `sb`, `sh`, `sw` at every offset of a word, then `lw`, `lhu`, `lbu` of it; line present, absent, and evicted between store and load | 1, 2 |
| 1 to 12 stores in a row, two to the same word, then a load of the first, the last and another line | 3, buffer full |
| Stores, then UART output, a BLK command, `PRESENT`; reading the stores back | 4–6 |
| Write a function, `fence.i`, call it; the same with its line in the I-cache and with `sb` and `amoadd` | 8 |
| Buffer full, then `lr`/`sc` and each AMO on a buffered word and on an absent line | 9, 10 |
| Store a PTE, `sfence.vma`, load, store and jump through it at once; both levels | 11, 12 |
| Buffer full, then a store that faults for each reason (misaligned, page, access); the handler checks `mepc`, `mtval` and the earlier stores | 13, 14 |
| Buffer full, then `ecall`, a timer interrupt at each of the next 8 instructions, `wfi` | 14–16 |
| Stores as the last instructions before the finisher | 17 |

**Torture generator** (`rtl/tests/torture/gen.py`). A new item `burst`: 2 to 10 stores of random sizes in a window of 16 bytes, or at strides of 512 and 4096 bytes, followed with
equal probability by a load of one of them, an AMO, `lr`/`sc`, a device access, `ecall`, `wfi` or `fence.i`. Another, `patch`: rewrite
one word of the `ABUSE_EXEC` pages with one of two valid instructions, then `fence.i` and `call`. Every PTE edit must be followed at once by an access in half of the cases.

**What the gates gain:**

- `make -C rtl check`: the module test; `wbuf.elf` on `fast` with latency 1, 3 and 10, and on `gate` with 6; `emu-diff-quick` a second time with `--latency 7` (about 5 s); `equiv` of
  `Machine` with `RAM_LATENCY=3`, for which `equiv.sh` must accept several parameters.
- `make -C rtl test`: all torture seeds with L > 0, not one in four, alternating latency 1, 7 and 30 and 16 and 128 lines; `rtl/tests/long kernel` once with `--latency 10`.
- **Seeded bugs**: once, by hand, remove in turn the line rule, the I-cache update, the byte enables and the order. Each must fail in `make check`; today the second does not.

## 6. Implementation plan

Each step is a commit or a few, and ends with `make -C rtl check` green.

1. **Measure.** `n2d-chip --stats` prints idle cycles apart (done) and cycles per state (reading `core.state` when asked). The breakdown of section 1 becomes a command, and 1.583 gets a window.
2. **TLB 64 + 64.** Done, see section 7. `STEP = 4` in the divider was part of this step and has not been done.
3. **Memory comparison at halt, assertions in the exit status, L > 0 in `make check`.** Done. No RTL but two assertions. Finds what exists before anything is added.
4. **Write buffer** in `MainMemory`, parameter `WBUF = 4`: first the module test, seen to fail with the seeded bugs; then the RTL, `wbuf.S`, `burst` and `patch` in the generator. Correct the sentence about stores in README.
5. **Store port**, both latencies in one core: split TLB, `WritePort` in `defs.nhdl`, second lookup in the caches. Directed tests for the store to the next instruction and for `PUSH` on the tick that consumes.
6. Then decide, with the numbers of step 1, on one-cycle loads (own design first). Line bursts only if the slow machine becomes a goal.

Step 2 was the best gain in Doom, for almost no risk. The store port is the one that helps everything else. If the slow machine is not going to be used beyond tests, stop after 3 and skip 4 until 5 is wanted.

## 7. The TLB of 64 + 64 on the circuit

Built in December 2026 as `rtl/design/tlb64.patch` has it, and measured with both chips over the same stretches of `mtime` (`n2d-chip --max-time`), in lock-step
with the emulator (the boot without it). The model has the new TLB as "L0 TLB 64".

| Stretch | Instructions | CPI, 16 + 16: circuit / model | CPI, 64 + 64: circuit / model | Cycles | Simulator work per instruction |
|---|---|---|---|---|---|
| **Doom, first demo**: `mtime` 800 to 1100 M, 102 frames | 299.5 M | 1.683 / 1.684 | **1.480** / 1.480 | −12.1 % | 1810 → 1668: **−7.8 %** |
| Doom from reset to there: boot, title screen, loading | 457.4 M | 1.529 / 1.529 | 1.428 / 1.428 | −6.6 % | 1938 → 1870: −3.5 % |
| Kernel test suite, its first 454 M instructions | 453.9 M | 1.602 / 1.602 | 1.582 / 1.582 | −1.3 % | 1899 → 1893: −0.3 % |
| Boot of the demo image, built with our own compiler | 4.65 M | 1.438 / 1.438 | 1.399 / 1.399 | −2.7 % | 1593 → 1572: −1.3 % |
| First demo again, kernel and Doom built with our own compiler | 299.0 M | not run / 1.639 | 1.470 / 1.470 | −10.3 % by the model | 1653 with the new TLB |

Kernel, ROM and Doom of the first three rows were built with GCC.

- **The model was right** to 0.001 everywhere. In the kernel's stretch it is 79 cycles short of the 727,400,000 and of the 717,976,473 measured. So its figures for
  other TLB sizes can be believed; those for one-cycle loads rest on a state machine that does not exist yet.
- The gain in this stretch is 0.204 cycles per instruction and not the 0.234 of the summary, because the stretch is another one: 300 M instructions of the
  demo and not 12 M. The model gives 1.684 → 1.480 here.
- **Work** came out as estimated in section 3: −0.204 × 730 + 6 × 1.48 is −140 units, measured are −142. It is higher in total than the 1050 units per cycle assumed there: 1074 before, 1126 now.
- **Time**: 25 M instructions of the demo, both chips in turn, three times each, in lock-step, on a busy machine: 33.2, 32.8, 31.6 s against 28.9, 29.8, 29.2 s, that is −10 %,
  or 0.77 → 0.85 M instructions per second. In the boot the difference is lost in the noise. The relative gain is what section 3 predicts; the base of 0.91 M there is not:
  it takes 1.55 MHz for a level, but that is the speed of a run with much idle time, whose cycles are cheap. A level runs at about 1.3 MHz.
- **Gates**: `Machine` 110,165 → 103,564 NAND and 7,412 → 6,132 flip-flops, with the table now a memory macro of 128 × 41 bits.

What a larger TLB hides from the tests: the 64 data pages of the random programs no longer share an index, so the tag was hardly compared. With its lowest bit left out, all
100 programs passed. Their pages now differ in single address bits, and `crates/chip-tb/tests/modules.rs` checks the TLB alone against a model.
