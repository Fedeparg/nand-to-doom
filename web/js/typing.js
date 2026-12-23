// What does a key type? The page gets keys as positions (event.code) and as the characters of the
// user's own keyboard layout (event.key). The machine is given both: see docs/contracts/MACHINE.md,
// KEY_TEXT, for the screen; the serial console takes the characters alone.
//
// Accents typed with two keys, and input methods, compose their text in the browser, and only in an
// element that can be edited. So the keyboard belongs to a hidden <textarea>, one for the screen and
// one for the console, and most keys are kept from it. It gets only the keys that compose.

export const MAC = /^(Mac|iP)/.test(navigator.platform);

// The character that a keydown types: "" if none yet, as it goes into a composition;
// null if it is not text: a control key or a shortcut.
export function textOf(e, mac = MAC) {
  if (e.isComposing || e.keyCode === 229 || e.key === "Dead" || e.key === "Process") return "";
  if ([...e.key].length !== 1 || e.metaKey) return null;
  if (e.getModifierState("AltGraph")) return e.key; // some systems report it as Ctrl+Alt as well
  if (e.ctrlKey) return null;
  return e.altKey && !mac ? null : e.key; // the Mac's Option chooses characters, Alt elsewhere does not
}

const MODIFIERS = /^(Shift|Control|Alt|AltGraph|Meta|CapsLock)$/;

export class Typing {
  // down(event, text): a key was pressed; text as in textOf. Returns true if it was used, and the
  // browser must not act on it. up(event). composed(text): text that belongs to no single key.
  constructor(element, { down, up = () => {}, composed }) {
    this.element = element;
    this.composed = composed;
    this.dead = false; // the next key belongs to an accent, however the browser reports it
    element.addEventListener("keydown", (e) => {
      const own = textOf(e);
      const compose = own === "" || (this.dead && own !== null);
      const used = down(e, compose ? "" : own);
      if (compose) {
        this.dead = e.key === "Dead";
      } else {
        if (!MODIFIERS.test(e.key)) this.dead = false;
        if (used) e.preventDefault();
      }
    });
    element.addEventListener("keyup", up);
    element.addEventListener("compositionend", () => this.flush());
    element.addEventListener("input", (e) => {
      if (!e.isComposing) this.flush();
    });
    element.addEventListener("blur", () => {
      this.dead = false;
      element.value = "";
    });
  }

  flush() {
    const text = this.element.value;
    this.element.value = "";
    if (text) this.composed(text);
  }
}
