//! Memory: the host allocation behind ROM, framebuffer and RAM, Sv32 translation, the software
//! TLBs and the decoded-code cache.
use crate::decode::{Op, PAGE_END, PAGE_WORDS, UNDECODED};
use crate::exec::Trap;
use crate::machine::{Machine, MXR};
use n2d_defs::*;
use std::alloc::{alloc_zeroed, dealloc, Layout};

pub const ROM_OFF: usize = 0;
pub const FB_OFF: usize = N2D_ROM_SIZE as usize;
pub const RAM_OFF: usize = FB_OFF + N2D_FBMEM_SIZE as usize;
const PAGE: usize = N2D_PAGE_SIZE as usize;

/// ROM, framebuffer and RAM in one page-aligned, zero-initialised allocation.
pub struct Mem {
    ptr: *mut u8,
    len: usize,
}

// SAFETY: `Mem` owns its allocation.
unsafe impl Send for Mem {}

impl Mem {
    pub fn new(ram: usize) -> Option<Mem> {
        let len = RAM_OFF.checked_add(ram)?;
        // SAFETY: the layout has non-zero size.
        let ptr = unsafe { alloc_zeroed(Layout::from_size_align(len, PAGE).ok()?) };
        (!ptr.is_null()).then_some(Mem { ptr, len })
    }
    pub fn pages(&self) -> usize {
        self.len / PAGE
    }
    /// Offset in the allocation of a physical address, if it is memory.
    #[inline]
    pub fn offset(&self, pa: u64) -> Option<usize> {
        let ram = pa.wrapping_sub(N2D_RAM_BASE as u64);
        if ram < (self.len - RAM_OFF) as u64 {
            return Some(RAM_OFF + ram as usize);
        }
        let fb = pa.wrapping_sub(N2D_FBMEM_BASE as u64);
        if fb < N2D_FBMEM_SIZE as u64 {
            return Some(FB_OFF + fb as usize);
        }
        let rom = pa.wrapping_sub(N2D_ROM_BASE as u64);
        (rom < N2D_ROM_SIZE as u64).then_some(ROM_OFF + rom as usize)
    }
    pub fn bytes(&self) -> &[u8] {
        // SAFETY: ptr/len describe our live, initialised allocation.
        unsafe { std::slice::from_raw_parts(self.ptr, self.len) }
    }
    pub fn bytes_mut(&mut self) -> &mut [u8] {
        // SAFETY: as above, and we hold the only reference.
        unsafe { std::slice::from_raw_parts_mut(self.ptr, self.len) }
    }
    /// Read `size` (1, 2, 4) bytes at an in-range offset, zero-extended.
    #[inline]
    pub fn get(&self, off: usize, size: u32) -> u32 {
        let b = &self.bytes()[off..off + size as usize];
        match size {
            1 => b[0] as u32,
            2 => u16::from_le_bytes([b[0], b[1]]) as u32,
            _ => u32::from_le_bytes([b[0], b[1], b[2], b[3]]),
        }
    }
    #[inline]
    fn set(&mut self, off: usize, size: u32, v: u32) {
        self.bytes_mut()[off..off + size as usize].copy_from_slice(&v.to_le_bytes()[..size as usize]);
    }
}

impl Drop for Mem {
    fn drop(&mut self) {
        // SAFETY: allocated in `new` with this layout.
        unsafe { dealloc(self.ptr, Layout::from_size_align_unchecked(self.len, PAGE)) }
    }
}

// ---------------------------------------------------------------- TLBs

pub const DATA_ENTRIES: usize = 1024;
const FETCH_ENTRIES: usize = 256;
/// No access compares equal to this: tags have bits 11:2 clear.
const INVALID: u32 = 0xffc;

/// `tag` is the virtual page address; host address = virtual address + `delta` (wrapping).
#[derive(Clone, Copy)]
pub struct DataEntry {
    pub tag: u32,
    pub delta: usize,
}
#[derive(Clone, Copy)]
pub struct FetchEntry {
    tag: u32,
    /// Offset of the page in `Mem`.
    base: usize,
    ops: *mut Op,
}

const NO_DATA: DataEntry = DataEntry { tag: INVALID, delta: 0 };
const NO_FETCH: FetchEntry = FetchEntry { tag: INVALID, base: 0, ops: std::ptr::null_mut() };

/// Direct-mapped TLBs, one set per translation context (see `Machine::data_ctx`).
/// A write entry exists only for writable memory pages that hold no decoded code.
pub struct Tlbs {
    pub read: [[DataEntry; DATA_ENTRIES]; 4],
    pub write: [[DataEntry; DATA_ENTRIES]; 4],
    fetch: [[FetchEntry; FETCH_ENTRIES]; 4],
    /// 4 MiB regions of which some entry came from a superpage.
    super_regions: [u32; 32],
}

// SAFETY: the raw pointers refer to the `CodeCache` owned by the same `Machine`.
unsafe impl Send for Tlbs {}

impl Tlbs {
    pub fn new() -> Box<Tlbs> {
        Box::new(Tlbs {
            read: [[NO_DATA; DATA_ENTRIES]; 4],
            write: [[NO_DATA; DATA_ENTRIES]; 4],
            fetch: [[NO_FETCH; FETCH_ENTRIES]; 4],
            super_regions: [0; 32],
        })
    }
    pub fn flush_all(&mut self) {
        self.flush_virtual();
        self.read[0].fill(NO_DATA);
        self.write[0].fill(NO_DATA);
        self.fetch[0].fill(NO_FETCH);
    }
    /// Drop everything that came from page tables.
    pub fn flush_virtual(&mut self) {
        for c in 1..4 {
            self.read[c].fill(NO_DATA);
            self.write[c].fill(NO_DATA);
            self.fetch[c].fill(NO_FETCH);
        }
        self.super_regions = [0; 32];
    }
    /// SFENCE.VMA with an address: every entry derived from its leaf PTE.
    pub fn flush_address(&mut self, va: u32) {
        let region = va >> 22;
        if self.super_regions[(region / 32) as usize] >> (region % 32) & 1 != 0 {
            return self.flush_virtual();
        }
        let vpn = (va >> 12) as usize;
        for c in 1..4 {
            self.read[c][vpn % DATA_ENTRIES] = NO_DATA;
            self.write[c][vpn % DATA_ENTRIES] = NO_DATA;
            self.fetch[c][vpn % FETCH_ENTRIES] = NO_FETCH;
        }
    }
    fn flush_writes(&mut self) {
        self.write.iter_mut().for_each(|t| t.fill(NO_DATA));
    }
    fn flush_fetches(&mut self) {
        self.fetch.iter_mut().for_each(|t| t.fill(NO_FETCH));
    }
}

// ---------------------------------------------------------------- decoded code

type OpPage = [Op; PAGE_WORDS + 1];

/// Decoded instructions by physical page. Words are decoded when first executed; a store to a
/// page with decoded code resets the word it touches, so the cache is always coherent.
pub struct CodeCache {
    /// Per memory page: 0 = no decoded code, else slot number + 1.
    slot_of: Vec<u32>,
    slots: Vec<Box<OpPage>>,
    /// Memory page and number of stores seen, per slot.
    owner: Vec<(usize, u32)>,
    free: Vec<u32>,
}

/// Beyond this many decoded pages the cache starts over (8 KiB of host memory per page).
const MAX_SLOTS: usize = 4096;
/// Stores into a decoded page before it is treated as a data page again.
const MAX_STORES: u32 = 256;

impl CodeCache {
    pub fn new(pages: usize) -> Self {
        CodeCache { slot_of: vec![0; pages], slots: Vec::new(), owner: Vec::new(), free: Vec::new() }
    }
    /// Forget everything. Fetch and write TLBs must be flushed with it.
    pub fn flush(&mut self) {
        self.slot_of.fill(0);
        self.slots.clear();
        self.owner.clear();
        self.free.clear();
    }
    fn blank(page: &mut OpPage) {
        page.fill(UNDECODED);
        page[PAGE_WORDS] = PAGE_END;
    }
}

// ---------------------------------------------------------------- translation

#[derive(Clone, Copy, PartialEq, Eq)]
pub enum Access {
    Fetch,
    Load,
    Store,
}

impl Access {
    pub fn page_fault(self, va: u32) -> Trap {
        let cause = match self {
            Access::Fetch => 12,
            Access::Load => 13,
            Access::Store => 15,
        };
        Trap { cause, tval: va }
    }
    pub fn access_fault(self, va: u32) -> Trap {
        let cause = match self {
            Access::Fetch => 1,
            Access::Load => 5,
            Access::Store => 7,
        };
        Trap { cause, tval: va }
    }
}

impl Machine {
    /// Virtual to physical address, with permission checks, in translation context `ctx`.
    pub(crate) fn translate(&mut self, va: u32, access: Access, ctx: usize) -> Result<u64, Trap> {
        if let Some(u) = &self.user {
            let low = (N2D_PAGE_SIZE..u.low_end).contains(&va);
            return if low {
                Ok(N2D_RAM_BASE as u64 + va as u64)
            } else if (u.stack_base..N2D_USER_STACK_TOP).contains(&va) {
                // The stack occupies the end of RAM.
                let ram_end = N2D_RAM_BASE as u64 + (self.mem.bytes().len() - RAM_OFF) as u64;
                Ok(ram_end - (N2D_USER_STACK_TOP - va) as u64)
            } else {
                Err(access.page_fault(va))
            };
        }
        if ctx == 0 {
            return Ok(va as u64);
        }
        let fault = Err(access.page_fault(va));
        let mut table = (self.csr.satp as u64 & 0x3f_ffff) << 12;
        let mut level = 1;
        let pte = loop {
            let index = va >> (12 + 10 * level) & 0x3ff;
            let Some(off) = self.mem.offset(table + index as u64 * 4) else {
                return Err(access.access_fault(va));
            };
            let pte = self.mem.get(off, 4);
            if pte & 1 == 0 || pte & 6 == 4 {
                return fault;
            }
            if pte & 0xa != 0 {
                break pte;
            }
            // Not a leaf: D, A and U are reserved there.
            if level == 0 || pte & 0xd0 != 0 {
                return fault;
            }
            table = (pte as u64 >> 10) << 12;
            level = 0;
        };
        let (r, w, x, u) = (pte & 2 != 0, pte & 4 != 0, pte & 8 != 0, pte & 16 != 0);
        let mode_ok = match ctx {
            1 => !u,
            2 => !u || access != Access::Fetch,
            _ => u,
        };
        let kind_ok = match access {
            Access::Fetch => x,
            Access::Load => r || x && self.csr.mstatus & MXR != 0,
            Access::Store => w,
        };
        let accessed = pte & 0x40 != 0 && (access != Access::Store || pte & 0x80 != 0);
        let misaligned = level == 1 && pte >> 10 & 0x3ff != 0;
        if !mode_ok || !kind_ok || !accessed || misaligned {
            return fault;
        }
        if level == 1 {
            self.tlb.super_regions[(va >> 27) as usize] |= 1 << (va >> 22 & 31);
        }
        let span = (1u64 << (12 + 10 * level)) - 1;
        Ok((pte as u64 >> 10) << 12 & !span | va as u64 & span)
    }

    /// Decoded page for `pc` and the offset of that page in memory.
    #[inline(always)]
    pub(crate) fn fetch_page(&mut self, pc: u32, ctx: usize) -> Result<(*mut Op, usize), Trap> {
        let e = &self.tlb.fetch[ctx][(pc >> 12) as usize % FETCH_ENTRIES];
        if e.tag == pc & 0xffff_f000 {
            return Ok((e.ops, e.base));
        }
        self.fetch_page_slow(pc, ctx)
    }

    #[cold]
    #[inline(never)]
    fn fetch_page_slow(&mut self, pc: u32, ctx: usize) -> Result<(*mut Op, usize), Trap> {
        let pa = self.translate(pc, Access::Fetch, ctx)?;
        let base = self.mem.offset(pa & !0xfff).ok_or(Access::Fetch.access_fault(pc))?;
        let ops = self.code_page(base / PAGE);
        self.tlb.fetch[ctx][(pc >> 12) as usize % FETCH_ENTRIES] = FetchEntry { tag: pc & 0xffff_f000, base, ops };
        Ok((ops, base))
    }

    fn code_page(&mut self, page: usize) -> *mut Op {
        if self.code.slot_of[page] == 0 {
            if self.code.free.is_empty() && self.code.slots.len() == MAX_SLOTS {
                self.code.flush();
                self.tlb.flush_fetches();
            }
            let c = &mut self.code;
            let slot = match c.free.pop() {
                Some(s) => s as usize,
                None => {
                    c.slots.push(vec![UNDECODED; PAGE_WORDS + 1].into_boxed_slice().try_into().unwrap());
                    c.owner.push((0, 0));
                    c.slots.len() - 1
                }
            };
            CodeCache::blank(&mut c.slots[slot]);
            c.owner[slot] = (page, 0);
            c.slot_of[page] = slot as u32 + 1;
            // Stores to this page must now take the slow path.
            self.tlb.flush_writes();
        }
        self.code.slots[self.code.slot_of[page] as usize - 1].as_mut_ptr()
    }

    /// The instruction word that `exec` will run at `pc`, 0 if it cannot be fetched. Goes through
    /// the TLB like `exec`, so that both see the same page even if its PTE has changed since.
    pub(crate) fn peek_insn(&mut self, pc: u32) -> u32 {
        let page = self.fetch_page(pc, self.fetch_ctx());
        page.map_or(0, |(_, base)| self.mem.get(base + (pc & 0xffc) as usize, 4))
    }

    /// Load that missed the TLB: faults, devices, TLB fill. Zero-extended result.
    #[inline(never)]
    pub(crate) fn load_slow(&mut self, va: u32, size: u32, ctx: usize) -> Result<u32, Trap> {
        if va & (size - 1) != 0 {
            return Err(Trap { cause: 4, tval: va });
        }
        let pa = self.translate(va, Access::Load, ctx)?;
        if let Some(off) = self.mem.offset(pa) {
            let entry = self.data_entry(va, off);
            self.tlb.read[ctx][(va >> 12) as usize % DATA_ENTRIES] = entry;
            return Ok(self.mem.get(off, size));
        }
        self.mmio_read(pa, size).ok_or(Access::Load.access_fault(va))
    }

    /// Store that missed the TLB: faults, devices, pages with code, TLB fill.
    /// Returns true if the decoded code may have changed.
    #[inline(never)]
    pub(crate) fn store_slow(&mut self, va: u32, size: u32, v: u32, ctx: usize) -> Result<bool, Trap> {
        if va & (size - 1) != 0 {
            return Err(Trap { cause: 6, tval: va });
        }
        let pa = self.translate(va, Access::Store, ctx)?;
        let fault = Access::Store.access_fault(va);
        let Some(off) = self.mem.offset(pa) else {
            return self.mmio_write(pa, size, v).ok_or(fault).map(|_| false);
        };
        if off < FB_OFF {
            return Err(fault); // ROM
        }
        let code = self.store_mem(off, size, v);
        if self.code.slot_of[off / PAGE] == 0 {
            let entry = self.data_entry(va, off);
            self.tlb.write[ctx][(va >> 12) as usize % DATA_ENTRIES] = entry;
        }
        Ok(code)
    }

    /// Store to memory keeping the decoded code coherent; true if the page had any.
    pub(crate) fn store_mem(&mut self, off: usize, size: u32, v: u32) -> bool {
        self.mem.set(off, size, v);
        let slot = self.code.slot_of[off / PAGE];
        if slot == 0 {
            return false;
        }
        let slot = slot as usize - 1;
        self.code.slots[slot][off % PAGE / 4] = UNDECODED;
        self.code.owner[slot].1 += 1;
        if self.code.owner[slot].1 > MAX_STORES {
            self.drop_code(self.code.owner[slot].0);
        }
        true
    }

    fn drop_code(&mut self, page: usize) {
        let slot = std::mem::take(&mut self.code.slot_of[page]);
        if slot != 0 {
            self.code.free.push(slot - 1);
            self.tlb.flush_fetches();
        }
    }

    /// Host access to `len` bytes of memory at `off` for writing.
    pub(crate) fn host_bytes(&mut self, off: usize, len: usize) -> &mut [u8] {
        for page in off / PAGE..(off + len).div_ceil(PAGE) {
            self.drop_code(page);
        }
        &mut self.mem.bytes_mut()[off..off + len]
    }

    fn data_entry(&self, va: u32, off: usize) -> DataEntry {
        let host = self.mem.bytes().as_ptr() as usize + off;
        DataEntry { tag: va & 0xffff_f000, delta: host.wrapping_sub(va as usize) }
    }
}
