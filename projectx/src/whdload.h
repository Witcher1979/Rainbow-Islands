#ifndef RI_WHDLOAD_H
#define RI_WHDLOAD_H
#include <stdint.h>
#include <stddef.h>
#define WHD_EXPMEM  0x100000u      /* expansion ("other") memory, 512 KB */
#define WHD_SLAVE   0x190000u      /* the installer slave's code */
#define WHD_RESLOAD 0x1f0000u      /* resload function table: a jsr here traps into whd_resload */
void whd_set_disk(int n, const uint8_t *data, size_t len);
void whd_set_dir(const char *dir);
void whd_set_custom(int n, int v);
int  whd_boot(const uint8_t *slave_file, size_t len);
void whd_resload(uint32_t off);
extern int WHD_ABORTED, WHD_SKIP_DECRUNCH_PATCH_AT;
#endif
