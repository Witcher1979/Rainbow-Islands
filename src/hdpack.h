#ifndef RI_HDPACK_H
#define RI_HDPACK_H
/* HD art replacement ("texture pack"): the game, its simulation and its collision run unchanged; only the
   picture changes. Every graphic the game draws is identified by a hash of its original pixels and the
   colours it is shown in. If the pack folder holds a picture for that hash, the renderer draws that picture
   (at any resolution) in its place; otherwise the original pixels are drawn as before. So the art can be
   replaced one tile or sprite at a time.

   Kinds of graphic (first letter of the file name):
     t  background tile: one 8x8 cell of the playfield background store (the level's tile grid)
     s  sprite / object frame drawn by the blitter (the whole source graphic, unshifted, with its mask)
     o  object drawn by the CPU (a connected group of pixels), at its exact shape
     c  screen cell: one 8x8 cell of the picture outside the playfield (score bar, titles, menus)
   File name: <kind>_<16 hex digits>.png, optionally followed by anything (e.g. t_0123456789abcdef_brick.png).
   Size: any multiple (or any size at all) of the original; it is scaled to fill the original's area at 4x.
   Transparency: alpha 0 shows what is behind (for s / o / c); partial alpha blends.
   palettes.txt: the game's full-brightness playfield palettes (written by the dumper; copy it into the pack)
   so pictures keep their identity while the game fades in and out. */
#include <stdint.h>
#include <stddef.h>

typedef struct { int w, h; uint8_t *rgba; } HdImg;

extern int HD_PACK;                 /* 1 = draw replacement art where available (4x renderer only) */
extern long HD_HITS, HD_MISSES;     /* lookups this session that found / did not find art */

int  hd_open(const char *dir);      /* pack folder; returns number of pictures found (0 = none / missing) */
void hd_close(void);
const HdImg *hd_find(char kind, uint64_t key);   /* NULL = no replacement */

/* hashing */
uint64_t hd_hash(const void *data, size_t n, uint64_t seed);
uint64_t hd_mix(uint64_t datahash, const uint8_t pal[16][3]);   /* graphic data hash + the colours it uses */

/* dumping originals for artists: each new graphic once, as <kind>_<hash>.png at 1x (RGBA), plus index.csv */
int  hd_dump_open(const char *dir);
void hd_dump(char kind, uint64_t key, int w, int h, const uint8_t *rgba, int frame);   /* call after hd_dump_known() == 0 */
int  hd_dumping(void);
int  hd_dump_known(char kind, uint64_t key);       /* 1 = already dumped (marks it as dumped otherwise) */
void hd_dump_context(char kind, uint64_t key, int w, int h, const uint8_t *rgba);   /* context/ picture (no index) */
void hd_dump_palette(const uint8_t pal[16][3]);    /* adds a full-brightness playfield palette to palettes.txt */
int  hd_pack_palettes(uint8_t (**pals)[16][3]);   /* palettes.txt of the pack (and of the dump folder) */
void hd_palette_file(const char *path);            /* palettes learned while playing: read now, added to later */
void hd_learned_palette(const uint8_t pal[16][3]);
void hd_dump_close(void);
extern int HD_DUMP_ISLAND;           /* written into index.csv */

/* Automatic art (HD_AUTO): where the pack has no picture, the game makes one itself from the original -
   a smooth-outline 4x upscale (rounded, anti-aliased edges, original colours) - and keeps it in memory.
   rgba: the original with `border` pixels of its surroundings (cw x ch). */
extern int HD_AUTO;
extern long HD_AUTO_BUDGET, HD_AUTO_MADE, HD_AUTO_KIND[4];   /* KIND: t s o c */   /* budget: work allowed this frame; made: pictures made so far */
const HdImg *hd_auto_find(char kind, uint64_t key, int *known);   /* known = 1: made before (NULL = not needed) */
const HdImg *hd_auto_make(char kind, uint64_t key, const uint8_t *rgba, int cw, int ch, int border);
void hd_auto_clear(void);

/* raw deflate (as in ZIP files) */
uint8_t *ri_inflate(const uint8_t *in, size_t n, size_t *outn);

/* PNG (8-bit; grey, RGB, palette incl. 1/2/4-bit, grey+alpha, RGBA) */
uint8_t *png_read_rgba(const char *path, int *w, int *h);
int png_write_rgba(const char *path, int w, int h, const uint8_t *rgba);
#endif
