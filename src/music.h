#ifndef RI_MUSIC_H
#define RI_MUSIC_H
/* MUSIC: AMIGA / ARCADE. In arcade mode the Amiga game still runs exactly as before (its sound driver and all
   its state are untouched); we only listen to it: when it starts a song, the matching arcade tune is started on
   the emulated arcade sound board, and the Paula channels that are playing Amiga music notes are left out of
   the mix. Sound effects stay Amiga. */
#include <stdint.h>

extern int MUSIC_ARCADE;           /* 1 = arcade music (needs the arcade sound program, see arcade.h) */
void music_install(void);          /* hook the game's sound driver (once) */
void music_set_arcade(int on);     /* switch while running: restarts the current song in the new style */
void music_mix(int16_t *lr, int n, int rate);   /* add the arcade music to one frame of game audio */
void music_after_load(void);       /* after loading a save: play the song the game is in */
int  music_song_for(int amiga_song);   /* arcade command for an Amiga song number (0 = none) */
extern int RT_SPECULATIVE;         /* 1 while run-ahead computes a frame that will be thrown away */
#endif
