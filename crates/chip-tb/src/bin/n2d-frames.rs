//! `n2d-frames`: finds moments worth a picture with the fast emulator, whose time is the circuit's.
use chip_tb::capture::Indexed;
use n2d_emu::{Config, Machine, Status};

const USAGE: &str = "\
usage: n2d-frames ROM DISK TO [POINTER PALETTE FROM]

Boots from ROM and disk and prints, for every frame presented until `mtime` reaches TO:
  frame N MTIME CHANGED                 CHANGED = pixels that differ from the frame before
With POINTER and PALETTE, virtual addresses in hexadecimal (see --indexed of n2d-chip), also what happens from FROM on
to the picture that a program prepares in its own memory:
  drawing N MTIME CHANGED KEPT          N = frames presented so far; CHANGED since the last such line;
                                        KEPT = pixels that are as they were when frame N was presented";

fn main() {
    let a: Vec<String> = std::env::args().skip(1).collect();
    if a.len() != 3 && a.len() != 6 {
        eprintln!("{USAGE}");
        std::process::exit(2);
    }
    let read = |p: &str| std::fs::read(p).unwrap_or_else(|e| panic!("{p}: {e}"));
    let number = |s: &str| s.parse::<u64>().expect("a number");
    let address = |s: &str| u32::from_str_radix(s.trim_start_matches("0x"), 16).expect("an address");
    let to = number(&a[2]);
    let watch = (a.len() == 6).then(|| (Indexed { pointer: address(&a[3]), palette: address(&a[4]) }, number(&a[5])));
    let mut m = Machine::new(Config { deterministic: true, ..Config::default() }).expect("no memory");
    m.load_rom(&read(&a[0])).unwrap();
    m.blk.attach(read(&a[1]));
    let (mut seq, mut last, mut drawn, mut shown) = (0, vec![], vec![], vec![]);
    while m.mtime() < to && m.run(5000) == Status::Budget {
        let picture = watch.filter(|w| m.mtime() >= w.1).and_then(|w| drawing(&m, w.0));
        if m.fb.seq != seq {
            seq = m.fb.seq;
            let now = m.frame().0.to_vec();
            println!("frame {seq} {} {}", m.mtime(), differ(&now, &last, 4));
            last = now;
            shown.clone_from(&drawn);
        }
        if let Some(p) = picture {
            let changed = differ(&p, &drawn, 1);
            if changed > 0 {
                println!("drawing {seq} {} {changed} {}", m.mtime(), p.len() - differ(&p, &shown, 1));
            }
            if shown.is_empty() {
                shown.clone_from(&p);
            }
            drawn = p;
        }
    }
}

fn drawing(m: &Machine, what: Indexed) -> Option<Vec<u8>> {
    let word = |a| m.peek(a, 4).map(|b| u32::from_le_bytes([b[0], b[1], b[2], b[3]]));
    let satp = m.csr(0x180);
    let (_, w, h) = m.frame();
    let [picture, _] = what.locate(word, (satp >> 31 != 0).then_some(satp & 0x3f_ffff)?, w * h)?;
    Some(picture.iter().flat_map(|&(a, n)| m.peek(a, n as usize).unwrap_or(&[]).to_vec()).collect())
}

fn differ(a: &[u8], b: &[u8], size: usize) -> usize {
    if a.len() != b.len() { a.len() / size } else { a.chunks(size).zip(b.chunks(size)).filter(|(a, b)| a != b).count() }
}
