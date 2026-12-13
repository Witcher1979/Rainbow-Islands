/* Settings file and a small original 5x7 pixel font for the launcher menu. */
#include "menu.h"
#include "platform.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

const int FPS_CHOICES[FPS_COUNT] = {50, 60, 100, 120, 140, 144, 0};

void settings_default(Settings *s) {
    memset(s, 0, sizeof *s);
    s->fullscreen = 0; s->res_w = 0; s->res_h = 0; s->aspect = 0; s->smooth = 0;
    s->jump_button = 0; s->sound = 1; s->lives = 0; s->widescreen = 0; s->runahead = 1;
    s->fps = FPS_COUNT - 1; s->motion = 2;          /* match monitor + interpolation */
    s->hdart = 1;                                   /* HD art on */
}

void settings_load(Settings *s, const char *path) {
    FILE *f = ri_fopen(path, "r");
    if (!f) return;
    char k[64]; int v, version = 1;
    while (fscanf(f, " %63[^=]=%d", k, &v) == 2) {
        if (!strcmp(k, "version")) version = v;
        if (!strcmp(k, "fullscreen")) s->fullscreen = v != 0;
        else if (!strcmp(k, "res_w")) s->res_w = v;
        else if (!strcmp(k, "res_h")) s->res_h = v;
        else if (!strcmp(k, "aspect")) s->aspect = (v >= 0 && v <= 2) ? v : 0;
        else if (!strcmp(k, "shader")) s->shader = (v >= 0 && v <= 3) ? v : 0;
        else if (!strcmp(k, "runahead")) s->runahead = v != 0;
        else if (!strcmp(k, "hdart")) s->hdart = v != 0;
        else if (!strcmp(k, "music")) s->music = v != 0;
        else if (!strcmp(k, "widescreen")) s->widescreen = (v >= 0 && v <= 3) ? v : 0;
        else if (!strcmp(k, "smooth")) s->smooth = (v >= 0 && v <= 4) ? v : 0;
        else if (!strcmp(k, "jump_button")) s->jump_button = v != 0;
        else if (!strcmp(k, "sound")) s->sound = v != 0;
        else if (!strcmp(k, "lives")) s->lives = v != 0;
        else if (!strcmp(k, "fps")) s->fps = (v >= 0 && v < FPS_COUNT) ? v : 0;
        else if (!strcmp(k, "motion")) s->motion = (v >= 0 && v <= 2) ? v : 2;
    }
    fclose(f);
    if (version < 2) s->fps = FPS_COUNT - 1;                       /* earlier files had a 50 Hz default */
    if (version < 3 && s->motion == 1) s->motion = 2;               /* blend was the best option before interpolation */
}

void settings_save(const Settings *s, const char *path) {
    FILE *f = ri_fopen(path, "w");
    if (!f) return;
    fprintf(f, "version=3\nfullscreen=%d\nres_w=%d\nres_h=%d\naspect=%d\nsmooth=%d\njump_button=%d\nsound=%d\nlives=%d\nfps=%d\nmotion=%d\nwidescreen=%d\nrunahead=%d\nshader=%d\nhdart=%d\nmusic=%d\n",
            s->fullscreen, s->res_w, s->res_h, s->aspect, s->smooth, s->jump_button, s->sound, s->lives, s->fps, s->motion, s->widescreen, s->runahead, s->shader, s->hdart, s->music);
    fclose(f);
}

/* ---- font: 5 columns x 7 rows per glyph, '#' = pixel ---- */
typedef struct { char c; const char *rows[7]; } Glyph;
static const Glyph FONT[] = {
    {'A', {".###.", "#...#", "#...#", "#####", "#...#", "#...#", "#...#"}},
    {'B', {"####.", "#...#", "#...#", "####.", "#...#", "#...#", "####."}},
    {'C', {".###.", "#...#", "#....", "#....", "#....", "#...#", ".###."}},
    {'D', {"###..", "#..#.", "#...#", "#...#", "#...#", "#..#.", "###.."}},
    {'E', {"#####", "#....", "#....", "####.", "#....", "#....", "#####"}},
    {'F', {"#####", "#....", "#....", "####.", "#....", "#....", "#...."}},
    {'G', {".###.", "#...#", "#....", "#.###", "#...#", "#...#", ".####"}},
    {'H', {"#...#", "#...#", "#...#", "#####", "#...#", "#...#", "#...#"}},
    {'I', {".###.", "..#..", "..#..", "..#..", "..#..", "..#..", ".###."}},
    {'J', {"..###", "...#.", "...#.", "...#.", "...#.", "#..#.", ".##.."}},
    {'K', {"#...#", "#..#.", "#.#..", "##...", "#.#..", "#..#.", "#...#"}},
    {'L', {"#....", "#....", "#....", "#....", "#....", "#....", "#####"}},
    {'M', {"#...#", "##.##", "#.#.#", "#.#.#", "#...#", "#...#", "#...#"}},
    {'N', {"#...#", "#...#", "##..#", "#.#.#", "#..##", "#...#", "#...#"}},
    {'O', {".###.", "#...#", "#...#", "#...#", "#...#", "#...#", ".###."}},
    {'P', {"####.", "#...#", "#...#", "####.", "#....", "#....", "#...."}},
    {'Q', {".###.", "#...#", "#...#", "#...#", "#.#.#", "#..#.", ".##.#"}},
    {'R', {"####.", "#...#", "#...#", "####.", "#.#..", "#..#.", "#...#"}},
    {'S', {".####", "#....", "#....", ".###.", "....#", "....#", "####."}},
    {'T', {"#####", "..#..", "..#..", "..#..", "..#..", "..#..", "..#.."}},
    {'U', {"#...#", "#...#", "#...#", "#...#", "#...#", "#...#", ".###."}},
    {'V', {"#...#", "#...#", "#...#", "#...#", "#...#", ".#.#.", "..#.."}},
    {'W', {"#...#", "#...#", "#...#", "#.#.#", "#.#.#", "#.#.#", ".#.#."}},
    {'X', {"#...#", "#...#", ".#.#.", "..#..", ".#.#.", "#...#", "#...#"}},
    {'Y', {"#...#", "#...#", ".#.#.", "..#..", "..#..", "..#..", "..#.."}},
    {'Z', {"#####", "....#", "...#.", "..#..", ".#...", "#....", "#####"}},
    {'0', {".###.", "#...#", "#..##", "#.#.#", "##..#", "#...#", ".###."}},
    {'1', {"..#..", ".##..", "..#..", "..#..", "..#..", "..#..", ".###."}},
    {'2', {".###.", "#...#", "....#", "...#.", "..#..", ".#...", "#####"}},
    {'3', {"####.", "....#", "....#", ".###.", "....#", "....#", "####."}},
    {'4', {"...#.", "..##.", ".#.#.", "#..#.", "#####", "...#.", "...#."}},
    {'5', {"#####", "#....", "####.", "....#", "....#", "#...#", ".###."}},
    {'6', {".###.", "#....", "#....", "####.", "#...#", "#...#", ".###."}},
    {'7', {"#####", "....#", "...#.", "..#..", ".#...", ".#...", ".#..."}},
    {'8', {".###.", "#...#", "#...#", ".###.", "#...#", "#...#", ".###."}},
    {'9', {".###.", "#...#", "#...#", ".####", "....#", "....#", ".###."}},
    {':', {".....", "..#..", "..#..", ".....", "..#..", "..#..", "....."}},
    {'.', {".....", ".....", ".....", ".....", ".....", "..#..", "..#.."}},
    {',', {".....", ".....", ".....", ".....", "..#..", "..#..", ".#..."}},
    {'-', {".....", ".....", ".....", "#####", ".....", ".....", "....."}},
    {'+', {".....", "..#..", "..#..", "#####", "..#..", "..#..", "....."}},
    {'/', {"....#", "....#", "...#.", "..#..", ".#...", "#....", "#...."}},
    {'(', {"...#.", "..#..", ".#...", ".#...", ".#...", "..#..", "...#."}},
    {')', {".#...", "..#..", "...#.", "...#.", "...#.", "..#..", ".#..."}},
    {'<', {"...#.", "..#..", ".#...", "#....", ".#...", "..#..", "...#."}},
    {'>', {".#...", "..#..", "...#.", "....#", "...#.", "..#..", ".#..."}},
    {'!', {"..#..", "..#..", "..#..", "..#..", "..#..", ".....", "..#.."}},
    {'=', {".....", ".....", "#####", ".....", "#####", ".....", "....."}},
    {'_', {".....", ".....", ".....", ".....", ".....", ".....", "#####"}},
    {'\'', {"..#..", "..#..", ".#...", ".....", ".....", ".....", "....."}},
};

static const Glyph *glyph(char c) {
    if (c >= 'a' && c <= 'z') c = (char)(c - 32);
    for (size_t i = 0; i < sizeof FONT / sizeof FONT[0]; i++) if (FONT[i].c == c) return &FONT[i];
    return NULL;
}

int font_width(const char *t, int scale) { return (int)strlen(t) * 6 * scale - scale; }

void font_draw(uint8_t *rgb, int bw, int bh, int x, int y, const char *t, uint8_t r, uint8_t g, uint8_t b, int scale) {
    for (; *t; t++, x += 6 * scale) {
        const Glyph *gl = glyph(*t);
        if (!gl) continue;
        for (int row = 0; row < 7; row++)
            for (int col = 0; col < 5; col++) {
                if (gl->rows[row][col] != '#') continue;
                for (int sy = 0; sy < scale; sy++)
                    for (int sx = 0; sx < scale; sx++) {
                        int px = x + col * scale + sx, py = y + row * scale + sy;
                        if (px < 0 || py < 0 || px >= bw || py >= bh) continue;
                        uint8_t *o = rgb + (py * bw + px) * 3; o[0] = r; o[1] = g; o[2] = b;
                    }
            }
    }
}
