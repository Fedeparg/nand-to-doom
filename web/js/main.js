// The page: loads the machine named by the URL query and drives it in real time. With none of
// kernel, rom or disk in the query it boots rom.bin + disk.img found next to the page.
//
//   ?kernel=URL   ELF loaded into RAM          ?disk=URL   disk image (needs a ROM to boot)
//   ?rom=URL      boot ROM                     ?ram=MiB    default 128
//   ?timebase=HZ  default 100000000            ?deterministic=1  fixed clock, the disk as it comes
import { AudioOut } from "./audio.js";
import { SerialConsole } from "./console.js";
import { reason, SavedDisk } from "./disk.js";
import { download } from "./download.js";
import { EscapeRule, SETTLE } from "./escape.js";
import { buttonEvent, hidUsage, keyEvent, moveEvents, NO_KEY, textEvent, typesText, wheelEvent } from "./keys.js";
import { Loading } from "./loading.js";
import { Machine, STATUS } from "./machine.js";
import { fit } from "./scale.js";
import { Typing } from "./typing.js";

const $ = (id) => document.getElementById(id);
const screen = $("screen");
const screenKeys = $("screen-keys"); // has the keyboard on behalf of the canvas: typing.js
const serial = new SerialConsole($("console"), $("console-keys"));
const audio = new AudioOut();
const loading = new Loading($("loading"));
const query = new URLSearchParams(location.search);

const HOST_SLICE_MS = 13; // most of a 60 Hz frame; what is left goes to the browser
const MAX_LAG = 0.05; // seconds of guest time to catch up at most

function setStatus(state, text) {
  $("status").dataset.state = state;
  $("status").textContent = text;
}

function fail(message) {
  loading.end();
  setStatus("failed", message);
  $("error-message").textContent = message;
  $("error").hidden = false;
}

// One line for something that the user should know and that stops nothing.
function notice(message) {
  $("notice").textContent = message;
  $("notice").hidden = false;
  fitScreen();
}

function showDisplay(visible) {
  $("display").hidden = !visible;
  fitScreen();
}

// Size the canvas for its video mode and the window; scale.js has the rule.
function fitScreen() {
  const main = document.querySelector("main");
  const style = document.documentElement.style;
  if ($("display").hidden) return;
  if (document.fullscreenElement === $("display")) {
    const { width, smooth } = fit([screen.width, screen.height], { share: innerWidth, most: innerWidth, height: innerHeight }, devicePixelRatio);
    style.setProperty("--screen", `${width}px`);
    screen.classList.toggle("smooth", smooth);
    return;
  }
  const gap = 12; // as in style.css
  const all = main.clientWidth;
  const stacked = matchMedia("(max-width: 900px)").matches;
  const border = screen.offsetWidth - screen.clientWidth;
  const share = stacked ? all : Math.floor((all - gap) * 0.6);
  const top = $("display").getBoundingClientRect().top + scrollY;
  const { width, smooth } = fit([screen.width, screen.height], {
    share: share - border,
    most: (stacked ? all : all - gap - 320) - border, // the console keeps this much
    height: Math.max(innerHeight - top - 40 - gap - border, 150), // 40: two lines of hint
  }, devicePixelRatio);
  style.setProperty("--screen", `${width + border}px`);
  style.setProperty("--screen-column", `${Math.max(share, Math.ceil(width + border))}px`);
  screen.classList.toggle("smooth", smooth);
}
addEventListener("resize", fitScreen);

// The commands of the introduction as buttons, once the machine has printed it: each types its command
// into the serial console, as the visitor would. Only those that the introduction of this image names.
function offerCommands() {
  const row = $("try");
  const wait = setInterval(() => {
    const said = serial.element.textContent;
    if (!/^    help /m.test(said)) return;
    clearInterval(wait);
    let any = false;
    for (const button of row.querySelectorAll("button")) {
      button.hidden = !new RegExp(`^    ${button.dataset.needs}\\b`, "m").test(said);
      any ||= !button.hidden;
      button.addEventListener("click", () => {
        serial.type(`${button.dataset.command}\r`);
        $("console-keys").focus({ preventScroll: true });
      });
    }
    row.hidden = !any;
  }, 500);
}

class Runner {
  constructor(machine) {
    this.machine = machine;
    this.context = screen.getContext("2d", { alpha: false });
    this.image = null;
    this.frameSeq = 0;
    this.paused = false;
    this.finished = false;
    this.spoken = false;
    this.last = performance.now();
    this.releaseMouse = () => {}; // connectInput() knows how
    this.debt = 0; // guest ticks owed to real time
    this.window = { start: this.last, busy: 0, mtime: 0 };
  }

  start() {
    setStatus("running", "Running");
    requestAnimationFrame(() => this.tick());
  }

  tick() {
    try {
      this.step();
    } catch (error) {
      console.error(error);
      this.finished = true;
      return fail(`the emulator stopped: ${error.message}`);
    }
    requestAnimationFrame(() => this.tick());
  }

  step() {
    const m = this.machine;
    const now = performance.now();
    const elapsed = Math.min((now - this.last) / 1000, MAX_LAG);
    this.last = now;
    if (!this.paused && !this.finished) {
      this.debt = Math.min(this.debt + elapsed * m.timebase, MAX_LAG * m.timebase);
      const typed = serial.take(16);
      if (typed.length) m.uartWrite(typed);
      this.runFor(now + HOST_SLICE_MS);
      this.window.busy += performance.now() - now;
      this.output();
    }
    this.readout(now);
  }

  // Run the owed guest time, in pieces so as to notice when the host is too slow.
  runFor(deadline) {
    const m = this.machine;
    const piece = Math.ceil(m.timebase / 500);
    while (this.debt >= 1 && performance.now() < deadline) {
      const before = m.mtime;
      const ticks = Math.min(piece, Math.floor(this.debt));
      const status = m.run(ticks);
      if (status === STATUS.IDLE) m.advance(ticks - (m.mtime - before));
      if (status === STATUS.HALT_OK) return this.finish("halted", "Halted");
      if (status === STATUS.HALT_FAIL) return this.finish("failed", `Halted with code ${m.exitCode}`);
      if (status === STATUS.RESET) {
        m.reset();
        this.frameSeq = 0;
        this.releaseMouse();
        showDisplay(false);
        serial.focus();
        this.window = { start: performance.now(), busy: 0, mtime: 0 };
        this.debt = 0;
        return;
      }
      this.debt -= ticks;
    }
  }

  // The first output on the serial console.
  speaks() {
    this.spoken = true;
    loading.light("kernel");
    loading.end();
  }

  finish(state, text) {
    this.finished = true;
    loading.end();
    setStatus(state, text);
  }

  output() {
    const m = this.machine;
    for (let bytes; (bytes = m.uartRead()); ) {
      if (!this.spoken) this.speaks();
      serial.write(bytes);
    }
    for (let samples; (samples = m.audioRead()); ) audio.push(samples, m.audioRate);
    const seq = m.frameSeq;
    if (seq !== this.frameSeq) {
      if (this.frameSeq === 0) {
        loading.end(); // for a guest that draws and says nothing
        showDisplay(true);
        // A guest that draws at once wants the keyboard; a user already typing keeps it.
        if (!serial.used && serial.focused) screenKeys.focus({ preventScroll: true });
      }
      this.frameSeq = seq;
      this.blit();
    }
  }

  blit() {
    const { width, height, pixels } = this.machine.frame();
    if (this.image?.width !== width || this.image?.height !== height) {
      screen.width = width;
      screen.height = height;
      fitScreen();
      this.image = this.context.createImageData(width, height);
      this.rgba = new Uint32Array(this.image.data.buffer);
    }
    const rgba = this.rgba;
    for (let i = 0; i < rgba.length; i++) {
      const p = pixels[i]; // 0x00RRGGBB -> bytes R,G,B,A
      rgba[i] = 0xff000000 | ((p & 0xff) << 16) | (p & 0xff00) | ((p >>> 16) & 0xff);
    }
    this.context.putImageData(this.image, 0, 0);
  }

  // Speed over the last half second: guest time per real time, and what the host could do.
  readout(now) {
    const w = this.window;
    if (now - w.start < 500) return;
    const mtime = this.machine.mtime;
    const ticks = mtime - w.mtime;
    const percent = (100 * ticks) / this.machine.timebase / ((now - w.start) / 1000);
    const active = !this.paused && !this.finished;
    const busy = (100 * w.busy) / (now - w.start);
    // Ticks include the idle time the guest skips, so they count as instructions only under load.
    const mips = busy > 50 ? ` · ${(ticks / 1e3 / (now - w.start)).toFixed(0)} MIPS` : "";
    $("speed").textContent = active ? `${percent.toFixed(0)}% of real time${mips} · host busy ${busy.toFixed(0)}%` : "";
    if (active && w.busy > 0) document.body.dataset.peakMips = (ticks / 1e3 / w.busy).toFixed(0);
    this.window = { start: now, busy: 0, mtime };
  }
}

function connectInput(runner) {
  const m = runner.machine;
  const held = new Set();
  // The key's position, preceded by the character that it types if it types one.
  const press = (usage, text) => {
    if (text !== null) m.input(textEvent(text));
    m.input(keyEvent(usage, true));
  };
  const down = (e, text) => {
    const usage = hidUsage(e.code);
    if (usage === undefined) {
      if (text) composed(text); // a key that is on no keyboard, as those of a telephone
      return Boolean(text);
    }
    // Inside a composition Backspace, Enter and the arrows work on that, not on the machine.
    if (text === "" && !typesText(usage)) return false;
    // Its press may have been kept by the browser and sent by the rule below.
    if (e.code === "Escape" && e.repeat) return true;
    if (held.has(usage)) return true; // auto-repeat
    held.add(usage);
    // Ctrl and a letter: the letter of the user's layout, which may be elsewhere on ours.
    const shortcut = e.ctrlKey && !e.altKey && /^[a-z]$/i.test(e.key) ? e.key.toLowerCase() : null;
    press(usage, text ?? shortcut);
    return true;
  };
  const up = (e) => {
    const usage = hidUsage(e.code);
    if (usage === undefined) return;
    e.preventDefault();
    if (held.delete(usage)) m.input(keyEvent(usage, false)); // else a release we already sent
  };
  const composed = (text) => {
    for (const character of text) {
      press(NO_KEY, character);
      m.input(keyEvent(NO_KEY, false));
    }
  };
  new Typing(screenKeys, { down, up, composed });
  screenKeys.addEventListener("blur", () => {
    for (const usage of held) m.input(keyEvent(usage, false));
    held.clear();
  });

  const locked = () => document.pointerLockElement === screen;
  // The Esc that releases the mouse goes to the machine too: escape.js has the rule.
  const rule = new EscapeRule();
  const attention = () => rule.attention(document.hasFocus() && !document.hidden, performance.now());
  const giveEscape = () => {
    attention();
    if (rule.verdict()) for (const down of [true, false]) m.input(keyEvent(hidUsage("Escape"), down));
  };
  window.addEventListener("blur", () => rule.attention(false, performance.now()));
  window.addEventListener("focus", attention);
  document.addEventListener("visibilitychange", attention);
  for (const type of ["keydown", "keyup"]) {
    document.addEventListener(type, (e) => {
      if (e.code === "Escape") rule.key(type === "keydown", e.repeat, performance.now());
    }, { capture: true });
  }
  // The only ways in which the page itself lets go of the mouse, and enters or leaves full screen.
  const full = () => document.fullscreenElement === $("display");
  const turn = () => {
    rule.turn();
    (full() ? document.exitFullscreen() : $("display").requestFullscreen()).catch((error) => {
      rule.turnFailed();
      console.warn("full screen:", error);
    });
  };
  runner.releaseMouse = () => {
    rule.release();
    document.exitPointerLock();
    if (full()) turn();
  };
  document.addEventListener("fullscreenchange", () => {
    if (full()) {
      rule.filled(performance.now());
      screenKeys.focus({ preventScroll: true });
    } else {
      attention();
      if (rule.emptied(performance.now())) setTimeout(giveEscape, SETTLE);
    }
    fitScreen();
  });
  $("fullscreen").hidden = !document.fullscreenEnabled;
  $("fullscreen").addEventListener("click", turn);
  // Alt+Enter, wherever the keyboard is. The machine sees Alt go down and up, not the Enter: in Doom Alt
  // by itself does nothing, while Ctrl would fire. With Ctrl held it is not this: so arrives AltGr on Windows.
  document.addEventListener("keydown", (e) => {
    if (!/^(Numpad)?Enter$/.test(e.code) || !e.altKey || e.ctrlKey || e.metaKey || $("display").hidden || !document.fullscreenEnabled) return;
    e.preventDefault();
    e.stopImmediatePropagation();
    if (!e.repeat) turn();
  }, { capture: true });
  const BUTTONS = [0, 2, 1]; // DOM left, middle, right -> guest left 0, right 1, middle 2
  screen.addEventListener("mousedown", (e) => {
    e.preventDefault(); // it would take the keyboard away for a moment, and held keys would be let go
    screenKeys.focus({ preventScroll: true });
    if (!locked()) {
      // The first click only captures the mouse.
      Promise.resolve(screen.requestPointerLock()).catch(() => {});
    } else if (e.button < 3) {
      buttons.add(BUTTONS[e.button]);
      m.input(buttonEvent(BUTTONS[e.button], true));
    }
  });
  document.addEventListener("mouseup", (e) => {
    if (locked() && e.button < 3 && buttons.delete(BUTTONS[e.button])) m.input(buttonEvent(BUTTONS[e.button], false));
  });
  document.addEventListener("mousemove", (e) => {
    if (locked()) moveEvents(Math.round(e.movementX), Math.round(e.movementY)).forEach((w) => m.input(w));
  });
  screen.addEventListener("wheel", (e) => {
    if (!locked()) return;
    e.preventDefault();
    m.input(wheelEvent(-Math.sign(e.deltaY)));
  }, { passive: false });
  screen.addEventListener("contextmenu", (e) => e.preventDefault());

  const buttons = new Set();
  const showFocus = () => {
    const to = document.activeElement === screenKeys ? "screen" : serial.focused ? "serial console" : null;
    $("focus").textContent = locked() ? "mouse captured (Esc releases)" : to ? `keyboard → ${to}` : "";
  };
  document.addEventListener("focusin", showFocus);
  document.addEventListener("focusout", () => setTimeout(showFocus));
  document.addEventListener("pointerlockchange", () => {
    if (locked()) {
      rule.locked();
    } else {
      attention();
      if (rule.lost(performance.now())) setTimeout(giveEscape, SETTLE);
      // Releases that happen outside the lock are not seen: let go of everything now.
      for (const b of buttons) m.input(buttonEvent(b, false));
      buttons.clear();
    }
    showFocus();
  });
  showFocus();

  for (const type of ["keydown", "mousedown"]) document.addEventListener(type, () => audio.start(), { once: true });

  $("pause").addEventListener("click", () => {
    runner.paused = !runner.paused;
    $("pause").textContent = runner.paused ? "Resume" : "Pause";
    if (!runner.finished) setStatus(runner.paused ? "paused" : "running", runner.paused ? "Paused" : "Running");
  });
  $("reset").addEventListener("click", async () => {
    await runner.saved?.save();
    location.reload();
  });
  $("pause").disabled = $("reset").disabled = false;
}

// "Factory disk": as the page came. It works too when what was saved is what keeps the machine from starting.
function connectFactory(saved) {
  $("factory").addEventListener("click", () => $("factory-dialog").showModal());
  $("factory-dialog").addEventListener("close", async () => {
    if ($("factory-dialog").returnValue !== "erase") return;
    try {
      await saved?.erase();
      location.reload();
    } catch (error) {
      notice(`The saved disk could not be erased: ${reason(error)}.`);
    }
  });
  $("factory").disabled = false;
}

// Put what the user's last visit left on the disk over the image that comes with the page, if this
// browser keeps it. Without that everything works, and is forgotten on reload.
async function restoreDisk(url, image) {
  if (query.get("deterministic") === "1") return null; // every run the same
  try {
    const saved = await SavedDisk.open(new URL(url, location.href).pathname, image);
    if (saved.replaced) notice("This page has a new disk: the files saved on the old one do not fit it and were discarded.");
    return saved;
  } catch (error) {
    console.warn("the disk will not be saved:", error);
    notice(`The disk will be forgotten on reload: ${reason(error)}.`);
    return null;
  }
}

async function main() {
  const number = (name, fallback) => Number(query.get(name)) || fallback;
  const get = (layer, url, what) => {
    loading.begin(layer);
    setStatus("loading", `Loading ${what}`);
    return download(url, what, (size, total) => loading.progress(layer, size, total));
  };
  const emulator = await Machine.compile(await get("emulator", new URL("../n2d_emu.wasm", import.meta.url), "emulator"));
  loading.light("emulator");
  const machine = new Machine(emulator, {
    ram: number("ram", 128) * 1048576,
    timebase: number("timebase", 100000000),
    deterministic: query.get("deterministic") === "1",
  });
  loading.light("hdl", "chip");
  // What each one is made with is lit when it is loaded.
  const sources = [
    ["rom", "ROM", "loadRom", ["compiler"]],
    ["kernel", "kernel", "loadElf", ["compiler"]],
    ["disk", "disk image", "attachDisk", ["libc", "shell"]],
  ];
  const defaults = sources.some(([name]) => query.has(name)) ? {} : { rom: "rom.bin", disk: document.querySelector('meta[name="n2d-disk"]')?.content || "disk.img" };
  let saved = null;
  for (const [name, what, method, layers] of sources) {
    const url = query.get(name) ?? defaults[name];
    if (!url) continue;
    const data = await get(layers[0], url, what);
    if (name === "disk") {
      saved = await restoreDisk(url, data);
      connectFactory(saved);
    }
    machine[method](data);
    loading.light(...layers);
  }
  if (defaults.disk) offerCommands();
  saved?.watch(machine, (error) => notice(`From here on, changes to the disk are forgotten on reload: ${reason(error)}.`));
  const runner = new Runner(machine);
  runner.saved = saved;
  connectInput(runner);
  serial.focus();
  window.n2d = { machine, runner, serial, audio, saved }; // for the browser console and the tests
  loading.begin("kernel", "starting");
  runner.start();
}

main().catch((error) => {
  console.error(error);
  fail(error.message);
});
