# Contract: emulator host interface (v1)

The fast emulator (`crates/emu`) is one Rust library with a plain C ABI, built natively and for
`wasm32-unknown-unknown` (no wasm-bindgen, no JS glue generator). The native CLI (`n2d-emu`), the
co-simulation harness and the web page all use this same surface. One machine instance per module.

```
// lifecycle
n2d_init(ram_bytes: u32, timebase_hz: u32, flags: u32) -> i32     // flags bit0 = deterministic (RTC fixed, no real-time stamping)
n2d_reset()
// host buffers: the host asks for memory inside the module, fills it, then hands it over
n2d_alloc(len: u32) -> *mut u8
n2d_free(ptr: *mut u8, len: u32)
n2d_load_rom(ptr, len) -> i32
n2d_load_ram(addr: u32, ptr, len) -> i32                          // raw bytes at a physical address
n2d_load_elf(ptr, len) -> i32                                     // PT_LOAD at p_paddr; returns 0 or <0 (does not change PC)
n2d_disk_attach(ptr, len) -> i32                                  // the module takes the buffer as the disk (len multiple of 512)
n2d_disk_ptr() -> *mut u8 ; n2d_disk_len() -> u32 ; n2d_disk_dirty_seq() -> u32   // for persistence by the host
n2d_set_rtc(lo: u32, hi: u32)                                     // the host's clock for the RTC: the module has none of its own
n2d_disk_take_dirty(ptr: *mut u32, max: u32) -> u32               // numbers of the sectors written since last taken, at most max; call until 0
// run
n2d_run(max_instructions: u32) -> u32
//   return: 0 = budget exhausted, 1 = idle (WFI with nothing scheduled; advance time with n2d_advance),
//           2 = halted OK, 3 = halted with failure (n2d_exit_code()), 4 = reset requested
n2d_advance(ticks: u32)                                           // idle time: mtime += ticks (bounded by the next event)
n2d_mtime_lo() -> u32 ; n2d_mtime_hi() -> u32 ; n2d_exit_code() -> u32
// console
n2d_uart_read(ptr, max) -> u32                                    // drain bytes the guest transmitted
n2d_uart_write(ptr, len)                                          // bytes typed by the host (stamped now)
// video
n2d_fb_ptr() -> *const u8 ; n2d_fb_width() -> u32 ; n2d_fb_height() -> u32 ; n2d_fb_seq() -> u32
//   pixels are guest words 0x00RRGGBB little-endian (bytes B,G,R,X); the page converts to RGBA
// input
n2d_input_push(event: u32)                                        // event word as in MACHINE.md, stamped now
n2d_event_at(mtime_lo, mtime_hi, kind: u32, value: u32)           // deterministic scripts: kind 0 = input event, 1 = uart byte
// audio
n2d_audio_rate() -> u32
n2d_audio_read(ptr: *mut i16, max_frames: u32) -> u32             // frames consumed by the device since the last call (interleaved L,R)
// network
n2d_net_tx_read(ptr, max) -> u32                                  // next frame sent by the guest, 0 = none
n2d_net_rx_write(ptr, len) -> i32                                 // deliver a frame to the guest
n2d_net_gateway()                                                 // enable the built-in virtual gateway 10.0.2.2 (DHCP, DNS, HTTP); then tx_read/rx_write are not used
// tracing / debugging
n2d_trace_enable(on: u32) ; n2d_trace_read(ptr, max_records) -> u32   // TraceRecord, fixed layout in crates/cosim
n2d_reg(i: u32) -> u32 ; n2d_pc() -> u32 ; n2d_priv() -> u32 ; n2d_csr(n: u32) -> u32
n2d_mem_read(addr, ptr, len) -> i32
```

Rules:
- All functions are `#[no_mangle] extern "C"`; pointers are offsets into the module's linear memory.
- The page drives the machine from `requestAnimationFrame`: run a time slice of `TIMEBASE_HZ/60` instructions (or less if the
  host is slower — the guest then simply runs slower than real time), blit the framebuffer if `fb_seq` changed, pump audio into an
  `AudioWorklet`/`ScriptProcessor`, forward keyboard/mouse events (`KeyboardEvent.code` → USB HID usage, preceded by `KEY_TEXT` with what the key types) and UART text.
- The page is static files only (`web/`): `index.html`, plain ES modules, the `.wasm`, a ROM and a disk image fetched at start. No framework, no bundler, no node.
- Disk persistence in the browser: optional, via IndexedDB: the blocks changed over the image that was shipped, keyed by that image.
- With no `kernel`, `rom` or `disk` query parameter the page boots `rom.bin` + `disk.img` found next to it.
