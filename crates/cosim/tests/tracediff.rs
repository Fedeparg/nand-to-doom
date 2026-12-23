//! Exit status of the command line tool.
use std::process::Command;

#[test]
fn empty_traces_are_not_a_match() {
    let dir = std::env::temp_dir().join(format!("n2d-tracediff-{}", std::process::id()));
    std::fs::create_dir_all(&dir).unwrap();
    let file = |name: &str, text: &str| {
        std::fs::write(dir.join(name), text).unwrap();
        dir.join(name)
    };
    let (none, blank) = (file("none", ""), file("blank", "# nothing\n\n"));
    let one = file("one", "3 80000000 00000013\n");
    let run = |a, b| {
        let o = Command::new(env!("CARGO_BIN_EXE_n2d-tracediff")).args([a, b]).output().unwrap();
        (o.status.code(), String::from_utf8(o.stderr).unwrap())
    };
    let (code, message) = run(&none, &blank);
    assert_eq!(code, Some(2));
    assert!(message.contains("both traces are empty"), "{message}");
    assert_eq!(run(&one, &one).0, Some(0));
    assert_eq!(run(&one, &none).0, Some(1));
    std::fs::remove_dir_all(&dir).unwrap();
}
