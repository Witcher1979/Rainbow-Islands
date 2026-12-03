#include "install.h"
#include "platform.h"
#include <stdio.h>
#include <string.h>
int main(int argc, char **argv) {
    snprintf(RI_BASE, sizeof RI_BASE, "%s/", argv[1]);
    char err[256] = "";
    int ok = ri_install(argv[2], err, sizeof err);
    printf("%s: %s%s\n", argv[2], ok ? "installed" : "refused - ", ok ? "" : err);
    return ok ? 0 : 1;
}
