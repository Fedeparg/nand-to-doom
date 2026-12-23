# Review of `desktop/`

First independent review of the window server, the toolkit, the terminal, the editors, the file manager and the browser. Every fix below is a
commit of its own, with a test that was seen failing on the sources before it. The tests are in `tests/desktop/host.py` and
`tests/desktop/host/unit.c`; one alone runs with `python3 -I tests/desktop/host.py build/host/desktop NAME`.

"Hostile page" and "hostile picture" need only a visit to a web site; "rude program" is any program of the machine.

## Fixed

### Browser
| Sev. | Finding | Test |
|---|---|---|
| HIGH, hostile picture | a GIF frame of no width at the right edge wrote past the pixels (heap) | images |
| HIGH, hostile picture | on 32 bits the offset of a BMP palette wrapped, and memory before the file was shown as colours | the BMP step of `tests/desktop/run` |
| HIGH, hostile server | an answer whose first line has no blank was read past its end | odd_answers |
| HIGH, hostile page | web pages and redirects could name `file:`; a FIFO or a device among them hung the browser. Links that the user clicks are still followed, but only regular files are read | odd_answers, web_and_files |
| HIGH, hostile page | matching a selector such as `a a a a a b` took time exponential in the depth of the page | nested_selectors |
| HIGH, hostile page | long words, long lists and tables with many captions took quadratic time | long_things |
| HIGH, hostile page | nothing bounded what a page takes of the 128 MiB: nodes, rules, items of the layout, the answer itself | big_pages |
| HIGH, hostile page | nor style sheets (each one restyled the page) or pixels of pictures (small files that unpack to hundreds of MiB) | greedy_pages |
| MEDIUM, hostile page | a host name with blanks or line ends went into the request (header injection); one of 128 letters and more was cut, so another host was asked | urls |
| MEDIUM, hostile page | a colour with a NUL in it was compared past the end of a name | colour_with_nul |
| LOW/MEDIUM, hostile page | sums of sizes overflowed; negative widths and heights were believed | big_numbers |

### Window server
| Sev. | Finding | Test |
|---|---|---|
| HIGH, rude program | a program that asks for the clipboard and never reads made the server take 1 GiB within one batch of requests | greedy_client |
| MEDIUM, rude program | sizes and places from messages overflowed in sums | nonsense_windows |
| MEDIUM | a key or button held while a program takes the screen (Doom) was held for ever afterwards | keys_during_takeover |

### Editors and file manager
| Sev. | Finding | Test |
|---|---|---|
| HIGH, data loss | "Delete a?" deleted what was chosen in the list when the answer came, not `a`; "Rename" and "Copy" too | files_asked_about |
| HIGH, data loss | when the new file could not be made (full disk, too many open files) saving fell back to the old one, and emptied it first | unit save |
| HIGH, data loss | a file that another program had changed, or that "Save as" found in its way, was replaced without a question | editor_and_other_programs, unit save |
| HIGH, data loss | changes were lost without a word when the desktop ended, the terminal of `edit` was closed or the memory ran out. They now go to `NAME.rescue~` (`unnamed.rescue~`), and the editor says so when it opens NAME | rescued_texts (the case of the memory was only read) |
| MEDIUM, data loss | a path of 256 letters or more was cut, and another file written | unit save |
| MEDIUM | "Save as" quit the editor if a question about quitting had been given up before | editor_and_other_programs |

### Terminal
| Sev. | Finding | Test |
|---|---|---|
| HIGH | `ESC[?47h` after a visit to the other screen in a larger window, then a smaller window: read past the lines (heap) | unit vt |
| MEDIUM, rude program | answers to `ESC[6n` that nobody reads were kept without end | terminal_and_rude_programs |
| MEDIUM, hostile page | `ESC[201~` in the clipboard ended a bracketed paste: the rest looked typed | paste_stays_a_paste |

The BMP picture is in `images` too, but the sum does not wrap on a 64-bit host, so there it passes either way. On the target the step fails
with the old `image.c` and passes with the new one.

### On the target
`tests/desktop/run` has three new steps: saving a file twice raises no question (n2fs, inode and time after a rename), the BMP picture, and a
text rescued when the desktop ends. The last two also passed with the desktop compiled by our own `ncc`. Doom was not in the tree of that
run, so `keys_during_takeover` was judged on the host only.

## Fuzzing
`fuzz_pages`, `fuzz_pictures`, `fuzz_answers` and `fuzz_clients` are part of `make -C desktop check`, with a few rounds each. `FUZZ_SEED=n
FUZZ_TIMES=n` make them different or longer; what fails is kept in `build/host/desktop/fuzz-input`. The sources after this review passed about
50 000 pages and 180 000 damaged pictures.

What they are worth, measured on the sources before this review: `fuzz_pages` and `fuzz_clients` fail at once. `fuzz_pictures` and
`fuzz_answers` pass, also with ten times the rounds and three seeds, though both parts had the memory errors listed above, which were found by
reading. So their silence says little; they would need to aim at the fields of the formats (sizes, offsets, lengths) to say more.

## New limits
A page: 8 MiB as received, 100 000 nodes, 1 MiB and 10 000 rules of style, 200 000 items of layout (then a note says that the rest is missing),
32 style sheets, 256 pictures, 32 MiB of pixels. A window: 4096 pixels each way. A terminal: 64 KiB of answers not read.

## Open
Seen in the source and not fixed; none has a test.

Browser:
- Pictures and style sheets have no time limit: a server that never finishes one keeps the page loading.
- An answer shorter than its `Content-Length` is shown as if it were whole; a 1xx answer is taken for the final one.
- Chunked answers are looked at from the start each time something arrives: quadratic with tiny chunks, up to the 8 MiB.
- Within the limits above, 10 000 rules on 100 000 nodes still take long, and so do attributes of repeated `<body>` tags.

Window server:
- One program can take all 48 windows or 32 connections, and new windows take the focus: what is being typed goes to them.
- Every program can read the clipboard, and can answer the question what is in the windows (`wmctl dump`) for another one.
- That a buffer is as large as a program says is checked by the kernel's `mmap` alone. This was read in `kernel/syscall.c`; the host tests
  cannot judge it, as Linux maps past the end.
- The frame of a window that is being resized stays when its program dies.

Editors:
- Other programs' changes are noticed by inode, size and time, and times have whole seconds: a change that keeps all three is missed. So is
  one in the moment between the question and the writing.
- Where no new file may be made next to the old one (EACCES, EPERM) saving still writes into the old one, and a full disk then loses it.
- A rescue file replaces the one before it. A `NAME.new~` of the user's own is overwritten by saving.
- `kill -9` and a crash still lose the changes: nothing is written while typing.
- After a "Save as" that failed the document keeps the new name. Backspace over broken UTF-8 deletes the whole run of stray bytes (undo
  brings it back). Undo has no limit of memory.
- Saving through a symbolic link would replace the link. Our system cannot make links, but a disk image can contain them.

## Suspicions, not proved
- The place of the cursor overflows in `editor.c` when it is some 500 000 lines off the screen.
- Two pastes in quick succession may change places with the keys typed between them (`ui.c` holds keys while it waits for the clipboard).

## Read and found sound
`buf.c`; bytes, CRLF and a missing last line end survive loading and saving; writing a file as a new one that is then renamed, which n2fs
makes safe against a cut without a sync; what is saved and what is modified across undo and redo; the parser of escape sequences, apart from the above; the inflater.
