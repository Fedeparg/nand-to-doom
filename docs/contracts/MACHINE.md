# Contract: the N2D machine (v1)

Normative for the chip (`rtl/`), the fast emulator (`crates/emu`), the co-simulation harness
(`crates/cosim`), the boot ROM and the kernel. All numbers live in `contracts/n2d.def`
(generated into `include/n2d/defs.h` and the `n2d-defs` crate); this document gives the semantics.
Public specs referenced: RISC-V Unprivileged ISA 20191213, Privileged 20211203, Sstc 1.0,
SiFive PLIC/CLINT register layouts, NS16550A.

## 1. CPU

- One hart. **RV32IMA + Zicsr + Zifencei**, privilege modes **M/S/U**, **Sv32**, **Sstc**.
  No C, no F/D (floating point is software, see SOFTWARE.md), no PMP (PMP CSRs raise illegal instruction).
- `misa` = RV32 | I M A S U (read-only). `mvendorid=0`, `marchid=0x4e324431`, `mimpid=1`, `mhartid=0`.
- Reset: PC = `N2D_ROM_BASE` (0x1000), mode M, all x registers 0, all CSRs 0 (except read-only ones).
- Misaligned load/store/AMO **trap** (cause 4/6). Misaligned branch/jump targets trap (cause 0). The compiler never emits misaligned accesses.
- Access to an unmapped physical address, a write to ROM, or a wrong-width access to a device raises an access fault (cause 1/5/7).
- LR/SC: one reservation (address of the aligned word). SC succeeds iff the reservation is valid and addresses match; any SC, any trap entry and any xRET clears it. AMO*.W all implemented.
- `ecall` (cause 8/9/11), `ebreak` (cause 3), `mret`, `sret`, `wfi`, `sfence.vma` (may be a no-op if there is no TLB, must flush if there is), `fence`, `fence.i`.
- **CSRs implemented** (anything else: illegal instruction):
  - M: `mstatus`, `mstatush`(=0), `misa`, `medeleg`, `mideleg`, `mie`, `mtvec`, `mcounteren`, `menvcfg`, `menvcfgh` (only STCE, bit 31 of `menvcfgh`), `mscratch`, `mepc`, `mcause`, `mtval`, `mip`, `mcycle[h]`, `minstret[h]`, `mvendorid`, `marchid`, `mimpid`, `mhartid`, `mconfigptr`(=0).
  - S: `sstatus`, `sie`, `stvec`, `scounteren`, `senvcfg`(=0), `sscratch`, `sepc`, `scause`, `stval`, `sip`, `satp`, `stimecmp[h]` (0x14D/0x15D).
  - U: `cycle[h]`, `time[h]`, `instret[h]` (gated by `mcounteren`/`scounteren` bits 0–2 as per spec).
  - `mstatus` fields: SIE, MIE, SPIE, MPIE, SPP, MPP, MPRV, SUM, MXR, TVM, TW, TSR. FS/XS/SD hardwired 0. MPP is WARL over {U,S,M}.
  - `mtvec`/`stvec`: direct and vectored modes. `mepc`/`sepc` bit 1:0 hardwired 0.
  - `mtval`/`stval`: faulting virtual address for address/access/page faults; the instruction bits for illegal instruction; 0 otherwise.
  - `mip`: MSIP (CLINT), MTIP (mtime ≥ mtimecmp), MEIP (PLIC ctx 0), SEIP (PLIC ctx 1, OR-ed with the software-writable bit), STIP (when STCE=1: read-only, `mtime ≥ stimecmp`; when STCE=0: software-writable from M), SSIP.
- **Sv32**: as specified, with superpages (4 MiB). A/D policy: **page fault if A=0, or if D=0 on a store** (no hardware update). The kernel always creates PTEs with A and D set. `satp.ASID` hardwired 0. MPRV, SUM, MXR honoured.
- Trap priority and delegation exactly per the privileged spec.

## 2. Time (deterministic by construction)

This is what makes the circuit and the fast emulator comparable instruction by instruction, and Doom demos reproducible.

- `mtime` **increments by exactly 1 for every retired instruction**. `mcycle` ≡ `minstret` ≡ low bits of the same count as written by software rules; `time` CSR reads `mtime`. An instruction that traps does not retire (and `ecall`/`ebreak` do not retire).
- `mtime` is read-only (CLINT writes to it are ignored). Nominal frequency `SYSINFO.TIMEBASE_HZ` (default 100 MHz): a host running in real time throttles to that many instructions per second.
- **WFI**: retires normally. If afterwards no interrupt is pending in `mip & mie`, the machine is *idle*: `mtime` advances with no instructions retiring until `mip & mie != 0`. In the circuit, `mtime` then counts clock cycles; in the emulator it jumps to the next event time (earliest of `mtimecmp`, `stimecmp`, the next device event). Both give the same `mtime` at wake-up. WFI with TW=1 from S/U traps per spec.
- **Interrupt sampling point**: after an instruction retires and `mtime`/device state are updated, if an interrupt is pending and enabled it is taken *before the next instruction retires*. So the trap happens at an exact, reproducible instruction boundary.
- **Every device behaviour that depends on time is a pure function of `mtime`** (vblank, audio consumption). External inputs (keys, mouse, UART RX, network frames) are *events stamped with an `mtime` value*; they become visible to the guest when `mtime` reaches the stamp. In deterministic mode they come from an event script; in real-time mode the host stamps them with the current `mtime`.
- Device commands complete synchronously inside the instruction that issues them (the circuit stalls the bus; no instruction retires meanwhile so no time passes).

## 3. Physical memory map

| Base | Size | What |
|---|---|---|
| 0x0000_1000 | 64 KiB | Boot ROM (read/execute) |
| 0x0010_0000 | 4 KiB | Test finisher: word write `0x5555` = halt OK, `0x3333 \| code<<16` = halt with failure code, `0x7777` = reset |
| 0x0200_0000 | 64 KiB | CLINT: `msip` +0x0, `mtimecmp` +0x4000 (64-bit), `mtime` +0xBFF8 (64-bit, RO) |
| 0x0C00_0000 | 64 MiB | PLIC: priority +4·src, pending +0x1000, enable +0x2000+0x80·ctx, threshold +0x20_0000+0x1000·ctx, claim/complete +4 after threshold. Sources 1–31, priorities 0–7, ctx 0 = M, ctx 1 = S, level-triggered |
| 0x1000_0000 | 8 B | UART NS16550A subset (byte access), IRQ 10 |
| 0x1001_0000 | 4 KiB | SYSINFO |
| 0x1001_1000 | 4 KiB | BLK |
| 0x1001_2000 | 4 KiB | FB control, IRQ 5 |
| 0x1001_3000 | 4 KiB | AUDIO, IRQ 4 |
| 0x1001_4000 | 4 KiB | INPUT, IRQ 3 |
| 0x1001_5000 | 8 KiB | NET (regs, TX buffer, RX buffer), IRQ 2 |
| 0x5000_0000 | 4 MiB | Framebuffer pixels (behaves as RAM, any access width) |
| 0x8000_0000 | `SYSINFO.RAM_SIZE` (default 128 MiB) | RAM |

UART, CLINT, PLIC, the finisher and the RAM base are placed where QEMU `virt` has them so that the
kernel also boots on `qemu-system-riscv32 -M virt -cpu rv32,pmp=off,sstc=on -bios none -kernel` (the judge).
The N2D devices at 0x1001_xxxx do not exist on QEMU: the kernel probes `SYSINFO.MAGIC` with a trap handler installed.

All N2D device registers are **32-bit, word access only**, little-endian. Unlisted offsets read 0 and ignore writes.

## 4. Devices

### UART (NS16550A subset, byte registers)
`RBR/THR` (0), `IER` (1; bit0 = RX-data interrupt), `IIR` (2, read: 0xC1 = none, 0xC4 = RX data; write FCR ignored),
`LCR` (3; stored, DLAB honoured: with DLAB=1 offsets 0/1 are a scratch divisor), `MCR` (4, stored), `LSR` (5; bit0 = data ready, bits 5 and 6 always 1), `MSR` (6, =0), `SCR` (7).
TX is instantaneous. RX has a 256-byte host-side queue.

### SYSINFO
`MAGIC` (0x3144324E), `VERSION` (1), `RAM_SIZE`, `TIMEBASE_HZ`, `FEATURES` (bitmask `N2D_FEAT_*`), `RTC_LO/HI` (Unix time in seconds at reset; 0x65000000 in deterministic mode).

### BLK — sector disk
`CAPACITY` (RO, in 512-byte sectors), `SECTOR` (RW), `CMD` (WO: 1 = read sector into buffer, 2 = write buffer to sector, 3 = flush),
`STATUS` (RO: bit1 = last command failed, e.g. out of range), `BUFFER` at +0x200..+0x3FF (128 words).
Synchronous; no interrupt in v1. A *flush* is the durability point: the power-cut test harness may drop or tear any write issued after the last completed flush.

### FB — framebuffer
Pixels at `N2D_FBMEM_BASE`: row-major, 32-bit `0x00RRGGBB` words, stride = `WIDTH*4`.
`WIDTH`/`HEIGHT` (RW; default 640×480; values that are 0, exceed 1024×768 or are not multiples of 8/2 are ignored),
`PRESENT` (WO: any write marks the frame complete and increments `SEQ`; hosts display the frame as of the last present),
`SEQ` (RO), `VBL_CTRL` (bit0 = interrupt enable), `VBL_STATUS` (bit0 = pending; write 1 to clear).
Vblank becomes pending every `TIMEBASE_HZ/60` ticks of `mtime` (when `mtime` is a multiple of that period).

### AUDIO — sample FIFO
`RATE` (RW; one of 11025, 22050, 44100; default 22050; other values ignored), `PUSH` (WO: one stereo frame, bits 15:0 = left s16, 31:16 = right s16; dropped if full),
`LEVEL` (RO: frames queued, capacity 8192), `WATERMARK` (RW), `CTRL` (bit0 = interrupt enable; the interrupt is level: `LEVEL < WATERMARK`).
The device consumes one frame every `TIMEBASE_HZ/RATE` ticks (integer division); underrun plays silence.

### INPUT — keyboard and mouse events
`COUNT` (RO: events queued, max 256, overflow drops the newest), `POP` (RO, reading pops the oldest event; 0 if empty), `CTRL` (bit0 = interrupt enable; level: `COUNT > 0`).
Event word: bits 31:24 = type. `KEY_DOWN`=1 / `KEY_UP`=2: bits 15:0 = USB HID keyboard usage ID (page 0x07).
`MOUSE_MOVE`=3: bits 23:12 = dx, bits 11:0 = dy (signed 12-bit, +y is down). `MOUSE_BTN`=4: bit 8 = pressed, bits 7:0 = button (0 left, 1 right, 2 middle).
`MOUSE_WHEEL`=5: bits 7:0 = signed delta.
`KEY_TEXT`=6: bits 20:0 = the Unicode character that the `KEY_DOWN` right after it types on the user's keyboard, 0 = none (a dead key).
Optional: a host that knows the user's layout sends it before the keys that type something; without it the guest applies a layout of its own.
Key events keep naming positions, so programs that want positions (games) ignore `KEY_TEXT`. Text that comes from no single key (a composed
accent, an input method) goes with `KEY_DOWN`/`KEY_UP` of usage 0, which is no key.

### NET — Ethernet frames
`MAC_LO` (bytes 0–3), `MAC_HI` (bytes 4–5) (RO; default 52:54:00:12:34:56), `TX_LEN` (WO: transmits the first *n* bytes of the TX buffer at +0x800; 14 ≤ n ≤ 1514),
`RX_LEN` (RO: length of the frame currently in the RX buffer at `N2D_NET_RX_BASE`, 0 = none), `RX_ACK` (WO: drop the current frame and load the next queued one),
`CTRL` (bit0 = RX interrupt enable; level: `RX_LEN > 0`). Frames carry no FCS. Host RX queue: 64 frames besides the one in the buffer, overflow drops.

## 5. Boot

1. Reset at 0x1000 in the **boot ROM** (our code, `rom/`). The ROM image is an input to the machine.
2. The default ROM reads sector 0 of the disk (see SOFTWARE.md §Disk image), loads the kernel ELF's `PT_LOAD` segments at their `p_paddr`, and jumps to `e_entry` in M mode with `a0 = 0`, `a1 = 0`.
3. With no disk (CAPACITY = 0) or a bad header, the ROM jumps to `N2D_RAM_BASE` — this is how tests preload an image directly in RAM, exactly like QEMU `-bios none -kernel`.
4. The kernel must not rely on `a1` (QEMU passes a device-tree pointer there).

## 6. Execution trace (for lock-step comparison)

One record per **retired instruction**, plus one record per **trap taken**. Logical content:

```
retire: priv(0/1/3)  pc  insn  [rd, value]  [store: addr, size(1/2/4), value]
trap:   cause(with interrupt bit)  epc  tval  new-priv
```

Canonical text form (lower-case hex, fixed width), one per line:

```
3 80000000 00000297 x05=80000000
1 80001234 00a12423 m4[80002008]=0000002a
! 80000009 80001238 00000000 3
```

`x0` writes are not reported. The Rust type lives in `crates/cosim` (`TraceRecord`); the circuit testbench,
the emulator and the QEMU log adapter all produce it. Emulator-vs-circuit comparison is exact, including
interrupts, because of §2. Comparison against QEMU is only meaningful for programs that do not depend on time or interrupts.

## 7. Changing this contract

Propose the change in your report (or a commit touching `contracts/` on your branch, clearly flagged); the
orchestrator decides and records it in `DECISIONS.md`. Never silently diverge.

## 8. Clarifications (v1.1) — normative; the emulator implements these and the chip must match

- **Counters**: `mcycle` and `minstret` count retired instructions only (no idle ticks) and are independently writable; `mtime` is the retired-instruction count plus idle ticks. `mtimecmp` resets to all ones; `stimecmp` resets to 0 (so STIP is pending as soon as STCE is set). Clock cycles are not visible to programs. The circuit spends one per idle tick, so cycles per instruction must be computed without the idle ticks (`mtime` minus instructions retired), as `n2d-chip --stats` does.
- **PLIC**: no latch. pending = line high and not currently being serviced (claimed but not completed). A claim after the level dropped returns 0.
- **Periodic devices**: vblank and audio consumption happen when `mtime` is a non-zero multiple of the period (first vblank at one period, not at 0).
- **Fault priority**: misaligned beats page/access fault. LR/SC/AMO addressed to a device is an access fault. SC translates its address (and can fault) before checking the reservation. WFI in U mode is always an illegal instruction.
- **WARL**: writing MPP=2 keeps the old value; `mtvec`/`stvec` bit 1 reads 0; `medeleg` writable mask 0xB3FF; `mideleg` writable mask 0x222.
- **Trace**: store addresses are virtual; store values print 8 hex digits; AMO and successful SC print the register part then the memory part. Traps take no `mtime` tick. An exception consumes one unit of a host run budget (so that a trap loop returns to the host); entering an interrupt consumes none.
- **Fences and lock-step**: normative is the RISC-V rule: a changed PTE is certain to be seen only after `SFENCE.VMA` (a write that changes `satp` also flushes on this machine); until then the old translation, the new one, or either in turn may be used. TLB sizes are not part of the contract and differ (emulator: 1024 data + 256 fetch entries per mode; chip: 64 data + 64 fetch entries for all modes together), so traces are only comparable for programs that execute the fence before using a changed translation. An unfenced difference is a bug in the program, not in a machine.
- **STIP and STCE**: `mip.STIP` has a software bit, writable only while STCE = 0. Setting STCE hides it and keeps its value; clearing STCE makes it visible again, unchanged. Writing `stimecmp` never touches it.
- **NET receive capacity**: 64 frames queued plus the one in the RX buffer (65 in all); a frame that arrives beyond that is dropped.
- **Host interface additions** (WASM.md): `n2d_set_rtc(lo, hi)`; `n2d_run`'s budget counts `mtime` ticks including idle time; `n2d_audio_read` returns only real frames; `n2d_fb_*` return the snapshot taken at the last present.
- **QEMU differences the kernel must tolerate**: 10 MHz timebase, misaligned accesses succeed there.
