// KeyboardEvent.code -> USB HID usage (keyboard page 0x07), and guest event words (MACHINE.md, INPUT).

const HID = {
  Enter: 0x28, Escape: 0x29, Backspace: 0x2a, Tab: 0x2b, Space: 0x2c, Minus: 0x2d, Equal: 0x2e,
  BracketLeft: 0x2f, BracketRight: 0x30, Backslash: 0x31, Semicolon: 0x33, Quote: 0x34,
  Backquote: 0x35, Comma: 0x36, Period: 0x37, Slash: 0x38, CapsLock: 0x39,
  PrintScreen: 0x46, ScrollLock: 0x47, Pause: 0x48, Insert: 0x49, Home: 0x4a, PageUp: 0x4b,
  Delete: 0x4c, End: 0x4d, PageDown: 0x4e,
  ArrowRight: 0x4f, ArrowLeft: 0x50, ArrowDown: 0x51, ArrowUp: 0x52,
  NumLock: 0x53, NumpadDivide: 0x54, NumpadMultiply: 0x55, NumpadSubtract: 0x56, NumpadAdd: 0x57,
  NumpadEnter: 0x58, NumpadDecimal: 0x63, IntlBackslash: 0x64, ContextMenu: 0x65, NumpadEqual: 0x67,
  IntlRo: 0x87, KanaMode: 0x88, IntlYen: 0x89, Convert: 0x8a, NonConvert: 0x8b,
  ControlLeft: 0xe0, ShiftLeft: 0xe1, AltLeft: 0xe2, MetaLeft: 0xe3,
  ControlRight: 0xe4, ShiftRight: 0xe5, AltRight: 0xe6, MetaRight: 0xe7,
};
for (let i = 0; i < 26; i++) HID[`Key${String.fromCharCode(65 + i)}`] = 0x04 + i;
for (let i = 1; i <= 10; i++) {
  HID[`Digit${i % 10}`] = 0x1d + i;
  HID[`Numpad${i % 10}`] = 0x58 + i;
}
for (let i = 1; i <= 12; i++) HID[`F${i}`] = 0x39 + i;

export const hidUsage = (code) => HID[code];

const word = (type, low) => ((type << 24) | low) >>> 0;
export const keyEvent = (usage, down) => word(down ? 1 : 2, usage);
export const buttonEvent = (button, down) => word(4, (down ? 0x100 : 0) | button);
// What the key pressed next types: a character, or "" for nothing.
export const textEvent = (character) => word(6, character ? character.codePointAt(0) : 0);
export const NO_KEY = 0; // the usage for text that comes from no single key
// Keys that type something on a keyboard of any layout: letters, digits, space, signs, the extra ISO and Japanese ones.
export const typesText = (usage) => (usage >= 0x04 && usage <= 0x27) || (usage >= 0x2c && usage <= 0x38) || usage === 0x64 || usage === 0x87 || usage === 0x89;
export const wheelEvent = (delta) => word(5, delta & 0xff);

// A movement as one or more events: each carries at most a signed 12-bit step per axis.
export function moveEvents(dx, dy) {
  const events = [];
  const clamp = (v) => Math.max(-2047, Math.min(2047, v));
  while (dx || dy) {
    const [sx, sy] = [clamp(dx), clamp(dy)];
    events.push(word(3, ((sx & 0xfff) << 12) | (sy & 0xfff)));
    dx -= sx;
    dy -= sy;
  }
  return events;
}
