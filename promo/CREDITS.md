# Credits, and how the film was made

## Third-party material

None of it is in this repository: `promo/fetch` downloads what is needed, from the addresses and with the checksums written there.
All of it may be used at no cost, commercially too, and none requires attribution in the film.

| What | Where in the film | Author | Licence | Source |
|---|---|---|---|---|
| “Shining Stars”, music | all of it, from 19.2 s into the piece, with fades and one constant gain | Rafael Krux | CC0 1.0 | FreePD.com. The site has closed: its [page of 3 February 2024](https://web.archive.org/web/20240203034658/https://freepd.com/romantic.php) names the author and says "Creative Commons 0"; the file comes from the copy at [archive.org](https://archive.org/details/freepd) |
| IBM Plex Sans and IBM Plex Mono, typefaces | all titles | IBM Corp. | SIL Open Font License 1.1 | [google/fonts](https://github.com/google/fonts/tree/ba5b6e57f9ba58c967fbe54dafb5eaa12fcc77c9/ofl) |

The shots of the real world are from [Mixkit](https://mixkit.co), under the
[Mixkit Stock Video Free License](https://mixkit.co/license/#videoFree), which the page of each clip names, "for commercial or personal use".
Mixkit does not name their authors. (Many of its clips have another licence, "Restricted", only for personal use: none of those is here.)

| Shot | Where in the film | Source |
|---|---|---|
| A hand writes in a notebook | 0:05 – 0:10 | [99910](https://mixkit.co/free-stock-video/beside-a-modern-laptop-the-hands-write-a-note-on-99910/) |
| A circuit board from near | 0:10 – 0:15 | [1140](https://mixkit.co/free-stock-video/microchip-technology-close-up-1140/) |
| Two hands measure a computer's board with probes | 0:29 – 0:34 | [101084](https://mixkit.co/free-stock-video/two-hands-working-on-a-motherboard-101084/) |
| Hands on a keyboard | 0:53 – 0:54 | [41266](https://mixkit.co/free-stock-video/hands-of-a-person-typing-on-an-editing-keyboard-41266/) |
| An old television without a signal | 1:02 – 1:05 | [4143](https://mixkit.co/free-stock-video/a-retro-ghetto-blaster-with-built-in-television-4143/) |

They illustrate; none of them shows anything of this project, whose chip has never been made. Their colours are changed to those of the film, the
camera moves over them slowly, and each picture of a clip lasts one of the film: the first four go 25 % faster than they were taken, the television at its own speed.

On the screen of the machine:

| What | Licence or origin |
|---|---|
| The game: [doomgeneric](https://github.com/ozkl/doomgeneric), with our adaptation (`ports/doom`) | GPL, version 2 or later |
| Its pictures and levels: [Freedoom](https://freedoom.github.io/) 0.13.0, Phase 1 | BSD, 3 clauses |
| The numbers of the language model | trained by the project outside the machine, on a GPU with PyTorch, on the stories of TinyStories (Eldan and Li, 2023): [LLM.md](../docs/LLM.md) |

The rest of what is seen is the project's own. The sound of the game is not in the film.

## What is real, and how it was filmed

- **The page** (0:00 – 0:05 and 0:54 – 1:07) is the demo page in Chrome, filmed by `promo/record` one frame at a time, because a picture of
  the page takes longer than a thirtieth of a second. While it is filmed the page has a clock that advances exactly the time of the film, so
  the machine is seen at its nominal speed, the one it has on a computer that keeps up with it. Nothing in the pictures is replaced; the film enlarges parts of them, puts a
  shade behind the titles that stand on them and, in the scene of the compiler, dims the lines above the command, which stay readable.
- **Doom** runs on the emulator, in the page. At the beginning (0:00 – 0:05) the game plays back the first of the demos recorded in Freedoom's data (`doom -playdemo demo1`),
  from about 37 seconds on; later (1:04 – 1:07) it is another level, played by a script that presses keys at fixed moments. When it fills the film, the top of its picture is cut.
- **The chip and the emulator** (0:34 – 0:39): the instructions are the first ones of the boot ROM, from both ([`trace.txt`](trace.txt)). The run of over 4 billion
  steps is of the chip on the `fast` simulator (`rtl/tests/long`).
- **The dots** (0:24 – 0:29) are as many as the chip has: 103,564 grey ones for the NAND gates and 6,132 amber ones for the flip-flops. Their place means nothing.
- **The line of the hardware language** (0:20 – 0:24), `s = a ^ b;`, was written for the drawing. The compiler of the language does turn an exclusive or into four NAND gates.
- **162 files** are the programs, libraries, kernel, ROM, fonts, headers and configuration that the system builds of itself ([SELFHOST.md](../docs/SELFHOST.md)).

The texts are in Spanish; [`story.json`](film/story.json) has them in English too, for `promo/make --lang en`.
