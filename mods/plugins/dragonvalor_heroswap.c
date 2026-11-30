/*
 * Dragon Valor (USA) "Play as" (experimental): trusted static plugin behind
 * mods/preloaded/packages/dragonvalor.heroswap.
 *
 * Every action stage loads with the hero the player picks (option `hero`,
 * also a row of the in-game menu's Experimental section) instead of its own.
 * The hero is data, not code (github victor-takai/dragon-valor-decomp,
 * docs/targets/hero-swap.md, tools/heroswap.py, whose rebuild this file
 * ports):
 *
 *   action pack (stage file 1)  the head of entry 0's install program: op 3
 *       (the hero object: behaviour script, 14 parts, 200 animation slots),
 *       its op 31 weld lists, op 52 kind 0 (its sound bank) and op 7 (its
 *       shadow); the entries those name. The stage's ops and entries follow.
 *   stage file 0  the VAB that op 51 kind 0 sends to sound slot 1 (the pack's
 *       entry 1 is its head), the TIMs that land in VRAM (384..447, 0..255),
 *       and the portrait, the TIM at (960, 432) 40 x 64 (CLUT row (0, 500)).
 *   event packs   frame 0 of every event image set (op 66) is the stage
 *       hero's portrait, uploaded back at each dialogue's end.
 *   name          g_Hero.index (0x80086318), written at a chapter start.
 *
 * Kits. At activation the plugin reads DATA.CDR from the disc in the drive
 * (psx_mod_read_disc_file, the whole file, about 440 / 500 MB, freed again;
 * a disc other than the session's straight from its image, see *the discs*)
 * and keeps, for each hero on that disc, a kit taken from the first stage of
 * the hero's first area (Clovis 1/1, Arlen 2/1, ..., Anita 9/1): the hero's
 * ops, the entries they name (animations no slot uses left out), the VAB,
 * the hero-page TIMs and the portrait. With them it keeps a table of every
 * action stage of the disc: the sizes the rebuild needs to lay the stage
 * out. Kits and tables are cached in mods/cache/dragonvalor.heroswap/ beside
 * the executable, so the next start reads nothing. The other disc's heroes
 * (Anna, Mihael, Anita on disc 2; Clovis to Phillip on disc 1; the Dragon
 * Valor, the prologue's dragon slayer, Clovis's kit dressed with his body
 * from 0/1, on disc 1: *a body from a story scene*) come from the
 * other disc's image when the runtime's disc roster knows where it is, and a
 * disc changed while the game runs (the game asks for disc 2) is read at the
 * next stage load.
 *
 * Two function-entry hooks (game.toml [recompiler] mod_function_entry_funcs):
 *
 *   StageBuffersAlloc (0x80035AB8), every stage load: when the stage is an
 *     action stage of the table and the chosen hero is not its own, the
 *     rebuilt sizes decide row 0 (file 0, then the pack, in whole sectors;
 *     g_StageBufferSizes[0], 0x80078B20) and sound slot 1 (the VAB body
 *     rounded up to 64 bytes; g_SoundBodySize[1], 0x80077DBC); they are
 *     raised when needed, unless the stage buffers or the sound slots would
 *     then go past the largest layout the game itself uses (that stage keeps
 *     its own hero). Otherwise the hero index the swap replaced comes back.
 *
 *   PackInstall (0x80035E48, a0 = the file just read): in a swapped stage,
 *     file 0 and the action pack (both read to ACTION's heap, 0x800C5E98)
 *     are rebuilt with the kit in place before the install; in any other
 *     pack, copies of the stage hero's portrait become the kit's (same size),
 *     the dialogues name the chosen hero (swap_names), a reload of the stage
 *     hero's texture becomes the kit's and a twin's variant of it is
 *     neutralised (swap_page_reloads), and a story scene's own copy of the
 *     stage's hero, or of the area hero's usual look, takes the kit's parts
 *     (swap_actors), when the rebuilt pack fits before the next stage buffer.
 *
 * Inert unless the feature is on and a hero chosen. Not handled: the scene
 * motions (op 23 into the hero's slots, a copy's own slots) stay the stage
 * hero's; the stage text bank (op 20) may name the hero; a scene copy's own
 * weapon (5/19's Kadum, 12/29's great sword) becomes the chosen hero's.
 */
#include <ctype.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#define dv_mkdir(p) _mkdir(p)
#else
#include <sys/stat.h>
#define dv_mkdir(p) mkdir((p), 0755)
#endif

#include <stdarg.h>

#include "cpu_state.h"
#include "mod_plugins.h"
#include "psx_sdl.h"   /* SDL_GetBasePath: the executable's folder */

#define DV_HS_PLUGIN          "dragonvalor.heroswap"
#define DV_HS_PKG             "dragonvalor.heroswap"
#define DV_HS_FEATURE         "play-as"
#define DV_HS_CACHE_DIR       "mods/cache/dragonvalor.heroswap"

#define DV_STAGE_AREA         0x800A2F18u   /* g_StageSelect.area (s16) */
#define DV_STAGE_STAGE        0x800A2F1Au   /* g_StageSelect.stage (s16) */
#define DV_STAGE_BUFFER_SIZES 0x80078B20u   /* g_StageBufferSizes[10], words */
#define DV_SOUND_BODY_SIZE    0x80077DB8u   /* g_SoundBodySize[12], bytes */
#define DV_HERO_INDEX         0x80086318u   /* g_Hero.index (u8) */
#define DV_STAGE_BUFFERS_ALLOC 0x80035AB8u
#define DV_PACK_INSTALL       0x80035E48u
#define DV_ACTION_HEAP        0x800C5E98u   /* g_ModuleHeapStart[3]: row 0 in ACTION */
#define DV_ARENA_END_MAX      0x801F269Cu   /* the largest stage layout of the discs (12/29, 0x801EE69C)
                                             * and 16 KB: above the buffers lies only the RAM stack, from
                                             * 0x801FFFF4 down, which the game uses for CD callbacks, sound
                                             * calls and two natives only (it runs on the scratchpad's);
                                             * measured 2026-11-25: its lowest word written in the test
                                             * states is 0x801FFBC0, and minutes of stages with 16 KB past
                                             * 0x801EE69C under a pattern wrote none of it (heroswap.py
                                             * ARENA_HEADROOM) */
#define DV_SPU_END_MAX        476096u       /* largest sound slots 1..9 of the discs (0/9) */
#define DV_RAM_END            0x80200000u
#define DV_SECTOR             2048u
#define DV_NODE               0x70u

#define HERO_COUNT 20
static const char* const kHeroValues[HERO_COUNT] = {
    "clovis", "arlen", "kodel", "felippe", "phillip", "gerome", "anna", "mihael", "anita",
    "dragonvalor", "oldclovis", "skeleton", "raimun", "lodonya", "shalya", "fannah", "jeanne", "phillipkadum",
    "mihael10", "gerome12"};
static const char* const kHeroNames[HERO_COUNT] = {
    "Clovis", "Arlen", "Kodel", "Felippe", "Phillip", "Gerome", "Anna", "Mihael", "Anita",
    "Dragon Valor", "Clovis (Old)", "Skeleton", "Raimun", "Lodonya", "Shalya", "Fannah", "Jeanne", "Phillip (Kadum)",
    "Mihael (area 10)", "Gerome (Old)"};
/* Where each kit comes from: the first stage of the hero's first area; the
 * bodies' is the prologue's Clovis (0/1), dressed (see *bodies from story
 * scenes*); the looks' (below) their area's: Gerome (Old)'s 12/4, whose
 * hero draws from page (576, 256) (its file 0's hero page is Anita's sheet;
 * kit_rehome bakes his into it). */
static const int kKitSource[HERO_COUNT][2] = {
    {1, 1}, {2, 1}, {3, 1}, {4, 1}, {5, 1}, {6, 1}, {7, 1}, {8, 1}, {9, 1},
    {0, 1}, {0, 1}, {0, 1}, {0, 1}, {0, 1}, {0, 1}, {0, 1}, {0, 1}, {0, 1},
    {10, 1}, {12, 4}};
static const uint8_t kHeroByArea[13] = {0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 7, 6, 5};   /* 0x8006CC70 */
/* The bodies (choices 9..17): characters with the heroes' body, worn by a
 * hero's kit (see *bodies from story scenes*; the player's requests,
 * 2026-11-23): by default the prologue Clovis's, or the one of option
 * `moves` (2026-11-24: "the women could use the female heroes' bodies").
 * They are no heroes of the game: for what it names by g_Hero.index (the
 * stats, the save, the spells) they play that hero's part, Clovis's for
 * the prologue's; the world map's walker is Clovis's. s_body_donor: the
 * hero whose kit the bodies' kits were last dressed from (-1: the prologue
 * Clovis's), see body_kits_refresh. */
#define BODY_FIRST 9
#define BODY_COUNT 9
/* The looks (2026-11-24, the player: "Mihael has two versions, green and
 * red"): two heroes wear another look in another area, each with its own
 * kit (model, moves, voice, portrait, weapon): Mihael in area 10 (green and
 * gold, the dark sword; area 8's, his kit, is red with the crystal one) and
 * Gerome in 12/1 and 12/4, Gerome (Old) in the menu (2026-11-30, the
 * player's name; a white lock, a brown vest, his own sword; drawn from page
 * (576, 256): kit_rehome; the rest of area 12 is Anita's). They play their hero's part
 * (g_Hero.index 7 / 5). The whole of area 10 is Mihael's green look, so
 * there the red Mihael is the swap and the green one the stage's own; area
 * 12 mixes Gerome's look and Anita, so the game's own hero there stays
 * Anita's index (dv_area_hero). */
#define LOOK_FIRST (BODY_FIRST + BODY_COUNT)
static const int kLookOf[HERO_COUNT - LOOK_FIRST] = {7, 5};      /* their hero */
static const int kLookArea[HERO_COUNT - LOOK_FIRST] = {10, -1};  /* an area all in that look, -1 none */
static int s_body_donor = -1;
static int is_body(int h) { return h >= BODY_FIRST && h < LOOK_FIRST; }
static int is_look(int h) { return h >= LOOK_FIRST && h < HERO_COUNT; }
static int game_hero(int h)
{
    return is_body(h) ? (s_body_donor >= 0 ? s_body_donor : 0) : is_look(h) ? kLookOf[h - LOOK_FIRST] : h;
}

/* The weapon models (hero node 2) of the action stages of both discs, by
 * geometry and look (a scan of the 226 stages, 2026-11-18; decomp
 * docs/targets/hero-swap.md, The weapon): each is taken from the first
 * stage that has it; the four magic swords are named by the game's own
 * dialogues. Azos (Clovis's; 3/1 "You're stealing the magic sword Azos?")
 * is also the first weapon of Arlen, Kodel, Phillip, Gerome and Anita (111
 * stages; the prologue's, 0/1..0/5, has a few more vertices and looks the
 * same, so it is not offered). Soul: Felippe's from 4/15 (4/13 "The magic
 * sword Soul is yours to protect now") and Anna's (area 7). Kadum: Mihael's
 * (area 8; 5/19 "You deserve to inherit Kadum", the twin there holds the
 * same model with another palette). Igunis: the three last campaigns
 * (areas 10, 11, 12: Mihael, Anna, Anita) start with the hero's own weapon
 * (dark, red, purple) and give Igunis (10/7, 12/7 "The magic sword Igunis
 * has chosen you as its master"; held at stage 2 and from 9 on). The 12/1
 * and 12/4 weapon is Gerome (Old)'s (first taken for Anita's: 12/1's hero is
 * his look, 2026-11-30), the purple one's design with a turquoise palette,
 * drawn from another page of its file 0 ((576, 256)): arm_kit moves its
 * texels into the hero page like the others'. */
/* The last four (2026-11-23, the player's request: "Raimun's sword"; decomp
 * `heroswap.py weapons`, docs/targets/hero-swap.md, Weapons of other
 * characters) are held by characters with the heroes' body: part 2 of the
 * object-th op 3 of a room file (file != 0), its texture in the file read
 * just before it into the same buffer (file - 1). Raimun, chapter 1's boss,
 * in 1/20 room 2's enemy group; Princess Jeanne in 4/1 room 1's scene;
 * Kodel in 3/1's opening scene, before Azos. (Mihael's in 11/4 looked the
 * same as Azos in play, the player: out.) The fifth (2026-11-25, the
 * player: "Clovis (Old)'s weapon on the other characters"): Old
 * Clovis's long sword, part 2 of 3/17 file 76's object 0 (his enemy group),
 * its texture in file 75. Its 54 prims of his sheet chain into one island
 * of 64 x 192 texels, taller than any hero page's free room, so it goes in
 * box by box (weapon_boxes, below): it fits every hero, look and body.
 * The last five (2026-11-30, the player: "Lodonya's sword"; names by the
 * player) are held in part 1: the bodies with their sword there and their
 * chest in part 2 were missed by the first scan, which looked at part 2
 * only; decomp `heroswap.py weapons` now looks at part 1 too and found
 * Lodonya's rapier (2/25 file 76's object 0, his enemy group; texture in
 * file 75, page (640, 256): a long thin blade with a black cross guard) and
 * the skeletons' bone (1/5 file 132, chapter 1's; texture in file 131); the
 * Dragon Valor's is Azos's look. A wider survey (every object, any part in
 * the hand region) found three more on bodies the scan's joint test skips
 * (3 of its 5 joints): Shalya's falchion (2/4 file 80, her scene), a red
 * broadsword of a common enemy (4/12 file 108; also 6/11 and chapters 7 to
 * 12) and an axe in 6/1's opening scene (file 176 object 1; its speakers
 * are Gerome, a Thief and the Thief Boss, the axe taken for the boss's). */
#define WEAPON_COUNT 18
#define WEAPON_CUTLASS 11
#define DV_WEAPON_NODE  2u
static const struct { const char* id; const char* name; int area, stage, file, obj, part; } kWeapons[WEAPON_COUNT] = {
    {"azos",       "Azos",                    1, 1, 0, 0, 2},
    {"soul",       "Soul",                    4, 15, 0, 0, 2},
    {"kadum",      "Kadum",                   8, 1, 0, 0, 2},
    {"igunis",     "Igunis",                  10, 2, 0, 0, 2},
    {"felippe",    "Felippe's first sword",   4, 3, 0, 0, 2},
    {"dark",       "Mihael's dark sword",     10, 1, 0, 0, 2},
    {"red",        "Anna's red weapon",       11, 1, 0, 0, 2},
    {"purple",     "Anita's purple sword",    12, 6, 0, 0, 2},
    {"turquoise",  "Gerome (Old)'s sword",    12, 1, 0, 0, 2},
    {"raimun",     "Raimun's sword",          1, 20, 84, 0, 2},
    {"jeanne",     "Jeanne's crystal sword",  4, 1, 80, 2, 2},
    {"cutlass",    "Kodel's cutlass",         3, 1, 80, 0, 2},
    {"longsword",  "Clovis (Old)'s long sword", 3, 17, 76, 0, 2},
    {"lodonya",    "Lodonya's rapier",        2, 25, 76, 0, 1},
    {"skeleton",   "Skeleton's bone",         1, 5, 132, 0, 1},
    {"falchion",   "Shalya's falchion",       2, 4, 80, 0, 1},
    {"redsword",   "Red broadsword",          4, 12, 108, 0, 1},
    {"axe",        "Thief Boss's axe",        6, 1, 176, 1, 1},
};
/* The cache key of a weapon model (the part-2 ones' as before; a part-1
 * weapon sets bit 27 and its part in bits 24..26: room files stay below
 * 256). */
static uint32_t weapon_key(int w)
{
    return (uint32_t)(kWeapons[w].area << 8 | kWeapons[w].stage) | (uint32_t)kWeapons[w].file << 16 |
           (uint32_t)kWeapons[w].obj << 28 |
           (kWeapons[w].part == (int)DV_WEAPON_NODE ? 0u : (0x8u | (uint32_t)kWeapons[w].part) << 24);
}

/* g_Hero.index during an area's chapter: ChapterInit writes g_HeroByArea,
 * ChapterStashMerge 8 in area 12 (decomp src/main/exeB_stats.c). */
static int dv_area_hero(int area) { return area == 12 ? 8 : (area >= 0 && area < 13 ? kHeroByArea[area] : -1); }

/* The hero (or look) an area shows by itself: its hero, or the look that
 * area is all in (Mihael's green in area 10). */
static int area_look(int area)
{
    int v;
    for (v = LOOK_FIRST; v < HERO_COUNT; v++)
        if (kLookArea[v - LOOK_FIRST] == area) return v;
    return dv_area_hero(area);
}

/* The look a stage's own hero object wears where its area mixes two: 12/1
 * and 12/4's hero is Gerome's area-12 look (every prim on page (576, 256),
 * which only those stages load), the rest of area 12 is Anita. There that
 * look with its own weapon is the stage's own: nothing to rebuild (its kit,
 * baked into the hero page by kit_rehome, would trade the stage's hero
 * page, Anita's sheet, for its own; heroswap.py does not rehome into a
 * stage whose hero draws from the same page). -1 elsewhere. */
static int stage_look(int area, int stage)
{
    return area == 12 && (stage == 1 || stage == 4) ? LOOK_FIRST + 1 : -1;
}

static const uint16_t kHeroPage[4] = {384, 0, 64, 256};
static const uint16_t kPortrait[4] = {960, 432, 40, 64};

/* --- bytes -------------------------------------------------------------- */

static uint32_t le32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void put32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static int16_t le16s(const uint8_t* p) { return (int16_t)(p[0] | p[1] << 8); }

typedef struct { uint8_t* p; uint32_t n, cap; } Buf;
static int buf_put(Buf* b, const void* d, uint32_t n)
{
    if (b->n + n > b->cap) {
        uint32_t cap = b->cap ? b->cap : 4096;
        uint8_t* q;
        while (cap < b->n + n) cap *= 2;
        if (!(q = (uint8_t*)realloc(b->p, cap))) return 0;
        b->p = q;
        b->cap = cap;
    }
    if (n) memcpy(b->p + b->n, d, n);
    b->n += n;
    return 1;
}
static int buf_u32(Buf* b, uint32_t v) { uint8_t t[4]; put32(t, v); return buf_put(b, t, 4); }
static void buf_free(Buf* b) { free(b->p); b->p = NULL; b->n = b->cap = 0; }

/* A container: { u32 count; u32 offset[count + 1]; entries }. */
typedef struct { const uint8_t* b; uint32_t len, n; uint32_t offs[4097]; } Ct;
static int ct_parse(Ct* c, const uint8_t* b, uint32_t len)
{
    uint32_t i;
    if (len < 8) return 0;
    c->b = b;
    c->len = len;
    c->n = le32(b);
    if (c->n < 1 || c->n > 4096 || 4u * (c->n + 2) > len) return 0;
    for (i = 0; i <= c->n; i++) c->offs[i] = le32(b + 4 + 4 * i);
    if (c->offs[0] != 4u * (c->n + 2) || c->offs[c->n] > len) return 0;
    for (i = 0; i < c->n; i++) if (c->offs[i] > c->offs[i + 1]) return 0;
    return 1;
}
#define CT_E(c, i) ((c)->b + (c)->offs[i])
#define CT_L(c, i) ((c)->offs[(i) + 1] - (c)->offs[i])

static int ct_build(Buf* out, const uint8_t* const* ents, const uint32_t* lens, uint32_t n)
{
    uint32_t i, off = 4 * (n + 2);
    out->n = 0;
    if (!buf_u32(out, n)) return 0;
    for (i = 0; i < n; i++) { if (!buf_u32(out, off)) return 0; off += lens[i]; }
    if (!buf_u32(out, off)) return 0;
    for (i = 0; i < n; i++) if (!buf_put(out, ents[i], lens[i])) return 0;
    return 1;
}

/* --- entry 0's program (decomp include/dv/pack.h, src/main/pack_install.c) -- */

typedef struct { uint32_t pos, op, size, ref0, nref; } Op;
typedef struct { Op ops[128]; int nops; uint32_t refs[2048]; int nrefs; } Prog;

/* Fixed size in words (opcode included) and the argument indices that hold
 * entry numbers; 0 = no such opcode (PackInstall would not advance). */
static const struct { uint8_t words; uint8_t refs[4]; uint8_t nrefs; } kOps[101] = {
    [1] = {15, {1, 2, 3, 4}, 4}, [2] = {1, {0}, 0}, [5] = {1, {0}, 0}, [6] = {2, {0}, 0},
    [7] = {3, {1, 2}, 2}, [8] = {2, {0}, 0}, [9] = {4, {0}, 0}, [10] = {2, {0}, 0},
    [11] = {2, {0}, 0}, [12] = {4, {0}, 0}, [13] = {3, {0}, 0}, [15] = {7, {1, 2, 3}, 3},
    [16] = {7, {0}, 0}, [17] = {7, {0}, 0}, [18] = {3, {0}, 0}, [19] = {3, {0}, 0},
    [20] = {2, {1}, 1}, [21] = {2, {1}, 1}, [23] = {4, {3}, 1}, [24] = {1, {0}, 0},
    [25] = {1, {0}, 0}, [28] = {2, {0}, 0}, [29] = {2, {0}, 0}, [30] = {2, {1}, 1},
    [54] = {2, {0}, 0}, [55] = {2, {0}, 0}, [56] = {1, {0}, 0}, [57] = {2, {0}, 0},
    [63] = {1, {0}, 0}, [64] = {1, {0}, 0}, [65] = {2, {1}, 1}, [66] = {3, {1, 2}, 2},
    [68] = {2, {0}, 0}, [70] = {3, {0}, 0}, [71] = {3, {0}, 0}, [72] = {2, {0}, 0},
    [73] = {2, {0}, 0}, [74] = {2, {0}, 0}, [75] = {2, {0}, 0}, [76] = {2, {0}, 0},
};

static int prog_ref(Prog* p, uint32_t pos)
{
    if (p->nrefs >= (int)(sizeof p->refs / sizeof p->refs[0])) return 0;
    p->refs[p->nrefs++] = pos;
    return 1;
}

static int prog_walk(Prog* p, const uint8_t* e0, uint32_t len)
{
    uint32_t pos = 0, i;
    p->nops = p->nrefs = 0;
    for (;;) {
        Op* o;
        uint32_t op;
        if (pos + 4 > len || p->nops >= (int)(sizeof p->ops / sizeof p->ops[0])) return 0;
        op = le32(e0 + pos);
        o = &p->ops[p->nops++];
        o->pos = pos;
        o->op = op;
        o->ref0 = (uint32_t)p->nrefs;
        if (op == 0) { o->size = 4; o->nref = 0; return 1; }
        if (op == 3) {
            uint32_t n, after, anims;
            if (pos + 16 > len) return 0;
            n = le32(e0 + pos + 12);
            after = pos + 16 + n * DV_NODE;
            if (n > 64 || after + 4 > len) return 0;
            anims = le32(e0 + after);
            if (anims > 1024 || after + 4 + 4 * anims > len) return 0;
            if (!prog_ref(p, pos + 8)) return 0;
            for (i = 0; i < n; i++)
                if (!prog_ref(p, pos + 16 + i * DV_NODE + 0x68) || !prog_ref(p, pos + 16 + i * DV_NODE + 0x6C)) return 0;
            for (i = 0; i < anims; i++) if (!prog_ref(p, after + 4 + 4 * i)) return 0;
            o->size = after + 4 + 4 * anims - pos;
        } else if (op == 31) {
            uint32_t n;
            if (pos + 12 > len) return 0;
            n = le32(e0 + pos + 8);
            o->size = 12 + 4 * n;
            if (!prog_ref(p, pos + 4)) return 0;
            for (i = 0; i < n && pos + 12 + 4 * i < len; i++) if (!prog_ref(p, pos + 12 + 4 * i)) return 0;
        } else if (op == 50) {
            if (pos + 8 > len) return 0;
            o->size = 8 + 0x48 * le32(e0 + pos + 4);
        } else if (op == 62) {
            uint32_t n = pos + 8 <= len ? le32(e0 + pos + 4) : 0;
            o->size = 8 + 4 * n;
            for (i = 0; i < n && pos + 8 + 4 * i < len; i++) if (!prog_ref(p, pos + 8 + 4 * i)) return 0;
        } else if (op == 67 || op == 100) {
            uint32_t n = pos + 8 <= len ? le32(e0 + pos + 4) : 0;
            o->size = 8 + 8 * n;
            for (i = 0; i < 2 * n && pos + 8 + 4 * i < len; i++) if (!prog_ref(p, pos + 8 + 4 * i)) return 0;
        } else if (op == 51 || op == 52 || op == 53) {
            uint32_t kind = pos + 8 <= len ? le32(e0 + pos + 4) : 99;
            o->size = 12;
            if (op == 53 ? (kind == 3 || kind == 4 || kind == 6) : (kind == 0 || (kind >= 3 && kind <= 6)))
                if (!prog_ref(p, pos + 8)) return 0;
        } else if (op <= 100 && kOps[op].words) {
            o->size = 4u * kOps[op].words;
            for (i = 0; i < kOps[op].nrefs; i++) if (!prog_ref(p, pos + 4u * kOps[op].refs[i])) return 0;
        } else {
            return 0;
        }
        o->nref = (uint32_t)p->nrefs - o->ref0;
        pos += o->size;
        if (pos > len) return 0;
    }
}

static int is_hero_op(const uint8_t* e0, const Op* o)
{
    return o->op == 31 || o->op == 7 || (o->op == 52 && le32(e0 + o->pos + 4) == 0);
}

/* The hero / stage split of an action pack (tools/heroswap.py split_pack). */
typedef struct {
    Ct ct;
    Prog prog;
    int k;                 /* ops[0..k) are the hero's */
    uint32_t prefix_end;   /* their bytes in entry 0 */
    uint32_t core;         /* entries 1..core */
    uint32_t tail[16];     /* hero entries after core, sorted */
    int ntail;
} Split;

static int split_pack(Split* s, const uint8_t* b, uint32_t len)
{
    const uint8_t* e0;
    int i, n7 = 0, n52 = 0;
    uint32_t r;
    if (!ct_parse(&s->ct, b, len)) return 0;
    e0 = CT_E(&s->ct, 0);
    if (!prog_walk(&s->prog, e0, CT_L(&s->ct, 0)) || s->prog.ops[0].op != 3) return 0;
    for (s->k = 1; s->prog.ops[s->k].op != 0 && is_hero_op(e0, &s->prog.ops[s->k]); s->k++) {}
    s->prefix_end = s->prog.ops[s->k].pos;
    s->core = 0;
    for (i = 0; i < s->k; i++) {
        const Op* o = &s->prog.ops[i];
        n7 += o->op == 7;
        n52 += o->op == 52;
        if (o->op == 3 || o->op == 52)
            for (r = 0; r < o->nref; r++) {
                uint32_t v = le32(e0 + s->prog.refs[o->ref0 + r]);
                if (v < 1) return 0;
                if (v > s->core) s->core = v;
            }
    }
    if (n7 != 1 || n52 != 1) return 0;
    s->ntail = 0;
    for (i = 0; i < s->k; i++) {
        const Op* o = &s->prog.ops[i];
        for (r = 0; r < o->nref; r++) {
            uint32_t v = le32(e0 + s->prog.refs[o->ref0 + r]);
            int j, dup = 0;
            if (o->op == 31 && r > 0 && v > s->core) return 0;   /* weld parts must be core */
            if (v >= s->ct.n) return 0;
            if (v <= s->core) continue;
            for (j = 0; j < s->ntail; j++) dup |= s->tail[j] == v;
            if (!dup) {
                if (s->ntail == 16) return 0;
                s->tail[s->ntail++] = v;
            }
        }
    }
    for (i = 1; i < s->ntail; i++) {           /* sort */
        uint32_t v = s->tail[i];
        int j = i - 1;
        while (j >= 0 && s->tail[j] > v) { s->tail[j + 1] = s->tail[j]; j--; }
        s->tail[j + 1] = v;
    }
    for (i = s->k; i < s->prog.nops; i++) {    /* the stage's ops name no hero entry */
        const Op* o = &s->prog.ops[i];
        for (r = 0; r < o->nref; r++) {
            uint32_t v = le32(e0 + s->prog.refs[o->ref0 + r]);
            int j;
            if (v <= s->core || v >= s->ct.n) return 0;
            for (j = 0; j < s->ntail; j++) if (s->tail[j] == v) return 0;
        }
    }
    return 1;
}

static int split_is_tail(const Split* s, uint32_t v)
{
    int j;
    for (j = 0; j < s->ntail; j++) if (s->tail[j] == v) return 1;
    return 0;
}

/* --- TIM chains (decomp src/main/exeD_texture.c, TimQueueAdd) ----------- */

typedef struct { uint32_t start, end; uint16_t clut[4], image[4]; int has_clut; } Tim;

static int tim_chain(const uint8_t* b, uint32_t len, Tim* out, int max, uint32_t* end)
{
    uint32_t pos = 0;
    int n = 0, k;
    while (pos + 0x1C <= len && !memcmp(b + pos, "TIM_CODE", 8) && le32(b + pos + 8) == 0x10 && n < max) {
        uint32_t flags = le32(b + pos + 12), bn = le32(b + pos + 16);
        Tim* t = &out[n];
        t->start = pos;
        if (flags == 2) {
            t->has_clut = 0;
            for (k = 0; k < 4; k++) t->image[k] = (uint16_t)le16s(b + pos + 20 + 2 * k);
            t->end = pos + 16 + bn;
        } else if (flags == 8 || flags == 9) {
            uint32_t ib = pos + 16 + bn;
            if (ib + 12 > len) break;
            t->has_clut = 1;
            for (k = 0; k < 4; k++) t->clut[k] = (uint16_t)le16s(b + pos + 20 + 2 * k);
            for (k = 0; k < 4; k++) t->image[k] = (uint16_t)le16s(b + ib + 4 + 2 * k);
            t->end = ib + le32(b + ib);
        } else {
            break;
        }
        if (t->end > len || t->end <= pos) break;
        pos = t->end;
        n++;
    }
    if (end) *end = pos;
    return n;
}

static int rect_overlaps(const uint16_t* a, const uint16_t* b)
{
    return a[0] < b[0] + b[2] && b[0] < a[0] + a[2] && a[1] < b[1] + b[3] && b[1] < a[1] + a[3];
}
static int tim_in_page(const Tim* t)
{
    return rect_overlaps(t->image, kHeroPage) || (t->has_clut && rect_overlaps(t->clut, kHeroPage));
}
static int tim_is_portrait(const Tim* t) { return !memcmp(t->image, kPortrait, sizeof kPortrait); }

/* --- kits ------------------------------------------------------------------ */

typedef struct {
    int ready;
    Buf ops;                  /* the hero's ops, entry refs renumbered to kit entries 1..n */
    uint32_t refs[512];       /* byte offsets of those refs in ops */
    uint32_t nrefs;
    uint32_t nent, ntail;     /* entries; the last ntail are the hero-tail ones */
    uint8_t* ent[400];
    uint32_t entlen[400];
    Buf vab;
    Buf page;                 /* the hero-page TIMs laid end to end */
    uint32_t npage;
    Buf portrait;
    /* a body's shot's sound left out (lite_of; for the stages it does not
     * fit): the VAB, the bank header entry lite_hb, the script entry
     * lite_se; lite_vab.n 0: none */
    Buf lite_vab, lite_bank, lite_script;
    uint32_t lite_hb, lite_se;
} Kit;

static Kit s_kits[HERO_COUNT];

/* A weapon model: its stage's hero node-2 prims and verts entries and the
 * stage's (last) hero-page TIM, where the weapon's texels and CLUTs are. */
typedef struct { int ready; Buf prims, verts, page; } WKit;
static WKit s_wkits[WEAPON_COUNT];

/* The world map's walker (decomp src/map/mod2_worldmap.c, MapWalkerDraw):
 * an 8-bit sprite on page (832, 0), 8 frames of 32 px per direction, CLUT
 * (384, 240). Map stages upload it in a 192 x 176 sheet at VRAM (768, 0)
 * (CLUT block (384, 240, 272, 2)), whose left half holds the map's own
 * labels and buttons: the walker is the right half (units 64..191) of rows
 * 0..143, its palette the first 256 entries of the CLUT's row 0. */
#define DV_SHEET_W      192u                  /* 16-bit units */
#define DV_SHEET_H      176u
#define DV_WALK_X0      64u
#define DV_WALK_W       128u
#define DV_WALK_H       144u
typedef struct {
    int ready;
    uint8_t walker[DV_WALK_H * DV_WALK_W * 2];
    uint8_t pal[512];
} MapKit;
static MapKit s_mapkits[HERO_COUNT];

/* The sheet TIM in a chain (img (768, 0, 192, 176), CLUT (384, 240, 272, 2)):
 * offsets of its CLUT data and image data in b, or 0. */
static int sheet_find(const uint8_t* b, uint32_t len, uint32_t* clut_at, uint32_t* img_at)
{
    static Tim t[64];
    int n = tim_chain(b, len, t, 64, NULL), j;
    for (j = 0; j < n; j++) {
        const uint16_t want_img[4] = {768, 0, DV_SHEET_W, DV_SHEET_H}, want_clut[4] = {384, 240, 272, 2};
        uint32_t cbn;
        if (!t[j].has_clut || memcmp(t[j].image, want_img, 8) || memcmp(t[j].clut, want_clut, 8)) continue;
        cbn = le32(b + t[j].start + 16);
        *clut_at = t[j].start + 16 + 12;
        *img_at = t[j].start + 16 + cbn + 12;
        if (*img_at + DV_SHEET_W * DV_SHEET_H * 2 > len || *clut_at + 512 > len) return 0;
        return 1;
    }
    return 0;
}

static void mapkit_take(MapKit* m, const uint8_t* b, uint32_t clut_at, uint32_t img_at)
{
    uint32_t y;
    for (y = 0; y < DV_WALK_H; y++)
        memcpy(m->walker + y * DV_WALK_W * 2, b + img_at + (y * DV_SHEET_W + DV_WALK_X0) * 2, DV_WALK_W * 2);
    memcpy(m->pal, b + clut_at, 512);
    m->ready = 1;
}

static void mapkit_put(const MapKit* m, uint8_t* b, uint32_t clut_at, uint32_t img_at)
{
    uint32_t y;
    for (y = 0; y < DV_WALK_H; y++)
        memcpy(b + img_at + (y * DV_SHEET_W + DV_WALK_X0) * 2, m->walker + y * DV_WALK_W * 2, DV_WALK_W * 2);
    memcpy(b + clut_at, m->pal, 512);
}

static void kit_free(Kit* k)
{
    uint32_t i;
    for (i = 0; i < k->nent; i++) free(k->ent[i]);
    buf_free(&k->ops);
    buf_free(&k->vab);
    buf_free(&k->page);
    buf_free(&k->portrait);
    buf_free(&k->lite_vab);
    buf_free(&k->lite_bank);
    buf_free(&k->lite_script);
    memset(k, 0, sizeof *k);
}

/* File 0: its VAB entry (op 51 kind 0) and TIM chain entry (op 30). */
static int file0_parts(const Ct* c, uint32_t* vab, uint32_t* tims)
{
    static Prog p;
    int i, nv = 0, nt = 0;
    if (!prog_walk(&p, CT_E(c, 0), CT_L(c, 0))) return 0;
    for (i = 0; i < p.nops; i++) {
        const Op* o = &p.ops[i];
        const uint8_t* e0 = CT_E(c, 0);
        if (o->op == 51 && le32(e0 + o->pos + 4) == 0 && o->nref) { *vab = le32(e0 + p.refs[o->ref0]); nv++; }
        if (o->op == 30 && o->nref) { *tims = le32(e0 + p.refs[o->ref0]); nt++; }
    }
    return nv == 1 && nt == 1 && *vab < c->n && *tims < c->n;
}

static int kit_build(Kit* k, const uint8_t* f0, uint32_t f0len, const uint8_t* pk, uint32_t pklen)
{
    static Split s;
    static Ct c0;
    static Tim tims[64];
    static uint32_t map[4097];
    const uint8_t* e0;
    uint32_t i, vab, te, end;
    int nt, j;

    memset(k, 0, sizeof *k);
    if (!split_pack(&s, pk, pklen)) return 0;
    e0 = CT_E(&s.ct, 0);
    memset(map, 0, sizeof map);
    /* entries: the named core ones in order, then the tail ones */
    for (i = 1; i <= s.core; i++) {
        int named = 0;
        uint32_t r;
        for (j = 0; j < s.k && !named; j++)
            for (r = 0; r < s.prog.ops[j].nref; r++)
                if (le32(e0 + s.prog.refs[s.prog.ops[j].ref0 + r]) == i) { named = 1; break; }
        if (!named) continue;
        if (k->nent == 400) return 0;
        map[i] = ++k->nent;
    }
    for (j = 0; j < s.ntail; j++) {
        if (k->nent == 400) return 0;
        map[s.tail[j]] = ++k->nent;
    }
    k->ntail = (uint32_t)s.ntail;
    for (i = 1; i <= s.core; i++)
        if (map[i]) {
            k->entlen[map[i] - 1] = CT_L(&s.ct, i);
            k->ent[map[i] - 1] = (uint8_t*)malloc(CT_L(&s.ct, i) ? CT_L(&s.ct, i) : 1);
            if (!k->ent[map[i] - 1]) return 0;
            memcpy(k->ent[map[i] - 1], CT_E(&s.ct, i), CT_L(&s.ct, i));
        }
    for (j = 0; j < s.ntail; j++) {
        uint32_t t = s.tail[j], m = map[t] - 1;
        k->entlen[m] = CT_L(&s.ct, t);
        k->ent[m] = (uint8_t*)malloc(CT_L(&s.ct, t) ? CT_L(&s.ct, t) : 1);
        if (!k->ent[m]) return 0;
        memcpy(k->ent[m], CT_E(&s.ct, t), CT_L(&s.ct, t));
    }
    /* the hero's ops, renumbered */
    if (!buf_put(&k->ops, e0, s.prefix_end)) return 0;
    for (j = 0; j < s.k; j++) {
        uint32_t r;
        for (r = 0; r < s.prog.ops[j].nref; r++) {
            uint32_t pos = s.prog.refs[s.prog.ops[j].ref0 + r];
            if (k->nrefs == 512) return 0;
            put32(k->ops.p + pos, map[le32(e0 + pos)]);
            k->refs[k->nrefs++] = pos;
        }
    }
    /* file 0: VAB, hero-page TIMs, portrait */
    if (!ct_parse(&c0, f0, f0len) || !file0_parts(&c0, &vab, &te)) return 0;
    if (!buf_put(&k->vab, CT_E(&c0, vab), CT_L(&c0, vab))) return 0;
    nt = tim_chain(CT_E(&c0, te), CT_L(&c0, te), tims, 64, &end);
    for (j = 0; j < nt; j++) {
        const uint8_t* t = CT_E(&c0, te) + tims[j].start;
        uint32_t n = tims[j].end - tims[j].start;
        if (tim_in_page(&tims[j])) { if (!buf_put(&k->page, t, n)) return 0; k->npage++; }
        if (tim_is_portrait(&tims[j])) { k->portrait.n = 0; if (!buf_put(&k->portrait, t, n)) return 0; }
    }
    if (!k->npage || !k->portrait.n) return 0;
    k->ready = 1;
    return 1;
}

/* VAB body bytes of a VAB_CODE section (decomp src/main/exeD_sound.c). */
static uint32_t vab_body(const uint8_t* v, uint32_t len)
{
    uint32_t hdr;
    int16_t ps;
    if (len < 12 || memcmp(v, "VAB_CODE", 8)) return 0;
    hdr = le32(v + 8) * 16 + 12;
    if (hdr + 0x20 > len || memcmp(v + hdr, "pBAV", 4)) return 0;
    ps = le16s(v + hdr + 0x12);
    return le32(v + hdr + 12) - (0xA20u + ((uint32_t)ps << 9));
}

/* --- per-stage table ------------------------------------------------------ */

typedef struct {
    uint8_t area, stage, ok, pad;
    uint32_t f0_len, f0_vab, f0_page;   /* file 0's length, its VAB, its hero-page TIMs */
    uint32_t pk_stage_n, pk_stage_bytes, pk_stage_ops;  /* the pack's stage entries, ops bytes */
    uint32_t copy_parts, copy_weld;     /* a story scene's copy of the hero: its parts, its weld lists (bytes) */
} StageRec;

static StageRec s_stages[2][64 * 13];
static int s_nstages[2];
static int s_disc_ready[2];

static const StageRec* stage_find(int area, int stage)
{
    int d = area >= 7, i;
    for (i = 0; i < s_nstages[d]; i++)
        if (s_stages[d][i].area == area && s_stages[d][i].stage == stage) return &s_stages[d][i];
    return NULL;
}

static uint32_t kit_entries_bytes(const Kit* k)
{
    uint32_t i, t = 0;
    for (i = 0; i < k->nent; i++) t += k->entlen[i];
    return t;
}

/* Bytes of the kit's 14 parts (prims + verts) and of its weld lists. */
static void kit_part_bytes(const Kit* k, uint32_t* parts, uint32_t* weld)
{
    uint32_t i, kn = le32(k->ops.p + 12), pos = 0;
    *parts = *weld = 0;
    for (i = 0; i < kn && i < 32; i++) {
        uint32_t pe = le32(k->ops.p + 16 + i * DV_NODE + 0x68), ve = le32(k->ops.p + 16 + i * DV_NODE + 0x6C);
        if (pe && pe <= k->nent) *parts += k->entlen[pe - 1];
        if (ve && ve <= k->nent) *parts += k->entlen[ve - 1];
    }
    /* the ops after op 3: op 31 = { 31, list, n, parts[n] } */
    pos = 16 + kn * DV_NODE;
    pos += 4 + 4 * le32(k->ops.p + pos);
    while (pos + 12 <= k->ops.n) {
        uint32_t op = le32(k->ops.p + pos);
        if (op == 31) {
            uint32_t list = le32(k->ops.p + pos + 4);
            if (list && list <= k->nent) *weld += k->entlen[list - 1] + 12 + 4 * le32(k->ops.p + pos + 8);
            pos += 12 + 4 * le32(k->ops.p + pos + 8);
        } else if (op == 52 || op == 7) {
            pos += 12;
        } else {
            break;
        }
    }
}

/* Sizes of the rebuilt files (the merges below build exactly these). */
static void rebuilt_sizes(const StageRec* r, const Kit* k, uint32_t* f0, uint32_t* pk)
{
    uint32_t n = 1 + k->nent + r->pk_stage_n;
    *pk = 4 * (n + 2) + (k->ops.n + r->pk_stage_ops) + kit_entries_bytes(k) + r->pk_stage_bytes;
    *f0 = r->f0_len - r->f0_vab + k->vab.n - r->f0_page + k->page.n;
}

/* --- DATA.CDR -------------------------------------------------------------- */

typedef struct { const uint8_t* b; uint32_t len; } Cdr;

static uint32_t msf(const uint8_t* p) { return ((uint32_t)p[0] * 60 + p[1]) * 75 + p[2]; }

static const uint8_t* cdr_at(const Cdr* d, uint32_t sector, uint32_t* avail)
{
    if ((uint64_t)sector * DV_SECTOR >= d->len) return NULL;
    *avail = d->len - sector * DV_SECTOR;
    return d->b + (size_t)sector * DV_SECTOR;
}

/* The stage's files: start sector (relative to the index) and sector count. */
static int cdr_stage(const Cdr* d, int area, int stage, uint32_t* idx, uint32_t* starts, uint32_t* counts, int* nfiles)
{
    static Ct h, sec;
    uint32_t avail, ah, ns, i, s[256];
    const uint8_t* p = cdr_at(d, 0, &avail);
    int n = 0, j;
    if (!p) return 0;
    ah = 1 + msf(p + 4 * area);
    if (!(p = cdr_at(d, ah, &avail)) || !ct_parse(&h, p, avail) || h.n != 3) return 0;
    if ((uint32_t)stage * 4 + 4 > CT_L(&h, 1) || !msf(CT_E(&h, 1) + 4 * stage)) return 0;
    *idx = ah + msf(CT_E(&h, 1) + 4 * stage);
    if (!(p = cdr_at(d, *idx, &avail)) || !ct_parse(&sec, p, avail) || sec.n != 4) return 0;
    ns = CT_L(&sec, 3) / 4;
    for (i = 0; i < ns && i < 256; i++) {
        uint32_t v = msf(CT_E(&sec, 3) + 4 * i);
        if (v) s[n++] = v;
    }
    *nfiles = 0;
    for (j = 0; j < n; j++) {
        uint32_t next = 0;
        int m;
        for (m = j + 1; m < n; m++) if (s[m] > s[j]) { next = s[m]; break; }
        if (!next) break;
        starts[*nfiles] = s[j];
        counts[(*nfiles)++] = next - s[j];
    }
    return *nfiles >= 2;
}

static const uint8_t* cdr_file(const Cdr* d, uint32_t idx, uint32_t start, uint32_t count, uint32_t* len)
{
    uint32_t avail;
    const uint8_t* p = cdr_at(d, idx + start, &avail);
    if (!p) return NULL;
    *len = count * DV_SECTOR < avail ? count * DV_SECTOR : avail;
    return p;
}

/* The area hero's look: its kit's vertex entries (node i -> bytes), so a
 * scene copy is found when the stage's own hero looks different. 5/20 and
 * 5/24 play Phillip with Kadum (13 of 14 vertex entries differ from 5/1's)
 * while their scene copies (file 80, object 0) are the plain Phillip of
 * 5/1 (12 of 14 equal). */
static uint32_t kit_node_ref(const Kit* k, uint32_t i, uint32_t field);
static int kit_verts(const Kit* k, const uint8_t** v, uint32_t* l)
{
    uint32_t i, n = 0;
    for (i = 0; i < 14; i++) { v[i] = NULL; l[i] = 0; }
    if (!k || !k->ready) return 0;
    for (i = 0; i < 14 && i < le32(k->ops.p + 12); i++) {
        uint32_t e = kit_node_ref(k, i, 0x6C);
        if (e && e <= k->nent) { v[i] = k->ent[e - 1]; l[i] = k->entlen[e - 1]; n++; }
    }
    return (int)n;
}

/* A story scene's copy of the stage's hero in the stage's room files (65..):
 * a 10+ part op 3 whose vertex entries are the hero's, or the area hero's
 * kit's (see swap_actors). Notes the bytes of its parts and of its weld
 * lists, which the swap replaces: the warp row grows by the difference. */
static void scan_scene_copy(const Cdr* d, uint32_t idx, const uint32_t* starts, const uint32_t* counts, int nf,
                            const Split* s, const Kit* ak, StageRec* r)
{
    static Ct ce;
    static Prog pp;
    const uint8_t *hv[14], *kv[14];
    uint32_t hl[14], kl[14], i, len;
    int n, m, j, nh = 0;
    kit_verts(ak, kv, kl);
    for (i = 0; i < 14; i++) {
        uint32_t v = le32(CT_E(&s->ct, 0) + 16 + i * DV_NODE + 0x6C);
        hv[i] = v < s->ct.n ? CT_E(&s->ct, v) : NULL;
        hl[i] = v < s->ct.n ? CT_L(&s->ct, v) : 0;
        nh += hv[i] != NULL;
    }
    if (nh < 10) return;
    for (n = 65; n < nf; n++) {
        const uint8_t* f;
        const uint8_t* e0;
        for (m = 65; m < n && starts[m] != starts[n]; m++) {}
        if (m < n) continue;                         /* same bytes as an earlier number */
        if (!(f = cdr_file(d, idx, starts[n], counts[n], &len)) || !ct_parse(&ce, f, len) ||
            !prog_walk(&pp, CT_E(&ce, 0), CT_L(&ce, 0)))
            continue;
        e0 = CT_E(&ce, 0);
        for (j = 0; j < pp.nops; j++) {
            const Op* o = &pp.ops[j];
            uint32_t nodes, hits = 0, khits = 0, parts = 0, weld = 0, k2, rr;
            if (o->op != 3) continue;
            nodes = le32(e0 + o->pos + 12);
            if (nodes < 10 || nodes > 32) continue;
            for (i = 0; i < nodes && i < 14; i++) {
                uint32_t v = le32(e0 + o->pos + 16 + i * DV_NODE + 0x6C);
                if (v < ce.n && hv[i] && CT_L(&ce, v) == hl[i] && !memcmp(CT_E(&ce, v), hv[i], hl[i])) hits++;
                if (v < ce.n && kv[i] && CT_L(&ce, v) == kl[i] && !memcmp(CT_E(&ce, v), kv[i], kl[i])) khits++;
            }
            if (hits < 10 && khits < 10) continue;
            for (i = 0; i < nodes && i < 14; i++) {
                uint32_t pe = le32(e0 + o->pos + 16 + i * DV_NODE + 0x68), ve = le32(e0 + o->pos + 16 + i * DV_NODE + 0x6C);
                if (pe < ce.n) parts += CT_L(&ce, pe);
                if (ve < ce.n) parts += CT_L(&ce, ve);
            }
            for (k2 = 0; k2 < (uint32_t)pp.nops; k2++) {      /* its weld lists */
                const Op* w = &pp.ops[k2];
                int mine = 0;
                if (w->op != 31 || !w->nref) continue;
                for (rr = 1; rr < w->nref && !mine; rr++) {
                    uint32_t pe = le32(e0 + pp.refs[w->ref0 + rr]);
                    for (i = 0; i < nodes && i < 14; i++)
                        if (pe == le32(e0 + o->pos + 16 + i * DV_NODE + 0x68)) mine = 1;
                }
                if (mine && le32(e0 + pp.refs[w->ref0]) < ce.n) weld += CT_L(&ce, le32(e0 + pp.refs[w->ref0]));
            }
            r->copy_parts = parts;
            r->copy_weld = weld;
            return;
        }
    }
}

/* --- the discs --------------------------------------------------------------
 * psxrecomp's plugin disc reads (psx_mod_read_disc_file, _disc_file_extent)
 * read the disc the session started with. The game asks for disc 2 at the end
 * of disc 1 and the runtime answers by mounting the roster's other image
 * (cdrom_disc_select, runtime include/cdrom.h); those reads never see it, so
 * disc 2's stages found no table and kept their own hero (seen 2026-11-17,
 * 9/10 reached from a disc 1 session). The roster says which image is in the
 * drive and where each image is, so a disc other than the session's is read
 * here from its image: the .cue's first FILE, MODE2/2352 sectors (2048 data
 * bytes at +24; a bare image of 2048-byte sectors also works), DATA.CDR in
 * the ISO 9660 root. The same reader fetches the other disc's kits, so a
 * disc 2 hero no longer needs disc 2 started once. */
int cdrom_disc_selected(void);
const char* cdrom_disc_roster_path(int index_1based);
int cdrom_disc_roster_count(void);

typedef struct { FILE* f; uint32_t ss, off; } DiscImg;

static int img_open(DiscImg* im, const char* path)
{
    char bin[1024];
    size_t n = path ? strlen(path) : 0;
    im->f = NULL;
    im->ss = 2352;
    im->off = 24;
    if (!n || n >= sizeof bin) return 0;
    if (n > 4 && (!strcmp(path + n - 4, ".cue") || !strcmp(path + n - 4, ".CUE"))) {
        FILE* c = fopen(path, "rb");
        char text[4096], *q, *e;
        size_t got;
        if (!c) return 0;
        got = fread(text, 1, sizeof text - 1, c);
        fclose(c);
        text[got] = 0;
        if (!(q = strstr(text, "FILE \"")) || !(e = strchr(q + 6, '"'))) return 0;
        *e = 0;
        q += 6;
        if (q[0] == '/' || q[0] == '\\' || (q[0] && q[1] == ':')) {
            if (strlen(q) >= sizeof bin) return 0;
            strcpy(bin, q);
        } else {
            const char* s1 = strrchr(path, '/');
            const char* s2 = strrchr(path, '\\');
            size_t dir = (size_t)((s1 > s2 ? s1 : s2) ? (s1 > s2 ? s1 : s2) - path + 1 : 0);
            if (dir + strlen(q) >= sizeof bin) return 0;
            memcpy(bin, path, dir);
            strcpy(bin + dir, q);
        }
        if (strstr(e + 1, "MODE1/2352") && !strstr(e + 1, "MODE2/2352")) im->off = 16;
    } else {
        strcpy(bin, path);
    }
    if (!(im->f = fopen(bin, "rb"))) return 0;
    if (fseek(im->f, 0, SEEK_END) == 0) {
        long len = ftell(im->f);
        if (len > 0 && len % 2352 != 0 && len % 2048 == 0) { im->ss = 2048; im->off = 0; }
    }
    return 1;
}

static int img_sector(DiscImg* im, uint32_t lba, uint8_t* out)
{
    return fseek(im->f, (long)(lba * im->ss + im->off), SEEK_SET) == 0 && fread(out, 1, 2048, im->f) == 2048;
}

/* LBA and size of a file in the image's ISO 9660 root ("DATA.CDR"). */
static int img_find(DiscImg* im, const char* name, uint32_t* lba, uint32_t* size)
{
    uint8_t sec[2048];
    uint32_t root, rsize, i, nl = (uint32_t)strlen(name);
    if (!img_sector(im, 16, sec) || memcmp(sec + 1, "CD001", 5)) return 0;
    root = le32(sec + 156 + 2);
    rsize = le32(sec + 156 + 10);
    for (i = 0; i < (rsize + 2047) / 2048 && i < 64; i++) {
        uint32_t p = 0;
        if (!img_sector(im, root + i, sec)) return 0;
        while (p + 33 < 2048 && sec[p]) {
            uint32_t len = sec[p], fl = sec[p + 32];
            if (fl >= nl && !memcmp(sec + p + 33, name, nl) && (fl == nl || sec[p + 33 + nl] == ';')) {
                *lba = le32(sec + p + 2);
                *size = le32(sec + p + 10);
                return 1;
            }
            p += len;
        }
    }
    return 0;
}

/* The disc psx_mod_read_disc_file reads: 0, 1, or -1 if unknown. */
static int session_disc(void)
{
    static int disc = -2;
    uint32_t lba, size;
    if (disc == -2) {
        if (!psx_mod_disc_file_extent("DATA.CDR", &lba, &size)) return -1;
        disc = psx_mod_disc_file_extent("SLUS_010.92", &lba, &size) ? 0 : 1;
    }
    return disc;
}

/* DATA.CDR of disc 0 / 1 (malloc'd), from the session's reads when it is the
 * session's disc, else from the roster's image; its LBA ^ size as the key. */
static uint8_t* disc_data_cdr(int disc, uint32_t* size, uint32_t* key)
{
    uint8_t* data;
    uint32_t got = 0, lba = 0, i;
    DiscImg im;
    *size = 0;
    if (disc == session_disc()) {
        if (!psx_mod_disc_file_extent("DATA.CDR", &lba, size) ||
            !psx_mod_read_disc_file("DATA.CDR", NULL, 0, size) || !*size) return NULL;
        *key = lba ^ *size;
        if (!(data = (uint8_t*)malloc(*size))) return NULL;
        if (!psx_mod_read_disc_file("DATA.CDR", data, *size, &got) || got != *size) { free(data); return NULL; }
        return data;
    }
    if (cdrom_disc_roster_count() < disc + 1 || !img_open(&im, cdrom_disc_roster_path(disc + 1))) return NULL;
    data = NULL;
    if (img_find(&im, "DATA.CDR", &lba, size) && *size && (data = (uint8_t*)malloc(*size + 2048))) {
        for (i = 0; i * 2048 < *size; i++)
            if (!img_sector(&im, lba + i, data + i * 2048)) { free(data); data = NULL; break; }
    }
    fclose(im.f);
    *key = lba ^ *size;
    return data;
}

/* A weapon model from its stage's file 0 and action pack (tools/heroswap.py
 * arm / weapon_texture take the same): node 2's prims and verts, and the
 * TIM they draw from, of file 0's chain the 4-bit TIM with a CLUT block in
 * the page of the first textured prim's tpage (the hero page, but Anita's
 * 12/1-12/4 weapon is drawn from page (576, 256)) that weapon_tim_pick
 * names. */
/* The tpage bits 0..4 of a prim table's first textured prim (records 0..3 in
 * order; its second u / v word: word 5 of FT3 / FT4, 6 of GT3 / GT4), or
 * 0xFFFFFFFF. */
static uint32_t first_tpage(const uint8_t* tab, uint32_t len)
{
    int r;
    for (r = 0; r < 4; r++) {
        uint32_t w1;
        if (!(tab[16 * r + 2] | tab[16 * r + 3] << 8)) continue;
        w1 = le32(tab + 16 * r + 4) + 4u * (r < 2 ? 5u : 6u);
        if (w1 + 4 > len) return 0xFFFFFFFFu;
        return (le32(tab + w1) >> 16) & 0x1F;
    }
    return 0xFFFFFFFFu;
}

/* The VRAM rect (x0, y0, x1, y1, inclusive) of the texels a weapon's
 * textured prims on page tp draw; 0 if none (defined with prim_box). */
static int weapon_texel_rect(const uint8_t* tab, uint32_t len, uint32_t tp, int rect[4]);

/* Of a chain's TIMs, the one a weapon's prims draw from (decomp
 * weapon_texture): the last with a CLUT block in page tp whose image holds
 * every texel of `rect`, else the last in that page (Lodonya's rapier: a
 * small TIM goes up after the one that holds it); -1 if none is in it. */
static int weapon_tim_pick(const Tim* t, int nt, uint32_t tp, const int rect[4])
{
    int j, found = -1, holds = -1;
    for (j = 0; j < nt; j++)
        if (t[j].has_clut && t[j].image[0] / 64 == (tp & 0xF) && t[j].image[1] / 256 == ((tp >> 4) & 1)) {
            found = j;
            if (rect && t[j].image[0] <= rect[0] && rect[2] < t[j].image[0] + t[j].image[2] &&
                t[j].image[1] <= rect[1] && rect[3] < t[j].image[1] + t[j].image[3])
                holds = j;
        }
    return holds >= 0 ? holds : found;
}

/* A character's weapon (kWeapons with a file): part `part` (2, or 1 for the
 * bodies with their sword there) of the obj-th op 3 of room file fo, its TIM
 * from file ft (the one before it): of the last entry of ft that has one, the
 * TIM weapon_tim_pick names (decomp tools/heroswap.py weapon_source, the
 * reference). */
static int weapon_take_obj(WKit* w, const uint8_t* fo, uint32_t lo, int obj, int part, const uint8_t* ft, uint32_t lt)
{
    static Ct co, ctx;
    static Prog p;
    static Tim t[64];
    const uint8_t* e0;
    uint32_t pe, ve, node, tp, i, last = 0, lastlen = 0, lastent = 0;
    int j, k = 0, nt, rect[4], have;
    if (part < 0 || part >= 14) return 0;
    if (!ct_parse(&co, fo, lo) || !prog_walk(&p, CT_E(&co, 0), CT_L(&co, 0))) return 0;
    e0 = CT_E(&co, 0);
    for (j = 0; j < p.nops; j++)
        if (p.ops[j].op == 3 && k++ == obj) break;
    if (j == p.nops || le32(e0 + p.ops[j].pos + 12) != 14) return 0;
    node = p.ops[j].pos + 16 + (uint32_t)part * DV_NODE;
    pe = le32(e0 + node + 0x68);
    ve = le32(e0 + node + 0x6C);
    if (!pe || pe >= co.n || !ve || ve >= co.n || CT_L(&co, pe) < 17 * 16) return 0;
    if ((tp = first_tpage(CT_E(&co, pe), CT_L(&co, pe))) == 0xFFFFFFFFu || !ct_parse(&ctx, ft, lt)) return 0;
    have = weapon_texel_rect(CT_E(&co, pe), CT_L(&co, pe), tp, rect);
    for (i = 0; i < ctx.n; i++) {
        nt = tim_chain(CT_E(&ctx, i), CT_L(&ctx, i), t, 64, NULL);
        if ((j = weapon_tim_pick(t, nt, tp, have ? rect : NULL)) >= 0) {
            last = t[j].start;
            lastlen = t[j].end - t[j].start;
            lastent = i;
        }
    }
    if (!lastlen) return 0;
    w->prims.n = w->verts.n = w->page.n = 0;
    if (!buf_put(&w->prims, CT_E(&co, pe), CT_L(&co, pe)) || !buf_put(&w->verts, CT_E(&co, ve), CT_L(&co, ve)) ||
        !buf_put(&w->page, CT_E(&ctx, lastent) + last, lastlen))
        return 0;
    w->ready = 1;
    return 1;
}

static int weapon_take(WKit* w, const uint8_t* f0, uint32_t l0, const uint8_t* f1, uint32_t l1)
{
    static Ct c0, cp;
    static Tim tims[64];
    uint32_t vab, te, pe, ve, last = 0, lastlen = 0, tp = 0xFFFFFFFFu, w1;
    int nt, j, r, rect[4], have;
    if (!ct_parse(&cp, f1, l1) || !ct_parse(&c0, f0, l0) || !file0_parts(&c0, &vab, &te)) return 0;
    pe = le32(CT_E(&cp, 0) + 16 + DV_WEAPON_NODE * DV_NODE + 0x68);
    ve = le32(CT_E(&cp, 0) + 16 + DV_WEAPON_NODE * DV_NODE + 0x6C);
    if (!pe || pe >= cp.n || !ve || ve >= cp.n || CT_L(&cp, pe) < 17 * 16) return 0;
    /* the first textured prim (records 0..3 in order): its tpage, in the
     * word holding the second u / v (word 5 of FT3 / FT4, 6 of GT3 / GT4) */
    for (r = 0; r < 4 && tp == 0xFFFFFFFFu; r++) {
        const uint8_t* tab = CT_E(&cp, pe);
        if (!(tab[16 * r + 2] | tab[16 * r + 3] << 8)) continue;
        w1 = le32(tab + 16 * r + 4) + 4u * (r < 2 ? 5u : 6u);
        if (w1 + 4 > CT_L(&cp, pe)) return 0;
        tp = (le32(tab + w1) >> 16) & 0x1F;
    }
    if (tp == 0xFFFFFFFFu) return 0;
    nt = tim_chain(CT_E(&c0, te), CT_L(&c0, te), tims, 64, NULL);
    have = weapon_texel_rect(CT_E(&cp, pe), CT_L(&cp, pe), tp, rect);
    if ((j = weapon_tim_pick(tims, nt, tp, have ? rect : NULL)) >= 0) {
        last = tims[j].start;
        lastlen = tims[j].end - tims[j].start;
    }
    if (!lastlen) return 0;
    w->prims.n = w->verts.n = w->page.n = 0;
    if (!buf_put(&w->prims, CT_E(&cp, pe), CT_L(&cp, pe)) || !buf_put(&w->verts, CT_E(&cp, ve), CT_L(&cp, ve)) ||
        !buf_put(&w->page, CT_E(&c0, te) + last, lastlen))
        return 0;
    w->ready = 1;
    return 1;
}

/* The bodies (taken below, after the weapon code they share; decomp
 * tools/heroswap.py BODIES): the stage, room file and object (its obj-th op
 * 3) of the character, its texture in the file before (file - 1), its
 * portrait (a scene pack's image set: file, entry, k-th TIM; BODY_POR_STAGE:
 * the body's stage hero's, from its file 0; BODY_POR_BLANK: the kit's
 * blanked, none drawn, the skeleton's at the player's word, 2026-11-25;
 * BODY_POR_NONE: the kit's stays),
 * the hero node each of its parts goes to, the weapon held when the
 * `weapon` option is the hero's own (-1: its own part 2), and its sword
 * trail's colours (retrail; 2026-11-24, the player: "each model has its own
 * colour effect on the sword"): its own script's where it swings with a trail
 * (Old Clovis, the skeleton, Raimun), Kadum's for Phillip (Kadum)
 * (Mihael's, 8/1), the others chosen after their look; the fades a ninth of
 * each channel where its script gives none. */
#define BODY_POR_BLANK (-3)
#define BODY_POR_STAGE (-2)
#define BODY_POR_NONE  (-1)
#define DV_VOICE_KIT   (-1)   /* kBodies voice: the kit's own SE stays */
#define DV_VOICE_MUTE  (-2)   /* kBodies voice: silent */
#define DV_SPECIAL_N   7      /* kBodies special: the tired end's two animations, the slash's two (his 21, 22),
                               * the shot's three (his 23, 24, 25) */
#define DV_VOICE_N     8      /* kBodies voice: its roles */
#define BODY_ORDER_SWAP12 {0, 2, 1, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13}
#define BODY_ORDER_SAME   {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13}
#define BODY_ORDER_ARMS   {0, 1, 2, 3, 4, 6, 5, 7, 8, 9, 11, 10, 12, 13}
static const struct {
    int area, stage, file, obj, por_file, por_entry, por_k;
    uint8_t order[14];
    int weapon;
    uint32_t trail[4];   /* sword trail: colour_a, fade_a, colour_b, fade_b (0xBBGGRR; retrail) */
    int8_t voice[DV_VOICE_N];   /* its bank's SE for each voice role (attack, hurt, jump, death, strong,
                                 * back-jump, tired, the shot): DV_VOICE_KIT the kit's own
                                 * (strong, back-jump: silent), DV_VOICE_MUTE silent */
    uint8_t special[DV_SPECIAL_N];  /* its slots of the special's tired end (tired, recovery), of its
                                     * slash (the cuts, recovery) and of its shot (wind-up, the shot,
                                     * recovery), 0 none */
    struct { uint8_t on, obj, tex_entry; uint16_t tex_x, tex_y; uint8_t charge, cobj, ctex_entry;
             uint16_t ctex_x, ctex_y; } shot;   /* its shot's projectile: its file's obj-th op 3, its texture the
                                     * TIM at (tex_x, tex_y) of entry tex_entry of the texture file; with
                                     * `charge`, the charge around him: op 3 cobj, its TIM at (ctex_x,
                                     * ctex_y) of entry ctex_entry (shot_take) */
} kBodies[BODY_COUNT] = {
    {0, 1, 80, 0, 80, 4, 0, BODY_ORDER_SWAP12, -1, {0x0060FF, 0x000A1C, 0x80FFFF, 0x0E1C1C}, {-1, -1, -1, -1, -1, -1, -1, -1}, {0}},                /* the Dragon Valor: 0/1's opening scene */
    {3, 17, 76, 0, 80, 3, 1, BODY_ORDER_SAME, -1, {0xFF0000, 0x1F0000, 0x00FF00, 0x001F00}, {16, 18, 17, 19, 17, 5, 20, 1}, {54, 57, 21, 22, 23, 24, 25},
     {1, 1, 2, 480, 256, 1, 2, 2, 464, 384}},               /* Old Clovis: 3/17's enemy group */
    {1, 5, 132, 0, BODY_POR_BLANK, 0, 0, BODY_ORDER_SWAP12, -1, {0xFFFFFF, 0x1C1C1C, 0xFFFFFF, 0x1C1C1C}, {DV_VOICE_MUTE, DV_VOICE_MUTE, DV_VOICE_MUTE, DV_VOICE_MUTE, DV_VOICE_KIT, DV_VOICE_KIT, DV_VOICE_KIT, DV_VOICE_KIT}, {0}},   /* a skeleton of chapter 1: no voice */
    {1, 20, 84, 0, 88, 3, 1, BODY_ORDER_ARMS, -1, {0x00BFBF, 0x001010, 0xFFFFFF, 0x1F1F1F}, {16, 18, 17, 19, -1, -1, -1, -1}, {0}},               /* Raimun, chapter 1's boss */
    {2, 25, 76, 0, 80, 4, 1, BODY_ORDER_SWAP12, -1, {0x1000C0, 0x010015, 0xC040FF, 0x15071C}, {17, 18, 17, 19, -1, -1, -1, -1}, {0}},             /* Lodonya, chapter 2's black knight */
    {2, 4, 80, 0, 80, 4, 1, BODY_ORDER_SWAP12, -1, {0xFFC000, 0x1C1500, 0xFFFFFF, 0x1C1C1C}, {-1, -1, -1, -1, -1, -1, -1, -1}, {0}},                /* Shalya */
    {3, 1, 80, 1, 80, 3, 1, BODY_ORDER_ARMS, WEAPON_CUTLASS, {0xE040A0, 0x180711, 0x40E0FF, 0x07181C}, {-1, -1, -1, -1, -1, -1, -1, -1}, {0}},      /* Fannah (part 2: a thing on her back) */
    {4, 1, 80, 2, 80, 4, 2, BODY_ORDER_ARMS, -1, {0xFF70E0, 0x1C0C18, 0xFFFFFF, 0x1C1C1C}, {-1, -1, -1, -1, -1, -1, -1, -1}, {0}},                  /* Princess Jeanne */
    /* Phillip in 5/19's scene where the Guardian gives him Kadum: Phillip's
     * parts but his hips (Kadum on his back) and the sword in his hand. (Felippe
     * as 4/1's scene draws him was here: the hero Felippe's look, out on the
     * player's word, 2026-11-24; the Guardian itself is another, armoured
     * figure: file 80 object 1, not on the heroes' joints.) */
    {5, 19, 80, 0, BODY_POR_STAGE, 0, 0, BODY_ORDER_SAME, -1, {0x0000FF, 0x00001C, 0xFFFFFF, 0x1C1C1C}, {-1, -1, -1, -1, -1, -1, -1, -1}, {0}},
};
/* A body as kit_dress takes it: its parts in hero node order, their prims
 * pointed at its baked hero page (body_bake; until then `tex` holds its
 * texture file), the page TIM, its portrait (empty: the kit's stays). */
#define DV_BODY_WELDS 4
/* An object of a body's file for the hero's kit (bobj_take): its script
 * (edits made), op 3's hidden count and node templates, their prims and
 * verts, its animations (the distinct entries, in the order its slots
 * first name them, and per slot which), and the TIM its texture comes
 * from; script.n 0: none. */
#define DV_BOBJ_PARTS 4
#define DV_BOBJ_SLOTS 16
typedef struct {
    Buf script, nodes, prims[DV_BOBJ_PARTS], verts[DV_BOBJ_PARTS], anims[DV_BOBJ_PARTS], tex;
    uint32_t hidden, nn, na, nslots;
    uint8_t slots[DV_BOBJ_SLOTS];
} BObj;
typedef struct {
    int ready;
    Buf prims[14], verts[14], tex, page, portrait, bank, anims[DV_SPECIAL_N];
    Buf weld[DV_BODY_WELDS];          /* its own weld lists (op 31 of its pack) */
    uint8_t weldn[DV_BODY_WELDS], weldnode[DV_BODY_WELDS][16];   /* their parts: the hero nodes they go to */
    uint32_t nweld;
    BObj shot, charge;                /* its shot's projectile and the charge around it (shot_take) */
} Body;
static Body s_bodies[BODY_COUNT];
static Kit s_prologue;   /* the prologue Clovis's kit (0/1): the bodies' moves by default */
static int body_take(int b, const uint8_t* fo, uint32_t lo, const uint8_t* ft, uint32_t lt, const uint8_t* fp,
                     uint32_t lp, const uint8_t* f0, uint32_t l0);
static int shot_take(Body* body, int b, const Ct* c, const Prog* p, const uint8_t* ft, uint32_t lt);
static int body_bake(Body* body);
static int kit_rehome(Kit* k, const uint8_t* f0, uint32_t l0);
static int kit_off_page(const Kit* k);
static void body_kits_refresh(void);

/* Table and kits of disc 0 (areas 0..6) or 1 (7..12). */
static int disc_scan(int disc)
{
    static Split s;
    static Ct c0, cp;
    static Tim tims[64];
    uint32_t size = 0, key = 0, idx, starts[256], counts[256];
    uint8_t* data;
    Cdr d;
    int area, stage, nf, h;

    if (!(data = disc_data_cdr(disc, &size, &key))) return 0;
    (void)key;
    d.b = data;
    d.len = size;
    s_nstages[disc] = 0;
    for (area = disc ? 7 : 0; area <= (disc ? 12 : 6); area++) {
        for (stage = 1; stage < 64; stage++) {
            uint32_t l0, l1, vab, te, end, page = 0, i;
            const uint8_t *f0, *f1;
            StageRec* r;
            int j, nt;
            if (!cdr_stage(&d, area, stage, &idx, starts, counts, &nf)) continue;
            f0 = cdr_file(&d, idx, starts[0], counts[0], &l0);
            f1 = cdr_file(&d, idx, starts[1], counts[1], &l1);
            /* a body's stage: its parts, page and portrait (its kit is
             * dressed from a hero's kit when needed: body_kits_refresh) */
            for (h = 0; h < BODY_COUNT; h++)
                if (kBodies[h].area == area && kBodies[h].stage == stage && !s_bodies[h].ready) {
                    uint32_t lo = 0, lt = 0, lp = 0;
                    const uint8_t *fo = NULL, *ft = NULL, *fp = NULL;
                    int bf = kBodies[h].file, pf = kBodies[h].por_file;
                    if (nf > bf) {
                        fo = cdr_file(&d, idx, starts[bf], counts[bf], &lo);
                        ft = cdr_file(&d, idx, starts[bf - 1], counts[bf - 1], &lt);
                    }
                    if (pf >= 0 && nf > pf) fp = cdr_file(&d, idx, starts[pf], counts[pf], &lp);
                    if (!fo || !ft || (pf >= 0 && !fp) || !body_take(h, fo, lo, ft, lt, fp, lp, f0, l0) ||
                        !body_bake(&s_bodies[h])) {
                        s_bodies[h].ready = 0;
                        fprintf(stderr, "%s: no %s body in %d/%d\n", DV_HS_PLUGIN, kHeroNames[BODY_FIRST + h], area, stage);
                    }
                }
            /* a map stage of a kit's area: the walker for that hero */
            if (f0 && ct_parse(&c0, f0, l0) && c0.n >= 2) {
                uint32_t ca, ia;
                for (h = 0; h < HERO_COUNT; h++)
                    if (kKitSource[is_body(h) ? 0 : h][0] == area && !s_mapkits[h].ready &&
                        sheet_find(CT_E(&c0, 1), CT_L(&c0, 1), &ca, &ia))
                        mapkit_take(&s_mapkits[h], CT_E(&c0, 1), ca, ia);
            }
            if (!f0 || !f1 || !ct_parse(&cp, f1, l1) || cp.n <= 100 || memcmp(CT_E(&cp, 1), "VAB_CODE", 8)) continue;
            if (!split_pack(&s, f1, l1) || !ct_parse(&c0, f0, l0) || !file0_parts(&c0, &vab, &te)) continue;
            nt = tim_chain(CT_E(&c0, te), CT_L(&c0, te), tims, 64, &end);
            for (j = 0; j < nt; j++) if (tim_in_page(&tims[j])) page += tims[j].end - tims[j].start;
            if (s_nstages[disc] == (int)(sizeof s_stages[0] / sizeof s_stages[0][0])) break;
            r = &s_stages[disc][s_nstages[disc]++];
            memset(r, 0, sizeof *r);
            r->area = (uint8_t)area;
            r->stage = (uint8_t)stage;
            r->ok = 1;
            r->f0_len = c0.offs[c0.n];
            r->f0_vab = CT_L(&c0, vab);
            r->f0_page = page;
            for (i = s.core + 1; i < s.ct.n; i++)
                if (!split_is_tail(&s, i)) { r->pk_stage_n++; r->pk_stage_bytes += CT_L(&s.ct, i); }
            r->pk_stage_ops = CT_L(&s.ct, 0) - s.prefix_end;
            scan_scene_copy(&d, idx, starts, counts, nf, &s,
                            dv_area_hero(area) >= 0 ? &s_kits[dv_area_hero(area)] : NULL, r);
            for (h = 0; h < HERO_COUNT; h++)
                if (kKitSource[h][0] == area && kKitSource[h][1] == stage && (is_body(h) || !s_kits[h].ready)) {
                    if (is_body(h)) {
                        /* the bodies' kits are dressed later (body_kits_refresh)
                         * from a hero's kit, by default this one */
                        if (!s_prologue.ready && !kit_build(&s_prologue, f0, l0, f1, l1)) {
                            kit_free(&s_prologue);
                            fprintf(stderr, "%s: no kit for the prologue Clovis from %d/%d\n", DV_HS_PLUGIN, area, stage);
                        }
                        continue;
                    }
                    if (!kit_build(&s_kits[h], f0, l0, f1, l1) || !kit_rehome(&s_kits[h], f0, l0)) {
                        kit_free(&s_kits[h]);
                        fprintf(stderr, "%s: no kit for %s from %d/%d\n", DV_HS_PLUGIN, kHeroNames[h], area, stage);
                    }
                }
            for (h = 0; h < WEAPON_COUNT; h++)
                if (kWeapons[h].area == area && kWeapons[h].stage == stage && !s_wkits[h].ready) {
                    int ok, wf = kWeapons[h].file;
                    if (!wf) {
                        ok = weapon_take(&s_wkits[h], f0, l0, f1, l1);
                    } else {
                        uint32_t lo = 0, lt = 0;
                        const uint8_t *fo = nf > wf ? cdr_file(&d, idx, starts[wf], counts[wf], &lo) : NULL;
                        const uint8_t *ft = nf > wf ? cdr_file(&d, idx, starts[wf - 1], counts[wf - 1], &lt) : NULL;
                        ok = fo && ft && weapon_take_obj(&s_wkits[h], fo, lo, kWeapons[h].obj, kWeapons[h].part, ft, lt);
                    }
                    if (!ok) fprintf(stderr, "%s: no %s from %d/%d\n", DV_HS_PLUGIN, kWeapons[h].name, area, stage);
                }
        }
    }
    free(data);
    s_disc_ready[disc] = s_nstages[disc] > 0;
    return s_disc_ready[disc];
}

/* --- cache ----------------------------------------------------------------- */

/* The cache lives beside the executable, as the runtime's mods/ does
 * (main.cpp, exe_dir_from_argv) and the menu's dragonvalor_settings.toml: a
 * path relative to the working directory failed for a game started from a
 * link or a shortcut elsewhere (Windows then often runs it in
 * C:\Windows\System32): the cache was neither found nor written, so the
 * disc-2 weapons and heroes it held were missing and every disc-2 weapon
 * fell back to the hero's own (the player's report, 2026-11-23: "everything
 * falls on Clovis's sword"). */
static const char* base_dir(void)
{
    static char dir[1024];
    if (!dir[0]) {
#if defined(PSX_SDL3)
        const char* b = SDL_GetBasePath();
        snprintf(dir, sizeof dir, "%s", b ? b : "");
#else
        char* b = SDL_GetBasePath();
        snprintf(dir, sizeof dir, "%s", b ? b : "");
        if (b) SDL_free(b);
#endif
        if (!dir[0]) snprintf(dir, sizeof dir, "./");
    }
    return dir;   /* with its trailing separator */
}

/* <executable's folder>/mods/cache/dragonvalor.heroswap/<name> */
static void cache_file(char* out, size_t n, const char* fmt, ...)
{
    char name[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(name, sizeof name, fmt, ap);
    va_end(ap);
    snprintf(out, n, "%s" DV_HS_CACHE_DIR "/%s", base_dir(), name);
}

static void cache_dir(void)
{
    char p[1200];
    snprintf(p, sizeof p, "%smods", base_dir());
    dv_mkdir(p);
    snprintf(p, sizeof p, "%smods/cache", base_dir());
    dv_mkdir(p);
    snprintf(p, sizeof p, "%s" DV_HS_CACHE_DIR, base_dir());
    dv_mkdir(p);
}

static int w32(FILE* f, uint32_t v) { uint8_t t[4]; put32(t, v); return fwrite(t, 1, 4, f) == 4; }
static int r32(FILE* f, uint32_t* v) { uint8_t t[4]; if (fread(t, 1, 4, f) != 4) return 0; *v = le32(t); return 1; }
static int wbuf(FILE* f, const uint8_t* p, uint32_t n) { return w32(f, n) && (!n || fwrite(p, 1, n, f) == n); }
static int rbuf(FILE* f, Buf* b, uint32_t max)
{
    uint32_t n;
    b->n = 0;
    if (!r32(f, &n) || n > max) return 0;
    if (!buf_put(b, NULL, 0)) return 0;
    if (n > b->cap) {
        uint8_t* q = (uint8_t*)realloc(b->p, n);
        if (!q) return 0;
        b->p = q;
        b->cap = n;
    }
    if (n && fread(b->p, 1, n, f) != n) return 0;
    b->n = n;
    return 1;
}

#define DV_KIT_MAGIC   0x4B485644u   /* "DVHK" */
#define DV_TABLE_MAGIC 0x53485644u   /* "DVHS" */
#define DV_KIT_VER     1u
#define DV_BODY_MAGIC  0x42485644u   /* "DVHB" */
#define DV_BODY_VER    10u   /* 2: the body's sound bank (its voice); 3: its special's animations (four, a first try); 4: its tired end (two); 5: its weld lists; 6: its slash (three more); 7: its first cut only (two); 8: its slash as the charged attack (21, 22); 9: its shot (three animations, the projectile); 10: its charge */
#define DV_PROLOGUE_ID 100u          /* the prologue Clovis's kit's id in its file */
#define DV_TABLE_VER   3u   /* 2: scene copies; 3: copies of the area hero's kit look too */

/* A kit in the cache (the heroes' hero<h>.kit, the prologue Clovis's
 * prologue.kit; the bodies' kits are not kept: they are dressed from these,
 * and hero9..18.kit of 2026-11-23 are left unread). */
static void kit_save_as(const Kit* k, const char* name, uint32_t id)
{
    char path[1200];
    FILE* f;
    uint32_t i, ok;
    cache_file(path, sizeof path, "%s", name);
    if (!(f = fopen(path, "wb"))) return;
    ok = w32(f, DV_KIT_MAGIC) && w32(f, DV_KIT_VER) && w32(f, id) && wbuf(f, k->ops.p, k->ops.n) &&
         w32(f, k->nrefs);
    for (i = 0; ok && i < k->nrefs; i++) ok = w32(f, k->refs[i]);
    ok = ok && w32(f, k->nent) && w32(f, k->ntail);
    for (i = 0; ok && i < k->nent; i++) ok = wbuf(f, k->ent[i], k->entlen[i]);
    ok = ok && wbuf(f, k->vab.p, k->vab.n) && w32(f, k->npage) && wbuf(f, k->page.p, k->page.n) &&
         wbuf(f, k->portrait.p, k->portrait.n);
    fclose(f);
    if (!ok) remove(path);
}

static int kit_load_as(Kit* k, const char* name, uint32_t id)
{
    char path[1200];
    FILE* f;
    uint32_t v, i;
    int ok;
    cache_file(path, sizeof path, "%s", name);
    if (!(f = fopen(path, "rb"))) return 0;
    memset(k, 0, sizeof *k);
    ok = r32(f, &v) && v == DV_KIT_MAGIC && r32(f, &v) && v == DV_KIT_VER && r32(f, &v) && v == id &&
         rbuf(f, &k->ops, 0x10000) && r32(f, &k->nrefs) && k->nrefs <= 512;
    for (i = 0; ok && i < k->nrefs; i++) ok = r32(f, &k->refs[i]) && k->refs[i] + 4 <= k->ops.n;
    ok = ok && r32(f, &k->nent) && k->nent <= 400 && r32(f, &k->ntail) && k->ntail <= k->nent;
    for (i = 0; ok && i < k->nent; i++) {
        Buf b = {0};
        ok = rbuf(f, &b, 0x200000);
        k->ent[i] = b.p;
        k->entlen[i] = b.n;
        if (ok && !b.p) k->ent[i] = (uint8_t*)malloc(1);
    }
    ok = ok && rbuf(f, &k->vab, 0x200000) && r32(f, &k->npage) && rbuf(f, &k->page, 0x100000) &&
         rbuf(f, &k->portrait, 0x10000) && k->npage && k->portrait.n;
    fclose(f);
    if (!ok) { kit_free(k); return 0; }
    k->ready = 1;
    return 1;
}

/* hero<h>.kit; a look's by its value (hero18.kit and hero19.kit may be an
 * older build's bodies) */
static void kit_name(int h, char* name, size_t n)
{
    if (is_look(h)) snprintf(name, n, "hero_%s.kit", kHeroValues[h]);
    else snprintf(name, n, "hero%d.kit", h);
}

static void kit_save(int h)
{
    char name[48];
    kit_name(h, name, sizeof name);
    kit_save_as(&s_kits[h], name, (uint32_t)h);
}

static int kit_load(int h)
{
    char name[48];
    kit_name(h, name, sizeof name);
    if (!kit_load_as(&s_kits[h], name, (uint32_t)h)) return 0;
    if (kit_off_page(&s_kits[h])) {
        /* a cache from before kit_rehome (Gerome's area-12 look drawn from
         * page (576, 256)): read from its disc again */
        fprintf(stderr, "%s: %s's cached kit draws from another page: read again\n", DV_HS_PLUGIN, kHeroNames[h]);
        kit_free(&s_kits[h]);
        return 0;
    }
    return 1;
}

/* A body object in the body cache (bobj_take's fields, in order). */
static int bobj_save(FILE* f, const BObj* o)
{
    uint32_t i;
    int ok = wbuf(f, o->script.p, o->script.n) && w32(f, o->hidden) && w32(f, o->nn) && w32(f, o->na) &&
             w32(f, o->nslots) && wbuf(f, o->slots, o->nslots) && wbuf(f, o->nodes.p, o->nodes.n) &&
             wbuf(f, o->tex.p, o->tex.n);
    for (i = 0; ok && i < o->nn; i++)
        ok = wbuf(f, o->prims[i].p, o->prims[i].n) && wbuf(f, o->verts[i].p, o->verts[i].n);
    for (i = 0; ok && i < o->na; i++) ok = wbuf(f, o->anims[i].p, o->anims[i].n);
    return ok;
}

static int bobj_load(FILE* f, BObj* o, int needed)
{
    static Buf sl;
    uint32_t i;
    int ok = rbuf(f, &o->script, 0x10000) && r32(f, &o->hidden) && r32(f, &o->nn) && r32(f, &o->na) &&
             r32(f, &o->nslots) && o->nn <= DV_BOBJ_PARTS && o->na <= DV_BOBJ_PARTS && o->nslots <= DV_BOBJ_SLOTS &&
             rbuf(f, &sl, DV_BOBJ_SLOTS) && sl.n == o->nslots && rbuf(f, &o->nodes, DV_BOBJ_PARTS * DV_NODE) &&
             o->nodes.n == o->nn * DV_NODE && rbuf(f, &o->tex, 0x100000);
    for (i = 0; ok && i < o->nslots; i++) ok = sl.p[i] < o->na, o->slots[i] = sl.p[i];
    for (i = 0; ok && i < o->nn; i++)
        ok = rbuf(f, &o->prims[i], 0x100000) && o->prims[i].n >= 17 * 16 && rbuf(f, &o->verts[i], 0x100000) &&
             o->verts[i].n;
    for (i = 0; ok && i < o->na; i++) ok = rbuf(f, &o->anims[i], 0x10000) && o->anims[i].n;
    return ok && (!needed || (o->script.n && o->tex.n && o->nn && o->nslots));
}

/* A body, baked (body_<value>.bin, by its option value: the list of
 * bodies changed once, 2026-11-24): its parts, page and portrait. */
static void body_save(int b)
{
    char path[1200];
    const Body* y = &s_bodies[b];
    FILE* f;
    int i, ok;
    cache_file(path, sizeof path, "body_%s.bin", kHeroValues[BODY_FIRST + b]);
    if (!(f = fopen(path, "wb"))) return;
    ok = w32(f, DV_BODY_MAGIC) && w32(f, DV_BODY_VER) && w32(f, (uint32_t)b);
    for (i = 0; ok && i < 14; i++) ok = wbuf(f, y->prims[i].p, y->prims[i].n) && wbuf(f, y->verts[i].p, y->verts[i].n);
    ok = ok && wbuf(f, y->page.p, y->page.n) && wbuf(f, y->portrait.p, y->portrait.n) &&
         wbuf(f, y->bank.p, y->bank.n);
    for (i = 0; ok && i < DV_SPECIAL_N; i++) ok = wbuf(f, y->anims[i].p, y->anims[i].n);
    ok = ok && w32(f, y->nweld);
    for (i = 0; ok && i < (int)y->nweld; i++)
        ok = wbuf(f, y->weld[i].p, y->weld[i].n) && wbuf(f, y->weldnode[i], y->weldn[i]);
    ok = ok && bobj_save(f, &y->shot) && bobj_save(f, &y->charge);
    fclose(f);
    if (!ok) remove(path);
}

static int body_load(int b)
{
    char path[1200];
    Body* y = &s_bodies[b];
    FILE* f;
    uint32_t v;
    int i, ok;
    cache_file(path, sizeof path, "body_%s.bin", kHeroValues[BODY_FIRST + b]);
    if (!(f = fopen(path, "rb"))) return 0;
    y->ready = 0;
    ok = r32(f, &v) && v == DV_BODY_MAGIC && r32(f, &v) && v == DV_BODY_VER && r32(f, &v) && v == (uint32_t)b;
    for (i = 0; ok && i < 14; i++)
        ok = rbuf(f, &y->prims[i], 0x100000) && y->prims[i].n >= 17 * 16 && rbuf(f, &y->verts[i], 0x100000) &&
             y->verts[i].n;
    ok = ok && rbuf(f, &y->page, 0x100000) && y->page.n && rbuf(f, &y->portrait, 0x10000) &&
         rbuf(f, &y->bank, 0x100000);
    for (i = 0; ok && i < DV_SPECIAL_N; i++)
        ok = rbuf(f, &y->anims[i], 0x10000) && (!kBodies[b].special[i] || y->anims[i].n);
    ok = ok && r32(f, &v) && v <= DV_BODY_WELDS;
    y->nweld = ok ? v : 0;
    for (i = 0; ok && i < (int)y->nweld; i++) {
        static Buf nb;
        uint32_t q;
        ok = rbuf(f, &y->weld[i], 0x10000) && y->weld[i].n && rbuf(f, &nb, 16) && nb.n >= 1;
        if (!ok) break;
        y->weldn[i] = (uint8_t)nb.n;
        for (q = 0; q < nb.n; q++) ok = ok && nb.p[q] < 14, y->weldnode[i][q] = nb.p[q];
    }
    ok = ok && bobj_load(f, &y->shot, kBodies[b].shot.on) && bobj_load(f, &y->charge, kBodies[b].shot.charge);
    fclose(f);
    y->ready = ok;
    return ok;
}

#define DV_MAP_MAGIC 0x4D485644u   /* "DVHM" */
#define DV_MAP_VER   1u
#define DV_WEAPON_MAGIC 0x57485644u   /* "DVHW" */
#define DV_WEAPON_VER   1u

/* weapon_<area>_<stage>.bin, a character's weapon_<area>_<stage>_f<file>_o<obj>.bin
 * (_p<part> after it when the weapon is not its part 2) */
static void weapon_path(char* path, size_t n, int w)
{
    if (kWeapons[w].file && kWeapons[w].part != (int)DV_WEAPON_NODE)
        cache_file(path, n, "weapon_%d_%d_f%d_o%d_p%d.bin", kWeapons[w].area, kWeapons[w].stage,
                 kWeapons[w].file, kWeapons[w].obj, kWeapons[w].part);
    else if (kWeapons[w].file)
        cache_file(path, n, "weapon_%d_%d_f%d_o%d.bin", kWeapons[w].area, kWeapons[w].stage,
                 kWeapons[w].file, kWeapons[w].obj);
    else
        cache_file(path, n, "weapon_%d_%d.bin", kWeapons[w].area, kWeapons[w].stage);
}

static void weapon_save(int w)
{
    char path[1200];
    const WKit* k = &s_wkits[w];
    FILE* f;
    int ok;
    weapon_path(path, sizeof path, w);
    if (!(f = fopen(path, "wb"))) return;
    ok = w32(f, DV_WEAPON_MAGIC) && w32(f, DV_WEAPON_VER) && w32(f, weapon_key(w)) &&
         wbuf(f, k->prims.p, k->prims.n) && wbuf(f, k->verts.p, k->verts.n) && wbuf(f, k->page.p, k->page.n);
    fclose(f);
    if (!ok) remove(path);
}

static int weapon_load(int w)
{
    char path[1200];
    WKit* k = &s_wkits[w];
    FILE* f;
    uint32_t v;
    int ok;
    weapon_path(path, sizeof path, w);
    if (!(f = fopen(path, "rb"))) return 0;
    ok = r32(f, &v) && v == DV_WEAPON_MAGIC && r32(f, &v) && v == DV_WEAPON_VER && r32(f, &v) &&
         v == weapon_key(w) && rbuf(f, &k->prims, 0x100000) &&
         rbuf(f, &k->verts, 0x100000) && rbuf(f, &k->page, 0x100000);
    fclose(f);
    k->ready = ok && k->prims.n && k->verts.n && k->page.n;
    return k->ready;
}

static void mapkit_save(int h)
{
    char path[1200];
    FILE* f;
    int ok;
    if (is_look(h)) cache_file(path, sizeof path, "hero_%s.map", kHeroValues[h]);
    else cache_file(path, sizeof path, "hero%d.map", h);
    if (!(f = fopen(path, "wb"))) return;
    ok = w32(f, DV_MAP_MAGIC) && w32(f, DV_MAP_VER) && w32(f, (uint32_t)h) &&
         fwrite(s_mapkits[h].walker, 1, sizeof s_mapkits[h].walker, f) == sizeof s_mapkits[h].walker &&
         fwrite(s_mapkits[h].pal, 1, sizeof s_mapkits[h].pal, f) == sizeof s_mapkits[h].pal;
    fclose(f);
    if (!ok) remove(path);
}

static int mapkit_load(int h)
{
    char path[1200];
    FILE* f;
    uint32_t v;
    int ok;
    if (is_look(h)) cache_file(path, sizeof path, "hero_%s.map", kHeroValues[h]);
    else cache_file(path, sizeof path, "hero%d.map", h);
    if (!(f = fopen(path, "rb"))) return 0;
    ok = r32(f, &v) && v == DV_MAP_MAGIC && r32(f, &v) && v == DV_MAP_VER && r32(f, &v) && v == (uint32_t)h &&
         fread(s_mapkits[h].walker, 1, sizeof s_mapkits[h].walker, f) == sizeof s_mapkits[h].walker &&
         fread(s_mapkits[h].pal, 1, sizeof s_mapkits[h].pal, f) == sizeof s_mapkits[h].pal;
    fclose(f);
    s_mapkits[h].ready = ok;
    return ok;
}

static void table_save(int disc, uint32_t key)
{
    char path[1200];
    FILE* f;
    cache_file(path, sizeof path, "disc%d.stages", disc + 1);
    if (!(f = fopen(path, "wb"))) return;
    if (!(w32(f, DV_TABLE_MAGIC) && w32(f, DV_TABLE_VER) && w32(f, key) && w32(f, (uint32_t)s_nstages[disc]) &&
          fwrite(s_stages[disc], sizeof(StageRec), (size_t)s_nstages[disc], f) == (size_t)s_nstages[disc])) {
        fclose(f);
        remove(path);
        return;
    }
    fclose(f);
}

static int table_load(int disc, uint32_t key)
{
    char path[1200];
    FILE* f;
    uint32_t v, n;
    int ok;
    cache_file(path, sizeof path, "disc%d.stages", disc + 1);
    if (!(f = fopen(path, "rb"))) return 0;
    ok = r32(f, &v) && v == DV_TABLE_MAGIC && r32(f, &v) && v == DV_TABLE_VER && r32(f, &v) && v == key &&
         r32(f, &n) && n <= sizeof s_stages[0] / sizeof s_stages[0][0] &&
         fread(s_stages[disc], sizeof(StageRec), n, f) == n;
    fclose(f);
    if (!ok) return 0;
    s_nstages[disc] = (int)n;
    s_disc_ready[disc] = n > 0;
    return s_disc_ready[disc];
}

/* The key of disc 0 / 1's DATA.CDR (LBA ^ size), from wherever it is read. */
static int disc_key(int disc, uint32_t* key)
{
    uint32_t lba = 0, size = 0;
    if (disc == session_disc()) {
        if (!psx_mod_disc_file_extent("DATA.CDR", &lba, &size)) return 0;
    } else {
        DiscImg im;
        int ok;
        if (cdrom_disc_roster_count() < disc + 1 || !img_open(&im, cdrom_disc_roster_path(disc + 1))) return 0;
        ok = img_find(&im, "DATA.CDR", &lba, &size);
        fclose(im.f);
        if (!ok) return 0;
    }
    *key = lba ^ size;
    return 1;
}

/* The disc in the drive: the roster's selection (game.toml discs: disc 1,
 * disc 2) when there is one, else the session's. */
static int mounted_disc(void)
{
    int sel = cdrom_disc_roster_count() >= 2 ? cdrom_disc_selected() : 0;
    return (sel == 1 || sel == 2) ? sel - 1 : session_disc();
}

/* Table and kits of one disc: from the cache, else from its DATA.CDR. */
static void disc_prepare(int disc)
{
    uint32_t key = 0;
    int h, need = 0;
    if (disc < 0 || s_disc_ready[disc] || !disc_key(disc, &key)) return;
    cache_dir();
    for (h = 0; h < HERO_COUNT; h++) if (!is_body(h) && !s_kits[h].ready) kit_load(h);
    if (!s_prologue.ready) kit_load_as(&s_prologue, "prologue.kit", DV_PROLOGUE_ID);
    for (h = 0; h < BODY_COUNT; h++) if (!s_bodies[h].ready) body_load(h);
    for (h = 0; h < HERO_COUNT; h++) if (!s_mapkits[h].ready) mapkit_load(h);
    for (h = 0; h < WEAPON_COUNT; h++) if (!s_wkits[h].ready) weapon_load(h);
    for (h = 0; h < HERO_COUNT; h++) need |= !is_body(h) && !s_kits[h].ready && (kKitSource[h][0] >= 7) == disc;
    for (h = 0; h < HERO_COUNT; h++) need |= !s_mapkits[h].ready && (kKitSource[h][0] >= 7) == disc;
    for (h = 0; h < WEAPON_COUNT; h++) need |= !s_wkits[h].ready && (kWeapons[h].area >= 7) == disc;
    if (disc == 0) {                     /* the bodies and the prologue Clovis are on disc 1 */
        need |= !s_prologue.ready;
        for (h = 0; h < BODY_COUNT; h++) need |= !s_bodies[h].ready;
    }
    if (!need && table_load(disc, key)) {
        fprintf(stderr, "%s: disc %d from the cache (%d action stages)\n", DV_HS_PLUGIN, disc + 1, s_nstages[disc]);
        return;
    }
    if (!disc_scan(disc)) {
        fprintf(stderr, "%s: DATA.CDR of disc %d not readable\n", DV_HS_PLUGIN, disc + 1);
        return;
    }
    table_save(disc, key);
    for (h = 0; h < HERO_COUNT; h++)
        if (!is_body(h) && s_kits[h].ready && (kKitSource[h][0] >= 7) == disc) kit_save(h);
    if (disc == 0) {
        if (s_prologue.ready) kit_save_as(&s_prologue, "prologue.kit", DV_PROLOGUE_ID);
        for (h = 0; h < BODY_COUNT; h++) if (s_bodies[h].ready) body_save(h);
    }
    for (h = 0; h < HERO_COUNT; h++)
        if (s_mapkits[h].ready && (kKitSource[h][0] >= 7) == disc) mapkit_save(h);
    for (h = 0; h < WEAPON_COUNT; h++)
        if (s_wkits[h].ready && (kWeapons[h].area >= 7) == disc) weapon_save(h);
    fprintf(stderr, "%s: disc %d read: %d action stages, kits:", DV_HS_PLUGIN, disc + 1, s_nstages[disc]);
    for (h = 0; h < HERO_COUNT; h++) if (s_kits[h].ready) fprintf(stderr, " %s", kHeroNames[h]);
    fprintf(stderr, "; weapons:");
    for (h = 0; h < WEAPON_COUNT; h++) if (s_wkits[h].ready) fprintf(stderr, " %s", kWeapons[h].id);
    fprintf(stderr, "\n");
}

/* The disc in the drive (again at every stage load: the game may have asked
 * for the other one), and once the other disc too when some of its heroes
 * have no kit yet and its image can be read. */
static void ensure_disc(void)
{
    static int tried_other[2];
    int disc = mounted_disc(), h, missing = 0;
    uint32_t key;
    if (disc < 0) return;
    disc_prepare(disc);
    for (h = 0; h < HERO_COUNT; h++) missing |= !is_body(h) && !s_kits[h].ready && (kKitSource[h][0] >= 7) != disc;
    for (h = 0; h < WEAPON_COUNT; h++) missing |= !s_wkits[h].ready && (kWeapons[h].area >= 7) != disc;
    if (disc != 0) {
        missing |= !s_prologue.ready;
        for (h = 0; h < BODY_COUNT; h++) missing |= !s_bodies[h].ready;
    }
    /* (only once its image opens: at activation the disc roster may not be
     * registered yet, and that must not count as the one try) */
    if (missing && !tried_other[1 - disc] && disc_key(1 - disc, &key)) {
        tried_other[1 - disc] = 1;
        disc_prepare(1 - disc);
    }
    body_kits_refresh();
}

/* --- the swap -------------------------------------------------------------- */

static int s_enabled;
static int s_hero = -1;                    /* chosen hero, -1 = each stage's own */
static int s_swap, s_swap_area, s_swap_stage, s_swap_hero;
static int s_saved_hero = -1;              /* g_Hero.index the swap replaced (the game's) */
static int s_written_hero = -1;            /* the one this plugin wrote, -1 = none */
extern volatile int dv_heroswap_restart_request;   /* set by the in-game menu, see dv_hs_vblank */
extern volatile int dv_heroswap_mismatch, dv_menu_present;   /* see resync_after_load */
extern char dv_heroswap_mismatch_saved[64], dv_heroswap_adopt_hero[16], dv_heroswap_adopt_weapon[16];
static Buf s_orig_portrait;                /* the stage hero's portrait (from its file 0) */
static Buf s_orig_page;                    /* the stage hero's hero-page TIMs (from its file 0), end to end */
static uint64_t s_hero_verts[14];          /* the stage hero's vertex entries (hash), for scene copies */
static uint32_t s_hero_verts_len[14];
static uint16_t s_name_old[16], s_name_new[16];   /* the stage hero's and the chosen hero's names (glyphs) */
static int s_name_old_n, s_name_new_n;
static int s_resync;                       /* a save state was loaded: re-read the swap from RAM */

static int s_weapon = -1;                  /* chosen weapon model (kWeapons), -1 = the hero's own */
static int s_moveset = -1;                 /* option `moves`: the hero (0..8) whose kit the bodies wear, -1 the prologue
                                            * Clovis's, DV_MOVES_OLD that with Old Clovis's own moves */
#define DV_MOVES_OLD (-2)                   /* `moves` = "oldclovis", Clovis (Old): the prologue Clovis's kit, Old
                                            * Clovis's own moves in it (special_patch); the others as Clovis (Young) */
static int s_swap_armed, s_swap_same;      /* the swap's kit is the armed one / the stage's own hero */
static int s_swap_lite;                    /* ... in its lite variant (lite_of) */

/* A kit with its body's shot's sound left out (heroswap.py build's lite: the
 * Moves > Clovis (Old) kit where its layout with the sound does not fit,
 * 7/34 on the discs, SPU RAM): a copy of `k` but the VAB, the bank header
 * and the script, or `k` itself without a lite variant. */
static const Kit* lite_of(const Kit* k)
{
    static Kit s_lite;
    if (!k->lite_vab.n || !k->lite_hb || k->lite_hb > k->nent || !k->lite_se || k->lite_se > k->nent) return k;
    s_lite = *k;
    s_lite.vab = k->lite_vab;
    s_lite.ent[k->lite_hb - 1] = k->lite_bank.p;
    s_lite.entlen[k->lite_hb - 1] = k->lite_bank.n;
    s_lite.ent[k->lite_se - 1] = k->lite_script.p;
    s_lite.entlen[k->lite_se - 1] = k->lite_script.n;
    return &s_lite;
}
static Kit s_armed;                        /* a hero's kit with another weapon model (arm_kit) */
static const Kit* arm_kit(int hero, int weapon);
static int weapon_is_own(int hero, int w);

static int option_hero(const char* id)
{
    char v[32];
    int h;
    if (!psx_mod_current_option_value(id, v, sizeof v) &&
        !psx_mod_option_value(DV_HS_PKG, DV_HS_FEATURE, id, v, sizeof v))
        return -1;
    for (h = 0; h < HERO_COUNT; h++) if (!strcmp(v, kHeroValues[h])) return h;
    return -1;
}

static void read_options(void)
{
    char v[32];
    int w;
    s_hero = option_hero("hero");
    s_weapon = -1;
    if (psx_mod_current_option_value("weapon", v, sizeof v) ||
        psx_mod_option_value(DV_HS_PKG, DV_HS_FEATURE, "weapon", v, sizeof v))
        for (w = 0; w < WEAPON_COUNT; w++) if (!strcmp(v, kWeapons[w].id)) s_weapon = w;
    s_moveset = -1;
    if (psx_mod_current_option_value("moves", v, sizeof v) ||
        psx_mod_option_value(DV_HS_PKG, DV_HS_FEATURE, "moves", v, sizeof v))
    {
        if (!strcmp(v, "oldclovis")) s_moveset = DV_MOVES_OLD;
        for (w = 0; w < BODY_FIRST; w++) if (!strcmp(v, kHeroValues[w])) s_moveset = w;
    }
}

static void ram_read(uint32_t addr, uint8_t* out, uint32_t n)
{
    uint32_t i;
    for (i = 0; i + 4 <= n; i += 4) put32(out + i, psx_mod_read_word(addr + i));
    for (; i < n; i++) out[i] = psx_mod_read_byte(addr + i);
}

static void restore_hero_index(void)
{
    if (s_saved_hero >= 0) {
        fprintf(stderr, "%s: g_Hero.index back to %d\n", DV_HS_PLUGIN, s_saved_hero);
        psx_mod_write_byte(DV_HERO_INDEX, (uint8_t)s_saved_hero);
        s_saved_hero = -1;
        s_written_hero = -1;
    }
}

/* g_Hero.index = hero (the name in the menus and the save). The value to
 * give back later is the game's own: one this plugin wrote (the hero of a
 * previous swap) is never taken for it. */
static void hold_hero_index(int hero)
{
    uint8_t cur = psx_mod_read_byte(DV_HERO_INDEX);
    if (s_saved_hero < 0 || (int)cur != s_written_hero) s_saved_hero = cur;
    if (cur != (uint8_t)hero) {
        psx_mod_write_byte(DV_HERO_INDEX, (uint8_t)hero);
        fprintf(stderr, "%s: g_Hero.index %u -> %d (the game's %d)\n", DV_HS_PLUGIN, cur, hero, s_saved_hero);
    }
    s_written_hero = hero;
}

static uint32_t sectors_bytes(uint32_t n) { return (n + DV_SECTOR - 1) / DV_SECTOR * DV_SECTOR; }

/* Layout of the stage buffers (StageBuffersAlloc) and the SPU slots
 * (SoundSpuLayout), from the sizes in RAM. */
static uint32_t arena_end(const uint32_t* b, int area, int stage)
{
    uint32_t w[10], warp;
    int i;
    for (i = 0; i < 10; i++) w[i] = b[i];
    if ((area == 6 && stage == 22) || (area == 7 && stage == 29) || (area == 8 && stage == 29) ||
        (area == 9 && stage == 29) || (area == 4 && stage == 26) || (area == 3 && stage == 26))
        w[5] = 0;
    warp = w[8] > w[6] + w[7] ? w[8] - (w[6] + w[7]) : 0;
    return DV_ACTION_HEAP + 4 * (w[0] + w[1] + w[3] + w[4] + w[5] + w[2] + w[6] + w[7] + warp) + 4;
}
static uint32_t spu_end(const uint32_t* s0)
{
    uint32_t s[12], a[10], end = 0;
    int i;
    for (i = 0; i < 12; i++) s[i] = s0[i];
    s[3] = s[11] = s[3] > s[11] ? s[3] : s[11];
    a[1] = 0;
    a[2] = a[1] + s[1];
    a[4] = a[2] + s[2];
    a[5] = a[4] + s[4];
    a[6] = a[5] + s[5];
    a[3] = a[6] + s[6];
    a[7] = a[9] = a[3] + s[3];
    a[8] = a[7] + s[7];
    for (i = 1; i <= 9; i++) if (a[i] + s[i] > end) end = a[i] + s[i];
    return end;
}

static void dv_hs_buffers_entry(struct CPUState* cpu, uint32_t address)
{
    int area = (int16_t)psx_mod_read_half(DV_STAGE_AREA), stage = (int16_t)psx_mod_read_half(DV_STAGE_STAGE);
    const StageRec* r;
    const Kit* k;
    uint32_t f0, pk, need, body, area64, sizes[10], snd[12], i;
    (void)cpu;
    (void)address;
    int ah = dv_area_hero(area), eh, ew, lite;
    s_swap = 0;
    dv_heroswap_restart_request = 0;   /* a stage loads anyway */
    if (!s_enabled) return;
    ensure_disc();
    eh = s_hero >= 0 ? s_hero : area_look(area);   /* the hero played, its weapon model (-1: its own) */
    ew = s_weapon;
    if (eh >= 0 && ew >= 0 && !s_wkits[ew].ready) {
        fprintf(stderr, "%s: %s not read yet (start disc %d once): the hero's own weapon\n", DV_HS_PLUGIN,
                kWeapons[ew].name, kWeapons[ew].area >= 7 ? 2 : 1);
        ew = -1;
    }
    if (eh >= 0 && ew < 0 && is_body(eh)) ew = kBodies[eh - BODY_FIRST].weapon;   /* Fannah's cutlass */
    if (eh >= 0 && ew >= 0 && !s_wkits[ew].ready) ew = -1;
    if (eh >= 0 && ew >= 0 && weapon_is_own(eh, ew)) ew = -1;
    if (eh < 0 || !(r = stage_find(area, stage)) ||
        ((eh == area_look(area) || eh == stage_look(area, stage)) && ew < 0)) {
        /* nothing to rebuild (the stage's own hero with its own weapon, or
         * not an action stage: world map, scenes, the save screen); a chosen
         * hero's name stays in g_Hero.index, so the menus and the save say
         * who is played */
        if (s_hero >= 0) hold_hero_index(game_hero(s_hero));
        else restore_hero_index();
        return;
    }
    s_armed.ready = 0;                          /* the kits may be new (a disc change) */
    k = ew >= 0 ? arm_kit(eh, ew) : &s_kits[eh];
    if (!k || !k->ready) {
        if (!s_kits[eh].ready)
            fprintf(stderr, "%s: stage %d/%d: no %s kit yet (start the disc that has %d/%d once)\n", DV_HS_PLUGIN,
                    area, stage, kHeroNames[eh], kKitSource[eh][0], kKitSource[eh][1]);
        else
            fprintf(stderr, "%s: stage %d/%d: %s not armed\n", DV_HS_PLUGIN, area, stage, kWeapons[ew].name);
        restore_hero_index();
        return;
    }
    for (lite = 0;; lite++) {                  /* the kit, else its lite variant (the shot's sound out) */
        for (i = 0; i < 10; i++) sizes[i] = psx_mod_read_word(DV_STAGE_BUFFER_SIZES + 4 * i);
        for (i = 0; i < 12; i++) snd[i] = psx_mod_read_word(DV_SOUND_BODY_SIZE + 4 * i);
        rebuilt_sizes(r, k, &f0, &pk);
        need = (sectors_bytes(f0) > sectors_bytes(pk) ? sectors_bytes(f0) : sectors_bytes(pk)) / 4;
        if (need > sizes[0]) sizes[0] = need;
        body = vab_body(k->vab.p, k->vab.n);
        area64 = (body + 63) / 64 * 64;
        if (area64 > snd[1]) snd[1] = area64;
        if (r->copy_parts) {
            /* a story scene's copy of the hero is swapped too: its event pack
             * (warp row, g_StageBufferSizes[8]) grows by the parts' difference */
            uint32_t kparts, kweld;
            int32_t grow;
            kit_part_bytes(k, &kparts, &kweld);
            grow = (int32_t)(kparts + kweld) - (int32_t)(r->copy_parts + r->copy_weld) + 256;
            if (grow > 0) sizes[8] += sectors_bytes((uint32_t)grow) / 4;
        }
        if (arena_end(sizes, area, stage) <= DV_ARENA_END_MAX && spu_end(snd) <= DV_SPU_END_MAX) break;
        if (lite || lite_of(k) == k) break;
        k = lite_of(k);
    }
    if (arena_end(sizes, area, stage) > DV_ARENA_END_MAX || spu_end(snd) > DV_SPU_END_MAX) {
        fprintf(stderr, "%s: stage %d/%d: %s does not fit (buffers end 0x%08X, sound %u B): own hero\n",
                DV_HS_PLUGIN, area, stage, kHeroNames[eh], arena_end(sizes, area, stage), spu_end(snd));
        restore_hero_index();
        return;
    }
    psx_mod_write_word(DV_STAGE_BUFFER_SIZES, sizes[0]);
    psx_mod_write_word(DV_STAGE_BUFFER_SIZES + 8 * 4, sizes[8]);
    psx_mod_write_word(DV_SOUND_BODY_SIZE + 4, snd[1]);
    s_swap = 1;
    s_swap_area = area;
    s_swap_stage = stage;
    s_swap_hero = eh;
    s_swap_armed = ew >= 0;
    s_swap_lite = lite > 0;
    s_swap_same = eh == area_look(area);        /* only the weapon changes: portrait and names stay */
    s_orig_portrait.n = 0;
    memset(s_hero_verts_len, 0, sizeof s_hero_verts_len);   /* noted again from this stage's pack */
    s_name_old_n = s_name_new_n = 0;
    fprintf(stderr, "%s: stage %d/%d as %s%s%s%s: file 0 %u B, pack %u B, row 0 %u words, slot 1 %u B\n",
            DV_HS_PLUGIN, area, stage, kHeroNames[eh], ew >= 0 ? " with weapon " : "",
            ew >= 0 ? kWeapons[ew].id : "", s_swap_lite ? " (without the shot's sound: it does not fit)" : "",
            f0, pk, sizes[0], snd[1]);
}

/* The kit the swap uses: the chosen hero's, or the armed one; its lite
 * variant where the full one did not fit. */
static const Kit* swap_kit(void)
{
    const Kit* k = s_swap_armed && s_armed.ready ? &s_armed : &s_kits[s_swap_hero];
    return s_swap_lite ? lite_of(k) : k;
}

/* The stage hero's portrait and hero-page TIMs, from the stage's own file 0
 * (for the portraits and texture reloads of the stage's other packs). */
static void note_orig_file0(const uint8_t* b, uint32_t len)
{
    static Ct c;
    static Tim tims[64];
    uint32_t vab, te;
    int nt, j;
    s_orig_portrait.n = 0;
    s_orig_page.n = 0;
    if (!ct_parse(&c, b, len) || c.n > 16 || !file0_parts(&c, &vab, &te)) return;
    nt = tim_chain(CT_E(&c, te), CT_L(&c, te), tims, 64, NULL);
    for (j = 0; j < nt; j++) {
        const uint8_t* e = CT_E(&c, te);
        if (tim_is_portrait(&tims[j])) {
            s_orig_portrait.n = 0;
            buf_put(&s_orig_portrait, e + tims[j].start, tims[j].end - tims[j].start);
        }
        if (tim_in_page(&tims[j])) buf_put(&s_orig_page, e + tims[j].start, tims[j].end - tims[j].start);
    }
}

/* File 0 with the kit's VAB, hero-page TIMs and portrait. */
static int merge_file0(Buf* out, const uint8_t* b, uint32_t len, const Kit* k)
{
    static Ct c;
    static Tim tims[64], kt[64];
    static const uint8_t* ents[16];
    static uint32_t lens[16];
    Buf chain = {0};
    uint32_t vab, te, end, i, pos = 0;
    int nt, nk, j, m, slots = 0, slot = 0;
    if (!ct_parse(&c, b, len) || c.n > 16 || !file0_parts(&c, &vab, &te)) return 0;
    note_orig_file0(b, len);
    nt = tim_chain(CT_E(&c, te), CT_L(&c, te), tims, 64, &end);
    nk = tim_chain(k->page.p, k->page.n, kt, 64, NULL);
    for (j = 0; j < nt; j++) slots += tim_in_page(&tims[j]);
    /* the hero-page TIMs: the kit's take their places in turn, any left over
     * go in the last (tools/heroswap.py replace_page_tims) */
    for (j = 0; j < nt; j++) {
        const uint8_t* e = CT_E(&c, te);
        if (!tim_in_page(&tims[j])) continue;
        buf_put(&chain, e + pos, tims[j].start - pos);
        for (m = slot; m < nk && (m == slot || slot == slots - 1); m++)
            buf_put(&chain, k->page.p + kt[m].start, kt[m].end - kt[m].start);
        slot++;
        pos = tims[j].end;
    }
    if (!slots) {
        buf_put(&chain, CT_E(&c, te), end);
        buf_put(&chain, k->page.p, k->page.n);
        pos = end;
    }
    buf_put(&chain, CT_E(&c, te) + pos, CT_L(&c, te) - pos);
    /* the portrait, in place of the stage's (same size) */
    if (!s_swap_same && s_orig_portrait.n && s_orig_portrait.n == k->portrait.n) {
        Tim ct[64];
        int n2 = tim_chain(chain.p, chain.n, ct, 64, NULL);
        for (j = 0; j < n2; j++)
            if (tim_is_portrait(&ct[j]) && ct[j].end - ct[j].start == k->portrait.n)
                memcpy(chain.p + ct[j].start, k->portrait.p, k->portrait.n);
    }
    for (i = 0; i < c.n; i++) {
        ents[i] = CT_E(&c, i);
        lens[i] = CT_L(&c, i);
    }
    ents[vab] = k->vab.p;
    lens[vab] = k->vab.n;
    ents[te] = chain.p;
    lens[te] = chain.n;
    i = ct_build(out, ents, lens, c.n);
    buf_free(&chain);
    return (int)i;
}

/* The action pack with the kit's hero (tools/heroswap.py merge_packs, --prune). */
static int merge_pack(Buf* out, const uint8_t* b, uint32_t len, const Kit* k)
{
    static Split s;
    static const uint8_t* ents[4097];
    static uint32_t lens[4097], tmap[4097], kmap[401];
    Buf e0 = {0};
    uint32_t n = 1, i, slots = 0, r;
    int j, ok;
    if (!split_pack(&s, b, len)) return 0;
    memset(tmap, 0, sizeof tmap);
    for (i = 0; i < k->nent - k->ntail; i++) { kmap[i + 1] = n; ents[n] = k->ent[i]; lens[n++] = k->entlen[i]; }
#define PUT_KIT_TAIL(t) do { uint32_t q = k->nent - k->ntail + (t); kmap[q + 1] = n; ents[n] = k->ent[q]; lens[n++] = k->entlen[q]; } while (0)
    for (i = s.core + 1; i < s.ct.n; i++) {
        if (split_is_tail(&s, i)) {
            slots++;
            if (slots == (uint32_t)s.ntail) { uint32_t t; for (t = slots - 1; t < k->ntail; t++) PUT_KIT_TAIL(t); }
            else if (slots - 1 < k->ntail) PUT_KIT_TAIL(slots - 1);
            continue;
        }
        tmap[i] = n;
        ents[n] = CT_E(&s.ct, i);
        lens[n++] = CT_L(&s.ct, i);
    }
    if (!s.ntail) { uint32_t t; for (t = 0; t < k->ntail; t++) PUT_KIT_TAIL(t); }
#undef PUT_KIT_TAIL
    /* entry 0: the kit's ops, then the stage's, renumbered */
    ok = buf_put(&e0, k->ops.p, k->ops.n) && buf_put(&e0, CT_E(&s.ct, 0) + s.prefix_end, CT_L(&s.ct, 0) - s.prefix_end);
    for (i = 0; ok && i < k->nrefs; i++) put32(e0.p + k->refs[i], kmap[le32(k->ops.p + k->refs[i])]);
    for (j = s.k; ok && j < s.prog.nops; j++)
        for (r = 0; r < s.prog.ops[j].nref; r++) {
            uint32_t pos = s.prog.refs[s.prog.ops[j].ref0 + r];
            put32(e0.p + k->ops.n + (pos - s.prefix_end), tmap[le32(CT_E(&s.ct, 0) + pos)]);
        }
    ents[0] = e0.p;
    lens[0] = e0.n;
    ok = ok && ct_build(out, ents, lens, n);
    buf_free(&e0);
    return ok;
}

/* In another pack: copies of the stage hero's portrait become the kit's. */
/* In another pack (host copy): copies of the stage hero's portrait become
 * the kit's, in place (same size). */
static int swap_portraits(uint8_t* b, uint32_t len, const Kit* k)
{
    static Ct c;
    static Tim t[64];
    /* the stage's own portrait (file 0), or the area hero's usual one (its
     * kit's): 12/29's ending scene shows 9/1's Anita, not 12/29's file 0 */
    int ah = dv_area_hero(s_swap_area);
    const Buf* alt = (ah >= 0 && s_kits[ah].ready && ah != s_swap_hero) ? &s_kits[ah].portrait : NULL;
    uint32_t i, plen = s_orig_portrait.n;
    int done = 0, j, nt;
    if (s_swap_same || !plen || plen != k->portrait.n || !ct_parse(&c, b, len)) return 0;
    if (alt && alt->n != plen) alt = NULL;
    for (i = 0; i < c.n; i++) {
        uint8_t* e = b + c.offs[i];
        nt = tim_chain(e, CT_L(&c, i), t, 64, NULL);
        for (j = 0; j < nt; j++)
            if (t[j].end - t[j].start == plen && tim_is_portrait(&t[j]) &&
                (!memcmp(e + t[j].start, s_orig_portrait.p, plen) || (alt && !memcmp(e + t[j].start, alt->p, plen)))) {
                memcpy(e + t[j].start, k->portrait.p, plen);
                done++;
            }
    }
    return done;
}

/* --- story scene actors ------------------------------------------------------
 * A few event packs install their own copy of the stage's hero for a scene
 * (14-part op 3 objects with their own script, motions and texture page;
 * 0/1, 3/1, 4/13, 5/19, 9/10, 12/29 on the discs). Recognised by their
 * vertex entries, which are the stage hero's parts byte for byte (10 of 14
 * at least), their parts become the kit's (whose packets use the hero page,
 * where the kit's texture is) and their weld lists (op 31, packet offsets
 * into those parts) the kit's. Their motions stay the scene's. */

static uint64_t fnv64(const uint8_t* p, uint32_t n)
{
    uint64_t h = 1469598103934665603ull;
    while (n--) { h ^= *p++; h *= 1099511628211ull; }
    return h;
}

static void note_hero_verts(const uint8_t* b, uint32_t len)
{
    static Split s;
    uint32_t i, n;
    memset(s_hero_verts_len, 0, sizeof s_hero_verts_len);
    if (!split_pack(&s, b, len)) return;
    n = le32(CT_E(&s.ct, 0) + 12);
    for (i = 0; i < n && i < 14; i++) {
        uint32_t v = le32(CT_E(&s.ct, 0) + 16 + i * DV_NODE + 0x6C);
        if (v < s.ct.n) {
            s_hero_verts[i] = fnv64(CT_E(&s.ct, v), CT_L(&s.ct, v));
            s_hero_verts_len[i] = CT_L(&s.ct, v);
        }
    }
}

/* Kit node i's prims / verts: kit entry numbers (1-based) from its op 3. */
static uint32_t kit_node_ref(const Kit* k, uint32_t i, uint32_t field)
{
    return le32(k->ops.p + 16 + i * DV_NODE + field);
}

/* --- the weapon -------------------------------------------------------------
 * Port of the decomp's tools/heroswap.py `arm` (the reference: same bytes).
 * The weapon is node 2 of the hero object (a spell's power-up trades exactly
 * this node, decomp src/main/exeC_hero.c; no weld list names it). Its
 * texture is in its hero's page (4-bit, the CLUTs in the page's bottom
 * rows) where another hero's body has its own. To give hero A weapon model
 * W (kWeapons: node 2 of W's stage), W's node-2 prims and verts replace A's,
 * and the texels W's prims use are copied from W's stage's page into A's
 * where A's other 13 nodes use none (A's own weapon texels are free then).
 * Prims that share texels move together ("islands", u aligned to whole
 * 16-bit units); an island keeps its place if free, else takes the first
 * free place scanning rows, then units. W's CLUTs keep their slot if A's
 * body leaves it free, else take the first free slot of A's CLUT block. If
 * the islands do not fit, A's image grows to 64 units x the CLUT block's
 * first row: on both discs nothing but the hero's own texture uploads into
 * the page (file 0, the twin variants neutralised below, 0/1's reload of
 * the hero texture). */
#define DV_HERO_TPAGE   6u
#define DV_MAX_TPRIMS   256

typedef struct { uint32_t off, size, nuv; uint8_t uvw[4]; } TexPrim;
typedef struct { int u0, v0, u1, v1; uint16_t clut; uint8_t tpage; } PBox;
typedef struct { Buf tim; uint32_t ihead; int cx, cy, cw, ch, iw, ih, ox, oy, tpage; } PageTim;

static uint16_t le16u(const uint8_t* p) { return (uint16_t)(p[0] | p[1] << 8); }

/* A prim table's textured prims (records 0..3: FT3 FT4 GT3 GT4; with
 * `sprites` record 15 too, a POLY_FT4 per sprite), in record order: buffer
 * 0's packet, its size, the words holding u / v (the first also the CLUT,
 * the second the tpage); include/dv/r2A_draw.h. */
static int tex_prims_ex(const uint8_t* tab, uint32_t len, TexPrim* out, int max, int sprites)
{
    static const uint32_t size[5] = {0x20, 0x28, 0x28, 0x34, 0x28};
    static const uint8_t uvw[5][4] = {{3, 5, 7, 0}, {3, 5, 7, 9}, {3, 6, 9, 0}, {3, 6, 9, 12}, {3, 5, 7, 9}};
    static const uint32_t nuv[5] = {3, 4, 3, 4, 4};
    uint32_t r, k;
    int n = 0;
    if (len < 17 * 16) return -1;
    for (r = 0; r < (sprites ? 5u : 4u); r++) {
        uint32_t rec = r < 4 ? r : 15, cnt = le16u(tab + 16 * rec + 2), poff = le32(tab + 16 * rec + 4);
        for (k = 0; k < cnt; k++) {
            if (n == max || poff + 2 * size[r] * (k + 1) > len) return -1;
            out[n].off = poff + 2 * size[r] * k;
            out[n].size = size[r];
            out[n].nuv = nuv[r];
            memcpy(out[n].uvw, uvw[r], 4);
            n++;
        }
    }
    return n;
}
static int tex_prims(const uint8_t* tab, uint32_t len, TexPrim* out, int max)
{
    return tex_prims_ex(tab, len, out, max, 0);
}

static void prim_box(const uint8_t* tab, const TexPrim* p, PBox* b)
{
    uint32_t j;
    b->u0 = b->v0 = 255;
    b->u1 = b->v1 = 0;
    for (j = 0; j < p->nuv; j++) {
        uint32_t w = le32(tab + p->off + 4 * p->uvw[j]);
        int u = (int)(w & 0xFF), v = (int)((w >> 8) & 0xFF);
        if (u < b->u0) b->u0 = u;
        if (u > b->u1) b->u1 = u;
        if (v < b->v0) b->v0 = v;
        if (v > b->v1) b->v1 = v;
        if (j == 0) b->clut = (uint16_t)(w >> 16);
        if (j == 1) b->tpage = (uint8_t)((w >> 16) & 0x1F);
    }
}

static int weapon_texel_rect(const uint8_t* tab, uint32_t len, uint32_t tp, int rect[4])
{
    static TexPrim tpr[DV_MAX_TPRIMS];
    PBox b;
    int n = tex_prims(tab, len, tpr, DV_MAX_TPRIMS), i, any = 0;
    const int px = (int)(tp & 0xF) * 64, py = (int)((tp >> 4) & 1) * 256;
    for (i = 0; i < n; i++) {
        prim_box(tab, &tpr[i], &b);
        if (b.tpage != tp) continue;
        if (!any || px + b.u0 / 4 < rect[0]) rect[0] = px + b.u0 / 4;
        if (!any || py + b.v0 < rect[1]) rect[1] = py + b.v0;
        if (!any || px + b.u1 / 4 > rect[2]) rect[2] = px + b.u1 / 4;
        if (!any || py + b.v1 > rect[3]) rect[3] = py + b.v1;
        any = 1;
    }
    return any;
}

/* The hero page's TIM (hero: image at (384, 0), CLUTs below it), or any
 * page's (a weapon drawn from another page): where in its texture page the
 * image starts (ox, oy; u / v of a prim are page-relative) and that page's
 * tpage bits 0..4. */
static int page_parse(PageTim* pg, const uint8_t* t, uint32_t n, int hero)
{
    uint32_t bn;
    int ix, iy;
    pg->tim.n = 0;
    if (n < 0x1C || memcmp(t, "TIM_CODE", 8) || !(le32(t + 12) & 8)) return 0;
    bn = le32(t + 0x10);
    pg->cx = le16s(t + 0x14); pg->cy = le16s(t + 0x16); pg->cw = le16s(t + 0x18); pg->ch = le16s(t + 0x1A);
    pg->ihead = 0x10 + bn;
    if (pg->ihead + 12 > n || 0x1Cu + 2u * (uint32_t)(pg->cw * pg->ch) > pg->ihead) return 0;
    ix = le16s(t + pg->ihead + 4);
    iy = le16s(t + pg->ihead + 6);
    pg->iw = le16s(t + pg->ihead + 8);
    pg->ih = le16s(t + pg->ihead + 10);
    if (ix < 0 || iy < 0 || pg->iw <= 0 || pg->iw > 64 || pg->ih <= 0 ||
        pg->ihead + 12 + 2u * (uint32_t)(pg->iw * pg->ih) > n)
        return 0;
    if (hero && (ix != 384 || iy != 0 || pg->cx != 384 || pg->ih > pg->cy)) return 0;
    pg->ox = ix % 64;
    pg->oy = iy % 256;
    pg->tpage = (ix / 64) | ((iy / 256) << 4);
    return buf_put(&pg->tim, t, pg->ihead + 12 + 2u * (uint32_t)(pg->iw * pg->ih));
}

static uint16_t pg_unit(const PageTim* p, int x, int y) { return le16u(p->tim.p + p->ihead + 12 + 2 * (y * p->iw + x)); }
static void pg_set_unit(PageTim* p, int x, int y, uint16_t v)
{
    uint8_t* q = p->tim.p + p->ihead + 12 + 2 * (y * p->iw + x);
    q[0] = (uint8_t)v;
    q[1] = (uint8_t)(v >> 8);
}
static uint8_t* pg_clut(const PageTim* p, uint16_t cid)
{
    int x = (cid & 0x3F) * 16, y = cid >> 6;
    return p->tim.p + 0x1C + 2 * ((y - p->cy) * p->cw + (x - p->cx));
}
static int pg_has_slot(const PageTim* p, uint16_t cid)
{
    int x = (cid & 0x3F) * 16, y = cid >> 6;
    return y >= p->cy && y < p->cy + p->ch && x >= p->cx && x + 16 <= p->cx + p->cw && (x - p->cx) % 16 == 0;
}

/* The page with its CLUT block grown `rows` rows up (zeros). */
static int pg_more_cluts(PageTim* p, int rows)
{
    static const uint8_t zero[128] = {0};
    Buf t = {0};
    uint32_t old = 2u * (uint32_t)(p->cw * p->ch), add = 2u * (uint32_t)(p->cw * rows), r;
    uint8_t hd[12];
    if (p->cw > 64 || !buf_put(&t, p->tim.p, 0x10)) return 0;
    put32(hd, 12 + add + old);
    hd[4] = (uint8_t)p->cx; hd[5] = (uint8_t)(p->cx >> 8);
    hd[6] = (uint8_t)(p->cy - rows); hd[7] = (uint8_t)((p->cy - rows) >> 8);
    hd[8] = (uint8_t)p->cw; hd[9] = (uint8_t)(p->cw >> 8);
    hd[10] = (uint8_t)(p->ch + rows); hd[11] = (uint8_t)((p->ch + rows) >> 8);
    if (!buf_put(&t, hd, 12)) { buf_free(&t); return 0; }
    for (r = 0; r < (uint32_t)rows; r++)
        if (!buf_put(&t, zero, 2u * (uint32_t)p->cw)) { buf_free(&t); return 0; }
    if (!buf_put(&t, p->tim.p + 0x1C, old) || !buf_put(&t, p->tim.p + p->ihead, p->tim.n - p->ihead)) {
        buf_free(&t);
        return 0;
    }
    buf_free(&p->tim);
    p->tim = t;
    p->cy -= rows;
    p->ch += rows;
    p->ihead = 0x10 + 12 + add + old;
    return 1;
}

/* The page with its image grown to 64 units x the CLUT block's first row. */
static int pg_grow(PageTim* p)
{
    Buf t = {0};
    uint32_t w = 64, h = (uint32_t)p->cy, y, img = 2 * w * h;
    uint8_t hd[12];
    if (!buf_put(&t, p->tim.p, p->ihead)) return 0;
    put32(hd, 12 + img);
    memcpy(hd + 4, p->tim.p + p->ihead + 4, 4);
    hd[8] = (uint8_t)w; hd[9] = 0; hd[10] = (uint8_t)h; hd[11] = (uint8_t)(h >> 8);
    if (!buf_put(&t, hd, 12)) { buf_free(&t); return 0; }
    for (y = 0; y < h; y++) {
        static const uint8_t zero[128] = {0};
        if (y < (uint32_t)p->ih) {
            if (!buf_put(&t, p->tim.p + p->ihead + 12 + 2 * y * (uint32_t)p->iw, 2 * (uint32_t)p->iw) ||
                !buf_put(&t, zero, 2 * (w - (uint32_t)p->iw))) { buf_free(&t); return 0; }
        } else if (!buf_put(&t, zero, 2 * w)) {
            buf_free(&t);
            return 0;
        }
    }
    buf_free(&p->tim);
    p->tim = t;
    p->iw = (int)w;
    p->ih = (int)h;
    return 1;
}

/* Occupancy of the page's texels (u 0..255, v 0..255) and its summed-area
 * table, for O(1) "is this rectangle free". */
static uint8_t s_occ[256 * 256];
static uint32_t s_sat[257 * 257];

static void occ_sat(void)
{
    int u, v;
    for (v = 0; v <= 256; v++) s_sat[v * 257] = 0;
    for (u = 0; u <= 256; u++) s_sat[u] = 0;
    for (v = 0; v < 256; v++)
        for (u = 0; u < 256; u++)
            s_sat[(v + 1) * 257 + u + 1] = s_occ[v * 256 + u] + s_sat[v * 257 + u + 1] + s_sat[(v + 1) * 257 + u] -
                                           s_sat[v * 257 + u];
}

static int occ_free(int u, int v, int w, int h, int W, int H)
{
    if (u + w > W || v + h > H) return 0;
    return s_sat[(v + h) * 257 + u + w] - s_sat[v * 257 + u + w] - s_sat[(v + h) * 257 + u] + s_sat[v * 257 + u] == 0;
}

typedef struct { int u0, v0, u1, v1; } Isl;

/* Islands of the prims on page `tpage` (tools/heroswap.py weapon_islands). */
static int weapon_islands(const PBox* b, int n, Isl* isl, int* owner, int tpage)
{
    int nr = 0, i, j, p;
    for (p = 0; p < n; p++) {
        owner[p] = -1;
        if (b[p].tpage != tpage) continue;
        isl[nr].u0 = b[p].u0 & ~3;
        isl[nr].v0 = b[p].v0;
        isl[nr].u1 = b[p].u1 | 3;
        isl[nr].v1 = b[p].v1;
        owner[p] = nr++;
    }
    i = 0;
    while (i < nr) {
        int merged = 0;
        for (j = i + 1; j < nr; j++) {
            Isl* a = &isl[i];
            const Isl* c = &isl[j];
            if (a->u0 <= c->u1 && c->u0 <= a->u1 && a->v0 <= c->v1 && c->v0 <= a->v1) {
                if (c->u0 < a->u0) a->u0 = c->u0;
                if (c->v0 < a->v0) a->v0 = c->v0;
                if (c->u1 > a->u1) a->u1 = c->u1;
                if (c->v1 > a->v1) a->v1 = c->v1;
                for (p = 0; p < n; p++) {
                    if (owner[p] == j) owner[p] = i;
                    else if (owner[p] > j) owner[p]--;
                }
                memmove(&isl[j], &isl[j + 1], sizeof(Isl) * (size_t)(nr - j - 1));
                nr--;
                merged = 1;
                break;
            }
        }
        i = merged ? 0 : i + 1;
    }
    return nr;
}

/* One rect per prim box on page `tpage` (tools/heroswap.py weapon_boxes): a
 * box inside an earlier rect joins it, then a rect inside another joins that
 * one; boxes that only overlap stay apart, their shared texels copied twice.
 * For a weapon whose merged islands do not fit even the grown page (Old
 * Clovis's long sword: 54 prims chained into one island of 64 x 192 texels);
 * each prim still draws the same texels, from its own box. */
static int weapon_boxes(const PBox* b, int n, Isl* isl, int* owner, int tpage)
{
    int nr = 0, p, q, a, c, changed;
    for (p = 0; p < n; p++) {
        Isl r;
        owner[p] = -1;
        if (b[p].tpage != tpage) continue;
        r.u0 = b[p].u0 & ~3;
        r.v0 = b[p].v0;
        r.u1 = b[p].u1 | 3;
        r.v1 = b[p].v1;
        for (q = 0; q < nr; q++)
            if (isl[q].u0 <= r.u0 && isl[q].v0 <= r.v0 && r.u1 <= isl[q].u1 && r.v1 <= isl[q].v1) break;
        if (q == nr) isl[nr++] = r;
        owner[p] = q;
    }
    do {
        changed = 0;
        for (a = 0; a < nr && !changed; a++)
            for (c = 0; c < nr; c++) {
                if (c == a || !(isl[c].u0 <= isl[a].u0 && isl[c].v0 <= isl[a].v0 && isl[a].u1 <= isl[c].u1 &&
                                isl[a].v1 <= isl[c].v1))
                    continue;
                for (p = 0; p < n; p++) {     /* a's prims to c, then a out of the list */
                    if (owner[p] == a) owner[p] = c;
                    if (owner[p] > a) owner[p]--;
                }
                memmove(&isl[a], &isl[a + 1], sizeof(Isl) * (size_t)(nr - a - 1));
                nr--;
                changed = 1;
                break;
            }
    } while (changed);
    return nr;
}

/* Places for the islands and the CLUT map in `pg` (place_weapon); 0 if
 * they do not fit. */
static int place_weapon(const PageTim* pg, const uint8_t* body, const uint8_t* body_clut, const PBox* b, int n,
                        const Isl* isl, const int* owner, int nr, int* pu, int* pv, uint16_t* cfrom, uint16_t* cto,
                        int* nc)
{
    int order[DV_MAX_TPRIMS], i, j, k, W = pg->iw * 4, H = pg->ih, x, y;
    uint16_t slots[256];
    int ns = 0;
    memcpy(s_occ, body, sizeof s_occ);
    for (i = 0; i < nr; i++) order[i] = i;
    for (i = 1; i < nr; i++)        /* stable, biggest first */
        for (j = i; j > 0; j--) {
            int a = order[j], c = order[j - 1];
            if ((isl[a].u1 - isl[a].u0 + 1) * (isl[a].v1 - isl[a].v0 + 1) <=
                (isl[c].u1 - isl[c].u0 + 1) * (isl[c].v1 - isl[c].v0 + 1)) break;
            order[j] = c;
            order[j - 1] = a;
        }
    for (k = 0; k < nr; k++) {
        const Isl* r = &isl[order[k]];
        int w = r->u1 - r->u0 + 1, h = r->v1 - r->v0 + 1, fu = -1, fv = -1;
        occ_sat();
        if (occ_free(r->u0, r->v0, w, h, W, H)) {
            fu = r->u0;
            fv = r->v0;
        }
        for (y = 0; fu < 0 && y + h <= H; y++)
            for (x = 0; x <= W - w; x += 4)
                if (occ_free(x, y, w, h, W, H)) { fu = x; fv = y; break; }
        if (fu < 0) return 0;
        for (y = fv; y < fv + h; y++) memset(s_occ + y * 256 + fu, 1, (size_t)w);
        pu[order[k]] = fu;
        pv[order[k]] = fv;
    }
    /* the weapon's CLUTs, ascending; the free slots of the block in order */
    *nc = 0;
    for (i = 0; i < n; i++) {
        if (owner[i] < 0) continue;
        for (j = 0; j < *nc && cfrom[j] != b[i].clut; j++) {}
        if (j == *nc) cfrom[(*nc)++] = b[i].clut;
    }
    for (i = 1; i < *nc; i++)
        for (j = i; j > 0 && cfrom[j] < cfrom[j - 1]; j--) { uint16_t t = cfrom[j]; cfrom[j] = cfrom[j - 1]; cfrom[j - 1] = t; }
    for (y = pg->cy; y < pg->cy + pg->ch; y++)
        for (x = pg->cx; x < pg->cx + pg->cw; x += 16) {
            uint16_t id = (uint16_t)((y << 6) | (x / 16));
            if (!(body_clut[id >> 3] & (1 << (id & 7))) && ns < 256) slots[ns++] = id;
        }
    for (i = 0; i < *nc; i++) {
        cto[i] = 0;
        for (j = 0; j < ns; j++)
            if (slots[j] == cfrom[i]) {
                cto[i] = cfrom[i];
                memmove(&slots[j], &slots[j + 1], sizeof(uint16_t) * (size_t)(ns - j - 1));
                ns--;
                break;
            }
    }
    for (i = 0; i < *nc; i++)
        if (!cto[i]) {
            if (!ns) return 0;
            cto[i] = slots[0];
            memmove(&slots[0], &slots[1], sizeof(uint16_t) * (size_t)(ns - 1));
            ns--;
        }
    return 1;
}

/* Whether weapon model `w` is the one hero `hero`'s kit holds already (the
 * same node-2 prims and verts): then there is nothing to arm. */
static int weapon_is_own(int hero, int w)
{
    const Kit* hk = &s_kits[hero];
    const WKit* wk = &s_wkits[w];
    uint32_t hp, hv;
    if (!hk->ready || !wk->ready) return 0;
    hp = kit_node_ref(hk, DV_WEAPON_NODE, 0x68);
    hv = kit_node_ref(hk, DV_WEAPON_NODE, 0x6C);
    return hp && hp <= hk->nent && hv && hv <= hk->nent && hk->entlen[hp - 1] == wk->prims.n &&
           hk->entlen[hv - 1] == wk->verts.n && !memcmp(hk->ent[hp - 1], wk->prims.p, wk->prims.n) &&
           !memcmp(hk->ent[hv - 1], wk->verts.p, wk->verts.n);
}

/* The op 3 of a kit's shot (shot_install: op 6 class 5 after the hero's ops,
 * then g_Objects[1..4]'s op 3s, the last the projectile's): its byte offset
 * in the kit's ops, or 0 for none. */
#define DV_SPELL_CLASS 5
#define DV_FREE_CLASS  7   /* g_Objects[74]: every object loop runs and draws it, no pack fills it */
#define DV_SHOT_OBJ    4
static uint32_t kit_shot_op(const Kit* k)
{
    static Buf ops;
    static Prog p;
    static const uint8_t end[4] = {0};
    int j, n = 0;
    ops.n = 0;
    if (!buf_put(&ops, k->ops.p, k->ops.n) || !buf_put(&ops, end, 4) || !prog_walk(&p, ops.p, ops.n)) return 0;
    for (j = 1; j < p.nops && p.ops[j].op != 6; j++) {}
    if (j >= p.nops || le32(ops.p + p.ops[j].pos + 4) != DV_SPELL_CLASS) return 0;
    for (j++; j < p.nops && p.ops[j].op == 3; j++) n++;
    return n == DV_SHOT_OBJ ? p.ops[j - 1].pos : 0;
}

/* The op 3 of the shot's charge (after op 6 class 7, past the shot's), or 0. */
static uint32_t kit_charge_op(const Kit* k)
{
    static Buf ops;
    static Prog p;
    static const uint8_t end[4] = {0};
    int j;
    if (!kit_shot_op(k)) return 0;
    ops.n = 0;
    if (!buf_put(&ops, k->ops.p, k->ops.n) || !buf_put(&ops, end, 4) || !prog_walk(&p, ops.p, ops.n)) return 0;
    for (j = 1; j + 1 < p.nops; j++)
        if (p.ops[j].op == 6 && le32(ops.p + p.ops[j].pos + 4) == DV_FREE_CLASS && p.ops[j + 1].op == 3)
            return p.ops[j + 1].pos;
    return 0;
}

/* The texels and CLUTs of the hero page that a kit's nodes but `skip` (-1:
 * none) draw with, and its shot's and charge's once moved in (heroswap.py
 * page_use). */
static void kit_page_use(const Kit* k, int skip, uint8_t* body, uint8_t* body_clut)
{
    static TexPrim tp[DV_MAX_TPRIMS];
    uint32_t nn = le32(k->ops.p + 12), node, sp[2], tabs[56], sprites[56], nt = 0, t, q;
    int n, i;
    memset(body, 0, 256 * 256);
    memset(body_clut, 0, 65536 / 8);
    for (node = 0; node < nn && node < 48; node++)
        if ((int)node != skip) {
            tabs[nt] = kit_node_ref(k, node, 0x68);
            sprites[nt++] = 0;
        }
    sp[0] = kit_shot_op(k);
    sp[1] = kit_charge_op(k);
    for (q = 0; q < 2; q++)
        for (node = 0; sp[q] && node < le32(k->ops.p + sp[q] + 12) && node < 4; node++) {
            tabs[nt] = le32(k->ops.p + sp[q] + 16 + node * DV_NODE + 0x68);
            sprites[nt++] = 1;
        }
    for (t = 0; t < nt; t++) {
        uint32_t e = tabs[t];
        if (!e || e > k->nent) continue;
        n = tex_prims_ex(k->ent[e - 1], k->entlen[e - 1], tp, DV_MAX_TPRIMS, (int)sprites[t]);
        for (i = 0; i < n; i++) {
            PBox b;
            int u, v;
            prim_box(k->ent[e - 1], &tp[i], &b);
            if (b.tpage != DV_HERO_TPAGE) continue;
            body_clut[b.clut >> 3] |= (uint8_t)(1 << (b.clut & 7));
            for (v = b.v0; v <= b.v1; v++)
                for (u = b.u0; u <= b.u1; u++) body[v * 256 + u] = 1;
        }
    }
}

/* The page with its image cut to its first `h` rows (PageTim.trimmed). */
static int pg_trim(PageTim* p, int h)
{
    Buf t = {0};
    uint8_t hd[12];
    if (h > p->ih || !buf_put(&t, p->tim.p, p->ihead)) return 0;
    put32(hd, 12 + 2u * (uint32_t)(p->iw * h));
    memcpy(hd + 4, p->tim.p + p->ihead + 4, 6);
    hd[10] = (uint8_t)h;
    hd[11] = (uint8_t)(h >> 8);
    if (!buf_put(&t, hd, 12) || !buf_put(&t, p->tim.p + p->ihead + 12, 2u * (uint32_t)(p->iw * h))) {
        buf_free(&t);
        return 0;
    }
    buf_free(&p->tim);
    p->tim = t;
    p->ih = h;
    return 1;
}

/* The prims of `tabs`, drawn from page `src`, drawn from the hero page `pg`
 * instead: their texels and CLUTs moved in where `body` / `body_clut` leave
 * room, the prims pointed there, in place (heroswap.py move_texture; with
 * `trim`, an image grown for them cut back to the rows they reach, the rows
 * under it left for a weapon's CLUTs). 1: done; 0: bad data; -1: no room
 * for the CLUTs; -2: it does not fit. */
static int move_texture(PageTim* pg, const uint8_t* body, const uint8_t* body_clut, const PageTim* src,
                        uint8_t* const* tabs, const uint32_t* lens, int ntabs, int sprites, int trim, int* nisl,
                        int* ncl, int* grown)
{
    static TexPrim tp[DV_MAX_TPRIMS];
    static PBox bx[DV_MAX_TPRIMS];
    static Isl isl[DV_MAX_TPRIMS];
    static int owner[DV_MAX_TPRIMS], pu[DV_MAX_TPRIMS], pv[DV_MAX_TPRIMS], tabof[DV_MAX_TPRIMS];
    uint16_t cfrom[64], cto[64];
    uint32_t j;
    int n = 0, nr, nc, i, t;
    for (t = 0; t < ntabs; t++) {
        int c = tex_prims_ex(tabs[t], lens[t], tp + n, DV_MAX_TPRIMS - n, sprites);
        if (c < 0) return 0;
        for (i = n; i < n + c; i++) {
            prim_box(tabs[t], &tp[i], &bx[i]);
            tabof[i] = t;
        }
        n += c;
    }
    nr = weapon_islands(bx, n, isl, owner, src->tpage);
    {
        /* more CLUTs than the hero's block has free (Raimun's sword's six):
         * the block grows up into the page's rows above it, which the image
         * leaves (heroswap.py PageTim.more_cluts) */
        uint16_t used[256];
        int nu = 0, nfree = 0, short_by, rows, x, y, q;
        for (i = 0; i < n; i++) {
            if (owner[i] < 0) continue;
            for (q = 0; q < nu && used[q] != bx[i].clut; q++) {}
            if (q == nu && nu < 256) used[nu++] = bx[i].clut;
        }
        for (y = pg->cy; y < pg->cy + pg->ch; y++)
            for (x = pg->cx; x < pg->cx + pg->cw; x += 16) {
                uint16_t id = (uint16_t)((y << 6) | (x / 16));
                nfree += !(body_clut[id >> 3] & (1 << (id & 7)));
            }
        short_by = nu - nfree;
        if (short_by > 0) {
            rows = (short_by + pg->cw / 16 - 1) / (pg->cw / 16);
            if (pg->ih > pg->cy - rows || !pg_more_cluts(pg, rows)) return -1;
        }
    }
    *grown = 0;
    if (!place_weapon(pg, body, body_clut, bx, n, isl, owner, nr, pu, pv, cfrom, cto, &nc)) {
        int ih = pg->ih;
        if (!pg_grow(pg)) return -2;
        if (!place_weapon(pg, body, body_clut, bx, n, isl, owner, nr, pu, pv, cfrom, cto, &nc)) {
            /* the prims' boxes apart (weapon_boxes; Old Clovis's long
             * sword): only when the islands do not fit, so the weapons that
             * fit before are placed as before */
            nr = weapon_boxes(bx, n, isl, owner, src->tpage);
            if (!place_weapon(pg, body, body_clut, bx, n, isl, owner, nr, pu, pv, cfrom, cto, &nc)) return -2;
        }
        *grown = 1;
        if (trim) {
            for (i = 0; i < nr; i++)
                if (pv[i] + isl[i].v1 - isl[i].v0 + 1 > ih) ih = pv[i] + isl[i].v1 - isl[i].v0 + 1;
            if (!pg_trim(pg, ih)) return 0;
        }
    }
    /* texels, CLUTs, then the prims' u / v and CLUT */
    for (i = 0; i < nr; i++) {
        int x, y, w4 = (isl[i].u1 - isl[i].u0 + 1) / 4, h = isl[i].v1 - isl[i].v0 + 1;
        /* the source's units are page-relative: its image starts at (ox, oy) of its page */
        if (isl[i].u0 / 4 < src->ox || isl[i].v0 < src->oy || isl[i].u1 / 4 - src->ox >= src->iw ||
            isl[i].v1 - src->oy >= src->ih)
            return 0;
        for (y = 0; y < h; y++)
            for (x = 0; x < w4; x++)
                pg_set_unit(pg, pu[i] / 4 + x, pv[i] + y, pg_unit(src, isl[i].u0 / 4 + x - src->ox, isl[i].v0 + y - src->oy));
    }
    for (i = 0; i < nc; i++) {
        if (!pg_has_slot(src, cfrom[i]) || !pg_has_slot(pg, cto[i])) return 0;
        memcpy(pg_clut(pg, cto[i]), pg_clut(src, cfrom[i]), 32);
    }
    for (i = 0; i < n; i++) {
        int du, dv, buf;
        if (owner[i] < 0) continue;
        du = pu[owner[i]] - isl[owner[i]].u0;
        dv = pv[owner[i]] - isl[owner[i]].v0;
        for (buf = 0; buf < 2; buf++)
            for (j = 0; j < tp[i].nuv; j++) {
                uint8_t* q = tabs[tabof[i]] + tp[i].off + (uint32_t)buf * tp[i].size + 4 * tp[i].uvw[j];
                uint32_t w = le32(q), hi = w >> 16;
                int k;
                if (j == 0)
                    for (k = 0; k < nc; k++) if (cfrom[k] == hi) { hi = cto[k]; break; }
                if (j == 1) hi = (hi & ~0x1Fu) | DV_HERO_TPAGE;   /* the tpage: now the hero page */
                put32(q, hi << 16 | (uint32_t)((int)((w >> 8) & 0xFF) + dv) << 8 | (uint32_t)((int)(w & 0xFF) + du));
            }
    }
    *nisl = nr;
    *ncl = nc;
    return 1;
}

/* The armed kit: hero `hero`'s kit with weapon model `weapon`'s node 2
 * (entries and page are this plugin's; the rest is the hero kit's, never
 * freed here). */
static Buf s_armed_prims;
static PageTim s_armed_page;
static int s_armed_hero = -1, s_armed_weapon = -1;

static const Kit* arm_kit(int hero, int weapon)
{
    static uint8_t body[256 * 256], body_clut[65536 / 8];
    static PageTim src;
    static Tim t[64];
    const Kit* hk;
    const WKit* wk;
    uint32_t hp, hv;
    int nr = 0, nc = 0, nt, grown = 0, r;

    if (s_armed.ready && s_armed_hero == hero && s_armed_weapon == weapon) return &s_armed;
    s_armed.ready = 0;
    s_armed_hero = s_armed_weapon = -1;
    if (hero < 0 || weapon < 0 || hero >= HERO_COUNT || weapon >= WEAPON_COUNT) return NULL;
    hk = &s_kits[hero];
    wk = &s_wkits[weapon];
    if (!hk->ready || !wk->ready) return NULL;
    hp = kit_node_ref(hk, DV_WEAPON_NODE, 0x68);
    hv = kit_node_ref(hk, DV_WEAPON_NODE, 0x6C);
    if (!hp || hp > hk->nent || !hv || hv > hk->nent) return NULL;
    /* the hero's body: texels and CLUTs of its other nodes' hero-page prims
     * (and its shot's); the two pages (the weapon's stage's and the hero
     * kit's last page TIM) */
    kit_page_use(hk, DV_WEAPON_NODE, body, body_clut);
    if (!page_parse(&src, wk->page.p, wk->page.n, 0)) return NULL;
    nt = tim_chain(hk->page.p, hk->page.n, t, 64, NULL);
    if (nt < 1 || !page_parse(&s_armed_page, hk->page.p + t[nt - 1].start, t[nt - 1].end - t[nt - 1].start, 1))
        return NULL;
    s_armed_prims.n = 0;
    if (!buf_put(&s_armed_prims, wk->prims.p, wk->prims.n)) return NULL;
    r = move_texture(&s_armed_page, body, body_clut, &src, &s_armed_prims.p, &s_armed_prims.n, 1, 0, 0, &nr, &nc,
                     &grown);
    if (r < 0)
        fprintf(stderr, "%s: %s %s %s's page\n", DV_HS_PLUGIN, kWeapons[weapon].name,
                r == -1 ? "has no room for its CLUTs in" : "does not fit in", kHeroNames[hero]);
    if (r <= 0) return NULL;
    s_armed = *hk;
    s_armed.ent[hp - 1] = s_armed_prims.p;
    s_armed.entlen[hp - 1] = s_armed_prims.n;
    s_armed.ent[hv - 1] = wk->verts.p;
    s_armed.entlen[hv - 1] = wk->verts.n;
    s_armed.page = s_armed_page.tim;
    s_armed.npage = 1;
    s_armed.ready = 1;
    s_armed_hero = hero;
    s_armed_weapon = weapon;
    fprintf(stderr, "%s: %s with %s: %d island(s)%s, %d CLUT(s)\n", DV_HS_PLUGIN, kHeroNames[hero],
            kWeapons[weapon].name, nr, grown ? " (page grown)" : "", nc);
    return &s_armed;
}

/* --- bodies from story scenes ---------------------------------------------
 * Port of the decomp's tools/heroswap.py `dress` / `bake_page` / BODIES (the
 * reference: `heroswap.py build 0 1 DST_A DST_S --prune --body NAME`, same
 * bytes; decomp docs/targets/hero-swap.md, Bodies). Characters drawn with the
 * heroes' body: 14 parts whose node templates equal the heroes' but for their
 * entries, every part modelled around a hero's joints, so a hero's
 * animations pose them. Their kit is the prologue Clovis's (0/1: script,
 * moves, animations, voice, shadow; the chapter-1 Clovis's animations hold a
 * shield up on the left arm, and a body without one lifted an empty hand,
 * the player), or with option `moves` a hero's (the women in Anna's or
 * Anita's: 2026-11-24, the player), dressed: the body's parts in the hero's
 * nodes (kBodies order: every hero's nodes are in the same order), no weld
 * list (the hero's weld the hero's own vertices), the hero page baked from
 * the body's texture file (its TIMs uploaded in order into a VRAM; the
 * image: the body's page from its top row to its prims' last texel row, at
 * (384, 0); the CLUTs its prims use, in ascending order, four to a row, in
 * the page's last rows), every textured prim's tpage and CLUT and every
 * untextured prim's DR_TPAGE pointed there, and the body's portrait (or the
 * kit's). The bake is done once, when the body is read (body_bake, cached
 * as body_<value>.bin); the dress over a kit whenever the kit changes
 * (kit_dress, body_kits_refresh). */
static int body_take(int b, const uint8_t* fo, uint32_t lo, const uint8_t* ft, uint32_t lt, const uint8_t* fp,
                     uint32_t lp, const uint8_t* f0, uint32_t l0)
{
    static Ct c, cpo, c0;
    static Prog p;
    static Tim t[64];
    Body* body = &s_bodies[b];
    const uint8_t* e0;
    uint32_t i, vab, te;
    int j, k = 0, op3 = -1, nt;
    body->ready = 0;
    if (!ct_parse(&c, fo, lo) || !prog_walk(&p, CT_E(&c, 0), CT_L(&c, 0))) return 0;
    e0 = CT_E(&c, 0);
    for (j = 0; j < p.nops && op3 < 0; j++)
        if (p.ops[j].op == 3 && k++ == kBodies[b].obj) op3 = j;
    if (op3 < 0 || le32(e0 + p.ops[op3].pos + 12) != 14) return 0;
    for (i = 0; i < 14; i++) {
        uint32_t node = p.ops[op3].pos + 16 + kBodies[b].order[i] * DV_NODE;
        uint32_t pe = le32(e0 + node + 0x68), ve = le32(e0 + node + 0x6C);
        if (!pe || pe >= c.n || !ve || ve >= c.n || CT_L(&c, pe) < 17 * 16) return 0;
        body->prims[i].n = body->verts[i].n = 0;
        if (!buf_put(&body->prims[i], CT_E(&c, pe), CT_L(&c, pe)) ||
            !buf_put(&body->verts[i], CT_E(&c, ve), CT_L(&c, ve)))
            return 0;
    }
    {   /* its own weld lists: the ops 31 whose parts are all its object's,
         * each part as the hero node that takes it (kBodies order) */
        uint32_t q, r;
        body->nweld = 0;
        for (j = 0; j < p.nops; j++) {
            const Op* o = &p.ops[j];
            uint32_t le, nodes[16];
            int ok = o->op == 31 && o->nref >= 2 && o->nref - 1 <= 16 && body->nweld < DV_BODY_WELDS;
            for (q = 1; ok && q < o->nref; q++) {
                uint32_t pe = le32(e0 + p.refs[o->ref0 + q]);
                nodes[q - 1] = 99;
                for (r = 0; r < 14; r++)
                    if (le32(e0 + p.ops[op3].pos + 16 + r * DV_NODE + 0x68) == pe) {
                        uint32_t h2;
                        for (h2 = 0; h2 < 14; h2++) if (kBodies[b].order[h2] == r) nodes[q - 1] = h2;
                    }
                ok = nodes[q - 1] < 14;
            }
            if (!ok) continue;
            le = le32(e0 + p.refs[o->ref0]);
            if (!le || le >= c.n) continue;
            body->weld[body->nweld].n = 0;
            if (!buf_put(&body->weld[body->nweld], CT_E(&c, le), CT_L(&c, le))) return 0;
            body->weldn[body->nweld] = (uint8_t)(o->nref - 1);
            for (q = 0; q + 1 < o->nref; q++) body->weldnode[body->nweld][q] = (uint8_t)nodes[q];
            body->nweld++;
        }
    }
    {   /* its special's tired end and its slash (its object's slots, kBodies special) */
        uint32_t after = p.ops[op3].pos + 16 + 14 * DV_NODE, cnt = le32(e0 + after), q;
        for (q = 0; q < DV_SPECIAL_N; q++) {
            uint32_t slot = kBodies[b].special[q], ref;
            body->anims[q].n = 0;
            if (!slot) continue;
            ref = slot < cnt ? le32(e0 + after + 4 + 4 * slot) : 0;
            if (!ref || ref >= c.n || !buf_put(&body->anims[q], CT_E(&c, ref), CT_L(&c, ref))) return 0;
        }
    }
    if (!shot_take(body, b, &c, &p, ft, lt)) return 0;
    body->tex.n = body->portrait.n = 0;
    if (!buf_put(&body->tex, ft, lt)) return 0;           /* the texture file, whole: baked with the kit */
    if (kBodies[b].por_file >= 0) {                       /* the k-th TIM of a scene pack's image set */
        uint32_t pe_ = (uint32_t)kBodies[b].por_entry;
        int pk = kBodies[b].por_k;
        if (!ct_parse(&cpo, fp, lp) || pe_ >= cpo.n || tim_chain(CT_E(&cpo, pe_), CT_L(&cpo, pe_), t, 64, NULL) <= pk ||
            !tim_is_portrait(&t[pk]) || !buf_put(&body->portrait, CT_E(&cpo, pe_) + t[pk].start, t[pk].end - t[pk].start))
            return 0;
    } else if (kBodies[b].por_file == BODY_POR_STAGE) {   /* the stage hero's, file 0's last portrait */
        if (!ct_parse(&c0, f0, l0) || c0.n > 16 || !file0_parts(&c0, &vab, &te)) return 0;
        nt = tim_chain(CT_E(&c0, te), CT_L(&c0, te), t, 64, NULL);
        for (j = nt - 1; j >= 0 && !tim_is_portrait(&t[j]); j--) {}
        if (j < 0 || !buf_put(&body->portrait, CT_E(&c0, te) + t[j].start, t[j].end - t[j].start)) return 0;
    }
    body->ready = 1;
    return 1;
}

/* The VRAM a body's texture file uploads into (1024 x 512 units). */
static uint8_t s_vram[2u * 1024u * 512u];
static void vram_put(int x, int y, int w, int h, const uint8_t* d, uint32_t n)
{
    int r;
    for (r = 0; r < h; r++) {
        if (y + r < 0 || y + r >= 512 || x < 0 || x + w > 1024 || 2u * (uint32_t)(w * (r + 1)) > n) continue;
        memcpy(s_vram + 2u * (uint32_t)((y + r) * 1024 + x), d + 2u * (uint32_t)(w * r), 2u * (uint32_t)w);
    }
}
static void vram_load(const uint8_t* b, uint32_t len)
{
    static Tim t[64];
    int n = tim_chain(b, len, t, 64, NULL), j;
    for (j = 0; j < n; j++) {
        uint32_t ib = t[j].start + 0x10;
        if (t[j].has_clut) {
            uint32_t bn = le32(b + t[j].start + 0x10);
            vram_put(t[j].clut[0], t[j].clut[1], t[j].clut[2], t[j].clut[3], b + t[j].start + 0x1C, bn - 12);
            ib = t[j].start + 0x10 + bn;
        }
        vram_put(t[j].image[0], t[j].image[1], t[j].image[2], t[j].image[3], b + ib + 12, t[j].end - ib - 12);
    }
}

/* --- a body's voice -------------------------------------------------------
 * Port of the decomp's tools/vab.py `revoice` (heroswap.py: same bytes). A
 * "VAB_CODE" section (decomp include/dv/exeD_sound.h) is an SE table (s32
 * count, then 16-byte records: voice, prog, tone, note, fine, volL, volR,
 * noRestart: SsUtKeyOnV's arguments) and a whole Sony VAB: VabHdr ("pBAV";
 * fsize +0xC, ps +0x12, vs +0x16), 128 ProgAtr of 0x10 (tones at +0), ps x 16
 * VagAtr of 0x20 (centre +4, shift +5, ADSR +0x10 / +0x12, vag +0x16), the
 * VAG size table (256 u16, sizes >> 3), then the body. The kit has it twice:
 * whole (file 0, k->vab) and header-only (the pack entry op 52 kind 0 names).
 * Every hero's voice is SE 32..44 (program 2, SPU voice 23), played by role
 * (decomp hero-swap.md, Sound banks; read from the code around each call,
 * after the player heard death cries on attacks): attack 32..41, hurt 42
 * (the hit reaction), jump 43, death 44. A body with a voice (an enemy
 * group's bank: program 1, SE 16..20) names the SE of its bank for each role
 * (kBodies voice: its hit reaction's SE above 0 hp and at 0, its attack cry,
 * a second short cry for the jump). Its kit's script cries only on the
 * combo's end and the charged attack (SE 32 / 36), the strong attack (37)
 * and the jumps back (38): quiet_cries; the other attack SEs are silent. The
 * attack cry is the one the enemy has. A body whose script has a cry for its
 * strong attack (power 8 under the screen blur: Old Clovis's 17) gives
 * it to SE 37; the others' 37 is silent. Old Clovis jumps back with
 * the heroes' motion and his SE 5 (the player: "his jump sound"), so 38
 * takes it; the others' 38 is silent. DV_VOICE_MUTE is silent (the skeleton
 * has no voice: it says nothing, the player's pick; the enemy's hit on it
 * still sounds, from the enemy's bank). Each named body SE's VAG is appended once; the hero
 * tones of the role's SEs point to it with the body tone's centre (+ the
 * SEs' note difference), shift and ADSR; the silent ones point to one
 * silent VAG, appended when the first is met; a hero VAG no tone uses any
 * more becomes one silent block; the size table, vs and fsize follow; the SE
 * table stays (the voices, volumes). As the decomp's tools/vab.py revoice. */
typedef struct {
    uint32_t h, ps, vs, vagatr, sizes_at, header_end, nse;
    uint32_t tone_at[128 * 16];   /* [prog * 16 + tone] -> offset of its VagAtr, 0 = none */
    uint32_t size[256], off[256];
    int has_body;
} VabInfo;

static int vab_info(const uint8_t* e, uint32_t len, VabInfo* v)
{
    uint32_t p, t, k = 0, o = 0, n;
    int32_t cnt;
    if (len < 12 || memcmp(e, "VAB_CODE", 8)) return 0;
    cnt = (int32_t)le32(e + 8);
    if (cnt < 0 || cnt > 4096 || 12u + 16u * (uint32_t)cnt + 0x20u > len) return 0;
    v->nse = (uint32_t)cnt;
    v->h = 12u + 16u * (uint32_t)cnt;
    if (memcmp(e + v->h, "pBAV", 4)) return 0;
    v->ps = le16u(e + v->h + 0x12);
    v->vs = le16u(e + v->h + 0x16);
    v->vagatr = v->h + 0x20 + 0x800;
    v->sizes_at = v->vagatr + 0x200 * v->ps;
    v->header_end = v->sizes_at + 0x200;
    if (v->ps > 128 || v->vs > 255 || v->header_end > len) return 0;
    memset(v->tone_at, 0, sizeof v->tone_at);
    for (p = 0; p < 128 && k < v->ps; p++) {
        if (!e[v->h + 0x20 + 0x10 * p]) continue;         /* ProgAtr tones */
        for (t = 0; t < 16; t++) v->tone_at[p * 16 + t] = v->vagatr + 0x200 * k + 0x20 * t;
        k++;
    }
    for (n = 0; n < 256; n++) v->size[n] = (uint32_t)le16u(e + v->sizes_at + 2 * n) << 3;
    for (n = 1; n <= v->vs; n++) { v->off[n] = o; o += v->size[n]; }
    v->has_body = len > v->header_end;
    return 1;
}

static const uint8_t kSilentVag[16] = {0, 1};
#define DV_KIT_SPECIAL 2   /* revoice: the special was put in (45 is its breath) */
#define DV_KIT_SHOT    4   /* revoice: the shot's sound (46, on voice 22) */
#define DV_SHOT_SE     46
#define DV_SHOT_VOICE  22

/* Fewer cries (2026-11-24, the player: "the triple combo: keep the voice at
 * its end, the other attacks none; keep the jump, the hurt, the death", then
 * "the charged attack too", and for Old Clovis "his special and his
 * tiredness too"; the jumps back: his own SE, the others' none). All ten
 * kits (areas 0..9's hero scripts) have the same moves in the same
 * animations: the standing combo 46, 48, 50 (only 50, its third hit,
 * cries), the charged attack 76, the strong attack 78, the jumps back 127 /
 * 128; each kit cries them with its own SE (the combo's end is 40 in 4/1, 32
 * in the others, where 32 also cries in other attacks). A body with a voice
 * gets its kit's script with every attack cry (sound.play / sound.stop slot
 * 1, SE 32..41) pointed to one SE per kept move, after the move's animation
 * (kCryOf), and every other one to DV_QUIET_SE, which revoice silences. The
 * script is walked instruction by instruction (the low byte of each head is
 * its length in words) up to its end, a zero word, the last `anim self` read
 * naming the move. As the decomp's heroswap.py quiet. */
static const uint16_t kCryOf[5][2] = {{50, 32}, {76, 36}, {78, 37}, {127, 38}, {128, 38}};
#define DV_QUIET_SE 41

static int quiet_cries(uint8_t* s, uint32_t len)
{
    uint32_t n = len / 4, p = 0, last = 0x200, w, op, c, i;
    while (p < n) {
        w = le32(s + 4 * p);
        if (!(w & 0xFF)) break;                           /* its end (the special's block after it: no cries) */
        op = (w >> 8) & 0xFF;
        if (w == 0x00000402u && p + 1 < n) {
            last = le32(s + 4 * p + 4) & 0x1FF;
        } else if ((w & 0xFF) == 1 && (op == 35 || op == 37) && ((w >> 16) & 0xFF) == 1 && (w >> 24) >= 32 &&
                   (w >> 24) <= 41) {
            c = DV_QUIET_SE;
            for (i = 0; i < 5; i++)
                if (kCryOf[i][0] == last) c = kCryOf[i][1];
            put32(s + 4 * p, (w & 0x00FFFFFFu) | c << 24);
        }
        p += w & 0xFF;
    }
    return 1;
}

/* Old Clovis's tired end on the hero's strong attack (2026-11-24, the
 * player: "the boss's own moves, or parts", then "his tired voice"; decomp
 * heroswap.py `special`, whose SPECIAL_TEXT is the block's source). His
 * special is the Clovis kits' strong attack (hold attack, press jump, 5 HP):
 * his anims 27, 55, 28, 56 are the hero's 78, 135, 79, 136 byte for byte.
 * What he adds is the end: tired, anim 54 looping with his breath (SE 20)
 * once, for 30 frames, then 57, then his idle. In the kit's script the
 * first jump after the strong attack's `anim self, 136` (once) goes to the
 * block appended to it, which ends with a jump to the old target; his two
 * animations go right after the kit's core, named by slots 195 and 196.
 * -1: no memory; 0: not this script (no anchor); 1: done. */
static const uint32_t kSpecialAnchor[2] = {0x00000402u, 0x00002088u};   /* anim self, 136, 0, 1, 0 */
static const uint16_t kSpecialSlots[DV_SPECIAL_N] = {195, 196, 192, 193, 189, 190, 191};   /* then the slash's,
                                                                                   * the shot's */
static const uint32_t kSpecialBlock[64] = {
    0x00010503u, 0x00000006u, 0x0000001Eu, 0x00000402u, 0x000040C3u, 0x00010603u,
    0x00000038u, 0x00000000u, 0x00010603u, 0x00000039u, 0x00000000u, 0x00010703u,
    0x0000001Eu, 0x00000000u, 0x00010703u, 0x0000001Du, 0x00000001u, 0x00010603u,
    0x0000004Au, 0x00000000u, 0x69690101u, 0x01011203u, 0x00000050u, 0x00000001u,
    0x2D012301u, 0x00020301u, 0x69690201u, 0x00000402u, 0x000040C3u, 0x69690101u,
    0x00010803u, 0x00000006u, 0xFFFFFFFFu, 0x01011103u, 0x00000006u, 0x00000000u,
    0x00020301u, 0x69690201u, 0x00000402u, 0x000020C4u, 0x00010603u, 0x00000038u,
    0x00000000u, 0x00010603u, 0x00000039u, 0x00000000u, 0x00010703u, 0x0000001Eu,
    0x00000000u, 0x00010703u, 0x0000001Du, 0x00000001u, 0x69690101u, 0x01011203u,
    0x00000053u, 0x00000001u, 0x69690201u, 0x00010503u, 0x00000006u, 0x00000000u,
    0x09012003u, 0x0000000Cu, 0x0000000Fu, 0xD3E20301u,
};

/* A body's own weld lists in the kit (decomp heroswap.py body_welds,
 * dress): the hero's are left out (they name the hero's corners), so a body
 * had none and showed gaps between its parts (the player: a gap at Old
 * Clovis's waist). Its lists name its parts by their place in the op's
 * list and an offset in their prims (PackListRelocate), and its parts keep
 * their prims' layout: ops 31 right after op 3, naming the hero nodes that
 * take those parts, their list entries at the end of the kit (hero tail). */
static int kit_add_welds(Kit* k, const Body* b)
{
    static Buf ops;
    static Prog p;
    static const uint8_t end[4] = {0};
    uint32_t at, w, q;
    int j;
    if (!b->nweld) return 1;
    if (k->nent + b->nweld > 400) return 0;
    at = 16 + le32(k->ops.p + 12) * DV_NODE;
    at += 4 + 4 * le32(k->ops.p + at);                /* op 3's end */
    if (at > k->ops.n) return 0;
    ops.n = 0;
    if (!buf_put(&ops, k->ops.p, at)) return 0;
    for (w = 0; w < b->nweld; w++) {
        if (!buf_u32(&ops, 31) || !buf_u32(&ops, k->nent + 1 + w) || !buf_u32(&ops, b->weldn[w])) return 0;
        for (q = 0; q < b->weldn[w]; q++)
            if (!buf_u32(&ops, kit_node_ref(k, b->weldnode[w][q], 0x68))) return 0;
    }
    if (!buf_put(&ops, k->ops.p + at, k->ops.n - at) || !buf_put(&ops, end, 4) || !prog_walk(&p, ops.p, ops.n) ||
        p.nrefs > 512)
        return 0;
    for (w = 0; w < b->nweld; w++) {
        uint8_t* t = (uint8_t*)malloc(b->weld[w].n);
        if (!t) return 0;
        memcpy(t, b->weld[w].p, b->weld[w].n);
        k->ent[k->nent] = t;
        k->entlen[k->nent] = b->weld[w].n;
        k->nent++;
        k->ntail++;
    }
    k->ops.n = 0;
    if (!buf_put(&k->ops, ops.p, ops.n - 4)) return 0;
    k->nrefs = 0;
    for (j = 0; j < p.nrefs; j++) k->refs[k->nrefs++] = p.refs[j];
    return 1;
}

/* Old Clovis's slash as the charged attack (2026-11-24, the player:
 * "the boss's moveset, or something like it"; as the combo's third hit,
 * whole, it read as "two hits", its first cut alone did not please, so "in
 * the charged attack"; decomp heroswap.py `slash`, whose SLASH_TEXT is the
 * block's source). The boss's one sword attack (3/17 file 76 entry 60,
 * L02AC) is his own anims 20 (wind-up), 21 (a level cut, a held pose, a
 * turn into a rising second cut) and 22 (recovery). The Clovis kits' charged
 * attack (hold attack: 74, then 75 looping with the hum SE 15) is released
 * by `anim self, 76, 0, 1, 5` (once), then the release's settings and
 * `sound.stop 1, 15`: the anchor becomes a jump to a block appended to the
 * script and a `wait` never run. The block repeats those settings (the first
 * DV_SLASH_PRE words, checked equal), plays his 21 in two parts and his
 * 22, then the idle. The two parts (2026-11-25, the player: "why does the
 * charged attack not give 2 hits?"): whole, 21 hit once, because a hit gives
 * the enemy hitCooldown and blink of what is left of the hero's animation + 3
 * frames, so the second cut fell inside them, and a swing's later hits do 1
 * (swingHits). So 21 plays up to frame 11 (animEnd written), the hit off,
 * then from frame 11 with the hit on from frame 13: the frames between end
 * the swing, as between two combo hits, and the second cut hits in full. The
 * charge stands for his wind-up (by the decomp's comparison of
 * the decoded poses, 75 to 21 moves less than the game's own 75 to 76). Its
 * hit (kind 1, power 5, his reach, frames 3..10 and 13..22; the hero's 76 is kind 3,
 * power 8) and trail are his word for word; the swing sound (SE 4, frames 2
 * and 17) and the cry (SE 36, the charged attack's, kept at the player's
 * word) are the kit's; its three exits are the release's (attack held after
 * 76 and after 77: charge again; the idle), read from it in their order and
 * checked by what comes before them. His animations take slots 192, 193.
 * `s` holds `n` words and room for DV_SLASH_WORDS more. 0: no anchor or
 * other words; 1: done. */
#define DV_SLASH_WORDS 140
#define DV_SLASH_PRE   13
static const uint32_t kSlashAnchor[2] = {0x00000402u, 0x0500204Cu};   /* anim self, 76, 0, 1, 5 */
static const uint32_t kSlashBlock[DV_SLASH_WORDS] = {
    0x00010703u, 0x0000001Du, 0x00000001u, 0x00010603u, 0x00000039u, 0x00000000u,
    0x00010503u, 0x00000003u, 0x00000002u, 0x00010503u, 0x00000002u, 0x00000001u,
    0x0F012501u, 0x00000402u, 0x000020C0u, 0x00010603u, 0x00000052u, 0x0000000Bu,
    0x69690101u, 0x01011203u, 0x00000050u, 0x00000002u, 0x04012301u, 0x01011203u,
    0x00000050u, 0x00000003u, 0x24012301u, 0x01081203u, 0x00000050u, 0x00000003u,
    0x00010703u, 0x000000C0u, 0x00000001u, 0x00010703u, 0x000000C1u, 0x00000005u,
    0x00010603u, 0x00000061u, 0x00000C00u, 0x00010603u, 0x00000062u, 0x000002AAu,
    0x00010603u, 0x00000063u, 0x00000266u, 0x00010603u, 0x00000064u, 0x00000433u,
    0x00010603u, 0x00000065u, 0x0000FE34u, 0x00010603u, 0x00000066u, 0x00000166u,
    0x08062208u, 0x00000003u, 0x01020000u, 0x00FF0000u, 0x001F0000u, 0x69010302u,
    0x0000FF00u, 0x00001F00u, 0x01011203u, 0x00000053u, 0x00000001u, 0x69690201u,
    0x00010703u, 0x000000C0u, 0x00000000u, 0x00000402u, 0x000B20C0u, 0x69690101u,
    0x01011203u, 0x00000050u, 0x00000011u, 0x04012301u, 0x01081203u, 0x00000050u,
    0x0000000Du, 0x00010703u, 0x000000C0u, 0x00000001u, 0x00010703u, 0x000000C1u,
    0x00000005u, 0x00010603u, 0x00000061u, 0x00000C00u, 0x00010603u, 0x00000062u,
    0x000002AAu, 0x00010603u, 0x00000063u, 0x00000266u, 0x00010603u, 0x00000064u,
    0x00000433u, 0x00010603u, 0x00000065u, 0x0000FE34u, 0x00010603u, 0x00000066u,
    0x00000166u, 0x01011203u, 0x00000050u, 0x00000016u, 0x00010703u, 0x000000C0u,
    0x00000000u, 0x08062208u, 0x00000003u, 0x01020000u, 0x00FF0000u, 0x001F0000u,
    0x69010302u, 0x0000FF00u, 0x00001F00u, 0x01011203u, 0x00000053u, 0x00000001u,
    0x69690201u, 0x00010703u, 0x000000C0u, 0x00000000u, 0x02010B03u, 0x00000011u,
    0x00000001u, 0x000D0301u, 0x00000402u, 0x000020C1u, 0x69690101u, 0x01011203u,
    0x00000053u, 0x00000001u, 0x69690201u, 0x02010B03u, 0x00000011u, 0x00000001u,
    0x00030301u, 0x00030301u,
};
static const uint8_t kSlashExits[3] = {127, 138, 139};   /* its jumps: charge again (twice), the idle */

static int same_insn(uint32_t a, uint32_t b)   /* alike, a jump's offset aside */
{
    return a == b || ((a & 0xFFFFu) == 0x0301u && (b & 0xFFFFu) == 0x0301u);
}

static int slash_patch(uint8_t* s, uint32_t n)
{
    uint32_t i, j, p = 0, q, hits = 0, ex[3], ne = 0, w = 0;
    for (i = 0; i + 1 < n; i++)
        if (le32(s + 4 * i) == kSlashAnchor[0] && le32(s + 4 * i + 4) == kSlashAnchor[1]) { p = i; hits++; }
    if (hits != 1 || p + 2 + DV_SLASH_PRE > n) return 0;
    for (i = 0; i < DV_SLASH_PRE; i++)                 /* the release's settings, as the block repeats them */
        if (le32(s + 4 * (p + 2 + i)) != kSlashBlock[i]) return 0;
    for (q = p; ne < 3; q += w & 0xFF) {               /* the three jumps after it */
        if (q >= n || !((w = le32(s + 4 * q)) & 0xFF)) return 0;
        if ((w & 0xFFFFu) == 0x0301u) ex[ne++] = q;
    }
    for (j = 0; j < 3; j++) {                          /* the condition (or the jump) before each */
        uint32_t x = kSlashExits[j], c = j == 2 ? 1 : 3;
        if (ex[j] < c) return 0;
        for (i = 1; i <= c; i++)
            if (!same_insn(le32(s + 4 * (ex[j] - i)), kSlashBlock[x - i])) return 0;
    }
    for (i = 0; i < DV_SLASH_WORDS; i++) put32(s + 4 * (n + i), kSlashBlock[i]);
    for (j = 0; j < 3; j++) {
        uint32_t x = kSlashExits[j];
        int32_t t = (int32_t)ex[j] + (int16_t)(le32(s + 4 * ex[j]) >> 16);
        put32(s + 4 * (n + x), (kSlashBlock[x] & 0xFFFFu) | ((uint32_t)(t - (int32_t)(n + x)) & 0xFFFFu) << 16);
    }
    put32(s + 4 * p, 0x0301u | ((n - p) & 0xFFFFu) << 16);   /* the anchor: to the block, */
    put32(s + 4 * p + 4, 0x69690201u);                         /* then a wait never run */
    return 1;
}

/* Old Clovis's energy shot (2026-11-25, the player: "and the fire
 * attack?"; on L2, my proposal: "ok, let's try"; decomp heroswap.py
 * shot_moves / shot_install / shot_texture, whose SHOT_TEXT is the block's
 * source). As the boss (3/17 file 76 entry 60, L0310) he plays his anims 23
 * (wind-up), 24 (blinking; at its 12th frame his cry, the shot's sound and
 * the projectile's signal: its deathTimer set to 1) and 25 (recovery). The
 * projectile is his file's second object (entry 67: a ring of quads and an
 * additive sprite, a ball of fire; 2 animations, 0 hidden, 1 the spin), at
 * rest in its own loop until the signal, then attached to his node 0's
 * point and sent along his facing for 25 frames with the effects page's
 * sparks, kind 3, power 8, until it hits or meets a wall. An object that
 * hits enemies must be one of g_Objects[1..4], CollisionUpdate's attackers
 * (41..72 would hit the hero too, and rooms free them): the spell objects
 * (class 5). A spell's pack puts its objects from 1 on, and of 3/17's spells
 * only spells 4 and 5 at level 3 reach 4. So the kit puts the projectile in
 * g_Objects[4] (shot_install): after the hero's ops, op 6 class 5 and three
 * op 3s for 1..3 (kShotDummy: off at once; a hidden node, a copy of the
 * hero's weapon node, as SpellCancel / SpellObjectsReset trade g_Objects[1]'s
 * hidden node with the hero's node 2 while a power-up is on), then the
 * projectile's, its entries right after the hero's script: its script's
 * address is the hero's plus the hero script's length, which the move
 * checks (a spell may have taken slot 4: then no shot). Its script is the
 * boss's but for kShotEdits: its attach point is the hero's (obj -4 from
 * slot 4), its direction the hero's facing (the boss passed his through acc,
 * which the spell objects between write), and its hit sound none. The move
 * (shot_patch): L2 (the raw button; Dash keeps L1, and L2's
 * Dash comes after these checks) pressed in the idle's loop or the walk's
 * (their yield becomes a jump to a hook that yields, checks and goes on;
 * not the run's, the player's word: running, L2 is Dash); it turns slot 4 on (SetCurrentSpell turns 1..4 off at stage
 * starts and spell changes), faces the auto-aim, plays his 23, 24, 25 (slots
 * 189..191) with his cry (SE 36, his by the body's voice) and the shot's
 * sound at the throw (below), then the idle; at
 * the throw two rings of six of the ball's own trail sparks leave his hand
 * (my addition, the player: "it could have fire particles as he throws it").
 * The charge (the player: "the particles going toward him, like a
 * charge"): his file's third object (entry 70: 3 nodes of 20 additive
 * sprites, purple sparks drawn in to his hand over its 30-frame animation),
 * started with the shot (its deathTimer, objects+0xAB28) and following his
 * node 0 point. It hits nothing, so it lives in g_Objects[74] (op 6 class
 * 7): every object loop runs and draws 0..75 and no pack selects class 7.
 * Its script is the boss's but for kChargeEdits (attach to obj -74, its yaw
 * the hero's); its 64 x 64 texture finds no room beside the ball's, so it
 * goes at half size (bobj_half; my choice, the sprites being small).
 * Its texture (his texture file's TIM at (480, 256)) moves into the hero
 * page (shot_texture; its 64 x 64 sprite makes the page's image grow, as far
 * as it reaches: the rows under it stay free for a weapon's CLUTs). The
 * shot's sound (the player: "the sound of the fireball as Old Clovis
 * lets it go"; the hero's magic charge, tried first, was not it): his bank's
 * SE 1 on the hero's SE 46 (revoice role 9, on SPU voice 22: the cry is on
 * 23). It adds 9 KB to file 0 and to sound slot 1: 1/9 and 8/1 fit with it
 * thanks to DV_ARENA_END_MAX's 16 KB (the player found the sound gone in
 * 1/9, the stage after 1/7's town), 7/34 does not (SPU RAM): there the
 * stage load takes the kit's lite variant
 * (lite_of: the VAB and bank header without it, the block's sound a no-op;
 * the player's choice), so he plays wherever he did. Its hit's sound (SE 3)
 * is not kept: the enemy's own hit reaction sounds. */
#define DV_SHOT_WORDS 235
static const uint32_t kShotEdits[4][3] = {     /* word, the disc's, the hero's */
    {157, 0x0000FFFFu, 0x0000FFFCu},           /* native attach obj=-1 -> -4 */
    {158, 0x0C012003u, 0x05012003u},           /* mov.h self+0x32, acc -> objects+0x32 */
    {160, 0x00000000u, 0x00000019u},
    {168, 0x03072301u, 0x00002801u},           /* sound.play 7, 3 -> self.rel +0 (none: see above) */
};
static const uint32_t kChargeEdits[7][3] = {   /* word, the disc's, the hero's */
    {135, 0x0000FFFEu, 0x0000FFB6u},           /* native attach obj=-2 -> -74 (three times) */
    {144, 0x0C012003u, 0x05012003u},           /* mov.h self+0x32, acc+0x2 -> objects+0x32 (twice) */
    {146, 0x00000001u, 0x00000019u},
    {152, 0x0000FFFEu, 0x0000FFB6u},
    {156, 0x0C012003u, 0x05012003u},
    {158, 0x00000001u, 0x00000019u},
    {161, 0x0000FFFEu, 0x0000FFB6u},
};
static const uint32_t kShotDummy[6] = {0x00010703u, 0x0000001Cu, 0x00000000u, 0x69690101u, 0x69690201u, 0};
static const uint32_t kShotBlock[DV_SHOT_WORDS] = {
    0x69690101u, 0x02010B03u, 0x00000012u, 0x01000000u, 0x00080301u, 0x00E60301u,
    0x69690101u, 0x02010B03u, 0x00000012u, 0x01000000u, 0x00020301u, 0x00E10301u,
    0x050C1F03u, 0x00000000u, 0x00000000u, 0x000C0803u, 0x00000000u, 0x5A5A5A5Au,
    0x05013104u, 0x00000250u, 0x0000000Cu, 0x00000000u, 0x00020301u, 0x00D60301u,
    0x00050703u, 0x0000095Cu, 0x00000043u, 0x00050503u, 0x00002ACAu, 0x00000001u,
    0x09012003u, 0x00000019u, 0x00000010u, 0x00010703u, 0x0000001Du, 0x00000001u,
    0x00010603u, 0x00000038u, 0x00000000u, 0x00010703u, 0x0000001Eu, 0x00000000u,
    0x00010703u, 0x000000C0u, 0x00000000u, 0x00010703u, 0x0000015Eu, 0x00000000u,
    0x00010603u, 0x0000004Au, 0x00000000u, 0x00000402u, 0x000020BDu, 0x69690101u,
    0x01011203u, 0x00000053u, 0x00000001u, 0x69690201u, 0x00000402u, 0x000020BEu,
    0x69690101u, 0x00010603u, 0x0000004Au, 0x00000002u, 0x01061203u, 0x00000050u,
    0x0000000Bu, 0x24012301u, 0x2E012301u, 0x050C1F03u, 0x00000000u, 0x00000000u,
    0x000C0803u, 0x00000000u, 0x5A5A5A5Au, 0x05013104u, 0x00000250u, 0x0000000Cu,
    0x00000000u, 0x00050503u, 0x00000252u, 0x00000001u, 0x01061203u, 0x00000050u,
    0x0000000Bu, 0x0B01220Bu, 0x003C0000u, 0x0000FFF4u, 0xC0001F1Fu, 0x5E5A0076u,
    0x000000FFu, 0xFFFFFFF1u, 0x00000800u, 0xFFFFFF88u, 0x00000011u, 0x00450010u,
    0x0B01220Bu, 0x003C0000u, 0x02ABFFF4u, 0xC0001F1Fu, 0x5E5A0076u, 0x000000FFu,
    0xFFFFFFF1u, 0x00000800u, 0xFFFFFF88u, 0x00000011u, 0x00450010u, 0x0B01220Bu,
    0x003C0000u, 0x0555FFF4u, 0xC0001F1Fu, 0x5E5A0076u, 0x000000FFu, 0xFFFFFFF1u,
    0x00000800u, 0xFFFFFF88u, 0x00000011u, 0x00450010u, 0x0B01220Bu, 0x003C0000u,
    0x0800FFF4u, 0xC0001F1Fu, 0x5E5A0076u, 0x000000FFu, 0xFFFFFFF1u, 0x00000800u,
    0xFFFFFF88u, 0x00000011u, 0x00450010u, 0x0B01220Bu, 0x003C0000u, 0x0AABFFF4u,
    0xC0001F1Fu, 0x5E5A0076u, 0x000000FFu, 0xFFFFFFF1u, 0x00000800u, 0xFFFFFF88u,
    0x00000011u, 0x00450010u, 0x0B01220Bu, 0x003C0000u, 0x0D55FFF4u, 0xC0001F1Fu,
    0x5E5A0076u, 0x000000FFu, 0xFFFFFFF1u, 0x00000800u, 0xFFFFFF88u, 0x00000011u,
    0x00450010u, 0x01061203u, 0x00000050u, 0x0000000Cu, 0x0B01220Bu, 0x00230000u,
    0x0155FFFAu, 0xC0001F1Fu, 0x5E5A0076u, 0x000000FFu, 0xFFFFFFF1u, 0x00000800u,
    0xFFFFFF88u, 0x00000011u, 0x00450010u, 0x0B01220Bu, 0x00230000u, 0x0400FFFAu,
    0xC0001F1Fu, 0x5E5A0076u, 0x000000FFu, 0xFFFFFFF1u, 0x00000800u, 0xFFFFFF88u,
    0x00000011u, 0x00450010u, 0x0B01220Bu, 0x00230000u, 0x06ABFFFAu, 0xC0001F1Fu,
    0x5E5A0076u, 0x000000FFu, 0xFFFFFFF1u, 0x00000800u, 0xFFFFFF88u, 0x00000011u,
    0x00450010u, 0x0B01220Bu, 0x00230000u, 0x0955FFFAu, 0xC0001F1Fu, 0x5E5A0076u,
    0x000000FFu, 0xFFFFFFF1u, 0x00000800u, 0xFFFFFF88u, 0x00000011u, 0x00450010u,
    0x0B01220Bu, 0x00230000u, 0x0C00FFFAu, 0xC0001F1Fu, 0x5E5A0076u, 0x000000FFu,
    0xFFFFFFF1u, 0x00000800u, 0xFFFFFF88u, 0x00000011u, 0x00450010u, 0x0B01220Bu,
    0x00230000u, 0x0EABFFFAu, 0xC0001F1Fu, 0x5E5A0076u, 0x000000FFu, 0xFFFFFFF1u,
    0x00000800u, 0xFFFFFF88u, 0x00000011u, 0x00450010u, 0x01011203u, 0x00000053u,
    0x00000001u, 0x69690201u, 0x00000402u, 0x000020BFu, 0x00010603u, 0x0000004Au,
    0x00000000u, 0x69690101u, 0x01011203u, 0x00000053u, 0x00000001u, 0x69690201u,
    0x00030301u,
};
#define DV_SHOT_HOOKS 2
static const uint8_t kShotHooks[DV_SHOT_HOOKS][2] = {{11, 2}, {17, 1}};   /* anim self, N, 0, 2, 0 (its first) and its
                                                                        * k-th yield: the idle's loop, the walk */
static const uint8_t kShotHookAt[DV_SHOT_HOOKS] = {0, 6};             /* their hooks in the block */
static const uint16_t kShotExits[4][2] = {{5, 0}, {11, 1}, {23, 2}, {234, 2}};   /* jump word: 0, 1 on after
                                                                        * hook k's yield, 2 the idle */
#define DV_SHOT_SE_AT 68                                       /* the block's `sound.play 1, 46` */
static const uint8_t kShotLen[2] = {17, 74};                          /* words that take the script's length */

/* An object of a body's file (its obj-th op 3, heroswap.py body_object):
 * its script with `edits` made, its nodes, prims, verts, animations, and
 * the TIM at (tex_x, tex_y) of entry tex_entry of the texture file `ct`. */
static int bobj_take(BObj* o, const Ct* c, const Prog* p, int obj, const uint32_t (*edits)[3], int nedits,
                     const Ct* ct, uint32_t tex_entry, int tex_x, int tex_y)
{
    static Tim t[64];
    const uint8_t* e0 = CT_E(c, 0);
    uint32_t pos, n, after, na, se, i, dist[DV_BOBJ_PARTS];
    int j, k = 0, op3 = -1, nt, nd = 0;
    for (j = 0; j < p->nops && op3 < 0; j++)
        if (p->ops[j].op == 3 && k++ == obj) op3 = j;
    if (op3 < 0) return 0;
    pos = p->ops[op3].pos;
    n = le32(e0 + pos + 12);
    after = pos + 16 + n * DV_NODE;
    na = le32(e0 + after);
    se = le32(e0 + pos + 8);
    if (!n || n > DV_BOBJ_PARTS || !na || na > DV_BOBJ_SLOTS || !se || se >= c->n ||
        !buf_put(&o->script, CT_E(c, se), CT_L(c, se)))
        return 0;
    for (j = 0; j < nedits; j++) {
        uint32_t w = edits[j][0];
        if (4 * w + 4 > o->script.n || le32(o->script.p + 4 * w) != edits[j][1]) return 0;
        put32(o->script.p + 4 * w, edits[j][2]);
    }
    o->hidden = le32(e0 + pos + 4);
    o->nn = n;
    if (!buf_put(&o->nodes, e0 + pos + 16, n * DV_NODE)) return 0;
    for (i = 0; i < n; i++) {
        uint32_t pe = le32(e0 + pos + 16 + i * DV_NODE + 0x68), ve = le32(e0 + pos + 16 + i * DV_NODE + 0x6C);
        if (!pe || pe >= c->n || !ve || ve >= c->n || CT_L(c, pe) < 17 * 16 ||
            !buf_put(&o->prims[i], CT_E(c, pe), CT_L(c, pe)) || !buf_put(&o->verts[i], CT_E(c, ve), CT_L(c, ve)))
            return 0;
    }
    for (i = 0; i < na; i++) {                         /* the distinct animations, as the slots first name them */
        uint32_t r = le32(e0 + after + 4 + 4 * i), q;
        for (q = 0; q < (uint32_t)nd && dist[q] != r; q++) {}
        if (q == (uint32_t)nd) {
            if (nd == DV_BOBJ_PARTS || !r || r >= c->n || !buf_put(&o->anims[nd], CT_E(c, r), CT_L(c, r))) return 0;
            dist[nd++] = r;
        }
        o->slots[i] = (uint8_t)q;
    }
    o->na = (uint32_t)nd;
    o->nslots = na;
    if (tex_entry >= ct->n) return 0;
    nt = tim_chain(CT_E(ct, tex_entry), CT_L(ct, tex_entry), t, 64, NULL);
    for (j = 0, k = 0; j < nt; j++)
        if (t[j].has_clut && t[j].image[0] == tex_x && t[j].image[1] == tex_y) {
            k++;
            o->tex.n = 0;
            if (!buf_put(&o->tex, CT_E(ct, tex_entry) + t[j].start, t[j].end - t[j].start)) return 0;
        }
    return k == 1;
}

/* The object's prims (sprites too) and texture at half size (heroswap.py
 * half_texture): each prim's u / v halved from its box's corner, the TIM's
 * image there 2 x 2 to 1 (the top-left texel of each four). One box only. */
static int bobj_half(BObj* o)
{
    static TexPrim tp[DV_MAX_TPRIMS];
    static PageTim pg;
    static uint16_t units[128 * 128];
    int u0 = -1, v0 = 0, u1 = 0, v1 = 0, n, i, x, y, q, w, h;
    uint32_t t, j, buf;
    for (t = 0; t < o->nn; t++) {
        if ((n = tex_prims_ex(o->prims[t].p, o->prims[t].n, tp, DV_MAX_TPRIMS, 1)) < 0) return 0;
        for (i = 0; i < n; i++) {
            PBox b;
            prim_box(o->prims[t].p, &tp[i], &b);
            if (u0 < 0) {
                u0 = b.u0; v0 = b.v0; u1 = b.u1; v1 = b.v1;
            } else if (b.u0 != u0 || b.v0 != v0 || b.u1 != u1 || b.v1 != v1) {
                return 0;
            }
        }
    }
    if (u0 < 0 || u0 % 4 || (u1 - u0 + 1) % 8) return 0;
    for (t = 0; t < o->nn; t++) {
        n = tex_prims_ex(o->prims[t].p, o->prims[t].n, tp, DV_MAX_TPRIMS, 1);
        for (i = 0; i < n; i++)
            for (buf = 0; buf < 2; buf++)
                for (j = 0; j < tp[i].nuv; j++) {
                    uint8_t* p = o->prims[t].p + tp[i].off + buf * tp[i].size + 4 * tp[i].uvw[j];
                    uint32_t wd = le32(p);
                    int u = (int)(wd & 0xFF), v = (int)((wd >> 8) & 0xFF);
                    put32(p, (wd & 0xFFFF0000u) | (uint32_t)(v0 + (v - v0) / 2) << 8 | (uint32_t)(u0 + (u - u0) / 2));
                }
    }
    if (!page_parse(&pg, o->tex.p, o->tex.n, 0)) return 0;
    w = (u1 - u0 + 1) / 2;
    h = (v1 - v0 + 1) / 2;
    if (u0 / 4 < pg.ox || v0 < pg.oy || u1 / 4 - pg.ox >= pg.iw || v1 - pg.oy >= pg.ih) return 0;
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x += 4) {
            uint16_t val = 0;
            for (q = 0; q < 4; q++) {
                int su = u0 + 2 * (x + q), sv = v0 + 2 * y;
                val |= (uint16_t)(((pg_unit(&pg, su / 4 - pg.ox, sv - pg.oy) >> (4 * (su % 4))) & 15) << (4 * q));
            }
            units[y * 128 + x / 4] = val;
        }
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x += 4) pg_set_unit(&pg, (u0 + x) / 4 - pg.ox, v0 + y - pg.oy, units[y * 128 + x / 4]);
    o->tex.n = 0;
    return buf_put(&o->tex, pg.tim.p, pg.tim.n);
}

/* A body's shot (kBodies shot): its projectile (kShotEdits) and the charge
 * around him (kChargeEdits, its texture halved: bobj_half); 1 also for a
 * body without one. */
static int shot_take(Body* body, int b, const Ct* c, const Prog* p, const uint8_t* ft, uint32_t lt)
{
    static Ct ct;
    BObj* o[2] = {&body->shot, &body->charge};
    uint32_t i, j;
    for (j = 0; j < 2; j++) {
        o[j]->script.n = o[j]->nodes.n = o[j]->tex.n = 0;
        o[j]->nn = o[j]->na = o[j]->nslots = o[j]->hidden = 0;
        for (i = 0; i < DV_BOBJ_PARTS; i++) o[j]->prims[i].n = o[j]->verts[i].n = o[j]->anims[i].n = 0;
    }
    if (!kBodies[b].shot.on) return 1;
    if (!ct_parse(&ct, ft, lt) ||
        !bobj_take(&body->shot, c, p, kBodies[b].shot.obj, kShotEdits, 4, &ct, kBodies[b].shot.tex_entry,
                   kBodies[b].shot.tex_x, kBodies[b].shot.tex_y))
        return 0;
    if (!kBodies[b].shot.charge) return 1;
    return bobj_take(&body->charge, c, p, kBodies[b].shot.cobj, kChargeEdits, 7, &ct, kBodies[b].shot.ctex_entry,
                     kBodies[b].shot.ctex_x, kBodies[b].shot.ctex_y) && bobj_half(&body->charge);
}

/* The shot's move in the script `s` (`n` words, room for DV_SHOT_WORDS
 * more): the block appended, the hooks' yields to it, its exits and the
 * script's length (in bytes) filled. 0: a state not found. */
static int shot_patch(uint8_t* s, uint32_t n)
{
    uint32_t hooks[DV_SHOT_HOOKS], to[DV_SHOT_HOOKS + 1], p, q, w = 0, i;
    int j;
    for (j = 0; j < DV_SHOT_HOOKS; j++) {
        uint32_t want = kShotHooks[j][0] | 2u << 13, h = 0, nth = 0, y = 0;
        int found = 0;
        for (p = 0; p < n && !found; p += w & 0xFF) {      /* the state: its first `anim self, N, 0, 2, 0` */
            if (!((w = le32(s + 4 * p)) & 0xFF)) return 0;
            if (w == 0x00000402u && p + 1 < n && le32(s + 4 * p + 4) == want) {
                h = p;
                found = 1;
            }
        }
        if (!found) return 0;
        for (q = h + 2; q < n; q += w & 0xFF) {            /* its k-th yield, before the next `anim self` */
            if (!((w = le32(s + 4 * q)) & 0xFF) || w == 0x00000402u) break;
            if (w == 0x69690101u && ++nth == kShotHooks[j][1]) {
                y = q;
                break;
            }
        }
        if (!y) return 0;
        hooks[j] = y;
        to[j] = y + 1;
        if (!j) to[DV_SHOT_HOOKS] = h;
    }
    for (i = 0; i < DV_SHOT_WORDS; i++) put32(s + 4 * (n + i), kShotBlock[i]);
    for (j = 0; j < 4; j++) {
        uint32_t x = kShotExits[j][0];
        put32(s + 4 * (n + x), 0x0301u | ((to[kShotExits[j][1]] - (n + x)) & 0xFFFFu) << 16);
    }
    for (j = 0; j < DV_SHOT_HOOKS; j++)
        put32(s + 4 * hooks[j], 0x0301u | ((n + kShotHookAt[j] - hooks[j]) & 0xFFFFu) << 16);
    for (j = 0; j < 2; j++) put32(s + 4 * (n + kShotLen[j]), 4 * (n + DV_SHOT_WORDS));
    return 1;
}

/* The kit with the body's projectile in g_Objects[DV_SHOT_OBJ] and its
 * charge in g_Objects[DV_CHARGE_OBJ]: their entries right after the hero's
 * script (the projectile's script first), the refs past it moved on, then
 * after the hero's ops op 6 class 5, the dummies' op 3s and the
 * projectile's, then op 6 class 7 and the charge's. -1: no memory; 0: no
 * room. */
static int bobj_op(Buf* ops, const BObj* o, uint32_t se, uint32_t pe)   /* op 3 for `o`: its script
                                                                       * entry se, its prims, verts,
                                                                       * animations from pe on */
{
    uint32_t i;
    if (!buf_u32(ops, 3) || !buf_u32(ops, o->hidden) || !buf_u32(ops, se) || !buf_u32(ops, o->nn)) return 0;
    for (i = 0; i < o->nn; i++) {
        uint32_t at = ops->n;
        if (!buf_put(ops, o->nodes.p + i * DV_NODE, DV_NODE)) return 0;
        put32(ops->p + at + 0x68, pe + i);
        put32(ops->p + at + 0x6C, pe + o->nn + i);
    }
    if (!buf_u32(ops, o->nslots)) return 0;
    for (i = 0; i < o->nslots; i++)
        if (!buf_u32(ops, pe + 2 * o->nn + o->slots[i])) return 0;
    return 1;
}

static int shot_install(Kit* k, const Body* b)
{
    static Buf ops, dummy;
    static Prog p;
    static const uint8_t end[4] = {0};
    const Buf* src[2 + 3 * DV_BOBJ_PARTS + 1 + 3 * DV_BOBJ_PARTS];
    uint8_t* ne[2 + 3 * DV_BOBJ_PARTS + 1 + 3 * DV_BOBJ_PARTS];
    const BObj* s = &b->shot;
    const BObj* c = b->charge.script.n ? &b->charge : NULL;
    uint32_t se = le32(k->ops.p + 8), first = se + 1, i, j, m = 0, cfirst = 0, weapon;
    dummy.n = 0;
    for (i = 0; i < 6; i++)
        if (!buf_u32(&dummy, kShotDummy[i])) return -1;
    src[m++] = &s->script;
    src[m++] = &dummy;
    for (i = 0; i < s->nn; i++) src[m++] = &s->prims[i];
    for (i = 0; i < s->nn; i++) src[m++] = &s->verts[i];
    for (i = 0; i < s->na; i++) src[m++] = &s->anims[i];
    if (c) {
        cfirst = m;
        src[m++] = &c->script;
        for (i = 0; i < c->nn; i++) src[m++] = &c->prims[i];
        for (i = 0; i < c->nn; i++) src[m++] = &c->verts[i];
        for (i = 0; i < c->na; i++) src[m++] = &c->anims[i];
    }
    if (!se || se > k->nent || k->nent + m > 400 || k->nrefs + 96 > 512) return 0;
    for (i = 0; i < m; i++) {
        if (!(ne[i] = (uint8_t*)malloc(src[i]->n ? src[i]->n : 1))) {
            while (i--) free(ne[i]);
            return -1;
        }
        memcpy(ne[i], src[i]->p, src[i]->n);
    }
    for (i = 0; i < k->nrefs; i++) {
        uint32_t v = le32(k->ops.p + k->refs[i]);
        if (v >= first) put32(k->ops.p + k->refs[i], v + m);
    }
    for (i = k->nent; i > se; i--) {
        k->ent[i - 1 + m] = k->ent[i - 1];
        k->entlen[i - 1 + m] = k->entlen[i - 1];
    }
    for (i = 0; i < m; i++) {
        k->ent[se + i] = ne[i];
        k->entlen[se + i] = src[i]->n;
    }
    k->nent += m;
    /* the ops: class 5; three dummies (a hidden node: the hero's weapon node);
     * the projectile; class 7 and the charge */
    weapon = 16 + DV_WEAPON_NODE * DV_NODE;
    ops.n = 0;
    if (!buf_put(&ops, k->ops.p, k->ops.n) || !buf_u32(&ops, 6) || !buf_u32(&ops, DV_SPELL_CLASS)) return -1;
    for (i = 0; i + 1 < DV_SHOT_OBJ; i++)
        if (!buf_u32(&ops, 3) || !buf_u32(&ops, 1) || !buf_u32(&ops, first + 1) || !buf_u32(&ops, 1) ||
            !buf_put(&ops, k->ops.p + weapon, DV_NODE) || !buf_u32(&ops, 0))
            return -1;
    if (!bobj_op(&ops, s, first, first + 2)) return -1;
    if (c && (!buf_u32(&ops, 6) || !buf_u32(&ops, DV_FREE_CLASS) ||
              !bobj_op(&ops, c, first + cfirst, first + cfirst + 1)))
        return -1;
    if (!buf_put(&ops, end, 4) || !prog_walk(&p, ops.p, ops.n) || p.nrefs > 512) return 0;
    k->ops.n = 0;
    if (!buf_put(&k->ops, ops.p, ops.n - 4)) return -1;
    k->nrefs = 0;
    for (j = 0; j < (uint32_t)p.nrefs; j++) k->refs[k->nrefs++] = p.refs[j];
    return 1;
}

/* The kit's page with its shot's texture moved in, then its charge's
 * (heroswap.py shot_texture; arm_kit's placement). 0: one does not fit. */
static int shot_texture(Kit* k, const Body* b)
{
    static uint8_t body[256 * 256], body_clut[65536 / 8];
    static PageTim src, pg;
    static Tim t[64];
    const BObj* objs[2] = {&b->shot, &b->charge};
    uint32_t ops[2], q;
    int nt;
    ops[0] = kit_shot_op(k);
    ops[1] = kit_charge_op(k);
    if (!ops[0]) return 0;
    for (q = 0; q < 2; q++) {
        uint8_t* tabs[DV_BOBJ_PARTS];
        uint32_t lens[DV_BOBJ_PARTS], i, nn;
        int nr = 0, nc = 0, grown = 0;
        if (!ops[q]) continue;
        nn = le32(k->ops.p + ops[q] + 12);
        if (!nn || nn > DV_BOBJ_PARTS) return 0;
        for (i = 0; i < nn; i++) {
            uint32_t e = le32(k->ops.p + ops[q] + 16 + i * DV_NODE + 0x68);
            if (!e || e > k->nent) return 0;
            tabs[i] = k->ent[e - 1];
            lens[i] = k->entlen[e - 1];
        }
        kit_page_use(k, -1, body, body_clut);
        nt = tim_chain(k->page.p, k->page.n, t, 64, NULL);
        if (!page_parse(&src, objs[q]->tex.p, objs[q]->tex.n, 0) || nt < 1 ||
            !page_parse(&pg, k->page.p + t[nt - 1].start, t[nt - 1].end - t[nt - 1].start, 1) ||
            move_texture(&pg, body, body_clut, &src, tabs, lens, (int)nn, 1, 1, &nr, &nc, &grown) <= 0)
            return 0;
        k->page.n = 0;
        if (!buf_put(&k->page, pg.tim.p, pg.tim.n)) return 0;
        k->npage = 1;
        fprintf(stderr, "%s: the %s's texture: %d island(s)%s, %d CLUT(s)\n", DV_HS_PLUGIN, q ? "charge" : "shot", nr,
                grown ? " (page grown)" : "", nc);
    }
    return 1;
}

/* The tired end and, with the slash's two animations, the slash, with the
 * shot's three the shot's move: the blocks after the script, all the
 * animations after the kit's core (slots kSpecialSlots: 195, 196, then 192,
 * 193, then 189..191). 0 when an anchor is missing: none of it. */
static int special_patch(Kit* k, const Body* b)
{
    uint32_t se = le32(k->ops.p + 8), n, hits = 0, i, p = 0, base, last, core, after, slots, w, na, words;
    uint8_t *s, *ns, *an[DV_SPECIAL_N];
    int32_t target;
    na = b->anims[4].n ? DV_SPECIAL_N : b->anims[2].n ? 4 : 2;
    if (!se || se > k->nent || k->nent + na > 400 || le32(k->ops.p + 12) != 14) return 0;
    after = 16 + 14 * DV_NODE;
    slots = le32(k->ops.p + after);
    for (i = 0; i < na; i++) if (kSpecialSlots[i] >= slots || !b->anims[i].n) return 0;
    s = k->ent[se - 1];
    n = k->entlen[se - 1] / 4;
    for (i = 0; i + 1 < n; i++)
        if (le32(s + 4 * i) == kSpecialAnchor[0] && le32(s + 4 * i + 4) == kSpecialAnchor[1]) { p = i; hits++; }
    if (hits != 1) return 0;
    for (;;) {                                        /* the first jump after it */
        if (p >= n || !((w = le32(s + 4 * p)) & 0xFF)) return 0;
        if (((w >> 8) & 0xFF) == 3) break;
        p += w & 0xFF;
    }
    target = (int32_t)p + (int16_t)(w >> 16);
    words = n + 64 + (na > 2 ? DV_SLASH_WORDS : 0) + (na > 4 ? DV_SHOT_WORDS : 0);
    if (!(ns = (uint8_t*)malloc(words * 4))) return -1;
    memcpy(ns, s, n * 4);
    base = n;
    last = base + 63;
    put32(ns + 4 * p, (w & 0xFFFFu) | ((base - p) & 0xFFFFu) << 16);   /* now to the block */
    for (i = 0; i < 64; i++) put32(ns + 4 * (n + i), kSpecialBlock[i]);
    put32(ns + 4 * last, (kSpecialBlock[63] & 0xFFFFu) | ((uint32_t)(target - (int32_t)last) & 0xFFFFu) << 16);
    if ((na > 2 && !slash_patch(ns, n + 64)) || (na > 4 && !shot_patch(ns, n + 64 + DV_SLASH_WORDS))) {
        free(ns);
        return 0;
    }
    for (i = 0; i < na; i++) {
        if (!(an[i] = (uint8_t*)malloc(b->anims[i].n))) {
            while (i--) free(an[i]);
            free(ns);
            return -1;
        }
        memcpy(an[i], b->anims[i].p, b->anims[i].n);
    }
    free(s);
    k->ent[se - 1] = ns;
    k->entlen[se - 1] = words * 4;
    core = k->nent - k->ntail;                        /* the animations after the core */
    for (i = k->nent; i > core; i--) {
        k->ent[i - 1 + na] = k->ent[i - 1];
        k->entlen[i - 1 + na] = k->entlen[i - 1];
    }
    for (i = 0; i < na; i++) {
        k->ent[core + i] = an[i];
        k->entlen[core + i] = b->anims[i].n;
    }
    k->nent += na;
    for (i = 0; i < k->nrefs; i++) {
        uint32_t v = le32(k->ops.p + k->refs[i]);
        if (v > core) put32(k->ops.p + k->refs[i], v + na);
    }
    for (i = 0; i < na; i++) put32(k->ops.p + after + 4 + 4u * kSpecialSlots[i], core + 1 + i);
    return 1;
}

static int revoice(Buf* out, const uint8_t* code, uint32_t len, const uint8_t* bank, uint32_t blen,
                   const int8_t* roles, int kitflags)
{
    static const uint8_t kRole[52] = {   /* hero SE -> role + 1 (attack 1, hurt 2, jump 3, death 4, strong 5,
                                          * back-jump 6, tired 7: the special's breath, a SE no script plays;
                                          * 8: quieted, quiet_cries leaves only 32 / 36 to the attack;
                                          * 9: the shot's, an empty tone, voice role 8) */
        [32] = 1, [33] = 8, [34] = 8, [35] = 8, [36] = 1, [37] = 5, [38] = 6, [39] = 8, [40] = 8, [41] = 8,
        [42] = 2, [43] = 3, [44] = 4, [45] = 7, [46] = 9};
    static VabInfo v, b;
    static uint8_t hdr[0x8000], silenced[256];
    uint32_t size[256], vs, n, se, fsize = 0;
    int newvag[64], i, silent = 0;
    if (!vab_info(code, len, &v) || !vab_info(bank, blen, &b) || !b.has_body || v.header_end > sizeof hdr) return 0;
    memcpy(hdr, code, v.header_end);
    memcpy(size, v.size, sizeof size);
    vs = v.vs;
    for (i = 0; i < 64; i++) newvag[i] = 0;
    for (se = 0; se < 52 && se < v.nse; se++) {          /* sorted by hero SE, as the decomp's */
        const uint8_t *e, *be;
        int r = kRole[se], bse;
        uint32_t at, bat, bvag;
        if (!r) continue;
        bse = r == 8 ? DV_VOICE_MUTE : r == 7 && !(kitflags & DV_KIT_SPECIAL) ? DV_VOICE_KIT
            : r == 9 ? (kitflags & DV_KIT_SHOT ? roles[7] : DV_VOICE_KIT) : roles[r - 1];
        if ((r == 5 || r == 6) && bse == DV_VOICE_KIT) bse = DV_VOICE_MUTE;   /* no strong / back-jump cry: none */
        if (bse == DV_VOICE_KIT) continue;
        e = code + 12 + 16 * se;
        if (le16u(e + 2) >= 128 || le16u(e + 4) >= 16) return 0;
        at = v.tone_at[le16u(e + 2) * 16 + le16u(e + 4)];
        if (!at) return 0;
        if (bse == DV_VOICE_MUTE) {                       /* one silent VAG for all */
            if (!silent) {
                if (++vs > 255) return 0;
                silent = (int)vs;
                size[vs] = sizeof kSilentVag;
            }
            hdr[at + 0x16] = (uint8_t)silent;
            hdr[at + 0x17] = (uint8_t)(silent >> 8);
            continue;
        }
        if (bse < 0 || (uint32_t)bse >= b.nse || bse >= 64) return 0;
        be = bank + 12 + 16 * (uint32_t)bse;
        if (le16u(be + 2) >= 128 || le16u(be + 4) >= 16) return 0;
        bat = b.tone_at[le16u(be + 2) * 16 + le16u(be + 4)];
        if (!bat) return 0;
        if (!newvag[bse]) {
            if (++vs > 255) return 0;
            newvag[bse] = (int)vs;
            bvag = le16u(bank + bat + 0x16);
            if (!bvag || bvag > b.vs) return 0;
            size[vs] = b.size[bvag];
        }
        if (!le16u(code + at + 0x16)) {
            /* an empty tone of the hero's program (the breath in SE 45: program
             * 2 holds 13 tones, its 14th slot has volume 0 and the note range
             * 0..0): the body tone's whole attributes, the program's own
             * number, and it counts (the program's tones, the VAB's ts) */
            uint32_t prog = le16u(e + 2), pa = v.h + 0x20 + 0x10 * prog;
            memcpy(hdr + at, bank + bat, 0x20);
            hdr[at + 0x14] = (uint8_t)prog;
            hdr[at + 0x15] = (uint8_t)(prog >> 8);
            if (hdr[pa] <= le16u(e + 4)) {
                uint32_t ts = le16u(hdr + v.h + 0x14) + 1u;
                hdr[pa] = (uint8_t)(le16u(e + 4) + 1);
                hdr[v.h + 0x14] = (uint8_t)ts;
                hdr[v.h + 0x15] = (uint8_t)(ts >> 8);
            }
        }
        {
            int c = (int)bank[bat + 4] + (int16_t)le16u(e + 6) - (int16_t)le16u(be + 6);
            hdr[at + 4] = (uint8_t)(c < 0 ? 0 : c > 127 ? 127 : c);
        }
        hdr[at + 5] = bank[bat + 5];
        memcpy(hdr + at + 0x10, bank + bat + 0x10, 4);    /* ADSR 1, 2 */
        hdr[at + 0x16] = (uint8_t)newvag[bse];
        hdr[at + 0x17] = (uint8_t)(newvag[bse] >> 8);
        if (r == 9) {                                     /* on the effects' voice, at its bank's volume
                                                           * (heroswap.py se_retarget) */
            uint8_t* rec = hdr + 12 + 16 * se;
            rec[0] = DV_SHOT_VOICE;
            rec[1] = 0;
            memcpy(rec + 10, be + 10, 4);
        }
    }
    {   /* hero VAGs no tone names any more: silent */
        static uint8_t used[256];
        memset(used, 0, sizeof used);
        for (n = 0; n < 128 * 16; n++)
            if (v.tone_at[n]) used[le16u(hdr + v.tone_at[n] + 0x16) & 0xFF] = 1;
        memset(silenced, 0, sizeof silenced);
        for (n = 1; n <= v.vs; n++)
            if (!used[n]) { size[n] = sizeof kSilentVag; silenced[n] = 1; }
    }
    hdr[v.h + 0x16] = (uint8_t)vs;
    hdr[v.h + 0x17] = (uint8_t)(vs >> 8);
    for (n = 1; n <= vs; n++) {
        hdr[v.sizes_at + 2 * n] = (uint8_t)(size[n] >> 3);
        hdr[v.sizes_at + 2 * n + 1] = (uint8_t)(size[n] >> 11);
        fsize += size[n];
    }
    put32(hdr + v.h + 12, (v.header_end - v.h) + fsize);
    out->n = 0;
    if (!buf_put(out, hdr, v.header_end)) return 0;
    if (!v.has_body) return 1;
    for (n = 1; n <= vs; n++) {
        const uint8_t* src;
        if ((n <= v.vs && silenced[n]) || (int)n == silent) {
            src = kSilentVag;
        } else if (n <= v.vs) {
            src = code + v.header_end + v.off[n];
            if (v.header_end + v.off[n] + size[n] > len) return 0;
        } else {
            int bse;
            uint32_t bvag = 0;
            for (bse = 0; bse < 64; bse++)
                if (newvag[bse] == (int)n) {
                    const uint8_t* be = bank + 12 + 16 * (uint32_t)bse;
                    bvag = le16u(bank + b.tone_at[le16u(be + 2) * 16 + le16u(be + 4)] + 0x16);
                    break;
                }
            if (!bvag || b.header_end + b.off[bvag] + b.size[bvag] > blen) return 0;
            src = bank + b.header_end + b.off[bvag];
        }
        if (!buf_put(out, src, size[n])) return 0;
    }
    return 1;
}

/* A hero page baked from the VRAM in s_vram (the caller loads it) for the
 * prim tables tabs[0..ntab) (one table once: they are rewritten in place),
 * all drawing from one page, and those tables pointed there (heroswap.py
 * bake_page + retarget): the image, that page from its top row to the
 * prims' last texel row, at (384, 0); the CLUTs they use, ascending, four to
 * a row, in the page's last rows; every textured prim's tpage and CLUT id,
 * and every untextured prim's DR_TPAGE on that page, the hero page's. The
 * TIM goes to *page. */
static int page_bake(uint8_t* const* tabs, const uint32_t* lens, int ntab, Buf* page)
{
    static const uint32_t usize[4] = {0x1C, 0x20, 0x24, 0x2C};   /* records 4..7 */
    static TexPrim tp[DV_MAX_TPRIMS];
    uint16_t cluts[256];
    uint32_t kk, r, h = 0, rows, cy, px, py;
    int i, j, n, ncl = 0, btp = -1;

    /* the page: the tables' one tpage, its last texel row, its CLUTs ascending */
    for (i = 0; i < ntab; i++) {
        if ((n = tex_prims(tabs[i], lens[i], tp, DV_MAX_TPRIMS)) < 0) return 0;
        for (j = 0; j < n; j++) {
            PBox b;
            int q, w;
            prim_box(tabs[i], &tp[j], &b);
            if (btp >= 0 && b.tpage != btp) return 0;
            btp = b.tpage;
            if ((uint32_t)b.v1 + 1 > h) h = (uint32_t)b.v1 + 1;
            for (q = 0; q < ncl && cluts[q] < b.clut; q++) {}
            if (q < ncl && cluts[q] == b.clut) continue;
            if (ncl == 256) return 0;
            for (w = ncl; w > q; w--) cluts[w] = cluts[w - 1];
            cluts[q] = b.clut;
            ncl++;
        }
    }
    if (btp < 0) return 0;
    rows = ((uint32_t)ncl + 3) / 4;
    cy = 256 - rows;
    if (h > cy) return 0;
    px = (uint32_t)(btp & 15) * 64;
    py = (uint32_t)((btp >> 4) & 1) * 256;
    page->n = 0;
    {
        uint8_t hd[0x1C];
        static const uint8_t zero[128] = {0};
        memcpy(hd, "TIM_CODE", 8);
        put32(hd + 8, 0x10);
        put32(hd + 12, 8);
        put32(hd + 16, 12 + 128 * rows);
        put32(hd + 20, 384u | cy << 16);
        put32(hd + 24, 64u | rows << 16);
        if (!buf_put(page, hd, 0x1C)) return 0;
        for (j = 0; j < (int)(4 * rows); j++) {
            if (j < ncl) {
                if (!buf_put(page, s_vram + 2u * ((uint32_t)(cluts[j] >> 6) * 1024u + (uint32_t)(cluts[j] & 0x3F) * 16u), 32)) return 0;
            } else if (!buf_put(page, zero, 32)) {
                return 0;
            }
        }
        put32(hd, 12 + 128 * h);
        put32(hd + 4, 384u);
        put32(hd + 8, 64u | h << 16);
        if (!buf_put(page, hd, 12)) return 0;
        for (r = 0; r < h; r++)
            if (!buf_put(page, s_vram + 2u * ((py + r) * 1024u + px), 128)) return 0;
    }
    for (i = 0; i < ntab; i++) {
        uint8_t* tab = tabs[i];
        if ((n = tex_prims(tab, lens[i], tp, DV_MAX_TPRIMS)) < 0) return 0;
        for (j = 0; j < n; j++) {
            uint32_t buf;
            for (buf = 0; buf < 2; buf++) {
                uint8_t* q0 = tab + tp[j].off + buf * tp[j].size + 4 * tp[j].uvw[0];
                uint8_t* q1 = tab + tp[j].off + buf * tp[j].size + 4 * tp[j].uvw[1];
                uint32_t clut = le32(q0) >> 16, tpage = le32(q1) >> 16, nc;
                int q;
                for (q = 0; q < ncl && cluts[q] != clut; q++) {}
                if (q == ncl) return 0;
                nc = (cy + (uint32_t)q / 4) << 6 | (384u / 16 + (uint32_t)q % 4);
                put32(q0, nc << 16 | (le32(q0) & 0xFFFF));
                put32(q1, ((tpage & ~0x1Fu) | DV_HERO_TPAGE) << 16 | (le32(q1) & 0xFFFF));
            }
        }
        /* untextured prims: the draw-mode word (E1) of the DR_TPAGE merged in
         * front of each (decomp include/dv/r2A_draw.h) names a page too */
        for (r = 4; r < 8; r++) {
            uint32_t cnt = le16u(tab + 16 * r + 2), poff = le32(tab + 16 * r + 4), sz = usize[r - 4], buf;
            for (kk = 0; kk < cnt; kk++)
                for (buf = 0; buf < 2; buf++) {
                    uint32_t o = poff + 2 * sz * kk + buf * sz + 4, w;
                    if (o + 4 > lens[i] || ((w = le32(tab + o)) >> 24) != 0xE1) return 0;
                    if ((int)(w & 0x1F) == btp) put32(tab + o, (w & ~0x1Fu) | DV_HERO_TPAGE);
                }
        }
    }
    return 1;
}

/* The body's hero page, baked from its texture file, and its prims pointed
 * there (page_bake); its sound bank (the VAB_CODE with a body) kept; the
 * texture file is let go. */
static int body_bake(Body* body)
{
    static Ct ctx;
    uint8_t* tabs[14];
    uint32_t lens[14], i;

    if (!body->ready) return 0;
    memset(s_vram, 0, sizeof s_vram);
    if (!ct_parse(&ctx, body->tex.p, body->tex.n)) return 0;
    for (i = 0; i < ctx.n; i++) vram_load(CT_E(&ctx, i), CT_L(&ctx, i));
    body->bank.n = 0;                                  /* its sound bank: the VAB_CODE with a body */
    for (i = 0; i < ctx.n && !body->bank.n; i++) {
        static VabInfo vi;
        if (vab_info(CT_E(&ctx, i), CT_L(&ctx, i), &vi) && vi.has_body && !buf_put(&body->bank, CT_E(&ctx, i), CT_L(&ctx, i)))
            return 0;
    }
    for (i = 0; i < 14; i++) { tabs[i] = body->prims[i].p; lens[i] = body->prims[i].n; }
    if (!page_bake(tabs, lens, 14, &body->page)) return 0;
    buf_free(&body->tex);
    return 1;
}

/* The kit's hero prim tables, each once (two nodes may name one entry), and
 * whether one of their textured prims draws from another page than the
 * hero page. */
static int kit_tabs(const Kit* k, uint8_t** tabs, uint32_t* lens, int* ntab, int* off)
{
    static TexPrim tp[DV_MAX_TPRIMS];
    uint32_t i;
    int j, m;
    *ntab = *off = 0;
    if (!k->ops.n || le32(k->ops.p + 12) != 14) return 0;
    for (i = 0; i < 14; i++) {
        uint32_t e = kit_node_ref(k, i, 0x68);
        if (!e || e > k->nent) return 0;
        for (j = 0; j < *ntab && tabs[j] != k->ent[e - 1]; j++) {}
        if (j < *ntab) continue;
        tabs[*ntab] = k->ent[e - 1];
        lens[*ntab] = k->entlen[e - 1];
        if ((m = tex_prims(tabs[*ntab], lens[*ntab], tp, DV_MAX_TPRIMS)) < 0) return 0;
        for (j = 0; j < m; j++) {
            PBox b;
            prim_box(tabs[*ntab], &tp[j], &b);
            if (b.tpage != DV_HERO_TPAGE) *off = 1;
        }
        (*ntab)++;
    }
    return 1;
}

/* A kit whose hero draws from another page than the hero page: its cache is
 * from before kit_rehome (kit_load lets it go, the disc is read again). */
static int kit_off_page(const Kit* k)
{
    uint8_t* tabs[14];
    uint32_t lens[14];
    int n, off;
    return !kit_tabs(k, tabs, lens, &n, &off) || off;
}

/* A kit whose hero draws from another page than the hero page (of the 226
 * action stages 12/1 and 12/4's, Gerome's area-12 look: every prim on page
 * (576, 256), which only those stages load; 12/4's own hero page holds
 * Anita's sheet): its parts pointed at a hero page baked from file 0's TIMs,
 * the kit's only page (heroswap.py rehome). Before it the look was drawn
 * from an empty page elsewhere: invisible (2026-11-30, the player's question
 * "is Gerome (Old) selectable?"). 1 also when there is nothing to do. */
static int kit_rehome(Kit* k, const uint8_t* f0, uint32_t l0)
{
    static Ct c0;
    uint8_t* tabs[14];
    uint32_t lens[14], i;
    int n, off;
    if (!kit_tabs(k, tabs, lens, &n, &off)) return 0;
    if (!off) return 1;
    memset(s_vram, 0, sizeof s_vram);
    if (!ct_parse(&c0, f0, l0)) return 0;
    for (i = 0; i < c0.n; i++) vram_load(CT_E(&c0, i), CT_L(&c0, i));
    k->page.n = 0;
    if (!page_bake(tabs, lens, n, &k->page)) return 0;
    k->npage = 1;
    fprintf(stderr, "%s: a hero drawn from another page: its parts baked into the hero page (%u bytes)\n",
            DV_HS_PLUGIN, k->page.n);
    return 1;
}

/* A hero's kit worn by a body (heroswap.py dress over the kit's pack; the
 * same bytes as kit_build over the dressed files): the kit's ops without
 * their weld lists (op 31), the entries those ops still name renumbered in
 * order (the weld lists' own entries go), the body's parts in the hero
 * nodes' entries, its page as the kit's only hero-page TIM, its portrait if
 * it has one; the VAB (the voice) stays the kit's. */
/* The sword trail (decomp heroswap.py retrail; src/main/trail.c,
 * objscript.c): the hero's behaviour script (the entry op 3 names at +8)
 * starts it with native 6, TrailStartTwoNodes, an 8-word instruction whose
 * words 3 / 4 and 6 / 7 are the two edge colours (0xBBGGRR) and the steps
 * they fade by over the ribbon's 7 segments. Every hero's script has its own
 * pair (Clovis red -> yellow, Arlen purple -> pale...), so a body swung with
 * its kit's: the calls with the script's most common pair (the hero's swing;
 * special moves keep theirs; ties: the larger pair) get the body's. The
 * script is swept as the decomp's tools/objscript.py does (a word whose
 * length or opcode cannot be an instruction is data). */
#define DV_TRAIL_NATIVE (0x08u | 34u << 8 | 6u << 16 | 8u << 24)
static void retrail(uint8_t* sc, uint32_t len, const uint32_t* trail)
{
    static uint32_t calls[1024];
    uint32_t n = len / 4, pc = 0, nc = 0, i, j, best = 0, ma = 0, mb = 0;
    while (pc < n) {
        uint32_t w0 = le32(sc + 4 * pc), ln = w0 & 0xFF, op = (w0 >> 8) & 0xFF;
        if (op > 54 || ln == 0 || pc + ln > n) { pc++; continue; }
        if (w0 == DV_TRAIL_NATIVE && nc < 1024) calls[nc++] = pc;
        pc += ln;
    }
    for (i = 0; i < nc; i++) {
        uint32_t a = le32(sc + 4 * (calls[i] + 3)), b = le32(sc + 4 * (calls[i] + 6)), c = 0;
        for (j = 0; j < nc; j++) c += le32(sc + 4 * (calls[j] + 3)) == a && le32(sc + 4 * (calls[j] + 6)) == b;
        if (c > best || (c == best && (a > ma || (a == ma && b > mb)))) { best = c; ma = a; mb = b; }
    }
    for (i = 0; i < nc; i++) {
        uint8_t* w = sc + 4 * calls[i];
        if (le32(w + 12) != ma || le32(w + 24) != mb) continue;
        put32(w + 12, trail[0]);
        put32(w + 16, trail[1]);
        put32(w + 24, trail[2]);
        put32(w + 28, trail[3]);
    }
}

/* The TIM with every colour of its CLUT and every texel 0: nothing drawn
 * (heroswap.py blank_tim; colour 0 is the PSX's transparent one). */
static void tim_blank(uint8_t* t, uint32_t n)
{
    uint32_t o = 0x10, bn;
    if (n < 0x1C) return;
    if (le32(t + 12) & 8) {                            /* the CLUT block, then the image's */
        bn = le32(t + o);
        if (bn < 12 || o + bn > n) return;
        memset(t + o + 12, 0, bn - 12);
        o += bn;
    }
    if (o + 12 > n) return;
    bn = le32(t + o);
    if (bn < 12 || o + bn > n) return;
    memset(t + o + 12, 0, bn - 12);
}

static int kit_dress(Kit* k, const Kit* d, const Body* b, const uint32_t* trail, const int8_t* voice,
                     int own_moves, int blank_portrait)
{
    static Prog p;
    static Buf ops;
    static uint32_t num[401];
    static uint8_t named[401];
    static const uint8_t end[4] = {0};
    uint32_t i, n = 0, core;
    int j, kitflags = 0;

    kit_free(k);
    if (!d->ready || !b->ready || d->nent > 400) return 0;
    ops.n = 0;
    if (!buf_put(&ops, d->ops.p, d->ops.n) || !buf_put(&ops, end, 4) || !prog_walk(&p, ops.p, ops.n) ||
        p.ops[0].op != 3 || le32(ops.p + 12) != 14)
        return 0;
    for (j = 0; j + 1 < p.nops; j++)
        if (p.ops[j].op != 31 && !buf_put(&k->ops, ops.p + p.ops[j].pos, p.ops[j].size)) goto fail;
    if (!buf_put(&k->ops, end, 4) || !prog_walk(&p, k->ops.p, k->ops.n) || p.nrefs > 512) goto fail;
    k->ops.n -= 4;
    memset(named, 0, sizeof named);
    for (j = 0; j < p.nrefs; j++) {
        uint32_t v = le32(k->ops.p + p.refs[j]);
        if (v < 1 || v > d->nent) goto fail;
        named[v] = 1;
    }
    core = d->nent - d->ntail;
    for (i = 1; i <= d->nent; i++) {
        num[i] = named[i] ? ++n : 0;
        if (!num[i]) continue;
        k->entlen[n - 1] = d->entlen[i - 1];
        if (!(k->ent[n - 1] = (uint8_t*)malloc(d->entlen[i - 1] ? d->entlen[i - 1] : 1))) goto fail;
        memcpy(k->ent[n - 1], d->ent[i - 1], d->entlen[i - 1]);
        k->nent = n;
        if (i > core) k->ntail++;
    }
    for (j = 0; j < p.nrefs; j++) {
        uint32_t pos = p.refs[j];
        put32(k->ops.p + pos, num[le32(k->ops.p + pos)]);
        k->refs[k->nrefs++] = pos;
    }
    /* the body's parts in the hero's nodes */
    for (i = 0; i < 14; i++) {
        uint32_t pe = kit_node_ref(k, i, 0x68), ve = kit_node_ref(k, i, 0x6C);
        const Buf* src[2] = {&b->prims[i], &b->verts[i]};
        uint32_t e[2] = {pe, ve}, q;
        for (q = 0; q < 2; q++) {
            uint8_t* t;
            if (!e[q] || e[q] > k->nent || !(t = (uint8_t*)malloc(src[q]->n ? src[q]->n : 1))) goto fail;
            memcpy(t, src[q]->p, src[q]->n);
            free(k->ent[e[q] - 1]);
            k->ent[e[q] - 1] = t;
            k->entlen[e[q] - 1] = src[q]->n;
        }
    }
    if (!buf_put(&k->vab, d->vab.p, d->vab.n) || !buf_put(&k->page, b->page.p, b->page.n) ||
        !buf_put(&k->portrait, b->portrait.n ? b->portrait.p : d->portrait.p,
                 b->portrait.n ? b->portrait.n : d->portrait.n))
        goto fail;
    if (blank_portrait) tim_blank(k->portrait.p, k->portrait.n);
    k->npage = 1;
    if (own_moves && b->anims[0].n) {                  /* Moves > Clovis (Old): his tired end, slash, shot */
        int sp = special_patch(k, b);
        if (sp < 0) goto fail;
        if (sp) {
            kitflags |= DV_KIT_SPECIAL;
            fprintf(stderr, "%s: a body's tired end on the strong attack (slots 195, 196)%s%s\n", DV_HS_PLUGIN,
                    b->anims[2].n ? ", its slash as the charged attack (slots 192, 193)" : "",
                    b->anims[4].n ? ", its shot on L2 (slots 189..191)" : "");
        }
        if (sp && b->anims[4].n && b->shot.script.n) {  /* the shot's projectile in g_Objects[4], its charge in
                                                         * g_Objects[74], their textures */
            int si = shot_install(k, b);
            if (si < 0) goto fail;
            if (si && shot_texture(k, b)) kitflags |= DV_KIT_SHOT;
            else fprintf(stderr, "%s: no room for the shot's projectile: L2 does nothing\n", DV_HS_PLUGIN);
        }
    }
    /* after the special: its entries are the tail's last; the ops moved, so
     * the program is walked again (the voice below finds op 52 by it) */
    if (!kit_add_welds(k, b) || !buf_put(&k->ops, end, 4) || !prog_walk(&p, k->ops.p, k->ops.n)) goto fail;
    k->ops.n -= 4;
    {
        uint32_t se = le32(k->ops.p + 8);              /* op 3's behaviour script */
        if (trail && se && se <= k->nent) retrail(k->ent[se - 1], k->entlen[se - 1], trail);
    }
    for (j = 0; voice && j < DV_VOICE_N && voice[j] == DV_VOICE_KIT; j++) {}
    if (voice && b->bank.n && j < DV_VOICE_N) {
        /* its cries only on the kept moves, then the body's voice in both
         * copies of the kit's bank */
        static Buf nv;
        uint32_t hb = 0, se = le32(k->ops.p + 8);
        if (!se || se > k->nent || !quiet_cries(k->ent[se - 1], k->entlen[se - 1])) goto fail;
        for (j = 0; j + 1 < p.nops; j++)
            if (p.ops[j].op == 52 && le32(k->ops.p + p.ops[j].pos + 4) == 0 && p.ops[j].nref)
                hb = le32(k->ops.p + p.refs[p.ops[j].ref0]);
        if (!hb || hb > k->nent) goto fail;
        if (kitflags & DV_KIT_SHOT) {
            /* the lite variant (lite_of): the voice without the shot's sound,
             * the block's `sound.play 1, 46` a no-op (heroswap.py shot_lite) */
            uint32_t at = k->entlen[se - 1] / 4 - DV_SHOT_WORDS + DV_SHOT_SE_AT;
            if (le32(k->ent[se - 1] + 4 * at) != kShotBlock[DV_SHOT_SE_AT] ||
                !revoice(&k->lite_vab, k->vab.p, k->vab.n, b->bank.p, b->bank.n, voice, kitflags & ~DV_KIT_SHOT) ||
                !revoice(&k->lite_bank, k->ent[hb - 1], k->entlen[hb - 1], b->bank.p, b->bank.n, voice,
                         kitflags & ~DV_KIT_SHOT) ||
                !buf_put(&k->lite_script, k->ent[se - 1], k->entlen[se - 1]))
                goto fail;
            put32(k->lite_script.p + 4 * at, 0x00002801u);   /* self.rel +0 */
            k->lite_hb = hb;
            k->lite_se = se;
        }
        if (!revoice(&nv, k->vab.p, k->vab.n, b->bank.p, b->bank.n, voice, kitflags)) goto fail;
        k->vab.n = 0;
        if (!buf_put(&k->vab, nv.p, nv.n)) goto fail;
        if (!revoice(&nv, k->ent[hb - 1], k->entlen[hb - 1], b->bank.p, b->bank.n, voice, kitflags)) goto fail;
        free(k->ent[hb - 1]);
        if (!(k->ent[hb - 1] = (uint8_t*)malloc(nv.n))) goto fail;
        memcpy(k->ent[hb - 1], nv.p, nv.n);
        k->entlen[hb - 1] = nv.n;
    }
    k->ready = 1;
    return 1;
fail:
    kit_free(k);
    return 0;
}

/* The bodies' kits, dressed from the kit of option `moves` (the prologue
 * Clovis's when it is "own" or that hero's kit is not read yet: disc 2's
 * heroes once disc 2 has been started), again whenever that or the bodies
 * read change; at every stage load (ensure_disc), so a change of the option
 * applies from the next stage load, like the hero's. */
static void body_kits_refresh(void)
{
    static int built_for = -9, built_n = -1;
    int want = s_moveset >= 0 && s_moveset < BODY_FIRST && s_kits[s_moveset].ready ? s_moveset : -1, b, n = 0;
    const int own = want < 0 && s_moveset == DV_MOVES_OLD, key = own ? DV_MOVES_OLD : want;
    const Kit* d = want >= 0 ? &s_kits[want] : &s_prologue;
    for (b = 0; b < BODY_COUNT; b++) n += s_bodies[b].ready;
    if (!d->ready) n = 0;
    if (key == built_for && n == built_n) return;
    for (b = 0; b < BODY_COUNT; b++) {
        Kit* k = &s_kits[BODY_FIRST + b];
        if (!n || !s_bodies[b].ready || !kit_dress(k, d, &s_bodies[b], kBodies[b].trail, kBodies[b].voice, own,
                                                    kBodies[b].por_file == BODY_POR_BLANK)) {
            kit_free(k);
            if (n && s_bodies[b].ready) fprintf(stderr, "%s: no kit for %s\n", DV_HS_PLUGIN, kHeroNames[BODY_FIRST + b]);
        }
    }
    built_for = key;
    built_n = n;
    s_body_donor = want;
    s_armed.ready = 0;
    if (s_moveset >= 0 && want < 0)
        fprintf(stderr, "%s: %s's moves not read yet (start disc %d once): the prologue Clovis's\n", DV_HS_PLUGIN,
                kHeroNames[s_moveset], kKitSource[s_moveset][0] >= 7 ? 2 : 1);
    fprintf(stderr, "%s: %d bodies wear %s's moves%s\n", DV_HS_PLUGIN, n,
            want >= 0 ? kHeroNames[want] : "the prologue Clovis", own ? " (Clovis (Old): Old Clovis's own in his)" : "");
}

/* --- reloads of the hero's texture ----------------------------------------
 * A pack can upload the stage hero's texture into the hero page again (0/1's
 * event file 81, after a scene that used the page): a chain whose hero-page
 * TIMs are all copies of file 0's gets the kit's, place by place, any left
 * over in the last (tools/heroswap.py replace_page_tims).
 * The other images in the page (2026-11-17) are variants of the stage
 * hero's texture for a story scene's twin of the hero: the enemy-group
 * files 77 / 75 / 77 of 5/19, 5/20, 5/24 upload Phillip's page with a
 * scythe and a dark palette (CLUT row 243) for file 80's copy (object 0),
 * file 77 of 12/29 Anita's with another face and a great sword (rows up to
 * 239, CLUT rows 241..255) for file 80's object 8. Those copies are the
 * scene copies swap_actors gives the chosen hero's parts, so they need the
 * kit's texture too, and the variant would paint the chosen hero (and the
 * twin) with the stage hero's texture: a variant becomes a two-unit TIM
 * that leaves the kit's texture (there since file 0) as it is. */
static int tim_is_orig_page(const uint8_t* t, uint32_t n)
{
    static Tim ot[64];
    int no = tim_chain(s_orig_page.p, s_orig_page.n, ot, 64, NULL), j;
    for (j = 0; j < no; j++)
        if (ot[j].end - ot[j].start == n && !memcmp(s_orig_page.p + ot[j].start, t, n)) return 1;
    return 0;
}

/* The first two image units at VRAM (384, 0) of the kit's page, from the
 * last of its TIMs that starts there (the last upload wins); 0 if none. */
static uint32_t kit_page_first_units(const Kit* k)
{
    static Tim kt[64];
    int nk = tim_chain(k->page.p, k->page.n, kt, 64, NULL), j;
    for (j = nk - 1; j >= 0; j--) {
        uint32_t img = kt[j].start + 0x10;
        if (kt[j].image[0] != 384 || kt[j].image[1] != 0 || kt[j].image[2] < 2) continue;
        if (kt[j].has_clut) img += le32(k->page.p + img);
        if (img + 16 > kt[j].end) continue;
        return le32(k->page.p + img + 12);
    }
    return 0;
}

static int swap_page_reloads(Buf* out, const uint8_t* b, uint32_t len, const Kit* k, int* swapped,
                             int* variants)
{
    static Ct c;
    static Tim t[64], kt[64];
    static const uint8_t* ents[4097];
    static uint32_t lens[4097];
    Buf pool = {0};
    uint32_t offs[64], idx[64], i;
    int nchanged = 0, nk, ok;
    *swapped = 0;
    *variants = 0;
    if (!s_orig_page.n || !ct_parse(&c, b, len)) return 0;
    nk = tim_chain(k->page.p, k->page.n, kt, 64, NULL);
    for (i = 0; i < c.n && nchanged < 64; i++) {
        const uint8_t* e = CT_E(&c, i);
        int nt = tim_chain(e, CT_L(&c, i), t, 64, NULL), j, slots = 0, slot = 0, all = 1, m;
        uint32_t pos = 0, start = pool.n;
        for (j = 0; j < nt; j++)
            if (tim_in_page(&t[j])) {
                slots++;
                all &= tim_is_orig_page(e + t[j].start, t[j].end - t[j].start);
            }
        if (!slots) continue;
        if (!all) *variants += 1;
        for (j = 0; j < nt; j++) {
            if (!tim_in_page(&t[j])) continue;
            buf_put(&pool, e + pos, t[j].start - pos);
            if (!all) {
                /* A variant: the kit's texture is in the page since file 0
                 * and nothing else in these stages uploads there, and the
                 * kit's TIM can be bigger than the variant (Felippe, Anna),
                 * more than the enemy group's buffer holds. A 16-bit TIM of
                 * two units at (384, 0) with the kit's own values keeps the
                 * chain valid and changes nothing. */
                uint8_t tiny[32];
                memcpy(tiny, "TIM_CODE", 8);
                put32(tiny + 8, 0x10u);
                put32(tiny + 12, 2u);
                put32(tiny + 16, 16u);
                put32(tiny + 20, 384u);          /* x 384, y 0 */
                put32(tiny + 24, 2u | (1u << 16)); /* w 2, h 1 */
                put32(tiny + 28, kit_page_first_units(k));
                buf_put(&pool, tiny, sizeof tiny);
            } else {
                for (m = slot; m < nk && (m == slot || slot == slots - 1); m++)
                    buf_put(&pool, k->page.p + kt[m].start, kt[m].end - kt[m].start);
            }
            slot++;
            pos = t[j].end;
        }
        buf_put(&pool, e + pos, CT_L(&c, i) - pos);
        offs[nchanged] = start;
        idx[nchanged++] = i;
        lens[i] = pool.n - start;
        *swapped += slots;
    }
    if (!nchanged) { buf_free(&pool); return 0; }
    for (i = 0; i < c.n; i++) {
        int j, hit = 0;
        for (j = 0; j < nchanged; j++) if (idx[j] == i) { ents[i] = pool.p + offs[j]; hit = 1; }
        if (!hit) { ents[i] = CT_E(&c, i); lens[i] = CT_L(&c, i); }
    }
    ok = ct_build(out, ents, lens, c.n);
    buf_free(&pool);
    return ok;
}

/* --- names in the dialogues -------------------------------------------------
 * Text is u16 glyph codes (decomp docs/FORMATS.md, Text). An event pack's
 * messages (op 62 entries) name the stage's hero in its speaker label
 * ("Kodel:", a message of its own) and in the lines: every whole-word copy
 * of the stage hero's name becomes the chosen hero's. The names come from
 * the game itself, ACTION.BIN's g_HeroNames (0x800C5E14, the Magic menu's,
 * the same glyph codes), read when the stage's pack is installed. */
#define DV_HERO_NAMES 0x800C5E14u

static const uint16_t kNameGlyphs[HERO_COUNT][16];   /* below, with the epilogue */
static const int kNameLen[HERO_COUNT];

/* kNameGlyphs: the nine heroes' rows are the game's table's (checked
 * against ACTION.BIN's g_HeroNameText), read from there no more since the
 * table in RAM can hold a body's name (status_name_sync). */
static int read_hero_name(int hero, uint16_t* out)
{
    if (hero < 0 || hero >= HERO_COUNT) return 0;
    memcpy(out, kNameGlyphs[hero], sizeof kNameGlyphs[hero]);
    return kNameLen[hero];
}

static int glyph_letter(uint16_t w)
{
    int idx = (w & 31) * 21 + ((w >> 5) & 31);
    return w < 0x8000 && idx >= 43 && idx <= 94;
}

static int swap_names(Buf* out, const uint8_t* b, uint32_t len, int* swapped)
{
    static Ct c;
    static Prog p;
    static const uint8_t* ents[4097];
    static uint32_t lens[4097];
    static uint8_t is_msg[4097];
    Buf pool = {0};
    uint32_t offs[4097], i;
    int j, ok;
    *swapped = 0;
    if (!s_name_old_n || !s_name_new_n || !ct_parse(&c, b, len) || !prog_walk(&p, CT_E(&c, 0), CT_L(&c, 0))) return 0;
    memset(is_msg, 0, sizeof is_msg);
    for (j = 0; j < p.nops; j++)
        if (p.ops[j].op == 62) {
            uint32_t r;
            for (r = 0; r < p.ops[j].nref; r++) {
                uint32_t e = le32(CT_E(&c, 0) + p.refs[p.ops[j].ref0 + r]);
                if (e < c.n) is_msg[e] = 1;
            }
        }
    for (i = 0; i < c.n; i++) {
        const uint8_t* e = CT_E(&c, i);
        uint32_t nw = CT_L(&c, i) / 2, w, start = pool.n;
        int hit = 0;
        offs[i] = UINT32_MAX;
        if (!is_msg[i]) continue;
        for (w = 0; w < nw;) {
            uint16_t cur = (uint16_t)(e[2 * w] | e[2 * w + 1] << 8);
            int m = 0, q;
            if (w + (uint32_t)s_name_old_n <= nw && (w == 0 || !glyph_letter((uint16_t)(e[2 * w - 2] | e[2 * w - 1] << 8)))) {
                for (q = 0; q < s_name_old_n; q++)
                    if ((uint16_t)(e[2 * (w + q)] | e[2 * (w + q) + 1] << 8) != s_name_old[q]) break;
                m = q == s_name_old_n && (w + q == nw || !glyph_letter((uint16_t)(e[2 * (w + q)] | e[2 * (w + q) + 1] << 8)));
            }
            if (m) {
                for (q = 0; q < s_name_new_n; q++) { uint8_t t[2] = {(uint8_t)s_name_new[q], (uint8_t)(s_name_new[q] >> 8)}; buf_put(&pool, t, 2); }
                w += (uint32_t)s_name_old_n;
                hit++;
            } else {
                uint8_t t[2] = {(uint8_t)cur, (uint8_t)(cur >> 8)};
                buf_put(&pool, t, 2);
                w++;
            }
        }
        if (!hit) { pool.n = start; continue; }
        if ((pool.n - start) & 3) { uint8_t z[2] = {0, 0}; buf_put(&pool, z, 2); }   /* entries stay 4-aligned */
        offs[i] = start;
        lens[i] = pool.n - start;
        *swapped += hit;
    }
    if (!*swapped) { buf_free(&pool); return 0; }
    for (i = 0; i < c.n; i++) {
        if (offs[i] != UINT32_MAX) ents[i] = pool.p + offs[i];
        else { ents[i] = CT_E(&c, i); lens[i] = CT_L(&c, i); }
    }
    ok = ct_build(out, ents, lens, c.n);
    buf_free(&pool);
    return ok;
}

static int swap_actors(Buf* out, const uint8_t* b, uint32_t len, const Kit* k, int* swapped)
{
    static Ct c;
    static Prog p, kp;
    static const uint8_t* ents[4200];
    static uint32_t lens[4200];
    static uint8_t drop[128];
    Buf e0 = {0}, kops = {0}, ins = {0};
    const uint8_t *src, *kv[14];
    uint32_t i, kn = le32(k->ops.p + 12), part_entry[4097], first_drop = 0, insert_at = 0, n, kl[14];
    int j, nact = 0, ok = 1;

    *swapped = 0;
    if (!ct_parse(&c, b, len) || c.n + 16 > 4200 || !prog_walk(&p, CT_E(&c, 0), CT_L(&c, 0))) return 0;
    src = CT_E(&c, 0);
    for (i = 0; i < c.n; i++) { ents[i] = CT_E(&c, i); lens[i] = CT_L(&c, i); }
    memset(part_entry, 0, sizeof part_entry);        /* prims entry -> node index + 1 */
    memset(drop, 0, sizeof drop);
    kit_verts(dv_area_hero(s_swap_area) >= 0 ? &s_kits[dv_area_hero(s_swap_area)] : NULL, kv, kl);
    for (j = 0; j < p.nops; j++) {
        const Op* o = &p.ops[j];
        uint32_t nodes, m = 0, mk = 0;
        if (o->op != 3) continue;
        nodes = le32(src + o->pos + 12);
        if (nodes < 10 || nodes > 32) continue;
        for (i = 0; i < nodes && i < 14; i++) {
            uint32_t v = le32(src + o->pos + 16 + i * DV_NODE + 0x6C);
            if (v < c.n && s_hero_verts_len[i] == CT_L(&c, v) && fnv64(CT_E(&c, v), CT_L(&c, v)) == s_hero_verts[i]) m++;
            if (v < c.n && kv[i] && kl[i] == CT_L(&c, v) && !memcmp(CT_E(&c, v), kv[i], kl[i])) mk++;
        }
        if (m < 10 && mk < 10) continue;
        /* a copy of the stage's hero (or of the area hero's usual look):
         * its parts become the kit's */
        for (i = 0; i < nodes && i < kn; i++) {
            uint32_t pe = le32(src + o->pos + 16 + i * DV_NODE + 0x68), ve = le32(src + o->pos + 16 + i * DV_NODE + 0x6C);
            uint32_t kpe = kit_node_ref(k, i, 0x68), kve = kit_node_ref(k, i, 0x6C);
            if (pe >= c.n || ve >= c.n || !kpe || !kve || kpe > k->nent || kve > k->nent) { ok = 0; break; }
            ents[pe] = k->ent[kpe - 1]; lens[pe] = k->entlen[kpe - 1];
            ents[ve] = k->ent[kve - 1]; lens[ve] = k->entlen[kve - 1];
            part_entry[pe] = i + 1;
        }
        if (!insert_at) insert_at = o->pos + o->size;
        nact++;
    }
    if (!ok || !nact) return 0;
    /* its weld lists name its old parts: drop them */
    for (j = 0; j < p.nops && j < 128; j++) {
        const Op* o = &p.ops[j];
        uint32_t r;
        if (o->op != 31 || !o->nref) continue;
        for (r = 1; r < o->nref; r++) {
            uint32_t v = le32(src + p.refs[o->ref0 + r]);
            if (v < c.n && part_entry[v]) { drop[j] = 1; break; }
        }
        if (!drop[j]) continue;
        if (!first_drop) first_drop = o->pos;
        r = le32(src + p.refs[o->ref0]);              /* its list, used by nothing else now */
        if (r && r < c.n) lens[r] = 0;
    }
    if (first_drop) insert_at = first_drop;
    /* the kit's weld lists, on the copy's (new) parts: kit part entry -> node -> copy prims entry */
    n = c.n;
    buf_put(&kops, k->ops.p, k->ops.n);
    buf_u32(&kops, 0);
    if (prog_walk(&kp, kops.p, kops.n))
        for (j = 0; j < kp.nops; j++) {
            const Op* o = &kp.ops[j];
            uint32_t r, list, mark = ins.n;
            int all = 1;
            if (o->op != 31 || !o->nref) continue;
            list = le32(kops.p + kp.refs[o->ref0]);
            if (!list || list > k->nent) continue;
            buf_u32(&ins, 31);
            buf_u32(&ins, n);
            buf_u32(&ins, o->nref - 1);
            for (r = 1; r < o->nref; r++) {
                uint32_t ke = le32(kops.p + kp.refs[o->ref0 + r]), node = 0, q, target = 0;
                for (q = 0; q < kn; q++) if (kit_node_ref(k, q, 0x68) == ke) node = q + 1;
                for (q = 1; q < c.n && node; q++) if (part_entry[q] == node) target = q;
                buf_u32(&ins, target);
                all &= target != 0;
            }
            if (!all) { ins.n = mark; continue; }    /* a part the copy lacks: no such list */
            ents[n] = k->ent[list - 1];
            lens[n++] = k->entlen[list - 1];
        }
    buf_free(&kops);
    /* entry 0: the old ops less the dropped lists, the kit's lists at insert_at */
    for (j = 0; j < p.nops; j++) {
        const Op* o = &p.ops[j];
        if (o->pos == insert_at) buf_put(&e0, ins.p, ins.n);
        if (j < 128 && drop[j]) continue;
        buf_put(&e0, src + o->pos, o->size);
    }
    if (insert_at >= CT_L(&c, 0)) buf_put(&e0, ins.p, ins.n);
    buf_put(&e0, src + p.ops[p.nops - 1].pos + 4, CT_L(&c, 0) - (p.ops[p.nops - 1].pos + 4));   /* any tail */
    ents[0] = e0.p;
    lens[0] = e0.n;
    ok = ct_build(out, ents, lens, n);
    buf_free(&e0);
    buf_free(&ins);
    *swapped = nact;
    return ok;
}

/* Bytes free at a pack: up to the next stage buffer (or the heap's end),
 * at least the sectors its own read filled. */
#define DV_LOAD_ROWS   0x800A2B84u   /* g_GameState.row[10], 0x28 bytes each */
#define DV_HEAP_CURSOR 0x800A2B80u
static uint32_t pack_room(uint32_t pack, uint32_t orig_len)
{
    uint32_t end = psx_mod_read_word(DV_HEAP_CURSOR), r, c;
    /* the warp row (6) starts on the enemy groups' memory (row 5) and runs
     * over it, so a pack there ends at the next buffer after rows 5 / 6 */
    int warp = pack == psx_mod_read_word(DV_LOAD_ROWS + 6 * 0x28);
    for (r = 0; r < 10; r++)
        for (c = 0; c < 2; c++) {
            uint32_t b = psx_mod_read_word(DV_LOAD_ROWS + r * 0x28 + c * 4);
            if (warp && (r == 5 || (r == 6 && c == 0))) continue;
            if (b > pack && b < end) end = b;
        }
    if (end < pack + sectors_bytes(orig_len)) end = pack + sectors_bytes(orig_len);
    return end - pack;
}

/* A world map stage's file 0 (program [30 chain, 21 data, 20 text, 71 10 0],
 * decomp src/map/mod2_worldmap.c): its walker and its portrait (the map's
 * Status screen) become the chosen hero's, in place (same sizes). */
static void swap_map_stage(uint32_t pack)
{
    static Prog p;
    static Buf e0, chain;
    static Tim t[64];
    uint32_t n = psx_mod_read_word(pack), a0, a1, ta = 0, tz = 0, ca, ia;
    int j, ok30 = 0, ok21 = 0, ok71 = 0, nt, por = 0, area = (int16_t)psx_mod_read_half(DV_STAGE_AREA);
    const Kit* k;
    if (n < 2 || n > 16 || s_hero == dv_area_hero(area)) return;
    a0 = psx_mod_read_word(pack + 4);
    a1 = psx_mod_read_word(pack + 8);
    if (a1 <= a0 || a1 - a0 > 0x1000) return;
    if (e0.cap < a1 - a0 && !(e0.p = (uint8_t*)realloc(e0.p, e0.cap = a1 - a0))) { e0.cap = 0; return; }
    ram_read(pack + a0, e0.p, a1 - a0);
    if (!prog_walk(&p, e0.p, a1 - a0)) return;
    for (j = 0; j < p.nops; j++) {
        const Op* o = &p.ops[j];
        if (o->op == 30 && o->nref) {
            uint32_t e = le32(e0.p + p.refs[o->ref0]);
            if (e >= n) return;
            ta = psx_mod_read_word(pack + 4 + 4 * e);
            tz = psx_mod_read_word(pack + 8 + 4 * e);
            ok30 = 1;
        }
        ok21 |= o->op == 21;
        ok71 |= o->op == 71 && le32(e0.p + o->pos + 4) == 10;
    }
    if (!ok30 || !ok21 || !ok71 || tz <= ta || tz - ta > 0x100000) return;
    if (chain.cap < tz - ta && !(chain.p = (uint8_t*)realloc(chain.p, chain.cap = tz - ta))) { chain.cap = 0; return; }
    ram_read(pack + ta, chain.p, tz - ta);
    k = &s_kits[s_hero];
    if (s_mapkits[s_hero].ready && sheet_find(chain.p, tz - ta, &ca, &ia))
        mapkit_put(&s_mapkits[s_hero], chain.p, ca, ia);   /* a body's: its game hero's walker */
    else
        ca = 0;
    nt = tim_chain(chain.p, tz - ta, t, 64, NULL);
    for (j = 0; j < nt; j++)
        if (k->ready && tim_is_portrait(&t[j]) && t[j].end - t[j].start == k->portrait.n) {
            memcpy(chain.p + t[j].start, k->portrait.p, k->portrait.n);
            por++;
        }
    if (!ca && !por) return;
    psx_mod_host_write_ram(pack + ta, chain.p, tz - ta);
    fprintf(stderr, "%s: map %d/%d: %s%s for %s\n", DV_HS_PLUGIN, area, (int16_t)psx_mod_read_half(DV_STAGE_STAGE),
            ca ? "walker" : "", por ? (ca ? " and portrait" : "portrait") : "", kHeroNames[s_hero]);
}

/* --- the chapter epilogue ----------------------------------------------------
 * Besides the dialogues (op 62, swap_names), the only texts of either disc
 * that name a hero are the op-20 banks of the epilogue stages (MAP.BIN mode
 * 11, program [30 1, 20 2, 71 11 0]: 1/35, 1/37, 2/29, 3/29, 3/31, 4/27,
 * 5/26, 6/23, 7/30, 8/30, 9/30; decomp src/map/mod2_epilogue.c) and of the
 * character profiles after them (mode 12). The epilogue tells what the
 * chapter's hero did ("... once Clovis rescued Princess Celia ..."), so the
 * area hero's name becomes the chosen hero's, whole words; the lines are
 * centred when drawn. The profiles stay: each is a character's page with its
 * own picture. The text: glyph codes, 0x3000 / 0x1800 spaces, 0x8888 a new
 * line, 0xFCCC + a colour, 0xFFFF the end. ACTION.BIN, where g_HeroNames
 * lives, is not in RAM during MAP.BIN's modes, so the names are kept here
 * (the glyph codes carry each glyph's advance in their top bits). */
static const uint16_t kNameGlyphs[HERO_COUNT][16] = {
    {0x2862, 0x1623, 0x1e83, 0x20c4, 0x15c3, 0x1864},                  /* Clovis */
    {0x2822, 0x1c44, 0x1623, 0x1d43, 0x2263},                          /* Arlen */
    {0x2962, 0x1e83, 0x2123, 0x1d43, 0x1623},                          /* Kodel */
    {0x24c2, 0x1d43, 0x1623, 0x15c3, 0x2004, 0x2004, 0x1d43},          /* Felippe */
    {0x2602, 0x25a3, 0x15c3, 0x1623, 0x1623, 0x15c3, 0x2004},          /* Phillip */
    {0x28e2, 0x1d43, 0x1c44, 0x1e83, 0x2e43, 0x1d43},                  /* Gerome */
    {0x2822, 0x2263, 0x2263, 0x20c3},                                  /* Anna */
    {0x31a2, 0x15c3, 0x25a3, 0x20c3, 0x1d43, 0x1623},                  /* Mihael */
    {0x2822, 0x2263, 0x15c3, 0x1884, 0x20c3},                          /* Anita */
    /* Dragon Valor: the speaker line of 0/1's scene (file 80), 0x1800 a space */
    {0x2882, 0x1c44, 0x20c3, 0x2183, 0x1e83, 0x2263, 0x1800, 0x2823, 0x20c3, 0x1623, 0x1e83, 0x1c44},
    {0x2862, 0x1623, 0x1e83, 0x20c4, 0x15c3, 0x1864},                  /* Old Clovis: Clovis */
    {0x2262, 0x2203, 0x1d43, 0x1623, 0x1d43, 0x1884, 0x1e83, 0x2263},  /* a skeleton: Skeleton (the player, 2026-11-25) */
    {0x2642, 0x20c3, 0x15c3, 0x2e43, 0x1ca4, 0x2263},                  /* Raimun (1/20's speaker lines) */
    {0x2582, 0x1e83, 0x2123, 0x1e83, 0x2263, 0x2524, 0x20c3},          /* Lodonya (2/25) */
    {0x2262, 0x25a3, 0x20c3, 0x1623, 0x2524, 0x20c3},                  /* Shalya (2/4) */
    {0x24c2, 0x20c3, 0x2263, 0x2263, 0x20c3, 0x25a3},                  /* Fannah (3/1) */
    {0x1d42, 0x1d43, 0x20c3, 0x2263, 0x2263, 0x1d43},                  /* Jeanne (4/1) */
    {0x2602, 0x25a3, 0x15c3, 0x1623, 0x1623, 0x15c3, 0x2004},     /* Phillip (Kadum): Phillip */
    {0x31a2, 0x15c3, 0x25a3, 0x20c3, 0x1d43, 0x1623},                  /* Mihael (area 10): Mihael */
    {0x28e2, 0x1d43, 0x1c44, 0x1e83, 0x2e43, 0x1d43},                  /* Gerome (Old): Gerome */
};
static const int kNameLen[HERO_COUNT] = {6, 5, 5, 7, 7, 6, 4, 6, 5, 12, 6, 8, 6, 7, 6, 6, 6, 7, 6, 6};

static void swap_epilogue(uint32_t pack)
{
    static Ct c;
    static Prog p;
    static Buf in, text, out;
    static const uint8_t* ents[64];
    static uint32_t lens[64];
    uint32_t n = psx_mod_read_word(pack), len, e20 = UINT32_MAX, nw, w, i, room;
    int area = (int16_t)psx_mod_read_half(DV_STAGE_AREA), ah = dv_area_hero(area), j, mode11 = 0, hits = 0;
    const uint16_t *on, *nn;
    if (ah < 0 || ah == s_hero || !kNameLen[s_hero] || n < 2 || n > 63) return;
    len = psx_mod_read_word(pack + 4 + 4 * n);
    if (len < 8 || len > 0x100000u || pack + len > DV_RAM_END) return;
    if (in.cap < len && !(in.p = (uint8_t*)realloc(in.p, in.cap = len))) { in.cap = 0; return; }
    ram_read(pack, in.p, len);
    if (!ct_parse(&c, in.p, len) || !prog_walk(&p, CT_E(&c, 0), CT_L(&c, 0))) return;
    for (j = 0; j < p.nops; j++) {
        const Op* o = &p.ops[j];
        mode11 |= o->op == 71 && le32(CT_E(&c, 0) + o->pos + 4) == 11;
        if (o->op == 20 && o->nref) e20 = le32(CT_E(&c, 0) + p.refs[o->ref0]);
    }
    if (!mode11 || e20 >= c.n) return;
    on = kNameGlyphs[ah];
    nn = kNameGlyphs[s_hero];
    text.n = 0;
    nw = CT_L(&c, e20) / 2;
    for (w = 0; w < nw;) {
        const uint8_t* e = CT_E(&c, e20);
        uint16_t cur = (uint16_t)(e[2 * w] | e[2 * w + 1] << 8);
        int m = 0, q;
        if (cur == 0xFCCC && w + 1 < nw) {                  /* a colour and its argument */
            buf_put(&text, e + 2 * w, 4);
            w += 2;
            continue;
        }
        if (cur != 0xFFFF && w + (uint32_t)kNameLen[ah] <= nw &&
            (w == 0 || !glyph_letter((uint16_t)(e[2 * w - 2] | e[2 * w - 1] << 8)))) {
            for (q = 0; q < kNameLen[ah]; q++)
                if ((uint16_t)(e[2 * (w + q)] | e[2 * (w + q) + 1] << 8) != on[q]) break;
            m = q == kNameLen[ah] &&
                (w + q == nw || !glyph_letter((uint16_t)(e[2 * (w + q)] | e[2 * (w + q) + 1] << 8)));
        }
        if (m) {
            for (q = 0; q < kNameLen[s_hero]; q++) {
                uint8_t t2[2] = {(uint8_t)nn[q], (uint8_t)(nn[q] >> 8)};
                buf_put(&text, t2, 2);
            }
            w += (uint32_t)kNameLen[ah];
            hits++;
        } else {
            buf_put(&text, e + 2 * w, 2);
            w++;
        }
    }
    if (!hits) return;
    if (text.n & 3) { uint8_t z[2] = {0xFF, 0xFF}; buf_put(&text, z, 2); }   /* entries stay 4-aligned */
    for (i = 0; i < c.n; i++) { ents[i] = CT_E(&c, i); lens[i] = CT_L(&c, i); }
    ents[e20] = text.p;
    lens[e20] = text.n;
    if (!ct_build(&out, ents, lens, c.n)) return;
    room = pack_room(pack, len);
    if (out.n > room) {
        fprintf(stderr, "%s: epilogue %d/%d left as it is: %u bytes, room %u\n", DV_HS_PLUGIN, area,
                (int16_t)psx_mod_read_half(DV_STAGE_STAGE), out.n, room);
        return;
    }
    psx_mod_host_write_ram(pack, out.p, out.n);
    fprintf(stderr, "%s: epilogue %d/%d: %d name(s) for %s (%u -> %u bytes)\n", DV_HS_PLUGIN, area,
            (int16_t)psx_mod_read_half(DV_STAGE_STAGE), hits, kHeroNames[s_hero], len, out.n);
}

static void dv_hs_pack_install_entry(struct CPUState* cpu, uint32_t address)
{
    uint32_t pack = cpu->gpr[4], n, len;
    const Kit* k;
    static Buf in, out;
    (void)address;
    if (s_enabled && !s_swap && s_hero >= 0 && pack >= 0x80000000u && !(pack & 3u) && pack < DV_RAM_END) {
        swap_map_stage(pack);   /* a world map stage, or nothing */
        swap_epilogue(pack);    /* a chapter epilogue, or nothing */
        return;
    }
    if (!s_enabled || !s_swap || (int16_t)psx_mod_read_half(DV_STAGE_AREA) != s_swap_area ||
        (int16_t)psx_mod_read_half(DV_STAGE_STAGE) != s_swap_stage || pack < 0x80000000u || (pack & 3u))
        return;
    k = swap_kit();
    n = psx_mod_read_word(pack);
    if (n < 1 || n > 4096) return;
    len = psx_mod_read_word(pack + 4 + 4 * n);
    if (len < 8 || len > 0x200000u || pack + len > DV_RAM_END) return;
    if (len > in.cap) {
        uint8_t* q = (uint8_t*)realloc(in.p, len);
        if (!q) return;
        in.p = q;
        in.cap = len;
    }
    ram_read(pack, in.p, len);
    in.n = len;
    if (pack != DV_ACTION_HEAP) {
        /* any other pack: the portrait, and a scene's copy of the stage's hero */
        static Buf mid;
        const uint8_t* cur = in.p;
        uint32_t curn = in.n, room;
        static Buf mid2;
        int portraits = swap_portraits(in.p, in.n, k), names = 0, actors = 0, pages = 0, variants = 0;
        if (swap_names(&mid, cur, curn, &names) && names) { cur = mid.p; curn = mid.n; }
        if (swap_page_reloads(&mid2, cur, curn, k, &pages, &variants) && pages) { cur = mid2.p; curn = mid2.n; }
        if (swap_actors(&out, cur, curn, k, &actors) && actors) { cur = out.p; curn = out.n; }
        if (!portraits && !names && !actors && !pages) return;
        room = pack_room(pack, len);
        if (curn > room) {
            fprintf(stderr, "%s: pack at 0x%08X left as it is but its portraits: %u bytes rebuilt, room %u\n",
                    DV_HS_PLUGIN, pack, curn, room);
            if (portraits) psx_mod_host_write_ram(pack, in.p, in.n);
            return;
        }
        psx_mod_host_write_ram(pack, cur, curn);
        fprintf(stderr, "%s: pack at 0x%08X: %d portrait(s), %d name(s), %d hero texture reload(s) "
                "(%d twin variant(s) neutralised), %d scene copy(ies) of the hero (%u -> %u bytes of %u)\n",
                DV_HS_PLUGIN, pack, portraits, names, pages, variants, actors, len, curn, room);
        return;
    }
    if (n == 3) {                                    /* file 0 */
        if (!merge_file0(&out, in.p, in.n, k)) { fprintf(stderr, "%s: file 0 not rebuilt\n", DV_HS_PLUGIN); return; }
        if (!psx_mod_host_write_ram(pack, out.p, out.n)) return;
        fprintf(stderr, "%s: stage %d/%d file 0 rebuilt (%u bytes)\n", DV_HS_PLUGIN, s_swap_area, s_swap_stage, out.n);
    } else if (n > 100) {                            /* the action pack */
        uint8_t cur;
        note_hero_verts(in.p, in.n);
        s_name_old_n = read_hero_name(dv_area_hero(s_swap_area), s_name_old);
        s_name_new_n = read_hero_name(s_swap_hero, s_name_new);
        if (!s_name_old_n || !s_name_new_n || s_swap_same) s_name_old_n = s_name_new_n = 0;
        if (!merge_pack(&out, in.p, in.n, k)) { fprintf(stderr, "%s: pack not rebuilt\n", DV_HS_PLUGIN); return; }
        if (!psx_mod_host_write_ram(pack, out.p, out.n)) return;
        fprintf(stderr, "%s: stage %d/%d pack rebuilt (%u bytes)\n", DV_HS_PLUGIN, s_swap_area, s_swap_stage, out.n);
        (void)cur;
        hold_hero_index(game_hero(s_swap_hero));
    }
}

static void dv_hs_activate(void)
{
    s_enabled = 1;
    s_swap = 0;
    read_options();
    ensure_disc();
    fprintf(stderr, "%s: play as %s\n", DV_HS_PLUGIN, s_hero >= 0 ? kHeroNames[s_hero] : "each stage's hero");
}

static int dv_hs_option_changed(const char* option_id, const char* value)
{
    (void)option_id;
    (void)value;
    read_options();
    fprintf(stderr, "%s: play as %s (from the next stage load)\n", DV_HS_PLUGIN,
            s_hero >= 0 ? kHeroNames[s_hero] : "each stage's hero");
    return 1;
}

/* --- restart the stage from the menu ----------------------------------------
 * The in-game menu's Play as row sets this after a live change of hero: the
 * running stage is reloaded from its start, the way a stage exit or the
 * CONTINUE prompt does it (g_GameFlow mode 17 / sub-mode 0 and
 * g_GameState.stagePhase = 1; the loader's phase 1 tears the stage down),
 * with no GAME OVER, no Val and no HP change. Done by the VBlank callback
 * only in plain play: mode 8 / sub-mode 7 (decomp docs/SUBSYSTEMS.md), the
 * game's pause off, no event script running, no load phase or load slot
 * busy; a request waits for that and is dropped when a stage loads anyway. */
#define DV_MODE          0x8008634Cu   /* g_GameFlow.mode, +1 subMode */
#define DV_PAUSE_STATE   0x8007D826u   /* g_PauseState */
#define DV_EVENT_RUNNING 0x8009F9F8u   /* g_EventVm.running */
#define DV_AREA_PHASE    0x800A2D14u   /* g_GameState.areaPhase */
#define DV_STAGE_PHASE   0x800A2D18u   /* g_GameState.stagePhase */
volatile int dv_heroswap_restart_request = 0;
/* A save state loaded in an action stage was made with another hero or
 * weapon than the chosen ones: set here, taken (cleared) by the in-game menu,
 * which makes the save's choice the current one. The texts: what the save
 * holds ("Clovis with Azos") and the option values to write (hero "stage" /
 * "clovis".., empty to keep it; weapon "hero" or a weapon id). */
volatile int dv_heroswap_mismatch = 0;
char dv_heroswap_mismatch_saved[64], dv_heroswap_adopt_hero[16], dv_heroswap_adopt_weapon[16];
/* Set by the in-game menu's registration: it shows the mismatch itself. */
volatile int dv_menu_present = 0;

/* --- save states ------------------------------------------------------------
 * A save state brings back the RAM of its moment, the stage's packs as they
 * were installed then: a stage played as another hero (rebuilt when it
 * loaded) or with its own. The swap state above belongs to the session's
 * last stage load, so after a load it is read again from RAM at the next
 * VBlank: the hero in g_Hero.index says whether the stage in RAM was rebuilt.
 * If it was, the stage's other packs (scenes, dialogues, texture reloads)
 * must keep following that hero, and they need the stage hero's own
 * portrait, hero page and vertex entries. Those come from the area hero's
 * kit: the stage's own files would mean reading DATA.CDR, which the mod API
 * only does whole (over 4 s on the emulation thread: the runtime's
 * starvation watchdog stopped the game), and the kit is what the portrait
 * and scene-copy matches already fall back on (12/29's Anita, 5/20's
 * Phillip). A state taken with a hero other than the one chosen now plays
 * on as it was (a stage cannot be rebuilt in the middle); a notice says the
 * choice applies from the next stage load. */
void host_osd_push(const char* msg, int duration_ms);   /* runtime host_osd.h */

static int originals_from_kit(int ah)
{
    const Kit* k = ah >= 0 ? &s_kits[ah] : NULL;
    const uint8_t* v[14];
    uint32_t l[14], i;
    if (!k || !k->ready || !k->portrait.n || !k->page.n) return 0;
    s_orig_portrait.n = 0;
    s_orig_page.n = 0;
    buf_put(&s_orig_portrait, k->portrait.p, k->portrait.n);
    buf_put(&s_orig_page, k->page.p, k->page.n);
    kit_verts(k, v, l);
    for (i = 0; i < 14; i++) {
        s_hero_verts_len[i] = v[i] ? l[i] : 0;
        if (v[i]) s_hero_verts[i] = fnv64(v[i], l[i]);
    }
    return 1;
}

/* The weapon the hero object holds in RAM: the hero whose kit's node-2
 * vertex entry is byte for byte what g_Objects[0].nodes[2].verts points at
 * (an armed stage holds the weapon model's entry unchanged): -1 for hero
 * `h`'s own (or none recognised), else the weapon model. */
#define DV_HERO_OBJECT   0x8008A4E0u   /* g_Objects[0] */
#define DV_OBJ_NODES     0x80u         /* Object.nodes */
static int ram_is(uint32_t vp, const uint8_t* b, uint32_t n)
{
    static uint8_t ram[8192];
    if (!n || n > sizeof ram || vp + n > DV_RAM_END) return 0;
    ram_read(vp, ram, n);
    return !memcmp(ram, b, n);
}
static int weapon_in_ram(int h)
{
    uint32_t nodes = psx_mod_read_word(DV_HERO_OBJECT + DV_OBJ_NODES), vp, e;
    int w;
    if (nodes < 0x80000000u || nodes >= DV_RAM_END) return -1;
    vp = psx_mod_read_word(nodes + DV_WEAPON_NODE * DV_NODE + 0x6C);
    if (vp < 0x80000000u || vp >= DV_RAM_END) return -1;
    if (s_kits[h].ready && (e = kit_node_ref(&s_kits[h], DV_WEAPON_NODE, 0x6C)) && e <= s_kits[h].nent &&
        ram_is(vp, s_kits[h].ent[e - 1], s_kits[h].entlen[e - 1]))
        return -1;
    for (w = 0; w < WEAPON_COUNT; w++)
        if (s_wkits[w].ready && ram_is(vp, s_wkits[w].verts.p, s_wkits[w].verts.n)) return w;
    return -1;
}

/* A body's stage holds its moves' hero's g_Hero.index: the body is told by
 * the hero object's chest (node 1), byte for byte its kit's vertex entry
 * (its own, whatever kit it wears); -1 if none. */
static int body_in_ram(void)
{
    uint32_t nodes = psx_mod_read_word(DV_HERO_OBJECT + DV_OBJ_NODES), vp, e;
    int h;
    if (nodes < 0x80000000u || nodes >= DV_RAM_END) return -1;
    vp = psx_mod_read_word(nodes + 1 * DV_NODE + 0x6C);
    if (vp < 0x80000000u || vp >= DV_RAM_END) return -1;
    for (h = BODY_FIRST; h < LOOK_FIRST; h++) {
        const Kit* k = &s_kits[h];
        if (k->ready && (e = kit_node_ref(k, 1, 0x6C)) && e <= k->nent && ram_is(vp, k->ent[e - 1], k->entlen[e - 1]))
            return h;
    }
    return -1;
}

/* A look whose hero's index g_Hero.index holds (hi), told by the first
 * node whose vertex entry differs from the hero's kit, byte for byte in
 * RAM; -1 if none. In area 12 only when the look is the choice: there the
 * game's own Gerome wears it and its index turns Anita's mid-area. */
static int look_in_ram(int hi, int area)
{
    uint32_t nodes = psx_mod_read_word(DV_HERO_OBJECT + DV_OBJ_NODES), vp, e, be;
    int v, i;
    if (nodes < 0x80000000u || nodes >= DV_RAM_END) return -1;
    for (v = LOOK_FIRST; v < HERO_COUNT; v++) {
        const Kit *k = &s_kits[v], *b = &s_kits[kLookOf[v - LOOK_FIRST]];
        if (kLookOf[v - LOOK_FIRST] != hi || !k->ready || !b->ready || (area == 12 && s_hero != v)) continue;
        for (i = 0; i < 14; i++) {
            e = kit_node_ref(k, (uint32_t)i, 0x6C);
            be = kit_node_ref(b, (uint32_t)i, 0x6C);
            if (!e || e > k->nent || !be || be > b->nent) break;
            if (k->entlen[e - 1] == b->entlen[be - 1] && !memcmp(k->ent[e - 1], b->ent[be - 1], k->entlen[e - 1]))
                continue;
            vp = psx_mod_read_word(nodes + (uint32_t)i * DV_NODE + 0x6C);
            if (vp >= 0x80000000u && vp < DV_RAM_END && ram_is(vp, k->ent[e - 1], k->entlen[e - 1])) return v;
            break;
        }
    }
    return -1;
}

static void resync_after_load(void)
{
    int area = (int16_t)psx_mod_read_half(DV_STAGE_AREA), stage = (int16_t)psx_mod_read_half(DV_STAGE_STAGE);
    int h = psx_mod_read_byte(DV_HERO_INDEX), ah = dv_area_hero(area), want, w;
    char msg[160];
    s_resync = 0;
    s_swap = 0;
    s_saved_hero = s_written_hero = -1;
    if (!s_enabled || psx_mod_read_byte(DV_MODE) != 8 || ah < 0 || h >= HERO_COUNT || !stage_find(area, stage))
        return;   /* not in an action stage: the next stage load decides */
    const int h_ram = h;                       /* a body's game index (its moves' hero) */
    {
        int bh = body_in_ram();
        if (bh >= 0) h = bh;
        else if ((bh = look_in_ram(h, area)) >= 0) h = bh;
    }
    w = weapon_in_ram(h);
    if (w >= 0 && weapon_is_own(h, w)) w = -1;
    if ((h != area_look(area) || w >= 0) && s_kits[h].ready) {
        if (!originals_from_kit(ah)) {
            fprintf(stderr, "%s: save state %d/%d as %s: no %s kit; its scenes keep %s\n",
                    DV_HS_PLUGIN, area, stage, kHeroNames[h], kHeroNames[ah], kHeroNames[ah]);
        } else {
            s_swap = 1;
            s_swap_area = area;
            s_swap_stage = stage;
            s_swap_hero = h;
            s_swap_same = h == area_look(area);
            s_armed.ready = 0;
            s_swap_armed = w >= 0 && arm_kit(h, w) != NULL;
            s_swap_lite = 0;                    /* only the next stage load's files would differ */
            s_name_old_n = read_hero_name(ah, s_name_old);
            s_name_new_n = read_hero_name(h, s_name_new);
            if (!s_name_old_n || !s_name_new_n || s_swap_same) s_name_old_n = s_name_new_n = 0;
            if (!s_swap_same) {
                s_saved_hero = ah;  /* the game's own, given back at a stage without a swap */
                s_written_hero = is_body(h) ? h_ram : game_hero(h);
            }
            fprintf(stderr, "%s: save state %d/%d played as %s%s%s: its scenes follow\n", DV_HS_PLUGIN, area, stage,
                    kHeroNames[h], s_swap_armed ? " with weapon " : "", s_swap_armed ? kWeapons[w].id : "");
        }
    }
    want = s_hero >= 0 ? s_hero : area_look(area);
    msg[0] = 0;
    if (h != want) {
        snprintf(msg, sizeof msg, "Save made as %s: %s plays from the next stage", kHeroNames[h], kHeroNames[want]);
    } else {
        int ww = s_weapon >= 0 && !weapon_is_own(h, s_weapon) ? s_weapon : -1;   /* the weapon chosen now */
        if (ww < 0 && is_body(h)) ww = kBodies[h - BODY_FIRST].weapon;            /* a body's own default */
        if (w != ww)
            snprintf(msg, sizeof msg, "Save made with %s: %s from the next stage",
                     w >= 0 ? kWeapons[w].name : "the hero's own weapon", ww >= 0 ? kWeapons[ww].name : "the own one");
    }
    if (msg[0]) {
        /* The save's hero and weapon become the choice (the player, 2026-11-18:
         * rather than being asked each time; at first the menu offered a
         * restart with the old choice): the in-game menu
         * (dragonvalor_menu.cpp) writes them to the options, from the main
         * thread, and says so. Its own area hero is "each stage's own".
         * Without a menu, an OSD line says what happens instead. */
        int i;
        snprintf(dv_heroswap_mismatch_saved, sizeof dv_heroswap_mismatch_saved, "%s%s%s", kHeroNames[h],
                 w >= 0 ? " with " : "", w >= 0 ? kWeapons[w].name : "");
        dv_heroswap_adopt_hero[0] = 0;
        if (h != want) {
            if (h == area_look(area)) snprintf(dv_heroswap_adopt_hero, sizeof dv_heroswap_adopt_hero, "stage");
            else
                snprintf(dv_heroswap_adopt_hero, sizeof dv_heroswap_adopt_hero, "%s", kHeroValues[h]);
        }
        snprintf(dv_heroswap_adopt_weapon, sizeof dv_heroswap_adopt_weapon, "%s", w >= 0 ? kWeapons[w].id : "hero");
        dv_heroswap_mismatch = 1;
        if (!dv_menu_present) host_osd_push(msg, 6000);
        fprintf(stderr, "%s: %s (the save's choice is adopted: hero '%s', weapon '%s')\n", DV_HS_PLUGIN, msg,
                dv_heroswap_adopt_hero[0] ? dv_heroswap_adopt_hero : "unchanged", dv_heroswap_adopt_weapon);
    }
}

static void dv_hs_savestate_loaded(void)
{
    s_swap = 0;          /* until the next VBlank reads the loaded RAM */
    s_resync = 1;
}

/* --- the Status screen's name ----------------------------------------------
 * The Status screen (ACTION.BIN's magic menu, decomp mod1_magic_menu.c)
 * draws g_HeroNames[g_Hero.index]: a body plays its moves' hero's part
 * there, so it said "Clovis" (the player, 2026-11-24: "with Raimun it says
 * Clovis"). While a body's stage is played the table names the body:
 * g_HeroNameText (0x800BBF04, 0x80 bytes: the nine names, each ended by
 * 0x8000 and padded to a word) is laid out again with the body's name
 * first, under its game index, the other names after it (one that no longer
 * fits is made empty: only the played index is read in an action stage);
 * with any other hero the game's own layout comes back. Written only over a
 * table (the nine pointers inside the text block, each name ended inside
 * it): another module, MAP.BIN, has other data there. A body with no name
 * would keep its moves' hero's (the skeleton had none until 2026-11-25: the
 * player, "Skeleton"; its glyphs are the font's, decomp docs/FORMATS.md). */
#define DV_HERO_NAME_TEXT 0x800BBF04u
#define DV_HERO_NAME_HW   64u
static void name_table(int gi, int look, uint16_t* blk, uint32_t* ptr)
{
    static const uint8_t koff[9] = {0, 0x10, 0x1C, 0x28, 0x38, 0x48, 0x58, 0x64, 0x74};
    uint32_t pos = 0, i, q, end;
    memset(blk, 0, 2 * DV_HERO_NAME_HW);
    if (gi < 0) {
        for (i = 0; i < 9; i++) {
            ptr[i] = DV_HERO_NAME_TEXT + koff[i];
            for (q = 0; q < (uint32_t)kNameLen[i]; q++) blk[koff[i] / 2 + q] = kNameGlyphs[i][q];
            blk[koff[i] / 2 + q] = 0x8000;
        }
        return;
    }
    for (q = 0; q < (uint32_t)kNameLen[look]; q++) blk[pos++] = kNameGlyphs[look][q];
    end = pos;
    blk[pos++] = 0x8000;
    ptr[gi] = DV_HERO_NAME_TEXT;
    for (i = 0; i < 9; i++) {
        if ((int)i == gi) continue;
        if (pos + (uint32_t)kNameLen[i] + 1 > DV_HERO_NAME_HW) {
            ptr[i] = DV_HERO_NAME_TEXT + 2 * end;
            continue;
        }
        ptr[i] = DV_HERO_NAME_TEXT + 2 * pos;
        for (q = 0; q < (uint32_t)kNameLen[i]; q++) blk[pos++] = kNameGlyphs[i][q];
        blk[pos++] = 0x8000;
    }
}

static void status_name_sync(void)
{
    static uint16_t want[DV_HERO_NAME_HW];
    static uint32_t wptr[9];
    uint32_t p[9], i, q;
    int look = s_enabled && s_swap && is_body(s_swap_hero) && kNameLen[s_swap_hero] > 0 ? s_swap_hero : -1, same = 1;
    for (i = 0; i < 9; i++) p[i] = psx_mod_read_word(DV_HERO_NAMES + 4 * i);
    name_table(look >= 0 ? game_hero(look) : -1, look, want, wptr);
    if (!memcmp(p, wptr, sizeof p)) {
        for (i = 0; i < DV_HERO_NAME_HW && same; i++) same = psx_mod_read_half(DV_HERO_NAME_TEXT + 2 * i) == want[i];
        if (same) return;
    }
    for (i = 0; i < 9; i++) {                          /* a hero-name table? */
        if (p[i] < DV_HERO_NAME_TEXT || p[i] >= DV_HERO_NAME_TEXT + 2 * DV_HERO_NAME_HW || (p[i] & 1u)) return;
        for (q = p[i]; q < DV_HERO_NAME_TEXT + 2 * DV_HERO_NAME_HW && psx_mod_read_half(q) != 0x8000; q += 2) {}
        if (q >= DV_HERO_NAME_TEXT + 2 * DV_HERO_NAME_HW) return;
    }
    for (i = 0; i < DV_HERO_NAME_HW; i++) psx_mod_write_half(DV_HERO_NAME_TEXT + 2 * i, want[i]);
    for (i = 0; i < 9; i++) psx_mod_write_word(DV_HERO_NAMES + 4 * i, wptr[i]);
    fprintf(stderr, "%s: the Status screen names %s\n", DV_HS_PLUGIN, look >= 0 ? kHeroNames[look] : "the game's hero");
}

static void dv_hs_vblank(void)
{
    uint32_t r, c;
    if (s_resync) resync_after_load();
    status_name_sync();
    if (!dv_heroswap_restart_request) return;
    if (!s_enabled) { dv_heroswap_restart_request = 0; return; }
    if (psx_mod_read_byte(DV_MODE) != 8 || psx_mod_read_byte(DV_MODE + 1) != 7 || psx_mod_read_byte(DV_PAUSE_STATE) ||
        psx_mod_read_word(DV_EVENT_RUNNING) || psx_mod_read_word(DV_AREA_PHASE) || psx_mod_read_word(DV_STAGE_PHASE))
        return;
    for (r = 0; r < 10; r++)
        for (c = 0; c < 2; c++)
            if (psx_mod_read_byte(DV_LOAD_ROWS + r * 0x28 + 0x10 + c)) return;
    psx_mod_write_byte(DV_MODE, 17);
    psx_mod_write_byte(DV_MODE + 1, 0);
    psx_mod_write_word(DV_STAGE_PHASE, 1);
    dv_heroswap_restart_request = 0;
    fprintf(stderr, "%s: stage %d/%d restarts as %s\n", DV_HS_PLUGIN, (int16_t)psx_mod_read_half(DV_STAGE_AREA),
            (int16_t)psx_mod_read_half(DV_STAGE_STAGE), s_hero >= 0 ? kHeroNames[s_hero] : "its own hero");
}

PSX_MOD_CONSTRUCTOR(dv_register_heroswap)
{
    int ok = psx_mod_register_activation_plugin(DV_HS_PLUGIN, dv_hs_activate)
          && psx_mod_register_option_changed_plugin(DV_HS_PLUGIN, dv_hs_option_changed)
          && psx_mod_register_vblank_plugin(DV_HS_PLUGIN, dv_hs_vblank)
          && psx_mod_register_savestate_plugin(DV_HS_PLUGIN, dv_hs_savestate_loaded)
          && psx_mod_register_function_entry_plugin(DV_HS_PLUGIN, DV_STAGE_BUFFERS_ALLOC,
                                                    dv_hs_buffers_entry)
          && psx_mod_register_function_entry_plugin(DV_HS_PLUGIN, DV_PACK_INSTALL,
                                                    dv_hs_pack_install_entry);
    if (!ok) fprintf(stderr, "%s: plugin failed to register\n", DV_HS_PLUGIN);
}
