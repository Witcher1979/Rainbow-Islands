/* HD art replacement pack: lookup by hash, PNG reading/writing, dumping originals (see hdpack.h). */
#include "hdpack.h"
#include "platform.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int HD_PACK;
long HD_HITS, HD_MISSES;
int HD_DUMP_ISLAND = -1;

/* ---------------- hashing ---------------- */
uint64_t hd_hash(const void *data, size_t n, uint64_t seed) {        /* FNV-1a 64 */
    const uint8_t *p = (const uint8_t *)data; uint64_t h = 0xcbf29ce484222325ull ^ seed;
    for (size_t i = 0; i < n; i++) { h ^= p[i]; h *= 0x100000001b3ull; }
    return h;
}
uint64_t hd_mix(uint64_t datahash, const uint8_t pal[16][3]) {
    uint64_t h = hd_hash(pal, 48, datahash);
    h ^= h >> 31; h *= 0x7fb5d329728ea185ull; h ^= h >> 27;       /* finalise */
    return h ? h : 1;
}

/* ---------------- key table: (kind, key) -> picture ---------------- */
typedef struct { uint64_t key; char kind; uint8_t state; HdImg *img; } Ent;   /* state: 1 file present, 2 loaded, 3 failed */
static Ent *tab; static size_t tcap, tn;
static char pack_dir[1024];

static uint64_t kk(char kind, uint64_t key) { return key * 31u + (uint8_t)kind; }
static Ent *slot(char kind, uint64_t key, int add) {
    if (!tcap) { if (!add) return NULL; tcap = 1024; tab = calloc(tcap, sizeof(Ent)); }
    if (add && (tn + 1) * 2 > tcap) {                         /* grow */
        Ent *old = tab; size_t oc = tcap; tcap *= 2; tab = calloc(tcap, sizeof(Ent)); tn = 0;
        for (size_t i = 0; i < oc; i++) if (old[i].kind) { Ent *e = slot(old[i].kind, old[i].key, 1); *e = old[i]; }
        free(old);
    }
    size_t i = (size_t)(kk(kind, key) * 0x9e3779b97f4a7c15ull >> 20) & (tcap - 1);
    for (;;) {
        Ent *e = &tab[i];
        if (!e->kind) { if (!add) return NULL; e->kind = kind; e->key = key; tn++; return e; }
        if (e->kind == kind && e->key == key) return e;
        i = (i + 1) & (tcap - 1);
    }
}

static int parse_name(const char *n, char *kind, uint64_t *key) {
    if (!n[0] || n[1] != '_' || !strchr("tsoc", n[0])) return 0;
    uint64_t v = 0;
    for (int i = 0; i < 16; i++) {
        char c = n[2 + i]; int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (d < 0) return 0;
        v = v << 4 | (uint64_t)d;
    }
    const char *dot = strrchr(n, '.');
    if (!dot || (strcmp(dot, ".png") && strcmp(dot, ".PNG"))) return 0;
    *kind = n[0]; *key = v; return 1;
}
typedef struct { int n; } ListCtx;
static char **names; static size_t nnames, cnames;     /* file names, by table index of their entry */
static void on_name(const char *name, void *ctx) {
    char kind; uint64_t key;
    if (!parse_name(name, &kind, &key)) return;
    Ent *e = slot(kind, key, 1);
    if (e->state == 1) return;                             /* two files for one graphic: the first one wins */
    e->state = 1;
    if (nnames == cnames) { cnames = cnames ? cnames * 2 : 256; names = realloc(names, sizeof(char *) * cnames); }
    names[nnames] = malloc(strlen(name) + 1); strcpy(names[nnames], name);
    e->img = (HdImg *)(uintptr_t)(nnames + 1);             /* until loaded: the name's number */
    nnames++;
    ((ListCtx *)ctx)->n++;
}

static uint8_t (*ppal)[16][3]; static int nppal;
static void read_palette_file(const char *p) {
    FILE *f = ri_fopen(p, "r"); if (!f) return;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        uint8_t pl[16][3]; int n = 0; char *q = line;
        while (n < 16) {
            unsigned v; int used;
            if (sscanf(q, " %6x%n", &v, &used) != 1) break;
            pl[n][0] = (uint8_t)(v >> 16); pl[n][1] = (uint8_t)(v >> 8); pl[n][2] = (uint8_t)v; n++; q += used;
        }
        if (n != 16) continue;
        int dup = 0; for (int i = 0; i < nppal && !dup; i++) dup = !memcmp(ppal[i], pl, 48);
        if (dup) continue;
        ppal = realloc(ppal, sizeof *ppal * (size_t)(nppal + 1)); memcpy(ppal[nppal++], pl, 48);
    }
    fclose(f);
}
static void read_palettes(const char *dir) { char p[1100]; snprintf(p, sizeof p, "%s/palettes.txt", dir); read_palette_file(p); }
int hd_pack_palettes(uint8_t (**pals)[16][3]) { *pals = ppal; return nppal; }
static char learned_file[1100];
void hd_palette_file(const char *path) { snprintf(learned_file, sizeof learned_file, "%s", path); read_palette_file(path); }
void hd_learned_palette(const uint8_t pal[16][3]) {
    if (!learned_file[0]) return;
    FILE *f = ri_fopen(learned_file, "a"); if (!f) return;
    for (int c = 0; c < 16; c++) fprintf(f, "%s%02x%02x%02x", c ? " " : "", pal[c][0], pal[c][1], pal[c][2]);
    fprintf(f, "\n"); fclose(f);
}

int hd_open(const char *dir) {
    hd_close();
    snprintf(pack_dir, sizeof pack_dir, "%s", dir);
    read_palettes(dir);
    ListCtx c = {0};
    if (ri_list_dir(dir, on_name, &c) < 0) return 0;
    return c.n;
}
void hd_close(void) {
    for (size_t i = 0; i < tcap; i++) if (tab[i].state == 2) { free(tab[i].img->rgba); free(tab[i].img); }
    free(tab); tab = NULL; tcap = tn = 0;
    for (size_t i = 0; i < nnames; i++) free(names[i]);
    free(names); names = NULL; nnames = cnames = 0;
    HD_HITS = HD_MISSES = 0;
}

const HdImg *hd_find(char kind, uint64_t key) {
    Ent *e = slot(kind, key, 0);
    if (!e || e->state == 0 || e->state == 3) { HD_MISSES++; return NULL; }
    if (e->state == 1) {                                    /* first use: load the picture */
        size_t ni = (size_t)(uintptr_t)e->img - 1;
        char p[2100]; snprintf(p, sizeof p, "%s/%s", pack_dir, names[ni]);
        int w, h; uint8_t *px = png_read_rgba(p, &w, &h);
        e = slot(kind, key, 0);
        if (!px) { e->state = 3; e->img = NULL; fprintf(stderr, "HD pack: could not read %s\n", p); HD_MISSES++; return NULL; }
        HdImg *im = malloc(sizeof *im); im->w = w; im->h = h; im->rgba = px;
        e->img = im; e->state = 2;
    }
    HD_HITS++;
    return e->img;
}

/* ---------------- dumping ---------------- */
static char dump_dir[1024]; static FILE *dump_idx;
static Ent *dtab; static size_t dcap, dn;              /* keys already dumped */
static int dump_seen(char kind, uint64_t key) {
    if ((dn + 1) * 2 > dcap) {
        Ent *old = dtab; size_t oc = dcap; dcap = dcap ? dcap * 2 : 4096; dtab = calloc(dcap, sizeof(Ent)); dn = 0;
        for (size_t i = 0; i < oc; i++) if (old[i].kind) dump_seen(old[i].kind, old[i].key);
        free(old);
    }
    size_t i = (size_t)(kk(kind, key) * 0x9e3779b97f4a7c15ull >> 20) & (dcap - 1);
    for (;;) {
        Ent *e = &dtab[i];
        if (!e->kind) { e->kind = kind; e->key = key; dn++; return 0; }
        if (e->kind == kind && e->key == key) return 1;
        i = (i + 1) & (dcap - 1);
    }
}
int hd_dump_open(const char *dir) {
    snprintf(dump_dir, sizeof dump_dir, "%s", dir);
    ri_mkdir(dir);
    char p[1100]; snprintf(p, sizeof p, "%s/index.csv", dir);
    int fresh = !ri_exists(p);
    dump_idx = ri_fopen(p, "a");
    if (!dump_idx) return 0;
    if (fresh) fprintf(dump_idx, "file,kind,width,height,first_frame,island\n");
    read_palettes(dir);                                    /* palettes from an earlier dump */
    return 1;
}
static void on_dumped(const char *name, void *ctx) {
    (void)ctx; char kind; uint64_t key;
    if (parse_name(name, &kind, &key)) dump_seen(kind, key);
}
int hd_dumping(void) { return dump_idx != NULL; }
void hd_dump_palette(const uint8_t pal[16][3]) {
    char p[1100]; snprintf(p, sizeof p, "%s/palettes.txt", dump_dir);
    FILE *f = ri_fopen(p, "a"); if (!f) return;
    for (int c = 0; c < 16; c++) fprintf(f, "%s%02x%02x%02x", c ? " " : "", pal[c][0], pal[c][1], pal[c][2]);
    fprintf(f, "\n"); fclose(f);
}
int hd_dump_known(char kind, uint64_t key) {
    static int listed;
    if (!dump_idx) return 1;
    if (!listed) { listed = 1; ri_list_dir(dump_dir, on_dumped, NULL); }   /* skip what an earlier run dumped */
    return dump_seen(kind, key);
}
void hd_dump(char kind, uint64_t key, int w, int h, const uint8_t *rgba, int frame) {
    if (!dump_idx) return;
    char name[64], p[1200];
    snprintf(name, sizeof name, "%c_%016llx.png", kind, (unsigned long long)key);
    snprintf(p, sizeof p, "%s/%s", dump_dir, name);
    png_write_rgba(p, w, h, rgba);
    fprintf(dump_idx, "%s,%c,%d,%d,%d,%d\n", name, kind, w, h, frame, HD_DUMP_ISLAND);
}
void hd_dump_context(char kind, uint64_t key, int w, int h, const uint8_t *rgba) {
    if (!dump_idx) return;
    char p[1200]; snprintf(p, sizeof p, "%s/context", dump_dir); ri_mkdir(p);
    snprintf(p, sizeof p, "%s/context/%c_%016llx.png", dump_dir, kind, (unsigned long long)key);
    png_write_rgba(p, w, h, rgba);
}
void hd_dump_close(void) { if (dump_idx) fclose(dump_idx); dump_idx = NULL; }

/* ---------------- PNG ---------------- */
static uint32_t crc_tab[256];
static uint32_t crc32(uint32_t c, const uint8_t *p, size_t n) {
    if (!crc_tab[1]) for (uint32_t i = 0; i < 256; i++) { uint32_t v = i; for (int k = 0; k < 8; k++) v = v & 1 ? 0xedb88320u ^ (v >> 1) : v >> 1; crc_tab[i] = v; }
    c = ~c; for (size_t i = 0; i < n; i++) c = crc_tab[(c ^ p[i]) & 255] ^ (c >> 8);
    return ~c;
}
static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

/* inflate (RFC 1951) */
typedef struct { const uint8_t *in; size_t n, pos; uint32_t bit, nbit; uint8_t *out; size_t on, ocap; int err; } Inf;
static int getbit(Inf *s, int k) {
    while (s->nbit < (uint32_t)k) { if (s->pos >= s->n) { s->err = 1; return 0; } s->bit |= (uint32_t)s->in[s->pos++] << s->nbit; s->nbit += 8; }
    int v = (int)(s->bit & ((1u << k) - 1)); s->bit >>= k; s->nbit -= (uint32_t)k; return v;
}
typedef struct { uint16_t cnt[16], sym[320]; } Huff;
static void huff_build(Huff *h, const uint8_t *len, int n) {
    uint16_t off[16]; memset(h->cnt, 0, sizeof h->cnt);
    for (int i = 0; i < n; i++) h->cnt[len[i]]++;
    h->cnt[0] = 0; off[1] = 0;
    for (int i = 1; i < 15; i++) off[i + 1] = (uint16_t)(off[i] + h->cnt[i]);
    for (int i = 0; i < n; i++) if (len[i]) h->sym[off[len[i]]++] = (uint16_t)i;
}
static int huff_dec(Inf *s, const Huff *h) {
    int code = 0, first = 0, idx = 0;
    for (int l = 1; l < 16; l++) {
        code |= getbit(s, 1); if (s->err) return -1;
        int c = h->cnt[l];
        if (code - c < first) return h->sym[idx + (code - first)];
        idx += c; first += c; first <<= 1; code <<= 1;
    }
    s->err = 1; return -1;
}
static void outb(Inf *s, uint8_t b) {
    if (s->on == s->ocap) { s->ocap = s->ocap ? s->ocap * 2 : 65536; s->out = realloc(s->out, s->ocap); }
    s->out[s->on++] = b;
}
static const uint16_t LBASE[29] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
static const uint8_t LEXT[29] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
static const uint16_t DBASE[30] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
static const uint8_t DEXT[30] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};
static int inflate_block(Inf *s, const Huff *lt, const Huff *dt) {
    for (;;) {
        int sym = huff_dec(s, lt); if (sym < 0) return -1;
        if (sym < 256) outb(s, (uint8_t)sym);
        else if (sym == 256) return 0;
        else {
            sym -= 257; if (sym >= 29) return -1;
            int len = LBASE[sym] + getbit(s, LEXT[sym]);
            int ds = huff_dec(s, dt); if (ds < 0 || ds >= 30) return -1;
            size_t dist = (size_t)DBASE[ds] + (size_t)getbit(s, DEXT[ds]);
            if (s->err || dist > s->on) return -1;
            for (int i = 0; i < len; i++) outb(s, s->out[s->on - dist]);
        }
    }
}
static uint8_t *inflate_raw(const uint8_t *in, size_t n, size_t *outn) {
    Inf s; memset(&s, 0, sizeof s); s.in = in; s.n = n;
    int last;
    do {
        last = getbit(&s, 1); int type = getbit(&s, 2);
        if (s.err) break;
        if (type == 0) {
            s.bit = 0; s.nbit = 0;
            if (s.pos + 4 > s.n) { s.err = 1; break; }
            unsigned len = s.in[s.pos] | s.in[s.pos + 1] << 8; s.pos += 4;
            if (s.pos + len > s.n) { s.err = 1; break; }
            for (unsigned i = 0; i < len; i++) outb(&s, s.in[s.pos + i]);
            s.pos += len;
        } else if (type == 1) {
            static Huff lt, dt; static int built;
            if (!built) {
                uint8_t l[288]; int i = 0;
                for (; i < 144; i++) l[i] = 8;
                for (; i < 256; i++) l[i] = 9;
                for (; i < 280; i++) l[i] = 7;
                for (; i < 288; i++) l[i] = 8;
                huff_build(&lt, l, 288); for (i = 0; i < 30; i++) l[i] = 5; huff_build(&dt, l, 30); built = 1;
            }
            if (inflate_block(&s, &lt, &dt)) s.err = 1;
        } else if (type == 2) {
            int hl = getbit(&s, 5) + 257, hd = getbit(&s, 5) + 1, hc = getbit(&s, 4) + 4;
            static const uint8_t ord[19] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
            uint8_t cl[19] = {0}, l[320] = {0}; Huff ch, lt, dt;
            for (int i = 0; i < hc; i++) cl[ord[i]] = (uint8_t)getbit(&s, 3);
            huff_build(&ch, cl, 19);
            for (int i = 0; i < hl + hd && !s.err;) {
                int sym = huff_dec(&s, &ch); if (sym < 0) { s.err = 1; break; }
                if (sym < 16) l[i++] = (uint8_t)sym;
                else {
                    int rep, v = 0;
                    if (sym == 16) { if (!i) { s.err = 1; break; } v = l[i - 1]; rep = 3 + getbit(&s, 2); }
                    else if (sym == 17) rep = 3 + getbit(&s, 3); else rep = 11 + getbit(&s, 7);
                    if (i + rep > hl + hd) { s.err = 1; break; }
                    while (rep--) l[i++] = (uint8_t)v;
                }
            }
            if (s.err) break;
            huff_build(&lt, l, hl); huff_build(&dt, l + hl, hd);
            if (inflate_block(&s, &lt, &dt)) s.err = 1;
        } else s.err = 1;
    } while (!last && !s.err);
    if (s.err) { free(s.out); return NULL; }
    *outn = s.on; return s.out;
}

static uint8_t *inflate_zlib(const uint8_t *in, size_t n, size_t *outn) {
    if (n < 2 || (in[0] & 15) != 8 || ((in[0] << 8) | in[1]) % 31) return NULL;
    return inflate_raw(in + 2, n - 2, outn);
}
uint8_t *ri_inflate(const uint8_t *in, size_t n, size_t *outn) { return inflate_raw(in, n, outn); }

uint8_t *png_read_rgba(const char *path, int *pw, int *ph) {
    FILE *f = ri_fopen(path, "rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); long fl = ftell(f); fseek(f, 0, SEEK_SET);
    if (fl < 45 || fl > (64L << 20)) { fclose(f); return NULL; }
    uint8_t *buf = malloc((size_t)fl);
    if (fread(buf, 1, (size_t)fl, f) != (size_t)fl) { fclose(f); free(buf); return NULL; }
    fclose(f);
    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    uint8_t *z = NULL, *res = NULL, *raw = NULL; size_t zn = 0;
    int w = 0, h = 0, depth = 0, ctype = -1, inter = 0, npal = 0, ntrns = 0;
    uint8_t pal[256][4]; for (int i = 0; i < 256; i++) { pal[i][0] = pal[i][1] = pal[i][2] = 0; pal[i][3] = 255; }
    int trns_grey = -1; int trns_rgb[3] = {-1, -1, -1};
    if (memcmp(buf, sig, 8)) goto done;
    for (size_t p = 8; p + 12 <= (size_t)fl;) {
        uint32_t len = get32(buf + p); const uint8_t *type = buf + p + 4, *d = buf + p + 8;
        if (p + 12 + len > (size_t)fl) goto done;
        if (!memcmp(type, "IHDR", 4) && len >= 13) {
            w = (int)get32(d); h = (int)get32(d + 4); depth = d[8]; ctype = d[9]; inter = d[12];
        } else if (!memcmp(type, "PLTE", 4)) {
            npal = (int)(len / 3); if (npal > 256) npal = 256;
            for (int i = 0; i < npal; i++) { pal[i][0] = d[3 * i]; pal[i][1] = d[3 * i + 1]; pal[i][2] = d[3 * i + 2]; }
        } else if (!memcmp(type, "tRNS", 4)) {
            if (ctype == 3) { ntrns = (int)(len > 256 ? 256 : len); for (int i = 0; i < ntrns; i++) pal[i][3] = d[i]; }
            else if (ctype == 0 && len >= 2) trns_grey = d[0] << 8 | d[1];
            else if (ctype == 2 && len >= 6) for (int k = 0; k < 3; k++) trns_rgb[k] = d[2 * k] << 8 | d[2 * k + 1];
        } else if (!memcmp(type, "IDAT", 4)) {
            z = realloc(z, zn + len); memcpy(z + zn, d, len); zn += len;
        } else if (!memcmp(type, "IEND", 4)) break;
        p += 12 + len;
    }
    if (w <= 0 || h <= 0 || w > 16384 || h > 16384 || inter || !z) goto done;
    int ch = ctype == 0 ? 1 : ctype == 2 ? 3 : ctype == 3 ? 1 : ctype == 4 ? 2 : ctype == 6 ? 4 : 0;
    if (!ch) goto done;
    if (depth == 16 && ctype != 3) {} else if (depth != 8 && !(depth < 8 && (ctype == 0 || ctype == 3))) goto done;
    int bpp = (ch * depth + 7) / 8; size_t stride = ((size_t)w * (size_t)ch * (size_t)depth + 7) / 8;
    size_t rn; raw = inflate_zlib(z, zn, &rn);
    if (!raw || rn < (stride + 1) * (size_t)h) goto done;
    /* unfilter in place */
    uint8_t *prev = NULL;
    for (int y = 0; y < h; y++) {
        uint8_t *row = raw + (size_t)y * (stride + 1), ft = row[0], *r = row + 1;
        for (size_t i = 0; i < stride; i++) {
            int a = i >= (size_t)bpp ? r[i - bpp] : 0, b = prev ? prev[i] : 0, c = prev && i >= (size_t)bpp ? prev[i - bpp] : 0, v;
            switch (ft) {
            case 0: v = 0; break; case 1: v = a; break; case 2: v = b; break; case 3: v = (a + b) >> 1; break;
            case 4: { int pp = a + b - c, pa = abs(pp - a), pb = abs(pp - b), pc = abs(pp - c); v = pa <= pb && pa <= pc ? a : pb <= pc ? b : c; } break;
            default: goto done;
            }
            r[i] = (uint8_t)(r[i] + v);
        }
        prev = r;
    }
    res = malloc((size_t)w * (size_t)h * 4);
    for (int y = 0; y < h; y++) {
        const uint8_t *r = raw + (size_t)y * (stride + 1) + 1; uint8_t *o = res + (size_t)y * (size_t)w * 4;
        for (int x = 0; x < w; x++, o += 4) {
            int s16 = depth == 16;
            #define S(k) (s16 ? r[((size_t)x * ch + (k)) * 2] : r[(size_t)x * ch + (k)])
            #define S16(k) (s16 ? (r[((size_t)x * ch + (k)) * 2] << 8 | r[((size_t)x * ch + (k)) * 2 + 1]) : r[(size_t)x * ch + (k)])
            if (depth < 8) {
                int per = 8 / depth, v = (r[x / per] >> ((per - 1 - x % per) * depth)) & ((1 << depth) - 1);
                if (ctype == 3) memcpy(o, pal[v], 4);
                else { int g = v * 255 / ((1 << depth) - 1); o[0] = o[1] = o[2] = (uint8_t)g; o[3] = v == trns_grey ? 0 : 255; }
                continue;
            }
            switch (ctype) {
            case 0: o[0] = o[1] = o[2] = S(0); o[3] = S16(0) == trns_grey ? 0 : 255; break;
            case 2: o[0] = S(0); o[1] = S(1); o[2] = S(2);
                    o[3] = (S16(0) == trns_rgb[0] && S16(1) == trns_rgb[1] && S16(2) == trns_rgb[2]) ? 0 : 255; break;
            case 3: memcpy(o, pal[r[x]], 4); break;
            case 4: o[0] = o[1] = o[2] = S(0); o[3] = S(1); break;
            case 6: o[0] = S(0); o[1] = S(1); o[2] = S(2); o[3] = S(3); break;
            }
            #undef S
            #undef S16
        }
    }
    *pw = w; *ph = h;
done:
    free(buf); free(z); free(raw);
    return res;
}

int png_write_rgba(const char *path, int w, int h, const uint8_t *rgba) {
    size_t stride = (size_t)w * 4 + 1, rawn = stride * (size_t)h;
    size_t nblk = rawn / 65535 + 1, zn = 2 + rawn + nblk * 5 + 4;
    uint8_t *z = malloc(zn), *q = z;
    *q++ = 0x78; *q++ = 0x01;
    uint32_t s1 = 1, s2 = 0; size_t done = 0;
    uint8_t *raw = malloc(rawn);
    for (int y = 0; y < h; y++) { raw[(size_t)y * stride] = 0; memcpy(raw + (size_t)y * stride + 1, rgba + (size_t)y * (size_t)w * 4, (size_t)w * 4); }
    for (size_t i = 0; i < rawn; i++) { s1 = (s1 + raw[i]) % 65521; s2 = (s2 + s1) % 65521; }
    do {
        size_t len = rawn - done > 65535 ? 65535 : rawn - done;
        *q++ = (uint8_t)(done + len == rawn); *q++ = (uint8_t)len; *q++ = (uint8_t)(len >> 8); *q++ = (uint8_t)~len; *q++ = (uint8_t)(~len >> 8);
        memcpy(q, raw + done, len); q += len; done += len;
    } while (done < rawn);
    put32(q, s2 << 16 | s1); q += 4;
    zn = (size_t)(q - z);
    FILE *f = ri_fopen(path, "wb");
    if (!f) { free(z); free(raw); return -1; }
    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    fwrite(sig, 1, 8, f);
    uint8_t hdr[25]; put32(hdr, 13); memcpy(hdr + 4, "IHDR", 4); put32(hdr + 8, (uint32_t)w); put32(hdr + 12, (uint32_t)h);
    hdr[16] = 8; hdr[17] = 6; hdr[18] = hdr[19] = hdr[20] = 0; put32(hdr + 21, crc32(0, hdr + 4, 17)); fwrite(hdr, 1, 25, f);
    uint8_t b4[4]; put32(b4, (uint32_t)zn); fwrite(b4, 1, 4, f);
    uint8_t *chunk = malloc(zn + 4); memcpy(chunk, "IDAT", 4); memcpy(chunk + 4, z, zn);
    fwrite(chunk, 1, zn + 4, f); put32(b4, crc32(0, chunk, zn + 4)); fwrite(b4, 1, 4, f);
    static const uint8_t iend[12] = {0, 0, 0, 0, 'I', 'E', 'N', 'D', 0xae, 0x42, 0x60, 0x82};
    fwrite(iend, 1, 12, f);
    fclose(f); free(chunk); free(z); free(raw);
    return 0;
}

/* ---------------- automatic art: smooth-outline 4x upscale, made in the game ----------------
   Every colour area of the original becomes a soft mask (blurred slightly at 1x, then sampled bilinearly
   at 8x); each 8x pixel takes the colour whose mask is strongest, which gives rounded, straight-running
   outlines instead of stair steps; 2x2 averaging down to 4x anti-aliases them. Only original colours
   are used (plus their blends at the very edges). */
int HD_AUTO;
long HD_AUTO_BUDGET;                  /* work left for this frame (pixels x colours); <= 0: make nothing more */
long HD_AUTO_MADE, HD_AUTO_KIND[4];
static Ent *atab; static size_t acap, an;
static Ent *aslot(char kind, uint64_t key, int add) {
    if (!acap) { if (!add) return NULL; acap = 4096; atab = calloc(acap, sizeof(Ent)); }
    if (add && (an + 1) * 2 > acap) {
        Ent *old = atab; size_t oc = acap; acap *= 2; atab = calloc(acap, sizeof(Ent)); an = 0;
        for (size_t i = 0; i < oc; i++) if (old[i].kind) { Ent *e = aslot(old[i].kind, old[i].key, 1); *e = old[i]; }
        free(old);
    }
    size_t i = (size_t)(kk(kind, key) * 0x9e3779b97f4a7c15ull >> 20) & (acap - 1);
    for (;;) {
        Ent *e = &atab[i];
        if (!e->kind) { if (!add) return NULL; e->kind = kind; e->key = key; an++; return e; }
        if (e->kind == kind && e->key == key) return e;
        i = (i + 1) & (acap - 1);
    }
}
const HdImg *hd_auto_find(char kind, uint64_t key, int *known) {
    Ent *e = aslot(kind, key, 0);
    *known = e != NULL;
    return e ? e->img : NULL;
}
void hd_auto_clear(void);
const HdImg *hd_auto_make(char kind, uint64_t key, const uint8_t *rgba, int cw, int chh, int border) {
    int w = cw - 2 * border, h = chh - 2 * border;
    if (w <= 0 || h <= 0) return NULL;
    /* colours (all fully transparent pixels are one class) */
    uint32_t cls[64]; int nc = 0, n = cw * chh;
    uint8_t *ci = malloc((size_t)n);
    for (int i = 0; i < n; i++) {
        const uint8_t *p = rgba + 4 * i;
        uint32_t v = p[3] ? ((uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]) : 0;
        int k = 0; while (k < nc && cls[k] != v) k++;
        if (k == nc) { if (nc == 64) { free(ci); return NULL; } cls[nc++] = v; }
        ci[i] = (uint8_t)k;
    }
    int uni = 1; for (int y = 0; y < h && uni; y++) for (int x = 0; x < w; x++) if (ci[(y + border) * cw + x + border] != ci[border * cw + border]) { uni = 0; break; }
    if (an > 40000) hd_auto_clear();                       /* keep memory bounded (made again when needed) */
    Ent *e = aslot(kind, key, 1);
    if (uni) { free(ci); e->img = NULL; return NULL; }            /* one colour: the original is already perfect */
    HD_AUTO_BUDGET -= (long)cw * chh * 64 * 3; HD_AUTO_MADE++; HD_AUTO_KIND[kind == 't' ? 0 : kind == 's' ? 1 : kind == 'o' ? 2 : 3]++;
    /* Scale2x (EPX) three times: 8x, every pixel a copy of an original colour, diagonals rounded */
    uint32_t *A = malloc(sizeof(uint32_t) * (size_t)n * 64), *B = malloc(sizeof(uint32_t) * (size_t)n * 64);
    for (int i = 0; i < n; i++) A[i] = ci[i];
    int W = cw, H = chh;
    for (int pass = 0; pass < 3; pass++) {
        for (int y = 0; y < H; y++) {
            const uint32_t *r0 = A + (size_t)(y > 0 ? y - 1 : 0) * W, *r1 = A + (size_t)y * W, *r2 = A + (size_t)(y < H - 1 ? y + 1 : H - 1) * W;
            uint32_t *d0 = B + (size_t)(2 * y) * 2 * W, *d1 = d0 + 2 * W;
            for (int x = 0; x < W; x++) {
                uint32_t Bv = r0[x], Hv = r2[x], E = r1[x], D = r1[x > 0 ? x - 1 : 0], F = r1[x < W - 1 ? x + 1 : W - 1];
                if (Bv != Hv && D != F) {
                    d0[2 * x] = D == Bv ? D : E; d0[2 * x + 1] = Bv == F ? F : E;
                    d1[2 * x] = D == Hv ? D : E; d1[2 * x + 1] = Hv == F ? F : E;
                } else d0[2 * x] = d0[2 * x + 1] = d1[2 * x] = d1[2 * x + 1] = E;
            }
        }
        uint32_t *tmp = A; A = B; B = tmp; W *= 2; H *= 2;
    }
    enum { S = 8 };
    int OW = w * S;
    uint8_t *bc = malloc((size_t)OW * h * S);
    for (int y = 0; y < h * S; y++) for (int x = 0; x < OW; x++) bc[(size_t)y * OW + x] = (uint8_t)A[(size_t)(y + border * S) * W + x + border * S];
    free(A); free(B);
    HdImg *im = malloc(sizeof *im); im->w = w * 4; im->h = h * 4; im->rgba = malloc((size_t)im->w * im->h * 4);
    for (int y = 0; y < im->h; y++) for (int x = 0; x < im->w; x++) {
        float r = 0, g = 0, b = 0, a = 0;
        for (int dy = 0; dy < 2; dy++) for (int dx = 0; dx < 2; dx++) {
            uint32_t v = cls[bc[(2 * y + dy) * OW + 2 * x + dx]]; float al = (float)(v & 255);
            r += (float)(v >> 24) * al; g += (float)((v >> 16) & 255) * al; b += (float)((v >> 8) & 255) * al; a += al;
        }
        uint8_t *o = im->rgba + ((size_t)y * im->w + x) * 4;
        if (a > 0) { o[0] = (uint8_t)(r / a + 0.5f); o[1] = (uint8_t)(g / a + 0.5f); o[2] = (uint8_t)(b / a + 0.5f); }
        else o[0] = o[1] = o[2] = 0;
        o[3] = (uint8_t)(a / 4 + 0.5f);
    }
    free(bc); free(ci);
    e = aslot(kind, key, 0); e->img = im; e->state = 2;
    return im;
}
void hd_auto_clear(void) {
    for (size_t i = 0; i < acap; i++) if (atab[i].kind && atab[i].img) { free(atab[i].img->rgba); free(atab[i].img); }
    free(atab); atab = NULL; acap = an = 0;
}
