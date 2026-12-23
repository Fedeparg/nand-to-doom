// Serial console: a plain text pane that understands CR, BS, TAB, the ANSI sequences a line editor
// and `clear` use (cursor left/right, erase line, erase screen, reset); colours are ignored.

const MAX_LINES = 2000;

const KEYS = {
  Enter: "\r", Backspace: "\x7f", Tab: "\t", Escape: "\x1b", Delete: "\x1b[3~",
  ArrowUp: "\x1b[A", ArrowDown: "\x1b[B", ArrowRight: "\x1b[C", ArrowLeft: "\x1b[D",
  Home: "\x1b[H", End: "\x1b[F",
};

export class SerialConsole {
  constructor(element) {
    this.element = element;
    this.done = document.createTextNode(""); // finished lines
    this.live = document.createTextNode(""); // line being written, left of the cursor
    this.after = document.createTextNode(""); // and right of it
    const cursor = document.createElement("span");
    cursor.className = "cursor";
    element.append(this.done, this.live, cursor, this.after);
    this.used = false; // has the user typed here?
    this.line = [];
    this.column = 0;
    this.lines = 0;
    this.escape = ""; // partial escape sequence
    this.decoder = new TextDecoder();
    this.encoder = new TextEncoder();
    this.typed = [];
    element.addEventListener("keydown", (e) => this.key(e));
    element.addEventListener("paste", (e) => {
      e.preventDefault();
      this.type(e.clipboardData.getData("text").replace(/\r?\n/g, "\r"));
    });
  }

  key(e) {
    if (e.metaKey || e.altKey || e.isComposing) return;
    let text = KEYS[e.key];
    if (e.ctrlKey) {
      // Paste, and copy (Ctrl-Shift-C, or Ctrl-C with a selection), stay with the browser.
      if (e.key === "v" || e.key === "V" || e.key === "C" || (e.key === "c" && String(getSelection()))) return;
      text = /^[a-z[\]\\]$/i.test(e.key) ? String.fromCharCode(e.key.toUpperCase().charCodeAt(0) & 31) : undefined;
    } else if ([...e.key].length === 1) {
      text = e.key;
    }
    if (text === undefined) return;
    e.preventDefault();
    this.type(text);
  }

  type(text) {
    this.used = true;
    this.typed.push(...this.encoder.encode(text));
  }

  // Next typed bytes, a few at a time: the guest's receive queue holds 256.
  take(max) {
    return Uint8Array.from(this.typed.splice(0, max));
  }

  write(bytes) {
    const follow = this.element.scrollTop + this.element.clientHeight >= this.element.scrollHeight - 8;
    let finished = "";
    for (const c of this.decoder.decode(bytes, { stream: true })) {
      if (this.escape) {
        this.escape += c;
        // ESC x, or ESC [ parameters final-byte
        if (this.escape.length === 2 ? c !== "[" : c >= "@" && c <= "~") {
          if (this.control(this.escape)) finished = "";
          this.escape = "";
        }
      } else if (c === "\x1b") {
        this.escape = c;
      } else if (c === "\n") {
        finished += `${this.line.join("")}\n`;
        this.line = [];
        this.column = 0;
        this.lines++;
      } else if (c === "\r") {
        this.column = 0;
      } else if (c === "\b") {
        this.column = Math.max(0, this.column - 1);
      } else if (c === "\t") {
        this.put(" ".repeat(8 - (this.column % 8)));
      } else if (c >= " " && c !== "\x7f") {
        this.put(c);
      }
    }
    if (finished) {
      this.done.appendData(finished);
      if (this.lines > MAX_LINES * 1.5) {
        const kept = this.done.data.split("\n").slice(-MAX_LINES - 1);
        this.done.data = kept.join("\n");
        this.lines = MAX_LINES;
      }
    }
    this.live.data = this.line.slice(0, this.column).join("").padEnd(Math.min(this.column, this.line.length));
    this.after.data = this.line.slice(this.column).join("");
    if (follow) this.element.scrollTop = this.element.scrollHeight;
  }

  put(text) {
    for (const c of text) {
      while (this.line.length < this.column) this.line.push(" ");
      this.line[this.column++] = c;
    }
  }

  clear() {
    this.done.data = "";
    this.line = [];
    this.column = 0;
    this.lines = 0;
  }

  // Returns true if the screen was cleared.
  control(sequence) {
    const [, count, kind] = /^\x1b\[(\d*)[\d;?]*(.)$/.exec(sequence) ?? [];
    const n = Number(count) || 1;
    if (sequence === "\x1bc" || (kind === "J" && Number(count) >= 2)) {
      this.clear();
      return true;
    }
    if (kind === "K") {
      if (count === "2") this.line = [];
      else this.line.length = Math.min(this.line.length, this.column);
    } else if (kind === "C") this.column += n;
    else if (kind === "D") this.column = Math.max(0, this.column - n);
    else if (kind === "H" || kind === "G") this.column = 0; // no screen grid: line start only
    return false;
  }
}
