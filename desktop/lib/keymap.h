/* From USB HID keyboard usages (what /dev/input delivers) to characters. */
#ifndef KEYMAP_H
#define KEYMAP_H

enum { MOD_SHIFT = 1, MOD_CTRL = 2, MOD_ALT = 4, MOD_ALTGR = 8, MOD_SUPER = 16, MOD_CAPS = 32 };

/* Keys without a character, by their usage */
enum {
    K_ENTER = 0x28, K_ESC = 0x29, K_BACKSPACE = 0x2a, K_TAB = 0x2b, K_CAPS = 0x39,
    K_F1 = 0x3a, K_F3 = 0x3c, K_F4 = 0x3d, K_F5 = 0x3e, K_F11 = 0x44, K_F12 = 0x45, K_INSERT = 0x49, K_HOME = 0x4a,
    K_PGUP = 0x4b, K_DELETE = 0x4c, K_END = 0x4d, K_PGDN = 0x4e, K_RIGHT = 0x4f, K_LEFT = 0x50,
    K_DOWN = 0x51, K_UP = 0x52
};

enum { LAYOUT_US, LAYOUT_ES, LAYOUT_COUNT };

struct keymap {
    int layout;
    int mods;                   /* MOD_* now in force */
    unsigned dead;              /* accent waiting for its letter */
};

int keymap_layout(const char *name);                    /* -1 if unknown */
const char *keymap_name(int layout);
/* Follows the modifiers and dead keys. Returns the character typed, with '\n', '\t', 8 and 27 for
 * their keys, or 0. With Ctrl or Alt held it is the character of the bare key. */
unsigned keymap_key(struct keymap *k, int usage, int down);
/* The machine's host knows the user's own layout and says that the key just pressed types `text`
 * (N2D_EV_KEY_TEXT; 0: nothing), whatever keymap_key returned. Returns the modifiers that remain:
 * those that only chose the character (AltGr, which some hosts report as Ctrl+Alt, or the Mac's
 * Option) are used up. Ctrl alone makes a shortcut and stays. */
int keymap_told(struct keymap *k, unsigned text);

#endif
