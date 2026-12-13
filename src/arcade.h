#ifndef RI_ARCADE_H
#define RI_ARCADE_H
/* The arcade Rainbow Islands sound board (Taito, 1987): Z80 at 4 MHz running the arcade sound program,
   YM2151 at 4 MHz, PC060HA command latch from the main CPU. The program comes from the player's own arcade
   ROM set (rbisland.zip, file b22-14.43); nothing of it is built in. */
#include <stdint.h>
#include <stddef.h>

int  arcade_load_zip(const char *zip_path, char *err, size_t errn);   /* 1 = sound program loaded */
int  arcade_load_rom(const uint8_t *rom, size_t n);                    /* the 64 KB b22-14.43 itself */
int  arcade_ready(void);
void arcade_reset(void);
void arcade_command(uint8_t cmd);          /* what the arcade main CPU would send (song / sound number) */
/* n stereo samples (interleaved L R) at `rate` Hz, mixed into out (added, with gain) */
void arcade_render(int16_t *out, int n, int rate, float gain);
long arcade_keyons(void);                  /* key-on count (for probing which commands play something) */
uint32_t arcade_keyon_channels(void);      /* bit per YM channel keyed since the last call */

/* read a member of a ZIP file (stored or deflated); returns malloc'd data or NULL */
uint8_t *zip_read(const char *zip_path, const char *member, size_t *n);
#endif
