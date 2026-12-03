#ifndef RI_INSTALL_H
#define RI_INSTALL_H
#include <stddef.h>
int ri_installed(void);                                   /* data present in RI_BASE/data */
int ri_install(const char *lha_or_disk, char *err, size_t errn);   /* 1 = installed; else err set */
#endif
