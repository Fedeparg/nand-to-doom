//! The C ABI end to end. One test: the surface drives a single global machine.
mod common;
use common::*;
use n2d_defs::*;
use n2d_emu::capi::*;

/// Copy `data` into a buffer from `n2d_alloc`.
unsafe fn buffer(data: &[u8]) -> (*mut u8, u32) {
    let p = n2d_alloc(data.len() as u32);
    std::ptr::copy_nonoverlapping(data.as_ptr(), p, data.len());
    (p, data.len() as u32)
}

#[test]
fn whole_surface() {
    let mut a = asm();
    a.li(S0, N2D_UART_BASE).ops(&[addi(T0, 0, 'A' as i32), sb(T0, 0, S0), sb(T0, 0, S0)]);
    a.li(S1, N2D_BLK_BASE).ops(&[addi(T0, 0, 1), sw(T0, 4, S1), addi(T0, 0, 2), sw(T0, 8, S1)]); // write sector 1
    a.li(S1, N2D_AUDIO_BASE).li(T0, 0xfffe_0005).op(sw(T0, 4, S1));
    a.li(S1, N2D_NET_BASE).ops(&[addi(T0, 0, 60), sw(T0, 8, S1)]);
    a.li(S1, N2D_FB_BASE).ops(&[sw(0, 8, S1), addi(T0, 0, 1)]);
    a.csr(0x304, 1 << 3).op(WFI); // idle for ever
    a.halt();
    unsafe {
        assert_eq!(n2d_run(10), 3); // no machine yet
        let null = std::ptr::null_mut();
        assert_eq!(n2d_disk_attach(null, 0), -1);
        assert_eq!(n2d_load_rom(null, 4), -1);
        assert_eq!(n2d_init(8 << 20, 0, 0), 0);
        n2d_set_rtc(1, 2);
        // Bad pointers from the host are refused; no pointer and no length is an empty buffer.
        assert_eq!(n2d_load_rom(null, 4), -1);
        assert_eq!(n2d_load_ram(RAM, null, 4), -1);
        assert_eq!(n2d_load_elf(null, 100), -1);
        assert_eq!(n2d_net_rx_write(null, 60), -1);
        n2d_uart_write(null, 1);
        assert_eq!(n2d_disk_attach(null, 512), -1);
        assert_eq!((n2d_disk_attach(null, 0), n2d_disk_len()), (0, 0)); // no disk
        assert_eq!(n2d_mem_read(RAM, null, 4), -1);
        n2d_free(null, 5);
        let (p, n) = buffer(&elf(&a, RAM, 0));
        assert_eq!(n2d_load_elf(p, n), 0);
        assert_eq!(n2d_load_elf(p, 20), -1);
        assert_eq!(n2d_load_ram(0, p, n), -1);
        n2d_free(p, n);
        let (p, n) = buffer(&[7; 1024]);
        assert_eq!(n2d_disk_attach(p, 1000), -1);
        assert_eq!(n2d_disk_attach(p, n), 0);
        assert_eq!((n2d_disk_ptr(), n2d_disk_len(), n2d_disk_dirty_seq()), (p, 1024, 0));

        n2d_trace_enable(1);
        assert_eq!(n2d_run(1_000_000), 1);
        let mut records = [n2d_cosim::TraceRecord::default(); 4];
        assert_eq!(n2d_trace_read(records.as_mut_ptr(), 4), 4);
        assert_eq!(records[2].to_string(), format!("3 80000000 {:08x} x08=10000000", lui(S0, N2D_UART_BASE)));
        n2d_trace_enable(0);
        assert_eq!(n2d_trace_read(records.as_mut_ptr(), 4), 0);

        let mut buf = [0u8; 2048];
        assert_eq!(n2d_uart_read(buf.as_mut_ptr(), 1), 1);
        assert_eq!(n2d_uart_read(buf.as_mut_ptr(), 100), 1);
        assert_eq!((buf[0], n2d_uart_read(buf.as_mut_ptr(), 100)), (b'A', 0));
        assert_eq!(n2d_disk_dirty_seq(), 1);
        let mut sectors = [9u32; 2];
        assert_eq!((n2d_disk_take_dirty(sectors.as_mut_ptr(), 0), n2d_disk_take_dirty(null.cast(), 2)), (0, 0));
        assert_eq!((n2d_disk_take_dirty(sectors.as_mut_ptr(), 2), sectors), (1, [1, 9])); // it was still there
        assert_eq!(n2d_disk_take_dirty(sectors.as_mut_ptr(), 2), 0);
        assert_eq!(std::slice::from_raw_parts(n2d_disk_ptr(), 1024)[510..514], [7, 7, 0, 0]);
        assert_eq!((n2d_fb_seq(), n2d_fb_width(), n2d_fb_height()), (1, 640, 480));
        assert!(!n2d_fb_ptr().is_null());
        assert_eq!(n2d_net_tx_read(buf.as_mut_ptr(), 2048), 60);
        assert_eq!(n2d_net_tx_read(buf.as_mut_ptr(), 2048), 0);
        assert_eq!((n2d_net_rx_write(buf.as_ptr(), 60), n2d_net_rx_write(buf.as_ptr(), 5)), (0, -1));

        let before = n2d_mtime_lo();
        n2d_advance(5000);
        assert_eq!((n2d_mtime_lo() - before, n2d_mtime_hi()), (5000, 0));
        let mut frames = [0i16; 8];
        assert_eq!((n2d_audio_rate(), n2d_audio_read(frames.as_mut_ptr(), 4)), (22050, 1));
        assert_eq!(frames[..2], [5, -2]);

        n2d_uart_write(b"xy".as_ptr(), 2);
        n2d_input_push(1);
        n2d_event_at(before + 6000, 0, 0, 2);
        assert_eq!(n2d_run(100), 0); // an event is scheduled: no longer hopeless
        assert_eq!((n2d_pc(), n2d_priv(), n2d_reg(T0), n2d_csr(0x304)), (RAM + 4 * 28, 3, 1, 8));
        let mut sink = [0u8; 4];
        assert_eq!(n2d_mem_read(RAM, sink.as_mut_ptr(), 4), 0);
        assert_eq!(u32::from_le_bytes(sink), lui(S0, N2D_UART_BASE));
        assert_eq!(n2d_mem_read(0, sink.as_mut_ptr(), 4), -1);
        n2d_reset();
        assert_eq!((n2d_pc(), n2d_mtime_lo(), n2d_exit_code()), (N2D_ROM_BASE, 0, 0));
    }
}
