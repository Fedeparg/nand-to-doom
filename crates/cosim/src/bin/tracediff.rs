//! `n2d-tracediff A B [--context N]`: compare two text traces; exit 0 = identical, 1 = different, 2 = error or both empty.
use n2d_cosim::{diff, read_text, Diff, TraceRecord};
use std::{fs::File, io::BufReader, process::exit};

fn main() {
    let mut files = Vec::new();
    let mut context = 8;
    let mut args = std::env::args().skip(1);
    while let Some(a) = args.next() {
        if a == "--context" {
            context = args.next().and_then(|n| n.parse().ok()).unwrap_or_else(|| usage());
        } else {
            files.push(a);
        }
    }
    let [a, b] = files.as_slice() else { usage() };
    let open = |p: &String| {
        read_text(BufReader::new(File::open(p).unwrap_or_else(|e| {
            eprintln!("{p}: {e}");
            exit(2)
        })))
    };
    match diff(open(a), open(b), context) {
        Err(e) => {
            eprintln!("{e}");
            exit(2)
        }
        Ok(Diff::Same(0)) => {
            eprintln!("n2d-tracediff: both traces are empty, nothing was compared");
            exit(2)
        }
        Ok(Diff::Same(n)) => println!("identical: {n} records"),
        Ok(Diff::At { record, left, right, context }) => {
            let show = |r: Option<TraceRecord>| r.map_or("<end of trace>".to_string(), |r| r.to_string());
            println!("first difference at record {record}");
            for c in context {
                println!("  {c}");
            }
            println!("< {}\n> {}", show(left), show(right));
            exit(1)
        }
    }
}

fn usage() -> ! {
    eprintln!("usage: n2d-tracediff A B [--context N]");
    exit(2)
}
