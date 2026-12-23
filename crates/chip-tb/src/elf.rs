//! Just enough ELF32 to preload a memory: PT_LOAD segments, the entry point and symbols.

pub struct Segment<'a> {
    pub paddr: u32,
    pub data: &'a [u8],
    pub memsz: u32,
}

pub struct Elf<'a> {
    pub entry: u32,
    pub segments: Vec<Segment<'a>>,
    pub symbols: Vec<(&'a str, u32)>,
}

fn u16_at(b: &[u8], o: usize) -> Option<usize> {
    Some(u16::from_le_bytes(b.get(o..o + 2)?.try_into().ok()?) as usize)
}
fn u32_at(b: &[u8], o: usize) -> Option<u32> {
    Some(u32::from_le_bytes(b.get(o..o + 4)?.try_into().ok()?))
}
fn str_at(b: &[u8], o: usize) -> Option<&str> {
    let s = b.get(o..)?;
    std::str::from_utf8(&s[..s.iter().position(|&c| c == 0)?]).ok()
}

impl<'a> Elf<'a> {
    pub fn is_elf(b: &[u8]) -> bool {
        b.starts_with(b"\x7fELF")
    }

    /// None if this is not a well-formed little-endian RISC-V ELF32 file.
    pub fn parse(b: &'a [u8]) -> Option<Elf<'a>> {
        if !Self::is_elf(b) || b.get(4..6)? != [1, 1] || u16_at(b, 18)? != 243 {
            return None;
        }
        let mut elf = Elf { entry: u32_at(b, 24)?, segments: Vec::new(), symbols: Vec::new() };
        let (phoff, phentsize, phnum) = (u32_at(b, 28)? as usize, u16_at(b, 42)?, u16_at(b, 44)?);
        for i in 0..phnum {
            let p = phoff + i * phentsize;
            if u32_at(b, p)? == 1 {
                let (off, filesz) = (u32_at(b, p + 4)? as usize, u32_at(b, p + 16)? as usize);
                let data = b.get(off..off.checked_add(filesz)?)?;
                elf.segments.push(Segment { paddr: u32_at(b, p + 12)?, data, memsz: u32_at(b, p + 20)? });
            }
        }
        let (shoff, shentsize, shnum) = (u32_at(b, 32)? as usize, u16_at(b, 46)?, u16_at(b, 48)?);
        for i in 0..shnum {
            let s = shoff + i * shentsize;
            if u32_at(b, s + 4)? != 2 {
                continue; // not SHT_SYMTAB
            }
            let (off, size) = (u32_at(b, s + 16)? as usize, u32_at(b, s + 20)? as usize);
            let strtab = u32_at(b, shoff + u32_at(b, s + 24)? as usize * shentsize + 16)? as usize;
            for e in (off..off + size).step_by(16) {
                elf.symbols.push((str_at(b, strtab + u32_at(b, e)? as usize)?, u32_at(b, e + 4)?));
            }
        }
        Some(elf)
    }

    pub fn symbol(&self, name: &str) -> Option<u32> {
        self.symbols.iter().find(|s| s.0 == name).map(|s| s.1)
    }
}
