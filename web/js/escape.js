// When does losing the mouse, or full screen, mean that the user pressed Esc?
//
// While the page holds the pointer lock or is in full screen, the browser keeps Esc for itself: it
// releases the mouse, or leaves full screen, and the page is not told about the key. The machine
// should see that Esc all the same. What the page does get is `pointerlockchange` or
// `fullscreenchange`, which say that the thing is gone but not why. The rule:
//
//   A lock or a full screen that was held and is lost counts as one Esc (press and release), unless,
//   from SETTLE before the loss to SETTLE after it,
//   - the page let go of the mouse itself (release()), or
//   - the page was, became or is without focus, or hidden: alt-tab, another tab, another window,
//     the address bar. Browsers do not agree on whether `blur` and `visibilitychange` come before
//     or after `pointerlockchange`, hence a verdict after a pause instead of at once; or
//   - an Esc key reached the page, or is being held: that browser delivers the key, and it goes
//     to the machine like any other.
//
// One Esc may take both away, and then the two losses are not at the same time: leaving full screen
// may be animated. So the loss of one within SAME after the loss of the other is the same Esc. (Where
// each takes an Esc of its own, two in a hurry come out as one.) And when the page itself enters or
// leaves full screen (turn()), browsers may release the mouse as well: neither is an Esc.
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
export const SAME = 1000;

export class EscapeRule {
  #locked = false;
  #ours = false; // the page itself is letting go
  #full = false;
  #turning = false; // the page itself is entering or leaving full screen
  #filledAt = -Infinity;
  #lockLostAt = -Infinity;
  #fullLostAt = -Infinity;
  #away = false; // no focus, or hidden
  #awayAt = -Infinity; // last time that it was
  #keyDown = false;
  #keyAt = -Infinity;
  #lostAt = null; // a loss that waits for its verdict

  locked() {
    this.#locked = true;
    this.#ours = false;
    this.#lostAt = null;
    this.#lockLostAt = this.#fullLostAt = this.#filledAt = -Infinity; // what comes now is about this lock
  }

  // The page is about to let go of the mouse.
  release() {
    if (this.#locked) this.#ours = true;
  }

  // The page is about to enter or leave full screen; and that did not work.
  turn() {
    this.#turning = true;
  }
  turnFailed() {
    this.#turning = false;
  }

  // The page is now in full screen.
  filled(now) {
    this.#full = true;
    this.#turning = false;
    this.#filledAt = now;
    this.#lockLostAt = this.#fullLostAt = -Infinity;
  }

  // The mouse is gone. True if a verdict is needed: call verdict() SETTLE ms later.
  lost(now) {
    const doubtful = this.#locked && !this.#ours && !this.#turning && now - this.#filledAt >= SAME && now - this.#fullLostAt >= SAME;
    this.#locked = this.#ours = false;
    if (doubtful) this.#lostAt = this.#lockLostAt = now;
    return doubtful;
  }

  // The page is no longer in full screen. True as for lost().
  emptied(now) {
    const doubtful = this.#full && !this.#turning && now - this.#lockLostAt >= SAME;
    if (this.#full) this.#fullLostAt = now;
    this.#full = this.#turning = false;
    if (doubtful) this.#lostAt = now;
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
