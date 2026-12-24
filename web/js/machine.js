// Thin wrapper over the emulator's C ABI (docs/contracts/WASM.md).

export const STATUS = { BUDGET: 0, IDLE: 1, HALT_OK: 2, HALT_FAIL: 3, RESET: 4 };

const CHUNK = 65536; // scratch buffer, bytes

export class Machine {
  static async load(url, options) {
    const response = await fetch(url);
    if (!response.ok) throw new Error(`${url}: HTTP ${response.status}`);
    return new Machine(await Machine.compile(await response.arrayBuffer()), options);
  }

  // The emulator's functions, from the bytes of n2d_emu.wasm. They hold one machine.
  static async compile(bytes) {
    return (await WebAssembly.instantiate(bytes, {})).instance.exports;
  }

  constructor(exports, { ram, timebase, deterministic }) {
    this.x = exports;
    if (this.x.n2d_init(ram, timebase, deterministic ? 1 : 0) !== 0) {
      throw new Error(`cannot allocate ${ram / 1048576} MiB of guest memory`);
    }
    this.timebase = timebase;
    this.scratch = this.x.n2d_alloc(CHUNK) >>> 0;
    // The other end of the network cable is inside the module too: an address by DHCP, names, and a
    // small site at http://www.n2d. Nothing leaves the page.
    this.x.n2d_net_gateway();
    this.setClock();
  }

  // Memory growth detaches old views, so they are made on demand.
  bytes(ptr, len) {
    return new Uint8Array(this.x.memory.buffer, ptr >>> 0, len);
  }

  setClock() {
    const now = Math.floor(Date.now() / 1000);
    this.x.n2d_set_rtc(now >>> 0, Math.floor(now / 2 ** 32));
  }

  // Copy `data` into the module and call `use(ptr, len)`; the buffer is freed unless `keep`.
  hand(data, use, keep = false) {
    const ptr = this.x.n2d_alloc(data.length) >>> 0;
    this.bytes(ptr, data.length).set(data);
    const result = use(ptr, data.length);
    if (!keep || result !== 0) this.x.n2d_free(ptr, data.length);
    return result;
  }

  loadRom(data) {
    if (this.hand(data, this.x.n2d_load_rom) !== 0) throw new Error("ROM image too large");
  }
  loadElf(data) {
    if (this.hand(data, this.x.n2d_load_elf) !== 0) throw new Error("the kernel is not a loadable RISC-V ELF file");
  }
  attachDisk(data) {
    if (this.hand(data, this.x.n2d_disk_attach, true) !== 0) throw new Error("disk image size is not a multiple of 512");
  }
  // Sectors written since the last call. They stay together with diskBlock() until the next run().
  takeDirty() {
    const sectors = [];
    for (let n; (n = this.x.n2d_disk_take_dirty(this.scratch, CHUNK / 4)); ) {
      sectors.push(...new Uint32Array(this.x.memory.buffer, this.scratch, n));
    }
    return sectors;
  }
  // A copy of `len` bytes of the disk, or less at its end.
  diskBlock(at, len) {
    return this.bytes((this.x.n2d_disk_ptr() >>> 0) + at, Math.min(len, (this.x.n2d_disk_len() >>> 0) - at)).slice();
  }

  reset() {
    this.x.n2d_reset();
    this.setClock();
  }
  run(ticks) {
    return this.x.n2d_run(ticks);
  }
  advance(ticks) {
    this.x.n2d_advance(ticks);
  }
  get mtime() {
    return (this.x.n2d_mtime_hi() >>> 0) * 2 ** 32 + (this.x.n2d_mtime_lo() >>> 0);
  }
  get exitCode() {
    return this.x.n2d_exit_code() >>> 0;
  }

  uartRead() {
    const n = this.x.n2d_uart_read(this.scratch, CHUNK);
    return n ? this.bytes(this.scratch, n).slice() : null;
  }
  uartWrite(data) {
    this.hand(data, this.x.n2d_uart_write);
  }
  input(event) {
    this.x.n2d_input_push(event);
  }

  get frameSeq() {
    return this.x.n2d_fb_seq() >>> 0;
  }
  frame() {
    const width = this.x.n2d_fb_width();
    const height = this.x.n2d_fb_height();
    return { width, height, pixels: new Uint32Array(this.x.memory.buffer, this.x.n2d_fb_ptr() >>> 0, width * height) };
  }

  get audioRate() {
    return this.x.n2d_audio_rate();
  }
  // Interleaved s16 stereo frames played since the last call, or null.
  audioRead() {
    const n = this.x.n2d_audio_read(this.scratch, CHUNK / 4);
    return n ? new Int16Array(this.x.memory.buffer, this.scratch, n * 2).slice() : null;
  }
}
