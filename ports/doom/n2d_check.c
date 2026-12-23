/* Frame and game state log used to compare two builds of the game.
 *
 *   F <gametic> <frame hash> <palette hash> <state hash>
 *   E <gametic> <level> <x> <y> <z> <angle> <health> <rndindex> <prndindex> <state hash>
 *   A <sound frames mixed> <not silent> <not taken by the device>
 *
 * The frame hash covers the 320x200 paletted screen as it is at the end of a
 * main loop pass; frames of a screen wipe depend on the clock and are not
 * logged. The state hash accumulates every tic, logged or not: a difference in
 * any moving object at any tic changes all later records. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>

#include "doomstat.h"
#include "i_video.h"
#include "m_argv.h"
#include "p_local.h"
#include "n2d_check.h"
#include "n2d_sound.h"

extern int rndindex, prndindex;     /* m_random.c */

static int every;                   /* 0: off */
static int stop_at = -1;
static int last_tic = -1;
static uint32_t state = 2166136261u;

static uint32_t mix(uint32_t h, uint32_t v)
{
    h = (h ^ v) * 16777619u;
    return h ^ h >> 15;
}

static uint32_t hash_words(const uint32_t *p, int n)
{
    uint32_t h = 2166136261u;
    while (n-- > 0) h = mix(h, *p++);
    return h;
}

static uint32_t hash_state(uint32_t h)
{
    const thinker_t *t;
    int i;

    h = mix(h, (uint32_t)gametic);
    h = mix(h, (uint32_t)gamestate);
    h = mix(h, (uint32_t)rndindex << 8 | (uint32_t)prndindex);
    for (i = 0; i < MAXPLAYERS; i++) {
        if (!playeringame[i]) continue;
        h = mix(h, (uint32_t)players[i].health);
        h = mix(h, (uint32_t)players[i].armorpoints);
        h = mix(h, (uint32_t)players[i].killcount);
        h = mix(h, (uint32_t)players[i].itemcount);
        h = mix(h, (uint32_t)players[i].readyweapon);
    }
    if (gamestate != GS_LEVEL || !thinkercap.next) return h;
    for (t = thinkercap.next; t != &thinkercap; t = t->next) {
        const mobj_t *m = (const mobj_t *)t;
        if (t->function.acp1 != (actionf_p1)P_MobjThinker) continue;
        h = mix(h, (uint32_t)m->type);
        h = mix(h, (uint32_t)m->x);
        h = mix(h, (uint32_t)m->y);
        h = mix(h, (uint32_t)m->z);
        h = mix(h, (uint32_t)m->angle);
        h = mix(h, (uint32_t)m->momx);
        h = mix(h, (uint32_t)m->momy);
        h = mix(h, (uint32_t)m->momz);
        h = mix(h, (uint32_t)m->health);
        h = mix(h, (uint32_t)m->tics);
    }
    return h;
}

void check_init(void)
{
    int p = M_CheckParmWithArgs("-check", 1);
    if (p) every = atoi(myargv[p + 1]);
    p = M_CheckParmWithArgs("-stopat", 1);
    if (p) stop_at = atoi(myargv[p + 1]);
}

int check_tic(void)
{
    if (gametic == last_tic) return 0;
    last_tic = gametic;
    if (every > 0) {
        state = hash_state(state);
        if (gametic % every == 0) {
            uint32_t pal = 2166136261u;
            int i;
            for (i = 0; i < 256; i++)
                pal = mix(pal, (uint32_t)colors[i].r << 16 | (uint32_t)colors[i].g << 8 | colors[i].b);
            /* the zone allocator aligns the buffer; its size is a multiple of 4 */
            printf("F %d %08x %08x %08x\n", gametic,
                   (unsigned)hash_words((const uint32_t *)(const void *)I_VideoBuffer, SCREENWIDTH * SCREENHEIGHT / 4),
                   (unsigned)pal, (unsigned)state);
        }
    }
    return stop_at >= 0 && gametic >= stop_at;
}

void check_end(void)
{
    const mobj_t *m = players[consoleplayer].mo;
    if (every <= 0) return;
    printf("E %d e%dm%d", gametic, gameepisode, gamemap);
    if (gamestate == GS_LEVEL && m)
        printf(" %d %d %d %08x", (int)m->x, (int)m->y, (int)m->z, (unsigned)m->angle);
    else
        printf(" - - - -");
    printf(" %d %d %d %08x\n", players[consoleplayer].health, rndindex, prndindex, (unsigned)state);
    printf("A %u %u %u\n", n2d_sound_frames, n2d_sound_audible, n2d_sound_lost);
}
