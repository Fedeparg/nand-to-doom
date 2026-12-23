// When does losing the mouse mean that the user pressed Esc?
//
// While the page holds the pointer lock, the browser keeps Esc for itself: it releases the mouse
// and the page is not told about the key. The machine should see that Esc all the same. What the
// page does get is `pointerlockchange`, which says that the lock is gone but not why. The rule:
//
//   A lock that was held and is lost counts as one Esc (press and release), unless, from SETTLE
//   before the loss to SETTLE after it,
//   - the page let go of the mouse itself (release()), or
//   - the page was, became or is without focus, or hidden: alt-tab, another tab, another window,
//     the address bar. Browsers do not agree on whether `blur` and `visibilitychange` come before
//     or after `pointerlockchange`, hence a verdict after a pause instead of at once; or
//   - an Esc key reached the page, or is being held: that browser delivers the key, and it goes
//     to the machine like any other.
//
// A request for the lock that fails never held it, so it loses nothing. Two details:
//   - Held down, Esc begins to repeat after the lock has gone, and those repeats do reach the
//     page. They belong to the press that was already counted: a repeat is never a press.
//   - The release of the Esc that the browser kept may reach the page. A release without its
//     press says nothing about whether presses are delivered, so it does not count as a key.
//
// Not told apart from Esc: a browser that takes the lock away for a reason of its own while the
// page keeps the focus. No clock in here: times are given in ms, so tests can play any order.

export const SETTLE = 100;

export class EscapeRule {
  #locked = false;
  #ours = false; // the page itself is letting go
  #away = false; // no focus, or hidden
  #awayAt = -Infinity; // last time that it was
  #keyDown = false;
  #keyAt = -Infinity;
  #lostAt = null; // a loss that waits for its verdict

  locked() {
    this.#locked = true;
    this.#ours = false;
    this.#lostAt = null;
  }

  // The page is about to let go of the mouse.
  release() {
    if (this.#locked) this.#ours = true;
  }

  // True if a verdict is needed: call verdict() SETTLE ms later.
  lost(now) {
    const doubtful = this.#locked && !this.#ours;
    this.#locked = this.#ours = false;
    this.#lostAt = doubtful ? now : null;
    return doubtful;
  }

  attention(present, now) {
    if (!present || this.#away) this.#awayAt = now;
    if (!present) this.#keyDown = false; // its release will go elsewhere
    this.#away = !present;
  }

  // An Esc key event that reached the page.
  key(down, repeat, now) {
    if (repeat || (!down && !this.#keyDown)) return;
    this.#keyDown = down;
    this.#keyAt = now;
  }

  // Does the machine get an Esc? At most one yes for each loss.
  verdict() {
    if (this.#lostAt === null) return false;
    const since = this.#lostAt - SETTLE;
    this.#lostAt = null;
    return !this.#away && this.#awayAt < since && !this.#keyDown && this.#keyAt < since;
  }
}
