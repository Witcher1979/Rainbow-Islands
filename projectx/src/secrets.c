/* Secrets tracker: which of the seven diamond colours have been collected.
   Read from the game's own bottom panel (no changes to the game): each collected diamond is shown there
   in a white-framed box. The colour is taken from the box position (slots 16 pixels apart, red first),
   checked against the colours inside the box. Per island, the colours ever collected are remembered
   in ri_secrets.txt. The overlay draws its own simple diamond shapes. */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "secrets.h"
#include "menu.h"
#include "platform.h"

#define PANEL_TOP 196            /* top row of the white frame */
#define SLOT0_X 104              /* left edge of the red slot's frame; slot i at SLOT0_X + 16 * i */
static const uint8_t COLS[7][3] = {{235,50,50},{245,145,30},{245,225,40},{60,200,70},{40,190,235},{70,80,220},{170,70,210}};
static const char *NAMES[7] = {"RED", "ORANGE", "YELLOW", "GREEN", "BLUE", "INDIGO", "VIOLET"};

static int now_mask = -1;        /* colours shown in the panel right now (-1 = no panel visible) */
static int island_mask[10];      /* colours ever collected per island (remembered) */
static int cur_island = -1;
static int dirty;

static int is_white(const uint8_t *p) { return p[0] > 220 && p[1] > 220 && p[2] > 220; }
static int hue_slot(int r, int g, int b) {      /* nearest of the seven colours by hue, or -1 */
    int mx = r > g ? (r > b ? r : b) : (g > b ? g : b), mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
    if (mx - mn < 40) return -1;
    double h;
    if (mx == r) h = 60.0 * (g - b) / (mx - mn); else if (mx == g) h = 120 + 60.0 * (b - r) / (mx - mn); else h = 240 + 60.0 * (r - g) / (mx - mn);
    if (h < 0) h += 360;
    if (h < 15 || h >= 330) return 0;
    if (h < 40) return 1;
    if (h < 75) return 2;
    if (h < 160) return 3;
    if (h < 215) return 4;
    if (h < 255) return 5;
    return 6;
}

/* find white-framed boxes in the panel; returns the colour mask, or -1 if this is not a game screen */
static int scan(const uint8_t *rgb) {
    int mask = 0, found = 0;
    for (int x0 = 0; x0 + 14 < 320; x0++) {
        const uint8_t *l = rgb + ((size_t)(PANEL_TOP + 4) * 320) * 3;
        if (!is_white(l + x0 * 3) || !is_white(l + (x0 + 14) * 3)) continue;
        int top = 1, bot = 1;
        for (int x = x0 + 2; x <= x0 + 12; x++) {
            top &= is_white(rgb + ((size_t)PANEL_TOP * 320 + x) * 3);
            bot &= is_white(rgb + ((size_t)(PANEL_TOP + 14) * 320 + x) * 3);
        }
        if (!top || !bot) continue;
        /* the diamond inside: vote by hue */
        int votes[7] = {0};
        for (int y = PANEL_TOP + 2; y <= PANEL_TOP + 12; y++) for (int x = x0 + 2; x <= x0 + 12; x++) {
            const uint8_t *p = rgb + ((size_t)y * 320 + x) * 3; int k = hue_slot(p[0], p[1], p[2]); if (k >= 0) votes[k]++;
        }
        int by_hue = -1, best = 0; for (int k = 0; k < 7; k++) if (votes[k] > best) { best = votes[k]; by_hue = k; }
        int d = x0 - SLOT0_X, by_pos = (d >= -2 && d <= 16 * 6 + 2 && ((d + 2) % 16) <= 4) ? (d + 2) / 16 : -1;
        int k = by_pos >= 0 ? by_pos : by_hue;
        if (k >= 0) { mask |= 1 << k; found = 1; }
        x0 += 14;
    }
    (void)found;
    return mask;
}

static void load(const char *path) {
    FILE *f = ri_fopen(path, "r"); if (!f) return;
    int i, m; while (fscanf(f, "island %d %d\n", &i, &m) == 2) if (i >= 0 && i < 10) island_mask[i] = m & 127;
    fclose(f);
}
void secrets_init(const char *path) { memset(island_mask, 0, sizeof island_mask); load(path); }
void secrets_save(const char *path) {
    if (!dirty) return;
    FILE *f = ri_fopen(path, "w"); if (!f) return;
    for (int i = 0; i < 10; i++) fprintf(f, "island %d %d\n", i, island_mask[i]);
    fclose(f); dirty = 0;
}

/* call once per game frame with the 1x picture and the current island (-1 = unknown) */
void secrets_update(const uint8_t *rgb, int island) {
    /* the panel only counts on a game screen: the frame row above the panel is the playfield edge */
    int m = scan(rgb);
    now_mask = m; cur_island = island;
    if (island >= 0 && island < 10 && (island_mask[island] | m) != island_mask[island]) { island_mask[island] |= m; dirty = 1; }
}

/* ---- overlay ---- */
static void put(uint8_t *buf, int bw, int bh, int x, int y, const uint8_t *c, int a) {   /* a: 0..256 alpha */
    if (x < 0 || y < 0 || x >= bw || y >= bh) return;
    uint8_t *o = buf + ((size_t)y * bw + x) * 3;
    for (int i = 0; i < 3; i++) o[i] = (uint8_t)((o[i] * (256 - a) + c[i] * a) >> 8);
}
static void diamond(uint8_t *buf, int bw, int bh, int cx, int cy, int r, const uint8_t *c, int filled) {
    static const uint8_t edge[3] = {235, 235, 245}, hl[3] = {255, 255, 255};
    for (int y = -r; y <= r; y++) for (int x = -r; x <= r; x++) {
        int d = (x < 0 ? -x : x) + (y < 0 ? -y : y);
        if (d > r) continue;
        if (d >= r - 1 + (r < 6 ? 1 : 0) - (r >= 6)) { put(buf, bw, bh, cx + x, cy + y, filled ? edge : c, filled ? 220 : 200); continue; }
        if (!filled) continue;
        uint8_t s[3]; int f = y < 0 ? 290 : 220;       /* top half lighter: a simple facet */
        for (int i = 0; i < 3; i++) { int v = c[i] * f / 256; s[i] = (uint8_t)(v > 255 ? 255 : v); }
        put(buf, bw, bh, cx + x, cy + y, s, 256);
        if (y == -r / 2 && x == -r / 3) put(buf, bw, bh, cx + x, cy + y, hl, 256);
    }
}
void secrets_draw(uint8_t *buf, int bw, int bh, int S) {
    int W = 150 * S, H = 116 * S, X0 = bw - W - 4 * S, Y0 = 4 * S;
    for (int y = Y0; y < Y0 + H; y++) for (int x = X0; x < X0 + W; x++) { uint8_t *o = buf + ((size_t)y * bw + x) * 3; o[0] = (uint8_t)(o[0] / 4 + 6); o[1] = (uint8_t)(o[1] / 4 + 8); o[2] = (uint8_t)(o[2] / 4 + 24); }
    font_draw(buf, bw, bh, X0 + 6 * S, Y0 + 5 * S, "SECRETS  (F2)", 255, 255, 170, S);
    char t[64];
    if (cur_island >= 0) snprintf(t, sizeof t, "ISLAND %d - THIS ROUND", cur_island + 1); else snprintf(t, sizeof t, "NOT IN A ROUND");
    font_draw(buf, bw, bh, X0 + 6 * S, Y0 + 17 * S, t, 190, 200, 230, S);
    for (int k = 0; k < 7; k++) {
        int have = now_mask > 0 && (now_mask >> k & 1);
        diamond(buf, bw, bh, X0 + (14 + k * 20) * S, Y0 + 36 * S, 7 * S, COLS[k], have);
    }
    font_draw(buf, bw, bh, X0 + 6 * S, Y0 + 50 * S, "COLLECTED PER ISLAND", 190, 200, 230, S);
    for (int i = 0; i < 10; i++) {
        int row = i % 5, col = i / 5, x = X0 + (6 + col * 72) * S, y = Y0 + (62 + row * 10) * S;
        snprintf(t, sizeof t, "%2d", i + 1);
        int done = island_mask[i] == 127;
        font_draw(buf, bw, bh, x, y, t, done ? 255 : 160, done ? 230 : 170, done ? 120 : 190, S);
        for (int k = 0; k < 7; k++) diamond(buf, bw, bh, x + (16 + k * 7) * S, y + 3 * S, 3 * S, COLS[k], island_mask[i] >> k & 1);
    }
    (void)NAMES;
}
int secrets_island_mask(int island) { return island >= 0 && island < 10 ? island_mask[island] : 0; }
int secrets_now_mask(void) { return now_mask; }
