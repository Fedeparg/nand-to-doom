# n2d-toolchain:1 -- cross toolchain and reference tools for nand-to-doom.
# Build: see tools/setup. Exact versions: see docs/INFRA.md.
FROM debian:trixie-slim@sha256:faa19aad47c2bab02ff384beff2e98af8a452d6a089015a639b502e123d48979

RUN apt-get update \
 && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends \
      gcc-riscv64-unknown-elf binutils-riscv64-unknown-elf picolibc-riscv64-unknown-elf \
      qemu-system-riscv qemu-user \
      csmith libcsmith-dev \
      gcc libc6-dev make git python3 gdb-multiarch ca-certificates \
 && rm -rf /var/lib/apt/lists/* /usr/share/doc/* /usr/share/man/* \
 # Size: only the RISC-V user-mode emulator, and only the rv32 integer multilibs
 # (rv32i, ia, im, iac, imac; plus GCC's default directory). Other -march/-mabi
 # values will fail at link time: add their directory here if ever needed.
 && find /usr/bin -maxdepth 1 -name 'qemu-*' \
      ! -name 'qemu-riscv32' ! -name 'qemu-system-riscv32' -delete \
 && for d in /usr/lib/gcc/riscv64-unknown-elf/*/ /usr/lib/picolibc/riscv64-unknown-elf/lib/ \
             /usr/lib/picolibc/riscv64-unknown-elf/lib/release/; do \
      [ -d "$d" ] && find "$d" -mindepth 1 -maxdepth 1 -type d \( -name 'rv64*' -o -name 'rv32e*' \
        -o -name 'rv32*f*' \) -exec rm -rf {} + ; \
    done \
 # riscv-tests and friends default to riscv32-unknown-elf- when XLEN=32.
 && for f in /usr/bin/riscv64-unknown-elf-*; do \
      ln -s "$f" "/usr/bin/riscv32-unknown-elf-${f#/usr/bin/riscv64-unknown-elf-}"; \
    done
