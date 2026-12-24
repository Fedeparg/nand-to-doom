// What is seen until the machine says its first word: its layers, from the gate up, each lit by the
// thing that really happened. No clock in here: a step that takes long looks long.
//
//   emulator            n2d_emu.wasm is here and compiled
//   hdl, chip           the machine exists: the emulator has made the one that the chip's design defines
//   compiler            the boot ROM (or a kernel by itself) is loaded: the first code that it compiled
//   libc, shell         the disk is loaded, with all the programs
//   kernel              begun when the machine starts, lit by the first output on the serial console

// "30.4 of 94.0 MiB", "4 KiB"
function amount(size, total = 0) {
  const small = Math.max(size, total) < 1048576;
  const number = (n) => (small ? Math.ceil(n / 1024) : (n / 1048576).toFixed(1));
  return `${number(size)}${total ? ` of ${number(total)}` : ""} ${small ? "KiB" : "MiB"}`;
}

export class Loading {
  constructor(element) {
    this.element = element;
    this.rows = Object.fromEntries([...element.querySelectorAll("[data-layer]")].map((row) => [row.dataset.layer, row]));
  }

  // `text`, if any, says on what the layer waits.
  begin(layer, text = "") {
    this.rows[layer].dataset.state = "begun";
    this.say(layer, text);
  }

  // Bytes of a download, for whoever waits for it. `total` is 0 if the server does not tell.
  progress(layer, size, total) {
    this.rows[layer].style.setProperty("--part", total ? size / total : 0);
    this.say(layer, size === total ? amount(size) : amount(size, total));
  }

  light(...layers) {
    for (const layer of layers) {
      this.rows[layer].dataset.state = "lit";
      this.rows[layer].dataset.at = performance.now();
    }
  }

  say(layer, text) {
    this.rows[layer].querySelector("span").textContent = text;
  }

  // The machine has something to show, or cannot run.
  end() {
    this.element.dataset.state = "over";
  }
}
