# Third-party components

None of this is committed. `tools/third_party/fetch [name...]` downloads it into
`third_party/` (gitignored) and writes `third_party/MANIFEST.md`. "Judge only"
means it is used to test our code and is never part of the system we ship.

The demo needs only `doomgeneric` and `freedoom` (63 MB on disk, seconds to fetch). All six components that
`fetch` knows take about 100 MB; `gcc-c-torture` also downloads the whole 92 MB GCC tarball and discards the rest.

A demo image built with Doom contains GPL code: whoever distributes it must offer the source
(`ports/doom/README.md`). Both licences are installed in it, in `/usr/share/doom`.

| Name | URL | Pinned version | License | Role |
|---|---|---|---|---|
| riscv-tests | https://github.com/riscv-software-src/riscv-tests | `d11abcf43810c3f3abcb3e033d4b7de165cd07e7`, env submodule (riscv/riscv-test-env) `6de71edb142be36319e380ce782c3d1830c65d68` | BSD-3-Clause | judge only |
| riscv-arch-test | https://github.com/riscv-non-isa/riscv-arch-test | tag 3.10.0, `fc32e41d49480fd99ba0a192dfff9c3319b44873`; only `env` and `rv32i_m/{I,M,A,Zifencei,privilege,pmp32}` | BSD-3-Clause, Apache-2.0, CC-BY-4.0 (per file) | judge only |
| c-testsuite | https://github.com/c-testsuite/c-testsuite | `5c7275656d751de0e68b2d340a95b5681858ed07` | MIT (the suite; see `tests/LICENSE` for the tests) | judge only |
| gcc-c-torture | https://ftp.gnu.org/gnu/gcc/gcc-14.2.0/gcc-14.2.0.tar.xz | GCC 14.2.0 (same release as the reference compiler), `gcc/testsuite/gcc.c-torture` only; sha256 `a7b39bc69cbf9e25826c5a60ab26477001f7c08d85cec04bc0e29cabed6f3cc9` | GPL-3.0-or-later | judge only |
| doomgeneric | https://github.com/ozkl/doomgeneric | `e257a09527062bfb986b6e5e0780839b6cbd5b71` | GPL-2.0-or-later | ported app |
| freedoom | https://github.com/freedoom/freedoom/releases/download/v0.13.0/freedoom-0.13.0.zip | 0.13.0 (`freedoom1.wad`, `freedoom2.wad`); sha256 `3f9b264f3e3ce503b4fb7f6bdcb1f419d93c7b546f4df3e874dd878db9688f59` | BSD-3-Clause | ported app (game data) |
| tinystories | https://huggingface.co/datasets/roneneldan/TinyStories | dataset commit `f54c09fd23315a6f9c86f9dc80f725de7d8f9c64`: `TinyStoriesV2-GPT4-valid.txt` (sha256 `6874bae9a4c1a4e7edcf0e53b86c17817e9cf881fc75ff2368da457b80c0585d`) and bytes [0, 75000000) of `TinyStoriesV2-GPT4-train.txt` (sha256 `7082fa92aaf8e60877e3f6dc8ad254473a980123c49680560bb99b75172e663c`), fetched by `tools/llm/fetch`; the committed weights were trained on the whole `TinyStoriesV2-GPT4-train.txt` (2.23 GB, sha256 `6418d412de72888f52b5142c761ac21a582f7d1166f0bfbdb5f03ccfdec90443`), downloaded only on the training machine by `tools/llm/gpu-train` and deleted there after tokenising | CDLA-Sharing-1.0 (share-alike on the data; the trained weights are a "Result", docs/LLM.md §10) | training data of the language model |
| sail-riscv (binary) | https://github.com/riscv/sail-riscv/releases/download/0.17.1/sail-riscv-Linux-x86_64.tar.gz | 0.17.1; sha256 `840cc6e51834ad9ef2906bb96f948aee6d5e18ddbe6d40fc30310c58b9d8893d` | BSD-2-Clause | judge only (riscv-arch-test reference; fetched by `tools/docker/Dockerfile.archtest`) |

The toolchain image adds distro packages that are only used as tools or judges
(GCC, binutils, picolibc, QEMU, Csmith, GDB); versions are in `INFRA.md`.
