//! User mode through the real command line.
#![cfg(unix)]
mod common;
use common::*;
use n2d_defs::*;
use std::io::Write;
use std::path::PathBuf;
use std::process::{Command, Output, Stdio};

const TEXT: u32 = N2D_USER_TEXT_BASE;
const A7: u32 = 17;
const SP: u32 = 2;

fn temp(name: &str) -> PathBuf {
    std::env::temp_dir().join(format!("n2d-emu-test-{}-{name}", std::process::id()))
}

fn run_user(name: &str, a: &Asm, args: &[&str], stdin: &[u8]) -> Output {
    let path = temp(name);
    std::fs::write(&path, elf(a, TEXT, 64)).unwrap();
    let mut child = Command::new(env!("CARGO_BIN_EXE_n2d-emu"))
        .arg("--user")
        .arg(&path)
        .args(args)
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .stderr(Stdio::piped())
        .spawn()
        .unwrap();
    child.stdin.take().unwrap().write_all(stdin).unwrap();
    let out = child.wait_with_output().unwrap();
    std::fs::remove_file(path).unwrap();
    out
}

fn sys(a: &mut Asm, n: u32) {
    a.ops(&[addi(A7, 0, n as i32), ECALL]);
}

#[test]
fn arguments_read_write_exit() {
    let mut a = asm();
    // write(1, argv[1], 3); n = read(0, buf, 100); write(1, buf, n); exit(argc + n)
    let buf = TEXT + 0x400;
    a.ops(&[lw(S0, 0, SP), lw(A1, 8, SP), addi(A0, 0, 1), addi(A2, 0, 3)]);
    sys(&mut a, SYS_WRITE);
    a.li(A1, buf).ops(&[addi(A0, 0, 0), addi(A2, 0, 100)]);
    sys(&mut a, SYS_READ);
    a.ops(&[addi(S1, A0, 0), addi(A2, A0, 0), addi(A0, 0, 1)]).li(A1, buf);
    sys(&mut a, SYS_WRITE);
    a.op(add(A0, S0, S1));
    sys(&mut a, SYS_EXIT);
    a.at(0x800);
    let o = run_user("rw", &a, &["abc", "x"], b"hello");
    assert_eq!((o.status.code(), o.stdout.as_slice()), (Some(3 + 5), b"abchello".as_slice()));
}

#[test]
fn brk_grows_and_errors_are_negative() {
    let mut a = asm();
    a.op(addi(A0, 0, 0));
    sys(&mut a, SYS_BRK);
    a.op(addi(S0, A0, 0)).li(T0, 0x10_0000).op(add(A0, A0, T0));
    sys(&mut a, SYS_BRK);
    a.ops(&[addi(T1, 0, 7), sw(T1, -4, A0), lw(S1, -4, A0)]); // s1 = 7
    a.op(addi(A0, 0, 99)); // close(99) = -EBADF
    sys(&mut a, SYS_CLOSE);
    a.op(add(S1, S1, A0)); // 7 - 9
    a.op(addi(A0, S1, 0));
    sys(&mut a, SYS_EXIT_GROUP);
    assert_eq!(run_user("brk", &a, &[], b"").status.code(), Some(254));
}

#[test]
fn files() {
    let path = temp("file");
    std::fs::write(&path, "0123456789").unwrap();
    let mut a = asm();
    // fd = openat(AT_FDCWD, argv[1], O_RDWR); lseek(fd, -4, SEEK_END); write(fd, argv[2], 2)
    a.ops(&[lw(A1, 8, SP), addi(A0, 0, -100), addi(A2, 0, 2)]);
    sys(&mut a, SYS_OPENAT);
    a.ops(&[addi(S0, A0, 0), addi(A1, 0, -4), addi(A2, 0, 2)]);
    sys(&mut a, SYS_LSEEK);
    a.ops(&[addi(S1, A0, 0), addi(A0, S0, 0), lw(A1, 12, SP), addi(A2, 0, 2)]);
    sys(&mut a, SYS_WRITE);
    // fstat(fd, buf); exit(fd * 16 + offset + size)
    a.op(addi(A0, S0, 0)).li(A1, TEXT + 0x400);
    sys(&mut a, SYS_FSTAT);
    a.li(A1, TEXT + 0x400).ops(&[lw(A0, 28, A1), add(A0, A0, S1)]);
    a.ops(&[add(S0, S0, S0); 4]).op(add(A0, A0, S0));
    sys(&mut a, SYS_EXIT);
    a.at(0x800);
    let o = run_user("files", &a, &[path.to_str().unwrap(), "ab"], b"");
    let content = std::fs::read_to_string(&path).unwrap();
    std::fs::remove_file(path).unwrap();
    assert_eq!((o.status.code(), content.as_str()), (Some(3 * 16 + 6 + 10), "012345ab89"));
}

#[test]
fn faults_look_like_signals() {
    let code = |name: &str, insns: &[u32]| run_user(name, asm().ops(insns), &[], b"").status.code();
    assert_eq!(code("segv", &[lw(A0, 0, 0)]), Some(128 + 11));
    assert_eq!(code("ill", &[0]), Some(128 + 4));
    assert_eq!(code("trap", &[EBREAK]), Some(128 + 5));
    assert_eq!(code("bus", &[lw(A0, 1, SP)]), Some(128 + 7));
    // Privileged state is out of reach.
    assert_eq!(code("csr", &[csrrs(A0, 0x300, 0)]), Some(128 + 4));
}
