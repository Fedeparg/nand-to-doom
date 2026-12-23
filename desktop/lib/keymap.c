#include "keymap.h"

#include <string.h>

/* Usages 0x1e to 0x38 without the control keys, and 0x64: plain, shifted, AltGr */
struct key { unsigned short c[3]; };

#define GRAVE 0x60
#define ACUTE 0xb4
#define CIRC 0x5e
#define DIAER 0xa8
#define TILDE 0x7e
#define DEAD 0x8000             /* the accent waits for a letter */

static const struct key us[] = {
    { { '1', '!', 0 } }, { { '2', '@', 0 } }, { { '3', '#', 0 } }, { { '4', '$', 0 } }, { { '5', '%', 0x20ac } },
    { { '6', '^', 0 } }, { { '7', '&', 0 } }, { { '8', '*', 0 } }, { { '9', '(', 0 } }, { { '0', ')', 0 } },
    { { '\n', '\n', '\n' } }, { { 27, 27, 27 } }, { { 8, 8, 8 } }, { { '\t', '\t', '\t' } }, { { ' ', ' ', ' ' } },
    { { '-', '_', 0 } }, { { '=', '+', 0 } }, { { '[', '{', 0 } }, { { ']', '}', 0 } }, { { '\\', '|', 0 } },
    { { '\\', '|', 0 } }, { { ';', ':', 0 } }, { { '\'', '"', 0 } }, { { '`', '~', 0 } }, { { ',', '<', 0 } },
    { { '.', '>', 0 } }, { { '/', '?', 0 } }
};
static const struct key us64 = { { '\\', '|', 0 } };

static const struct key es[] = {
    { { '1', '!', '|' } }, { { '2', '"', '@' } }, { { '3', 0xb7, '#' } }, { { '4', '$', TILDE | DEAD } },
    { { '5', '%', 0x20ac } }, { { '6', '&', 0xac } }, { { '7', '/', 0 } }, { { '8', '(', 0 } }, { { '9', ')', 0 } },
    { { '0', '=', 0 } }, { { '\n', '\n', '\n' } }, { { 27, 27, 27 } }, { { 8, 8, 8 } }, { { '\t', '\t', '\t' } },
    { { ' ', ' ', ' ' } }, { { '\'', '?', 0 } }, { { 0xa1, 0xbf, 0 } }, { { GRAVE | DEAD, CIRC | DEAD, '[' } },
    { { '+', '*', ']' } }, { { 0xe7, 0xc7, '}' } }, { { 0xe7, 0xc7, '}' } }, { { 0xf1, 0xd1, '~' } },
    { { ACUTE | DEAD, DIAER | DEAD, '{' } }, { { 0xba, 0xaa, '\\' } }, { { ',', ';', 0 } }, { { '.', ':', 0 } },
    { { '-', '_', 0 } }
};
static const struct key es64 = { { '<', '>', '|' } };

static const char *const names[LAYOUT_COUNT] = { "us", "es" };

int keymap_layout(const char *name)
{
    int i;
    for (i = 0; i < LAYOUT_COUNT; i++)
        if (!strcmp(name, names[i])) return i;
    return -1;
}

const char *keymap_name(int layout) { return names[layout]; }

static unsigned compose(unsigned accent, unsigned c)
{
    static const struct { unsigned short accent; const char *from; unsigned char to[13]; } t[] = {
        { GRAVE, "aeiouAEIOU", { 0xe0, 0xe8, 0xec, 0xf2, 0xf9, 0xc0, 0xc8, 0xcc, 0xd2, 0xd9 } },
        { ACUTE, "aeiouyAEIOUY", { 0xe1, 0xe9, 0xed, 0xf3, 0xfa, 0xfd, 0xc1, 0xc9, 0xcd, 0xd3, 0xda, 0xdd } },
        { CIRC, "aeiouAEIOU", { 0xe2, 0xea, 0xee, 0xf4, 0xfb, 0xc2, 0xca, 0xce, 0xd4, 0xdb } },
        { DIAER, "aeiouyAEIOU", { 0xe4, 0xeb, 0xef, 0xf6, 0xfc, 0xff, 0xc4, 0xcb, 0xcf, 0xd6, 0xdc } },
        { TILDE, "anoANO", { 0xe3, 0xf1, 0xf5, 0xc3, 0xd1, 0xd5 } }
    };
    unsigned i;
    const char *p;
    for (i = 0; i < sizeof t / sizeof *t; i++)
        if (t[i].accent == accent && c < 128 && c && (p = strchr(t[i].from, (int)c)) != NULL) return t[i].to[p - t[i].from];
    return 0;
}

static int modifier(int usage)
{
    switch (usage) {
    case 0xe0: case 0xe4: return MOD_CTRL;
    case 0xe1: case 0xe5: return MOD_SHIFT;
    case 0xe2: return MOD_ALT;
    case 0xe6: return MOD_ALTGR;
    case 0xe3: case 0xe7: return MOD_SUPER;
    default: return 0;
    }
}

static unsigned keypad(int usage)
{
    static const char pad[] = "/*-+\n1234567890.";
    return usage >= 0x54 && usage <= 0x63 ? (unsigned char)pad[usage - 0x54] : 0;
}

unsigned keymap_key(struct keymap *k, int usage, int down)
{
    int mod = modifier(usage), level = k->mods & MOD_ALTGR ? 2 : k->mods & MOD_SHIFT ? 1 : 0;
    const struct key *key = NULL;
    unsigned c = 0, accent = k->dead;

    if (mod) {
        if (down) k->mods |= mod;
        else k->mods &= ~mod;
        return 0;
    }
    if (usage == K_CAPS) {
        if (down) k->mods ^= MOD_CAPS;
        return 0;
    }
    if (k->mods & (MOD_CTRL | MOD_ALT)) level = 0;
    if (usage >= 0x04 && usage <= 0x1d) {
        c = (unsigned)('a' + usage - 0x04);
        if (level == 2) c = c == 'e' ? 0x20ac : 0;
        else if ((level == 1) != ((k->mods & MOD_CAPS) != 0) && !(k->mods & (MOD_CTRL | MOD_ALT))) c -= 32;
    } else if (usage >= 0x1e && usage <= 0x38) {
        key = &(k->layout == LAYOUT_ES ? es : us)[usage - 0x1e];
    } else if (usage == 0x64) {
        key = k->layout == LAYOUT_ES ? &es64 : &us64;
    } else {
        c = keypad(usage);
    }
    if (key) {
        c = key->c[level];
        if ((k->mods & MOD_CAPS) && (c == 0xf1 || c == 0xe7) && level == 0) c -= 32;
    }
    if (!down) return c & ~(unsigned)DEAD;
    if (c & DEAD) {
        c &= ~(unsigned)DEAD;
        if (accent) {                       /* twice: the accent itself */
            k->dead = 0;
            return accent;
        }
        k->dead = c;
        return 0;
    }
    if (accent && c) {
        unsigned both = compose(accent, c);
        k->dead = 0;
        return both ? both : c == ' ' ? accent : c;
    }
    return c;
}

int keymap_told(struct keymap *k, unsigned text)
{
    k->dead = 0;
    if (text && (k->mods & (MOD_ALT | MOD_ALTGR))) return k->mods & ~(MOD_CTRL | MOD_ALT | MOD_ALTGR);
    return k->mods;
}
