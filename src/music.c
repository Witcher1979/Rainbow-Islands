/* Arcade music for the Amiga game (see music.h). */
#include "music.h"
#include "arcade.h"
#include "m68k_rt.h"
#include <string.h>

int MUSIC_ARCADE;
int RT_SPECULATIVE;
extern uint8_t AUDIO_MUTE;           /* amiga.c: Paula channels left out of the mix (bit per channel) */

#define A5 0x1000u                   /* the game's global data base (a5 is fixed) */
#define VOICES (A5 + 1878u)          /* 4 voice records of $6a bytes */

/* Amiga song number -> arcade sound command. Found by comparing the notes both machines play
   (interval sequences of every channel): e.g. Amiga song 1 (main theme) shares 101 intervals in a row with arcade
   tune 06, song 14 (hurry) is the same theme faster = arcade 08. Song 15 (Doh's Island) is silent on the Amiga. */
static const uint8_t MAP[32] = {
    /* 0 */ 0,
    /* 1 main theme      */ 0x06, /* 2 */ 0x09, /* 3 life lost */ 0x16, /* 4 */ 0x07, /* 5 */ 0x0e,
    /* 6 */ 0x18, /* 7 */ 0x1a, /* 8 round start */ 0x03, /* 9 */ 0x0b, /* 10 */ 0x17,
    /* 11 */ 0x13, /* 12 */ 0x0c, /* 13 */ 0x15, /* 14 hurry */ 0x08, /* 15 Doh's Island */ 0,
    /* 16 */ 0x06, /* 17 */ 0x0b };
int music_song_for(int s) { return s > 0 && s < 32 ? MAP[s] : 0; }

static int owner_music[4];           /* per Paula channel: the sound playing is an Amiga music note */
static int cur_song;                 /* last song the game started */

static uint32_t m_rd32(uint32_t a) { a &= 0x7ffff; return (uint32_t)MEM[a] << 24 | (uint32_t)MEM[a + 1] << 16 | (uint32_t)MEM[a + 2] << 8 | MEM[a + 3]; }
static uint16_t m_rd16(uint32_t a) { a &= 0x7ffff; return (uint16_t)(MEM[a] << 8 | MEM[a + 1]); }

static void update_mute(void) {
    uint8_t m = 0;
    if (MUSIC_ARCADE && arcade_ready()) for (int c = 0; c < 4; c++) if (owner_music[c]) m |= (uint8_t)(1 << c);
    AUDIO_MUTE = m;
}
static void play(int song) {
    if (!arcade_ready()) return;
    int c = music_song_for(song);
    arcade_command(0xf4);                                  /* stop what was playing */
    if (c) arcade_command((uint8_t)c);
}

static void hook(uint32_t pc) {
    if (RT_SPECULATIVE) return;
    switch (pc) {
    case 0x3586u:                                          /* the driver accepted a new song (d0) */
        cur_song = D[0] & 0x7f;
        if (MUSIC_ARCADE) play(cur_song);
        break;
    case 0x33f6u:                                          /* all sound stopped (fade-out finished) */
        cur_song = 0;
        if (MUSIC_ARCADE && arcade_ready()) arcade_command(0xf4);
        memset(owner_music, 0, sizeof owner_music);
        break;
    case 0x36feu: {                                        /* a sound starts on voice a4 */
        uint32_t ret = m_rd32(A[7]);
        int dma = m_rd16(A[4] + 96), ch = dma & 1 ? 0 : dma & 2 ? 1 : dma & 4 ? 2 : dma & 8 ? 3 : -1;
        if (ch < 0) break;
        if (ret == 0x36c2u) owner_music[ch] = 1;           /* from the music sequencer */
        else if (ret != 0x3840u) owner_music[ch] = 0;      /* a sound effect ($3840: next part of the same sound) */
        break;
    }
    }
    update_mute();
}

void music_install(void) {
    RT_SOUND_HOOK = hook;
}
void music_set_arcade(int on) {
    MUSIC_ARCADE = on && arcade_ready();
    if (arcade_ready()) {
        arcade_reset();
        arcade_command(0xef);                              /* sound on, as the arcade main CPU does at power-up */
        if (MUSIC_ARCADE && cur_song) play(cur_song);
    }
    update_mute();
}
void music_after_load(void) {
    cur_song = MEM[(A5 + 1872) & 0x7ffff] & 0x7f;          /* the song the driver is playing */
    memset(owner_music, 0, sizeof owner_music);
    if (MUSIC_ARCADE) play(cur_song);
    update_mute();
}
void music_mix(int16_t *lr, int n, int rate) {
    if (!MUSIC_ARCADE || !arcade_ready()) return;
    int vol = m_rd16(A5 + 1864);                             /* the game's music volume (fades, pause) */
    float g = vol >= 255 ? 1.f : vol <= 0 ? 0.f : vol / 255.f;
    arcade_render(lr, n, rate, 0.75f * g);
}
