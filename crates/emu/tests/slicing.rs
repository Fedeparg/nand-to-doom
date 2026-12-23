//! Boots a real kernel several times with the run cut into random slices: the traces must be equal.
//!
//!   N2D_KERNEL=$PWD/build/target-n2d/kernel.elf cargo test --release -p n2d-emu --test slicing -- --ignored
use n2d_emu::machine::{EVENT_INPUT, EVENT_UART};
use n2d_emu::{Config, Machine, Status};
use std::hash::{Hash, Hasher};

const TICKS: u64 = 40_000_000;

struct Summary {
    /// Hash of all trace records after each checkpoint, to say roughly where runs part.
    hashes: Vec<u64>,
    records: u64,
    end: (u64, u64, u32, Vec<u32>),
    uart: Vec<u8>,
}

fn boot(image: &[u8], traced: bool, mut slice: impl FnMut() -> u32) -> Summary {
    let mut m = Machine::new(Config::default()).unwrap();
    m.load_elf(image).unwrap();
    m.plug_gateway(Default::default());
    let typed = b"echo hello\nls /\nls /bin | wc\n";
    for (i, b) in typed.iter().enumerate() {
        m.event_at(20_000_000 + 300_001 * i as u64, EVENT_UART, *b as u32);
    }
    for i in 0..50 {
        m.event_at(1_000_000 + 77_777 * i, EVENT_INPUT, 0x0100_0004);
    }
    m.set_trace(traced);
    let mut h = std::collections::hash_map::DefaultHasher::new();
    let (mut hashes, mut records) = (Vec::new(), 0);
    while m.mtime() < TICKS {
        let left = (TICKS - m.mtime()).min(1 << 19) as u32;
        let status = m.run(slice().min(left));
        for r in m.take_trace(usize::MAX) {
            (r.kind, r.prv, r.rd, r.st_size, r.pc, r.insn).hash(&mut h);
            (r.rd_val, r.st_addr, r.st_val, r.cause, r.tval).hash(&mut h);
            records += 1;
            if records % 1_000_000 == 0 {
                hashes.push(h.finish());
            }
        }
        if status != Status::Budget {
            break;
        }
    }
    hashes.push(h.finish());
    let regs = (0..32).map(|i| m.reg(i)).chain([0x300, 0x304, 0x344, 0x141, 0x142, 0x180].map(|n| m.csr(n))).collect();
    Summary { hashes, records, end: (m.mtime(), m.retired(), m.pc(), regs), uart: m.uart.tx.iter().copied().collect() }
}

#[test]
#[ignore = "needs a kernel: set N2D_KERNEL"]
fn kernel_boot_does_not_depend_on_slicing() {
    let path = std::env::var("N2D_KERNEL").expect("N2D_KERNEL=path of kernel.elf");
    let image = std::fs::read(path).unwrap();
    let whole = boot(&image, true, || u32::MAX);
    println!("{} records, uart: {}", whole.records, String::from_utf8_lossy(&whole.uart));
    assert!(whole.records > 1_000_000 && !whole.uart.is_empty());
    let mut seed = 1u64;
    let mut random = move |max: u64| {
        seed = seed.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407);
        ((seed >> 33) % max) as u32
    };
    for max in [3, 1000, 100_000] {
        for traced in [true, false] {
            let s = boot(&image, traced, || random(max));
            if traced {
                assert_eq!(s.hashes, whole.hashes, "slices up to {max}");
            }
            assert_eq!(s.end, whole.end, "slices up to {max}, traced {traced}");
            assert!(s.uart == whole.uart);
        }
    }
}
