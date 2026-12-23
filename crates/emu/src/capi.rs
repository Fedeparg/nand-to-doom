//! The C ABI of docs/contracts/WASM.md: one machine per module, no glue generator.
//!
//! Additions to the contract: `n2d_set_rtc` (the wasm module has no clock of its own).
//! Without a machine (before `n2d_init`) every call is harmless and returns 0 or a failure.
//!
//! Safety, for every function taking a pointer: it must come from `n2d_alloc` or otherwise be
//! valid for the length passed with it. The surface is not thread-safe.
#![allow(clippy::missing_safety_doc)]
use crate::machine::{Config, Machine, Status, EVENT_INPUT, EVENT_UART};
use n2d_cosim::TraceRecord;
use std::cell::UnsafeCell;

struct Global(UnsafeCell<Option<Box<Machine>>>);
// SAFETY: documented as single-threaded; wasm32-unknown-unknown has one thread.
unsafe impl Sync for Global {}
static MACHINE: Global = Global(UnsafeCell::new(None));

fn with<R>(none: R, f: impl FnOnce(&mut Machine) -> R) -> R {
    // SAFETY: single-threaded, and no function here calls another while holding the reference.
    match unsafe { &mut *MACHINE.0.get() } {
        Some(m) => f(m),
        None => none,
    }
}

unsafe fn input<'a>(ptr: *const u8, len: u32) -> &'a [u8] {
    if len == 0 { &[] } else { std::slice::from_raw_parts(ptr, len as usize) }
}

fn status(r: Result<(), &'static str>) -> i32 {
    if r.is_ok() { 0 } else { -1 }
}

// ---- lifecycle

#[no_mangle]
pub extern "C" fn n2d_init(ram_bytes: u32, timebase_hz: u32, flags: u32) -> i32 {
    let machine = Machine::new(Config { ram_bytes, timebase_hz, deterministic: flags & 1 != 0 });
    let ok = machine.is_some();
    // SAFETY: as in `with`.
    unsafe { *MACHINE.0.get() = machine.map(Box::new) };
    if ok { 0 } else { -1 }
}

#[no_mangle]
pub extern "C" fn n2d_reset() {
    with((), |m| m.reset())
}

/// Unix time that SYSINFO reports as the time of reset. Ignored in deterministic mode.
#[no_mangle]
pub extern "C" fn n2d_set_rtc(lo: u32, hi: u32) {
    with((), |m| m.set_rtc((hi as u64) << 32 | lo as u64))
}

// ---- host buffers

#[no_mangle]
pub extern "C" fn n2d_alloc(len: u32) -> *mut u8 {
    Box::into_raw(vec![0u8; len as usize].into_boxed_slice()) as *mut u8
}

#[no_mangle]
pub unsafe extern "C" fn n2d_free(ptr: *mut u8, len: u32) {
    drop(Box::from_raw(std::ptr::slice_from_raw_parts_mut(ptr, len as usize)))
}

#[no_mangle]
pub unsafe extern "C" fn n2d_load_rom(ptr: *const u8, len: u32) -> i32 {
    with(-1, |m| status(m.load_rom(input(ptr, len))))
}

#[no_mangle]
pub unsafe extern "C" fn n2d_load_ram(addr: u32, ptr: *const u8, len: u32) -> i32 {
    with(-1, |m| status(m.load(addr, input(ptr, len))))
}

#[no_mangle]
pub unsafe extern "C" fn n2d_load_elf(ptr: *const u8, len: u32) -> i32 {
    with(-1, |m| status(m.load_elf(input(ptr, len))))
}

/// Takes ownership of the buffer on success.
#[no_mangle]
pub unsafe extern "C" fn n2d_disk_attach(ptr: *mut u8, len: u32) -> i32 {
    if len % 512 != 0 {
        return -1;
    }
    with(-1, |m| {
        let image = Box::from_raw(std::ptr::slice_from_raw_parts_mut(ptr, len as usize));
        m.blk.attach(image.into_vec());
        0
    })
}

#[no_mangle]
pub extern "C" fn n2d_disk_ptr() -> *mut u8 {
    with(std::ptr::null_mut(), |m| m.blk.image.as_mut_ptr())
}
#[no_mangle]
pub extern "C" fn n2d_disk_len() -> u32 {
    with(0, |m| m.blk.image.len() as u32)
}
#[no_mangle]
pub extern "C" fn n2d_disk_dirty_seq() -> u32 {
    with(0, |m| m.blk.dirty_seq)
}

// ---- run

#[no_mangle]
pub extern "C" fn n2d_run(max_instructions: u32) -> u32 {
    with(Status::HaltFail as u32, |m| m.run(max_instructions) as u32)
}
#[no_mangle]
pub extern "C" fn n2d_advance(ticks: u32) {
    with((), |m| m.advance(ticks))
}
#[no_mangle]
pub extern "C" fn n2d_mtime_lo() -> u32 {
    with(0, |m| m.mtime() as u32)
}
#[no_mangle]
pub extern "C" fn n2d_mtime_hi() -> u32 {
    with(0, |m| (m.mtime() >> 32) as u32)
}
#[no_mangle]
pub extern "C" fn n2d_exit_code() -> u32 {
    with(0, |m| m.exit_code())
}

// ---- console

#[no_mangle]
pub unsafe extern "C" fn n2d_uart_read(ptr: *mut u8, max: u32) -> u32 {
    with(0, |m| {
        let n = m.uart.tx.len().min(max as usize);
        for (i, b) in m.uart.tx.drain(..n).enumerate() {
            ptr.add(i).write(b);
        }
        n as u32
    })
}
#[no_mangle]
pub unsafe extern "C" fn n2d_uart_write(ptr: *const u8, len: u32) {
    with((), |m| input(ptr, len).iter().for_each(|&b| m.event_now(EVENT_UART, b as u32)))
}

// ---- video

#[no_mangle]
pub extern "C" fn n2d_fb_ptr() -> *const u8 {
    with(std::ptr::null(), |m| m.frame().0.as_ptr())
}
#[no_mangle]
pub extern "C" fn n2d_fb_width() -> u32 {
    with(0, |m| m.frame().1)
}
#[no_mangle]
pub extern "C" fn n2d_fb_height() -> u32 {
    with(0, |m| m.frame().2)
}
#[no_mangle]
pub extern "C" fn n2d_fb_seq() -> u32 {
    with(0, |m| m.fb.seq)
}

// ---- input

#[no_mangle]
pub extern "C" fn n2d_input_push(event: u32) {
    with((), |m| m.event_now(EVENT_INPUT, event))
}
#[no_mangle]
pub extern "C" fn n2d_event_at(mtime_lo: u32, mtime_hi: u32, kind: u32, value: u32) {
    with((), |m| m.event_at((mtime_hi as u64) << 32 | mtime_lo as u64, kind, value))
}

// ---- audio

#[no_mangle]
pub extern "C" fn n2d_audio_rate() -> u32 {
    with(0, |m| m.audio.rate)
}
#[no_mangle]
pub unsafe extern "C" fn n2d_audio_read(ptr: *mut i16, max_frames: u32) -> u32 {
    with(0, |m| {
        m.audio_sync();
        let n = m.audio.played.len().min(max_frames as usize);
        for (i, f) in m.audio.played.drain(..n).enumerate() {
            ptr.add(2 * i).write_unaligned(f as i16);
            ptr.add(2 * i + 1).write_unaligned((f >> 16) as i16);
        }
        n as u32
    })
}

// ---- network

/// Next frame sent by the guest; cut to `max` bytes if longer. 0 = none.
#[no_mangle]
pub unsafe extern "C" fn n2d_net_tx_read(ptr: *mut u8, max: u32) -> u32 {
    with(0, |m| match m.net.tx_queue.pop_front() {
        Some(f) => {
            let n = f.len().min(max as usize);
            std::ptr::copy_nonoverlapping(f.as_ptr(), ptr, n);
            n as u32
        }
        None => 0,
    })
}
#[no_mangle]
pub unsafe extern "C" fn n2d_net_rx_write(ptr: *const u8, len: u32) -> i32 {
    with(-1, |m| if m.net_receive(input(ptr, len).to_vec()) { 0 } else { -1 })
}

/// Plug in the built-in gateway (LAN 10.0.2.0/24 with DHCP, DNS and a web server): from then on
/// the two functions above are not needed. Survives `n2d_reset`.
#[no_mangle]
pub extern "C" fn n2d_net_gateway() {
    with((), |m| m.plug_gateway(false))
}

// ---- tracing and debugging

#[no_mangle]
pub extern "C" fn n2d_trace_enable(on: u32) {
    with((), |m| m.set_trace(on != 0))
}
/// The machine pauses (status 0) while 2^20 records wait to be read.
#[no_mangle]
pub unsafe extern "C" fn n2d_trace_read(ptr: *mut TraceRecord, max_records: u32) -> u32 {
    with(0, |m| {
        let records = m.take_trace(max_records as usize);
        for (i, r) in records.iter().enumerate() {
            ptr.add(i).write_unaligned(*r);
        }
        records.len() as u32
    })
}
#[no_mangle]
pub extern "C" fn n2d_reg(i: u32) -> u32 {
    with(0, |m| m.reg(i))
}
#[no_mangle]
pub extern "C" fn n2d_pc() -> u32 {
    with(0, |m| m.pc())
}
#[no_mangle]
pub extern "C" fn n2d_priv() -> u32 {
    with(0, |m| m.prv() as u32)
}
#[no_mangle]
pub extern "C" fn n2d_csr(n: u32) -> u32 {
    with(0, |m| m.csr(n))
}
#[no_mangle]
pub unsafe extern "C" fn n2d_mem_read(addr: u32, ptr: *mut u8, len: u32) -> i32 {
    with(-1, |m| match m.peek(addr, len as usize) {
        Some(b) => {
            std::ptr::copy_nonoverlapping(b.as_ptr(), ptr, b.len());
            0
        }
        None => -1,
    })
}
