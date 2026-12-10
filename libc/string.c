/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * hobbyOS Minimal libc - Extended <string.h> functions (target-independent).
 */

#include "inc/string.h"

char *strncpy(char *dst, const char *src, size_t n) {
    size_t i = 0;
    while (i < n && src[i]) { dst[i] = src[i]; i++; }
    while (i < n) { dst[i] = '\0'; i++; }
    return dst;
}

char *strcat(char *dst, const char *src) {
    char *d = dst;
    while (*d) d++;
    while ((*d++ = *src++) != '\0') ;
    return dst;
}

char *strncat(char *dst, const char *src, size_t n) {
    char *d = dst;
    while (*d) d++;
    while (n > 0 && *src) { *d++ = *src++; n--; }
    *d = '\0';
    return dst;
}

int strncmp(const char *a, const char *b, size_t n) {
    while (n > 0) {
        if (*a != *b || *a == '\0') {
            return (int)(unsigned char)*a - (int)(unsigned char)*b;
        }
        a++; b++; n--;
    }
    return 0;
}

static int to_up(unsigned char c) {
    return (c >= 'a' && c <= 'z') ? (int)(c - 'a' + 'A') : (int)c;
}

int stricmp(const char *a, const char *b) {
    while (*a && to_up((unsigned char)*a) == to_up((unsigned char)*b)) { a++; b++; }
    return to_up((unsigned char)*a) - to_up((unsigned char)*b);
}

int strnicmp(const char *a, const char *b, size_t n) {
    while (n > 0) {
        int ca = to_up((unsigned char)*a);
        int cb = to_up((unsigned char)*b);
        if (ca != cb || ca == 0) return ca - cb;
        a++; b++; n--;
    }
    return 0;
}

char *strchr(const char *s, int c) {
    char ch = (char)c;
    while (*s) {
        if (*s == ch) return (char *)s;
        s++;
    }
    return (ch == '\0') ? (char *)s : NULL;
}

char *strrchr(const char *s, int c) {
    char ch = (char)c;
    const char *last = NULL;
    while (*s) {
        if (*s == ch) last = s;
        s++;
    }
    return (ch == '\0') ? (char *)s : (char *)last;
}

char *strstr(const char *haystack, const char *needle) {
    size_t nlen;
    if (!*needle) return (char *)haystack;
    nlen = strlen(needle);
    while (*haystack) {
        if (*haystack == *needle && strncmp(haystack, needle, nlen) == 0) {
            return (char *)haystack;
        }
        haystack++;
    }
    return NULL;
}

void *memmove(void *dst, const void *src, size_t n) {
    unsigned char *d = (unsigned char *)dst;
    const unsigned char *s = (const unsigned char *)src;
    if (d < s) {
        while (n--) *d++ = *s++;
    } else if (d > s) {
        d += n;
        s += n;
        while (n--) *--d = *--s;
    }
    return dst;
}

int memcmp(const void *a, const void *b, size_t n) {
    const unsigned char *pa = (const unsigned char *)a;
    const unsigned char *pb = (const unsigned char *)b;
    while (n--) {
        if (*pa != *pb) return (int)*pa - (int)*pb;
        pa++; pb++;
    }
    return 0;
}

void *memchr(const void *s, int c, size_t n) {
    const unsigned char *p = (const unsigned char *)s;
    unsigned char ch = (unsigned char)c;
    while (n--) {
        if (*p == ch) return (void *)p;
        p++;
    }
    return NULL;
}
