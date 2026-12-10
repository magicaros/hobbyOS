/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * hobbyOS Minimal libc - File formatted output (fprintf / vfprintf).
 * Kept separate from printf.c so printf() never pulls in FILE * / stdio.o.
 */

#include "inc/stdio.h"

int vfprintf(FILE *fp, const char *fmt, va_list ap) {
    char tmp[256];
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    if (n > 0) {
        if (fputs(tmp, fp) == EOF) return EOF;
    }
    return n;
}

int fprintf(FILE *fp, const char *fmt, ...) {
    va_list ap;
    int r;
    va_start(ap, fmt);
    r = vfprintf(fp, fmt, ap);
    va_end(ap);
    return r;
}
