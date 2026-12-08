/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Host CLI entrypoint wrapper for build/asm_host.
 */
#include <string.h>

const char *g_host_args = "";
int app_main(void);

int main(int argc, char **argv) {
    static char buf[256];
    int i;
    buf[0] = '\0';
    for (i = 1; i < argc; i++) {
        if (i > 1) strcat(buf, " ");
        strcat(buf, argv[i]);
    }
    g_host_args = buf;
    return app_main();
}
