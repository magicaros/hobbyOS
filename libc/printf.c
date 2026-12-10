/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * hobbyOS Minimal libc - Formatted output (printf/sprintf/snprintf/fprintf).
 * Target-independent; supports %c %s %d %i %u %x %X %o %p %ld %lu %lx %lX, width, 0, -.
 */

#include "inc/stdio.h"
#include "inc/string.h"
#include "inc/sys_hal.h"

typedef struct {
    char  *buf;      /* non-NULL for sprintf/snprintf */
    size_t limit;    /* max chars including NUL (0 = unlimited) */
    size_t pos;      /* total chars produced */
} fmt_out_t;

static void fmt_emit(fmt_out_t *o, char c) {
    if (o->buf) {
        if (o->limit == 0 || o->pos + 1u < o->limit) {
            o->buf[o->pos] = c;
        }
    } else {
        __sys_putc((unsigned char)c);
    }
    o->pos++;
}

static void fmt_emit_padded(fmt_out_t *o, const char *s, int len,
                            int width, int left, char pad, char sign) {
    int total = len + (sign ? 1 : 0);
    int pad_n = (width > total) ? (width - total) : 0;
    int i;

    if (!left && pad == ' ') {
        for (i = 0; i < pad_n; i++) fmt_emit(o, ' ');
    }
    if (sign) fmt_emit(o, sign);
    if (!left && pad == '0') {
        for (i = 0; i < pad_n; i++) fmt_emit(o, '0');
    }
    for (i = 0; i < len; i++) fmt_emit(o, s[i]);
    if (left) {
        for (i = 0; i < pad_n; i++) fmt_emit(o, ' ');
    }
}

static int u32_to_str(unsigned long v, unsigned int base, int upper, char *tmp) {
    char rev[16];
    int n = 0, i = 0;
    const char *digs = upper ? "0123456789ABCDEF" : "0123456789abcdef";

    if (v == 0UL) {
        tmp[0] = '0';
        return 1;
    }
    while (v > 0UL) {
        unsigned int d = (unsigned int)(v % (unsigned long)base);
        rev[n++] = digs[d];
        v = v / (unsigned long)base;
    }
    while (n > 0) tmp[i++] = rev[--n];
    return i;
}

static int fmt_core(fmt_out_t *o, const char *fmt, va_list ap) {
    while (*fmt) {
        int left = 0, width = 0, is_long = 0;
        char pad = ' ';
        char num[16];

        if (*fmt != '%') {
            fmt_emit(o, *fmt++);
            continue;
        }
        fmt++;
        if (*fmt == '%') {
            fmt_emit(o, '%');
            fmt++;
            continue;
        }
        while (*fmt == '-' || *fmt == '0') {
            if (*fmt == '-') left = 1;
            else if (*fmt == '0') pad = '0';
            fmt++;
        }
        if (left) pad = ' ';
        while (*fmt >= '0' && *fmt <= '9') {
            width = width * 10 + (*fmt - '0');
            fmt++;
        }
        if (*fmt == 'l') { is_long = 1; fmt++; }

        if (*fmt == 'c') {
            char ch = (char)va_arg(ap, int);
            fmt_emit_padded(o, &ch, 1, width, left, ' ', 0);
        } else if (*fmt == 's') {
            const char *s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            fmt_emit_padded(o, s, (int)strlen(s), width, left, ' ', 0);
        } else if (*fmt == 'd' || *fmt == 'i') {
            long sv = is_long ? va_arg(ap, long) : (long)va_arg(ap, int);
            unsigned long uv;
            char sign = 0;
            int len;
            if (sv < 0L) { sign = '-'; uv = (unsigned long)(0L - sv); }
            else         { uv = (unsigned long)sv; }
            len = u32_to_str(uv, 10u, 0, num);
            fmt_emit_padded(o, num, len, width, left, pad, sign);
        } else if (*fmt == 'u' || *fmt == 'x' || *fmt == 'X' || *fmt == 'o' || *fmt == 'p') {
            unsigned long uv;
            unsigned int base = 10u;
            int upper = 0, len;
            if (*fmt == 'p') {
                uv = (unsigned long)(unsigned int)va_arg(ap, void *);
                base = 16u;
                if (width == 0) { width = 4; pad = '0'; }
            } else {
                uv = is_long ? va_arg(ap, unsigned long) : (unsigned long)va_arg(ap, unsigned int);
                if (*fmt == 'x')      base = 16u;
                else if (*fmt == 'X') { base = 16u; upper = 1; }
                else if (*fmt == 'o') base = 8u;
            }
            len = u32_to_str(uv, base, upper, num);
            fmt_emit_padded(o, num, len, width, left, pad, 0);
        } else if (*fmt) {
            fmt_emit(o, '%');
            fmt_emit(o, *fmt);
        }
        if (*fmt) fmt++;
    }

    if (o->buf) {
        if (o->limit == 0) o->buf[o->pos] = '\0';
        else if (o->limit > 0) o->buf[(o->pos < o->limit) ? o->pos : (o->limit - 1u)] = '\0';
    }
    return (int)o->pos;
}

int vsnprintf(char *buf, size_t n, const char *fmt, va_list ap) {
    fmt_out_t o;
    o.buf = buf; o.limit = n; o.pos = 0;
    return fmt_core(&o, fmt, ap);
}

int vsprintf(char *buf, const char *fmt, va_list ap) {
    fmt_out_t o;
    o.buf = buf; o.limit = 0; o.pos = 0;
    return fmt_core(&o, fmt, ap);
}

int snprintf(char *buf, size_t n, const char *fmt, ...) {
    va_list ap;
    int r;
    va_start(ap, fmt);
    r = vsnprintf(buf, n, fmt, ap);
    va_end(ap);
    return r;
}

int sprintf(char *buf, const char *fmt, ...) {
    va_list ap;
    int r;
    va_start(ap, fmt);
    r = vsprintf(buf, fmt, ap);
    va_end(ap);
    return r;
}

int vprintf(const char *fmt, va_list ap) {
    fmt_out_t o;
    o.buf = NULL; o.limit = 0; o.pos = 0;
    return fmt_core(&o, fmt, ap);
}

int printf(const char *fmt, ...) {
    va_list ap;
    int r;
    va_start(ap, fmt);
    r = vprintf(fmt, ap);
    va_end(ap);
    return r;
}
