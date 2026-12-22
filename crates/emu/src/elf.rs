//! Minimal ELF32 RISC-V reader: program headers and symbol lookup.

pub struct Segment<'a> {
    pub vaddr: u32,
    pub paddr: u32,
    pub data: &'a [u8],
    pub memsz: u32,
}

pub struct Elf<'a> {
    pub entry: u32,
    pub segments: Vec<Segment<'a>>,
    image: &'a [u8],
}

fn u16_at(b: &[u8], o: usize) -> Option<u16> {
    Some(u16::from_le_bytes(b.get(o..o.checked_add(2)?)?.try_into().ok()?))
}
fn u32_at(b: &[u8], o: usize) -> Option<u32> {
    Some(u32::from_le_bytes(b.get(o..o.checked_add(4)?)?.try_into().ok()?))
}
fn range(b: &[u8], off: u32, len: u32) -> Option<&[u8]> {
    b.get(off as usize..(off as usize).checked_add(len as usize)?)
}

impl<'a> Elf<'a> {
    pub fn parse(image: &'a [u8]) -> Result<Elf<'a>, &'static str> {
        if image.len() < 52 || &image[..4] != b"\x7fELF" {
            return Err("not an ELF file");
        }
        if image[4] != 1 || image[5] != 1 || u16_at(image, 18) != Some(243) {
            return Err("not a little-endian ELF32 RISC-V file");
        }
        if u16_at(image, 16) != Some(2) {
            return Err("not a static executable (ET_EXEC)");
        }
        Self::headers(image).ok_or("truncated ELF file")
    }

    fn headers(image: &'a [u8]) -> Option<Elf<'a>> {
        let entry = u32_at(image, 24)?;
        let phoff = u32_at(image, 28)? as usize;
        let phentsize = u16_at(image, 42)? as usize;
        let mut segments = Vec::new();
        for i in 0..u16_at(image, 44)? as usize {
            let p = phoff.checked_add(i * phentsize)?;
            if u32_at(image, p)? != 1 {
                continue;
            }
            let (filesz, memsz) = (u32_at(image, p + 16)?, u32_at(image, p + 20)?);
            segments.push(Segment {
                vaddr: u32_at(image, p + 8)?,
                paddr: u32_at(image, p + 12)?,
                data: range(image, u32_at(image, p + 4)?, filesz)?,
                memsz: memsz.max(filesz),
            });
        }
        Some(Elf { entry, segments, image })
    }

    /// Value of a symbol, if the file has a symbol table that names it.
    pub fn symbol(&self, name: &str) -> Option<u32> {
        let b = self.image;
        let shoff = u32_at(b, 32)? as usize;
        let shentsize = u16_at(b, 46)? as usize;
        let shnum = u16_at(b, 48)? as usize;
        let header = |i: usize| shoff.checked_add(i.checked_mul(shentsize)?);
        let body = |h: usize| range(b, u32_at(b, h + 16)?, u32_at(b, h + 20)?);
        for i in 0..shnum {
            let h = header(i)?;
            if u32_at(b, h + 4)? != 2 {
                continue;
            }
            let strings = body(header(u32_at(b, h + 24)? as usize)?)?;
            for sym in body(h)?.chunks_exact(16) {
                let s = strings.get(u32_at(sym, 0)? as usize..)?;
                if s.len() > name.len() && s.starts_with(name.as_bytes()) && s[name.len()] == 0 {
                    return u32_at(sym, 4);
                }
            }
        }
        None
    }
}
