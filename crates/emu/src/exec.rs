//! The interpreter loop.
use crate::decode::{decode, Code, Op, PAGE_WORDS};
use crate::machine::Machine;
use crate::mmu::{Access, DATA_ENTRIES};

/// A synchronous exception or interrupt: `mcause` and `mtval` values.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Trap {
    pub cause: u32,
    pub tval: u32,
}

impl Machine {
    /// Retire up to `budget` instructions (at least one unless it traps), updating `pc`, `mtime`
    /// and registers. Returns early after a trap and after anything that can change interrupt
    /// lines, the privilege mode, translation or decoded code (`dirty` tells `run` to look).
    ///
    /// With `TRACE`, stores are noted in `traced_store`.
    ///
    /// # Safety
    /// The raw pointers used here are derived from `self` and stay valid because:
    /// - register numbers from `decode` are at most 32 and `x` has 64 entries;
    /// - TLB entries only map pages inside `mem`, which never moves;
    /// - decoded pages are freed only by `fetch_page` (called when no `ip` is live), by host calls
    ///   between runs, or by a store to a decoded page, after which this function returns;
    /// - `ip` stays in its page: sequential flow ends at the `PageEnd` sentinel and the local
    ///   branch forms were range-checked by the decoder.
    pub(crate) unsafe fn exec<const TRACE: bool>(&mut self, budget: u32) {
        let end = self.mtime + budget as u64;
        // Instructions still allowed, not counting the one in progress.
        let mut n = budget;
        let mut pc = self.pc;
        let x = self.x.as_mut_ptr();
        let fetch_ctx = self.fetch_ctx();
        let data_ctx = self.data_ctx();
        let read_tlb = self.tlb.read[data_ctx].as_ptr();
        let write_tlb = self.tlb.write[data_ctx].as_ptr();

        // Stop before the instruction in progress / after it, and report.
        macro_rules! trap {
            ($pc:expr, $trap:expr) => {{
                let t: Trap = $trap;
                self.pc = $pc;
                self.mtime = end - n as u64 - 1;
                self.take_trap(t);
                return;
            }};
        }

        'page: loop {
            if n == 0 {
                break;
            }
            let (page, base) = match self.fetch_page(pc, fetch_ctx) {
                Ok(p) => p,
                Err(t) => {
                    n -= 1;
                    trap!(pc, t)
                }
            };
            let page_va = pc & 0xffff_f000;
            let mut ip = page.add((pc >> 2) as usize % PAGE_WORDS);

            macro_rules! here {
                () => {
                    page_va.wrapping_add((ip as usize - page as usize) as u32 / 2)
                };
            }
            macro_rules! goto {
                ($target:expr) => {{
                    let target: u32 = $target;
                    if target & 0xffff_f000 == page_va {
                        ip = page.add((target >> 2) as usize % PAGE_WORDS);
                        continue;
                    }
                    pc = target;
                    continue 'page;
                }};
            }

            loop {
                if n == 0 {
                    pc = here!();
                    break 'page;
                }
                n -= 1;
                let op: Op = *ip;
                macro_rules! rs1 {
                    () => {
                        *x.add(op.rs1 as usize)
                    };
                }
                macro_rules! rs2 {
                    () => {
                        *x.add(op.rs2 as usize)
                    };
                }
                macro_rules! set {
                    ($v:expr) => {{
                        let v: u32 = $v;
                        *x.add(op.rd as usize) = v;
                        ip = ip.add(1);
                    }};
                }
                macro_rules! branch {
                    ($cond:expr) => {{
                        if $cond {
                            let target = here!().wrapping_add(op.imm);
                            if target & 3 != 0 {
                                trap!(here!(), Trap { cause: 0, tval: target });
                            }
                            goto!(target);
                        }
                        ip = ip.add(1);
                    }};
                }
                macro_rules! branch_local {
                    ($cond:expr) => {
                        ip = ip.offset(if $cond { op.imm as i32 as isize } else { 1 })
                    };
                }
                // After a slow-path operation: leave if it changed anything the loop depends on.
                macro_rules! finish_slow {
                    ($leave:expr) => {
                        ip = ip.add(1);
                        if $leave || self.dirty {
                            pc = here!();
                            break 'page;
                        }
                    };
                }
                macro_rules! load {
                    ($ty:ty, $size:expr, $conv:expr) => {{
                        let va = rs1!().wrapping_add(op.imm);
                        let e = &*read_tlb.add((va >> 12) as usize % DATA_ENTRIES);
                        if e.tag == va & (0xffff_f000 | ($size - 1)) {
                            let p = (va as usize).wrapping_add(e.delta) as *const $ty;
                            #[allow(clippy::redundant_closure_call)]
                            {
                                set!($conv(p.read_unaligned()));
                            }
                        } else {
                            self.mtime = end - n as u64 - 1;
                            match self.load_slow(va, $size, data_ctx) {
                                Ok(v) => {
                                    #[allow(clippy::redundant_closure_call)]
                                    {
                                        *x.add(op.rd as usize) = $conv(v as $ty);
                                    }
                                    finish_slow!(false);
                                }
                                Err(t) => trap!(here!(), t),
                            }
                        }
                    }};
                }
                macro_rules! store {
                    ($ty:ty, $size:expr) => {{
                        let va = rs1!().wrapping_add(op.imm);
                        let v = rs2!();
                        if TRACE {
                            self.traced_store = Some((va, $size as u8, v));
                        }
                        let e = &*write_tlb.add((va >> 12) as usize % DATA_ENTRIES);
                        if e.tag == va & (0xffff_f000 | ($size - 1)) {
                            let p = (va as usize).wrapping_add(e.delta) as *mut $ty;
                            p.write_unaligned(v as $ty);
                            ip = ip.add(1);
                        } else {
                            self.mtime = end - n as u64 - 1;
                            match self.store_slow(va, $size, v, data_ctx) {
                                Ok(code) => {
                                    finish_slow!(code);
                                }
                                Err(t) => trap!(here!(), t),
                            }
                        }
                    }};
                }

                match op.code {
                    Code::Undecoded => {
                        let index = ip.offset_from(page) as usize;
                        *ip = decode(self.mem.get(base + index * 4, 4), index);
                        n += 1;
                    }
                    Code::PageEnd => {
                        n += 1;
                        pc = page_va.wrapping_add(0x1000);
                        continue 'page;
                    }
                    Code::Illegal => trap!(here!(), Trap { cause: 2, tval: op.imm }),
                    Code::Nop => ip = ip.add(1),
                    Code::Li => set!(op.imm),
                    Code::Auipc => set!(here!().wrapping_add(op.imm)),

                    Code::Jal => {
                        let from = here!();
                        let target = from.wrapping_add(op.imm);
                        if target & 3 != 0 {
                            trap!(from, Trap { cause: 0, tval: target });
                        }
                        *x.add(op.rd as usize) = from.wrapping_add(4);
                        goto!(target);
                    }
                    Code::JalL => {
                        *x.add(op.rd as usize) = here!().wrapping_add(4);
                        ip = ip.offset(op.imm as i32 as isize);
                    }
                    Code::Jalr => {
                        let from = here!();
                        let target = rs1!().wrapping_add(op.imm) & !1;
                        if target & 3 != 0 {
                            trap!(from, Trap { cause: 0, tval: target });
                        }
                        *x.add(op.rd as usize) = from.wrapping_add(4);
                        goto!(target);
                    }

                    Code::Beq => branch!(rs1!() == rs2!()),
                    Code::Bne => branch!(rs1!() != rs2!()),
                    Code::Blt => branch!((rs1!() as i32) < rs2!() as i32),
                    Code::Bge => branch!(rs1!() as i32 >= rs2!() as i32),
                    Code::Bltu => branch!(rs1!() < rs2!()),
                    Code::Bgeu => branch!(rs1!() >= rs2!()),
                    Code::BeqL => branch_local!(rs1!() == rs2!()),
                    Code::BneL => branch_local!(rs1!() != rs2!()),
                    Code::BltL => branch_local!((rs1!() as i32) < rs2!() as i32),
                    Code::BgeL => branch_local!(rs1!() as i32 >= rs2!() as i32),
                    Code::BltuL => branch_local!(rs1!() < rs2!()),
                    Code::BgeuL => branch_local!(rs1!() >= rs2!()),

                    Code::Lb => load!(u8, 1, |v: u8| v as i8 as u32),
                    Code::Lh => load!(u16, 2, |v: u16| v as i16 as u32),
                    Code::Lw => load!(u32, 4, |v: u32| v),
                    Code::Lbu => load!(u8, 1, |v: u8| v as u32),
                    Code::Lhu => load!(u16, 2, |v: u16| v as u32),
                    Code::Sb => store!(u8, 1),
                    Code::Sh => store!(u16, 2),
                    Code::Sw => store!(u32, 4),

                    Code::Addi => set!(rs1!().wrapping_add(op.imm)),
                    Code::Slti => set!(((rs1!() as i32) < op.imm as i32) as u32),
                    Code::Sltiu => set!((rs1!() < op.imm) as u32),
                    Code::Xori => set!(rs1!() ^ op.imm),
                    Code::Ori => set!(rs1!() | op.imm),
                    Code::Andi => set!(rs1!() & op.imm),
                    Code::Slli => set!(rs1!() << (op.imm & 31)),
                    Code::Srli => set!(rs1!() >> (op.imm & 31)),
                    Code::Srai => set!((rs1!() as i32 >> (op.imm & 31)) as u32),

                    Code::Add => set!(rs1!().wrapping_add(rs2!())),
                    Code::Sub => set!(rs1!().wrapping_sub(rs2!())),
                    Code::Sll => set!(rs1!() << (rs2!() & 31)),
                    Code::Slt => set!(((rs1!() as i32) < rs2!() as i32) as u32),
                    Code::Sltu => set!((rs1!() < rs2!()) as u32),
                    Code::Xor => set!(rs1!() ^ rs2!()),
                    Code::Srl => set!(rs1!() >> (rs2!() & 31)),
                    Code::Sra => set!((rs1!() as i32 >> (rs2!() & 31)) as u32),
                    Code::Or => set!(rs1!() | rs2!()),
                    Code::And => set!(rs1!() & rs2!()),

                    Code::Mul => set!(rs1!().wrapping_mul(rs2!())),
                    Code::Mulh => set!((rs1!() as i32 as i64 * rs2!() as i32 as i64 >> 32) as u32),
                    Code::Mulhsu => set!((rs1!() as i32 as i64 * rs2!() as i64 >> 32) as u32),
                    Code::Mulhu => set!((rs1!() as u64 * rs2!() as u64 >> 32) as u32),
                    Code::Div => set!(match rs2!() {
                        0 => u32::MAX,
                        d => (rs1!() as i32).wrapping_div(d as i32) as u32,
                    }),
                    Code::Divu => set!(rs1!().checked_div(rs2!()).unwrap_or(u32::MAX)),
                    Code::Rem => set!(match rs2!() {
                        0 => rs1!(),
                        d => (rs1!() as i32).wrapping_rem(d as i32) as u32,
                    }),
                    Code::Remu => set!(rs1!().checked_rem(rs2!()).unwrap_or(rs1!())),

                    Code::Amo => match self.amo(&op, data_ctx) {
                        Ok(code) => {
                            finish_slow!(code);
                        }
                        Err(t) => trap!(here!(), t),
                    },
                    Code::System => {
                        let from = here!();
                        self.pc = from.wrapping_add(4);
                        self.mtime = end - n as u64 - 1;
                        match self.system(op.imm) {
                            Ok(()) => {
                                // May have moved `pc` (xRET) or changed the translation context.
                                pc = self.pc;
                                if self.dirty {
                                    break 'page;
                                }
                                continue 'page; // SFENCE.VMA may have dropped this very page
                            }
                            Err(t) => trap!(from, t),
                        }
                    }
                }
            }
        }
        self.pc = pc;
        self.mtime = end - n as u64;
    }

    /// LR.W, SC.W and AMO*.W. Returns true if decoded code may have changed.
    fn amo(&mut self, op: &Op, ctx: usize) -> Result<bool, Trap> {
        let va = self.x[op.rs1 as usize];
        let src = self.x[op.rs2 as usize];
        let kind = op.imm >> 27;
        let access = if kind == 2 { Access::Load } else { Access::Store };
        if va & 3 != 0 {
            return Err(Trap { cause: if kind == 2 { 4 } else { 6 }, tval: va });
        }
        let pa = self.translate(va, access, ctx)?;
        // Atomics need memory: devices and (for writes) the ROM refuse them.
        let off = self.mem.offset(pa).filter(|&o| kind == 2 || o >= crate::mmu::FB_OFF);
        let off = off.ok_or(access.access_fault(va))?;
        let old = self.mem.get(off, 4);
        let (result, new) = match kind {
            0x02 => {
                self.reservation = Some(off);
                (old, None)
            }
            0x03 => {
                let ok = self.reservation.take() == Some(off);
                (!ok as u32, ok.then_some(src))
            }
            0x00 => (old, Some(old.wrapping_add(src))),
            0x01 => (old, Some(src)),
            0x04 => (old, Some(old ^ src)),
            0x08 => (old, Some(old | src)),
            0x0c => (old, Some(old & src)),
            0x10 => (old, Some((old as i32).min(src as i32) as u32)),
            0x14 => (old, Some((old as i32).max(src as i32) as u32)),
            0x18 => (old, Some(old.min(src))),
            _ => (old, Some(old.max(src))),
        };
        let code = new.is_some_and(|v| self.store_mem(off, 4, v));
        if self.trace_on() {
            self.traced_store = new.map(|v| (va, 4, v));
        }
        self.x[op.rd as usize] = result;
        Ok(code)
    }
}
