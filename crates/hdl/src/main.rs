//! Command-line front end: `nhdl FILE TOP` elaborates a module.
fn main() {
    let a: Vec<String> = std::env::args().skip(1).collect();
    let [file, top] = &a[..] else { return eprintln!("usage: nhdl FILE TOP") };
    match n2d_hdl::compile_files(&[file.into()], top, &[]) {
        Ok(c) => println!("{}ok: {} nodes", c.warnings, c.design.g.len()),
        Err(e) => {
            eprint!("{e}");
            std::process::exit(1)
        }
    }
}
