/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * hobbyOS Minimal libc - <stdlib.h> utilities (target-independent).
 */

#include "inc/stdlib.h"
#include "inc/ctype.h"
#include "inc/sys_hal.h"

int abs(int n) { return (n < 0) ? -n : n; }
long labs(long n) { return (n < 0L) ? -n : n; }

void exit(int status) {
    __sys_exit(status);
}

static uint32_t s_rand_seed = 1UL;

void srand(unsigned int seed) {
    s_rand_seed = (uint32_t)seed;
}

int rand(void) {
    s_rand_seed = s_rand_seed * 1103515245UL + 12345UL;
    return (int)((s_rand_seed >> 16) & 0x7FFFu);
}

long strtol(const char *nptr, char **endptr, int base) {
    const char *p = nptr;
    long acc = 0;
    int neg = 0;
    int any = 0;

    while (isspace(*p)) p++;
    if (*p == '-') { neg = 1; p++; }
    else if (*p == '+') { p++; }

    if (base == 0) {
        if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) { base = 16; p += 2; }
        else if (p[0] == '0') { base = 8; p++; any = 1; }
        else { base = 10; }
    } else if (base == 16 && p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
        p += 2;
    }

    while (*p) {
        int d;
        if (*p >= '0' && *p <= '9')      d = *p - '0';
        else if (*p >= 'a' && *p <= 'z') d = *p - 'a' + 10;
        else if (*p >= 'A' && *p <= 'Z') d = *p - 'A' + 10;
        else break;
        if (d >= base) break;
        acc = acc * (long)base + (long)d;
        any = 1;
        p++;
    }

    if (endptr) *endptr = (char *)(any ? p : nptr);
    return neg ? -acc : acc;
}

long atol(const char *s) {
    return strtol(s, NULL, 10);
}

int atoi(const char *s) {
    return (int)strtol(s, NULL, 10);
}

char *itoa(int value, char *str, int base) {
    char tmp[18];
    int i = 0, k = 0;
    unsigned int u;

    if (base < 2 || base > 36) { str[0] = '\0'; return str; }
    if (value < 0 && base == 10) {
        str[k++] = '-';
        u = (unsigned int)(0 - value);
    } else {
        u = (unsigned int)value;
    }
    if (u == 0) {
        tmp[i++] = '0';
    } else {
        while (u > 0) {
            unsigned int d = u % (unsigned int)base;
            tmp[i++] = (char)(d < 10u ? ('0' + d) : ('a' + d - 10u));
            u /= (unsigned int)base;
        }
    }
    while (i > 0) str[k++] = tmp[--i];
    str[k] = '\0';
    return str;
}

static void swap_bytes(unsigned char *a, unsigned char *b, size_t size) {
    while (size--) {
        unsigned char t = *a;
        *a++ = *b;
        *b++ = t;
    }
}

/* Compact in-place Shellsort (O(N log^2 N), zero recursion / tiny stack for 8088/8080) */
void qsort(void *base, size_t nmemb, size_t size, int (*compar)(const void *, const void *)) {
    unsigned char *arr = (unsigned char *)base;
    size_t gap;
    if (nmemb < 2 || size == 0) return;
    for (gap = nmemb >> 1; gap > 0; gap >>= 1) {
        size_t i;
        for (i = gap; i < nmemb; i++) {
            size_t j = i;
            while (j >= gap) {
                unsigned char *pa = arr + (j - gap) * size;
                unsigned char *pb = arr + j * size;
                if (compar(pa, pb) <= 0) break;
                swap_bytes(pa, pb, size);
                j -= gap;
            }
        }
    }
}
