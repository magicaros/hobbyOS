/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * hobbyOS GEOS-Inspired Graphics Engine:
 * - 640x200 1-bit linear framebuffer (16,000 bytes in MCB segment)
 * - 16,000-byte background save-under buffer (RecoverRectangle)
 * - Dirty-rectangle tracking and fast CGA Mode 0x06 / VGA Mode 0x12 (2x H) blits
 * - Proportional BSW-style 9px bitmap font (ASCII 32..126)
 * - Software mouse cursor composited directly to VRAM + INT 0x33 / keyboard input
 */

#include "geos.h"

/* Global state */
geos_input_t g_input;
uint8_t      g_video_mode = GEOS_VID_NONE;

static uint16_t s_fb_seg = 0;
static uint16_t s_bg_seg = 0;
static uint8_t  s_force_cga = 0;
static const uint8_t *s_drag_icon = 0;

/* Dirty rectangle bounding box */
static uint8_t s_dirty_valid = 0;
static int16_t s_dirty_x0 = 0;
static int16_t s_dirty_y0 = 0;
static int16_t s_dirty_x1 = 0;
static int16_t s_dirty_y1 = 0;

/* Inline port I/O for VGA planar setup */
static void vga_outb(uint16_t port, uint8_t val);
#pragma aux vga_outb = \
    "out dx, al" \
    parm [dx] [al];

/* =========================================================================
 * Freestanding String, Memory & Number Helpers (Strict 8086, no 32-bit div)
 * ========================================================================= */
uint16_t g_strlen(const char *s) {
    uint16_t n = 0;
    while (s[n]) n++;
    return n;
}

void g_strcpy(char *dst, const char *src) {
    while ((*dst++ = *src++) != 0) {}
}

void g_strncpy(char *dst, const char *src, uint16_t max_len) {
    uint16_t i = 0;
    if (max_len == 0) return;
    while (i + 1 < max_len && src[i]) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

void g_strcat(char *dst, const char *src) {
    while (*dst) dst++;
    while ((*dst++ = *src++) != 0) {}
}

int g_strcmp(const char *a, const char *b) {
    while (*a && (*a == *b)) { a++; b++; }
    return (int)(uint8_t)*a - (int)(uint8_t)*b;
}

static char g_toupper(char c) {
    if (c >= 'a' && c <= 'z') return (char)(c - 32);
    return c;
}

int g_stricmp(const char *a, const char *b) {
    while (*a && (g_toupper(*a) == g_toupper(*b))) { a++; b++; }
    return (int)(uint8_t)g_toupper(*a) - (int)(uint8_t)g_toupper(*b);
}

void g_memset(void *dst, uint8_t val, uint16_t len) {
    uint8_t *p = (uint8_t *)dst;
    while (len--) *p++ = val;
}

void g_memcpy(void *dst, const void *src, uint16_t len) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (len--) *d++ = *s++;
}

void g_fmemcpy(void __far *dst, const void __far *src, uint16_t len) {
    uint8_t __far *d = (uint8_t __far *)dst;
    const uint8_t __far *s = (const uint8_t __far *)src;
    uint16_t words = len >> 1;
    uint16_t __far *dw = (uint16_t __far *)d;
    const uint16_t __far *sw = (const uint16_t __far *)s;
    while (words--) *dw++ = *sw++;
    if (len & 1) {
        d[len - 1] = s[len - 1];
    }
}

void g_fmemset(void __far *dst, uint8_t val, uint16_t len) {
    uint8_t __far *d = (uint8_t __far *)dst;
    uint16_t wval = (uint16_t)val | ((uint16_t)val << 8);
    uint16_t words = len >> 1;
    uint16_t __far *dw = (uint16_t __far *)d;
    while (words--) *dw++ = wval;
    if (len & 1) {
        d[len - 1] = val;
    }
}

void g_u16_to_str(uint16_t val, char *out) {
    char tmp[8];
    uint16_t n = 0;
    if (val == 0) {
        out[0] = '0';
        out[1] = '\0';
        return;
    }
    while (val > 0) {
        tmp[n++] = (char)('0' + (val % 10));
        val /= 10;
    }
    while (n > 0) {
        *out++ = tmp[--n];
    }
    *out = '\0';
}

/* 32-bit divide by 10 using 16-bit halves (strict freestanding 8086) */
static uint32_t u32_divmod10(uint32_t v, uint16_t *rem_out) {
    uint16_t hi = (uint16_t)(v >> 16);
    uint16_t lo = (uint16_t)(v & 0xFFFF);
    uint16_t qhi = hi / 10;
    uint16_t rhi = hi % 10;
    uint16_t qlo, rlo;
    /* Combine rhi (0..9) with lo (0..65535): (rhi * 65536 + lo) / 10 */
    /* 65536 = 6553 * 10 + 6 */
    uint16_t part_q = rhi * 6553;
    uint16_t part_r = rhi * 6;
    uint16_t lo_q = lo / 10;
    uint16_t lo_r = lo % 10;
    uint16_t sum_r = part_r + lo_r;
    qlo = part_q + lo_q + (sum_r / 10);
    rlo = sum_r % 10;
    *rem_out = rlo;
    return ((uint32_t)qhi << 16) | (uint32_t)qlo;
}

void g_u32_to_str(uint32_t val, char *out) {
    char tmp[14];
    uint16_t n = 0;
    uint16_t rem;
    if (val == 0) {
        out[0] = '0';
        out[1] = '\0';
        return;
    }
    while (val > 0) {
        val = u32_divmod10(val, &rem);
        tmp[n++] = (char)('0' + rem);
    }
    while (n > 0) {
        *out++ = tmp[--n];
    }
    *out = '\0';
}

void g_i32_to_str(int32_t val, char *out) {
    if (val < 0) {
        *out++ = '-';
        g_u32_to_str((uint32_t)(0 - val), out);
    } else {
        g_u32_to_str((uint32_t)val, out);
    }
}

uint32_t geos_get_ticks(void) {
    const volatile uint32_t __far *bda_ticks =
        (const volatile uint32_t __far *)MK_FP(0x0040, 0x006C);
    return *bda_ticks;
}

/* =========================================================================
 * Proportional Bitmap Font (BSW-inspired, 9px line height, ASCII 32..126)
 * Each glyph is 8 rows high (top-aligned in 9px cell), MSB-first in uint8_t.
 * Width table stores pixel advance (including 1px inter-character spacing).
 * ========================================================================= */
static const uint8_t s_font_w[95] = {
    4, /* ' ' */ 3, /* '!' */ 5, /* '"' */ 7, /* '#' */ 6, /* '$' */
    7, /* '%' */ 7, /* '&' */ 3, /* ''' */ 4, /* '(' */ 4, /* ')' */
    6, /* '*' */ 6, /* '+' */ 4, /* ',' */ 5, /* '-' */ 3, /* '.' */
    6, /* '/' */
    6, /* '0' */ 4, /* '1' */ 6, /* '2' */ 6, /* '3' */ 6, /* '4' */
    6, /* '5' */ 6, /* '6' */ 6, /* '7' */ 6, /* '8' */ 6, /* '9' */
    3, /* ':' */ 4, /* ';' */ 5, /* '<' */ 6, /* '=' */ 5, /* '>' */
    6, /* '?' */ 7, /* '@' */
    6, /* 'A' */ 6, /* 'B' */ 6, /* 'C' */ 6, /* 'D' */ 5, /* 'E' */
    5, /* 'F' */ 6, /* 'G' */ 6, /* 'H' */ 4, /* 'I' */ 5, /* 'J' */
    6, /* 'K' */ 5, /* 'L' */ 7, /* 'M' */ 6, /* 'N' */ 6, /* 'O' */
    6, /* 'P' */ 6, /* 'Q' */ 6, /* 'R' */ 6, /* 'S' */ 6, /* 'T' */
    6, /* 'U' */ 6, /* 'V' */ 7, /* 'W' */ 6, /* 'X' */ 6, /* 'Y' */
    6, /* 'Z' */
    4, /* '[' */ 6, /* '\' */ 4, /* ']' */ 6, /* '^' */ 6, /* '_' */
    4, /* '`' */
    6, /* 'a' */ 6, /* 'b' */ 5, /* 'c' */ 6, /* 'd' */ 6, /* 'e' */
    5, /* 'f' */ 6, /* 'g' */ 6, /* 'h' */ 3, /* 'i' */ 4, /* 'j' */
    5, /* 'k' */ 3, /* 'l' */ 7, /* 'm' */ 6, /* 'n' */ 6, /* 'o' */
    6, /* 'p' */ 6, /* 'q' */ 5, /* 'r' */ 5, /* 's' */ 5, /* 't' */
    6, /* 'u' */ 6, /* 'v' */ 7, /* 'w' */ 6, /* 'x' */ 6, /* 'y' */
    5, /* 'z' */
    5, /* '{' */ 3, /* '|' */ 5, /* '}' */ 6  /* '~' */
};

static const uint8_t s_font_bits[95][8] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, /* ' ' */
    {0x80,0x80,0x80,0x80,0x80,0x00,0x80,0x00}, /* '!' */
    {0xA0,0xA0,0xA0,0x00,0x00,0x00,0x00,0x00}, /* '"' */
    {0x48,0x48,0xFC,0x48,0xFC,0x48,0x48,0x00}, /* '#' */
    {0x40,0x78,0xA0,0x70,0x28,0xF0,0x40,0x00}, /* '$' */
    {0xC4,0xC8,0x10,0x20,0x4C,0x8C,0x00,0x00}, /* '%' */
    {0x60,0x90,0x60,0x98,0x90,0x68,0x00,0x00}, /* '&' */
    {0x80,0x80,0x00,0x00,0x00,0x00,0x00,0x00}, /* ''' */
    {0x40,0x80,0x80,0x80,0x80,0x80,0x40,0x00}, /* '(' */
    {0x80,0x40,0x40,0x40,0x40,0x40,0x80,0x00}, /* ')' */
    {0x00,0x40,0xE8,0x70,0xE8,0x40,0x00,0x00}, /* '*' */
    {0x00,0x40,0x40,0xF8,0x40,0x40,0x00,0x00}, /* '+' */
    {0x00,0x00,0x00,0x00,0x00,0x40,0x40,0x80}, /* ',' */
    {0x00,0x00,0x00,0xF0,0x00,0x00,0x00,0x00}, /* '-' */
    {0x00,0x00,0x00,0x00,0x00,0x00,0x80,0x00}, /* '.' */
    {0x08,0x10,0x20,0x40,0x80,0x00,0x00,0x00}, /* '/' */
    {0x70,0x88,0x98,0xA8,0xC8,0x88,0x70,0x00}, /* '0' */
    {0x40,0xC0,0x40,0x40,0x40,0x40,0xE0,0x00}, /* '1' */
    {0x70,0x88,0x08,0x30,0x40,0x80,0xF8,0x00}, /* '2' */
    {0x70,0x88,0x08,0x30,0x08,0x88,0x70,0x00}, /* '3' */
    {0x10,0x30,0x50,0x90,0xF8,0x10,0x10,0x00}, /* '4' */
    {0xF8,0x80,0xF0,0x08,0x08,0x88,0x70,0x00}, /* '5' */
    {0x70,0x80,0xF0,0x88,0x88,0x88,0x70,0x00}, /* '6' */
    {0xF8,0x08,0x10,0x20,0x40,0x40,0x40,0x00}, /* '7' */
    {0x70,0x88,0x88,0x70,0x88,0x88,0x70,0x00}, /* '8' */
    {0x70,0x88,0x88,0x78,0x08,0x88,0x70,0x00}, /* '9' */
    {0x00,0x00,0x80,0x00,0x00,0x80,0x00,0x00}, /* ':' */
    {0x00,0x00,0x40,0x00,0x00,0x40,0x40,0x80}, /* ';' */
    {0x10,0x20,0x40,0x80,0x40,0x20,0x10,0x00}, /* '<' */
    {0x00,0x00,0xF8,0x00,0xF8,0x00,0x00,0x00}, /* '=' */
    {0x80,0x40,0x20,0x10,0x20,0x40,0x80,0x00}, /* '>' */
    {0x70,0x88,0x08,0x30,0x20,0x00,0x20,0x00}, /* '?' */
    {0x78,0x84,0x9C,0xA4,0x9C,0x80,0x78,0x00}, /* '@' */
    {0x70,0x88,0x88,0xF8,0x88,0x88,0x88,0x00}, /* 'A' */
    {0xF0,0x88,0x88,0xF0,0x88,0x88,0xF0,0x00}, /* 'B' */
    {0x70,0x88,0x80,0x80,0x80,0x88,0x70,0x00}, /* 'C' */
    {0xF0,0x88,0x88,0x88,0x88,0x88,0xF0,0x00}, /* 'D' */
    {0xF0,0x80,0x80,0xE0,0x80,0x80,0xF0,0x00}, /* 'E' */
    {0xF0,0x80,0x80,0xE0,0x80,0x80,0x80,0x00}, /* 'F' */
    {0x70,0x88,0x80,0x98,0x88,0x88,0x70,0x00}, /* 'G' */
    {0x88,0x88,0x88,0xF8,0x88,0x88,0x88,0x00}, /* 'H' */
    {0xE0,0x40,0x40,0x40,0x40,0x40,0xE0,0x00}, /* 'I' */
    {0x10,0x10,0x10,0x10,0x90,0x90,0x60,0x00}, /* 'J' */
    {0x88,0x90,0xA0,0xC0,0xA0,0x90,0x88,0x00}, /* 'K' */
    {0x80,0x80,0x80,0x80,0x80,0x80,0xF0,0x00}, /* 'L' */
    {0x84,0xCC,0xB4,0x84,0x84,0x84,0x84,0x00}, /* 'M' */
    {0x88,0xC8,0xA8,0x98,0x88,0x88,0x88,0x00}, /* 'N' */
    {0x70,0x88,0x88,0x88,0x88,0x88,0x70,0x00}, /* 'O' */
    {0xF0,0x88,0x88,0xF0,0x80,0x80,0x80,0x00}, /* 'P' */
    {0x70,0x88,0x88,0x88,0xA8,0x90,0x68,0x00}, /* 'Q' */
    {0xF0,0x88,0x88,0xF0,0xA0,0x90,0x88,0x00}, /* 'R' */
    {0x70,0x88,0x80,0x70,0x08,0x88,0x70,0x00}, /* 'S' */
    {0xF8,0x20,0x20,0x20,0x20,0x20,0x20,0x00}, /* 'T' */
    {0x88,0x88,0x88,0x88,0x88,0x88,0x70,0x00}, /* 'U' */
    {0x88,0x88,0x88,0x88,0x50,0x50,0x20,0x00}, /* 'V' */
    {0x84,0x84,0x84,0x84,0xB4,0xCC,0x84,0x00}, /* 'W' */
    {0x88,0x88,0x50,0x20,0x50,0x88,0x88,0x00}, /* 'X' */
    {0x88,0x88,0x50,0x20,0x20,0x20,0x20,0x00}, /* 'Y' */
    {0xF8,0x08,0x10,0x20,0x40,0x80,0xF8,0x00}, /* 'Z' */
    {0xC0,0x80,0x80,0x80,0x80,0x80,0xC0,0x00}, /* '[' */
    {0x80,0x40,0x20,0x10,0x08,0x00,0x00,0x00}, /* '\' */
    {0xC0,0x40,0x40,0x40,0x40,0x40,0xC0,0x00}, /* ']' */
    {0x20,0x50,0x88,0x00,0x00,0x00,0x00,0x00}, /* '^' */
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xF8}, /* '_' */
    {0x80,0x40,0x00,0x00,0x00,0x00,0x00,0x00}, /* '`' */
    {0x00,0x00,0x70,0x08,0x78,0x88,0x78,0x00}, /* 'a' */
    {0x80,0x80,0xF0,0x88,0x88,0x88,0xF0,0x00}, /* 'b' */
    {0x00,0x00,0x70,0x80,0x80,0x80,0x70,0x00}, /* 'c' */
    {0x08,0x08,0x78,0x88,0x88,0x88,0x78,0x00}, /* 'd' */
    {0x00,0x00,0x70,0x88,0xF8,0x80,0x70,0x00}, /* 'e' */
    {0x30,0x40,0xE0,0x40,0x40,0x40,0x40,0x00}, /* 'f' */
    {0x00,0x00,0x78,0x88,0x88,0x78,0x08,0x70}, /* 'g' */
    {0x80,0x80,0xF0,0x88,0x88,0x88,0x88,0x00}, /* 'h' */
    {0x80,0x00,0x80,0x80,0x80,0x80,0x80,0x00}, /* 'i' */
    {0x40,0x00,0x40,0x40,0x40,0x40,0x40,0x80}, /* 'j' */
    {0x80,0x80,0x90,0xA0,0xC0,0xA0,0x90,0x00}, /* 'k' */
    {0x80,0x80,0x80,0x80,0x80,0x80,0x80,0x00}, /* 'l' */
    {0x00,0x00,0xEC,0xB4,0xA4,0xA4,0xA4,0x00}, /* 'm' */
    {0x00,0x00,0xF0,0x88,0x88,0x88,0x88,0x00}, /* 'n' */
    {0x00,0x00,0x70,0x88,0x88,0x88,0x70,0x00}, /* 'o' */
    {0x00,0x00,0xF0,0x88,0x88,0xF0,0x80,0x80}, /* 'p' */
    {0x00,0x00,0x78,0x88,0x88,0x78,0x08,0x08}, /* 'q' */
    {0x00,0x00,0xB0,0xC0,0x80,0x80,0x80,0x00}, /* 'r' */
    {0x00,0x00,0x70,0x80,0x70,0x10,0xE0,0x00}, /* 's' */
    {0x40,0x40,0xE0,0x40,0x40,0x40,0x30,0x00}, /* 't' */
    {0x00,0x00,0x88,0x88,0x88,0x88,0x78,0x00}, /* 'u' */
    {0x00,0x00,0x88,0x88,0x88,0x50,0x20,0x00}, /* 'v' */
    {0x00,0x00,0x84,0x84,0xA4,0xB4,0x68,0x00}, /* 'w' */
    {0x00,0x00,0x88,0x50,0x20,0x50,0x88,0x00}, /* 'x' */
    {0x00,0x00,0x88,0x88,0x88,0x78,0x08,0x70}, /* 'y' */
    {0x00,0x00,0xF0,0x20,0x40,0x80,0xF0,0x00}, /* 'z' */
    {0x20,0x40,0x40,0x80,0x40,0x40,0x20,0x00}, /* '{' */
    {0x80,0x80,0x80,0x80,0x80,0x80,0x80,0x00}, /* '|' */
    {0x80,0x40,0x40,0x20,0x40,0x40,0x80,0x00}, /* '}' */
    {0x00,0x50,0xA8,0x00,0x00,0x00,0x00,0x00}  /* '~' */
};

int16_t geos_char_width(char c) {
    if (c < 32 || c > 126) c = '?';
    return (int16_t)s_font_w[(uint8_t)(c - 32)];
}

int16_t geos_text_width(const char *s) {
    int16_t w = 0;
    while (*s) {
        w += geos_char_width(*s++);
    }
    return w;
}

/* =========================================================================
 * Classic 12x12 Arrow Pointer Cursor (Black Outline + White Interior)
 * ========================================================================= */
#define CURSOR_W 12
#define CURSOR_H 12

/* 1-bits = opaque mask (drawn), 0-bits = transparent */
static const uint16_t s_cur_mask[CURSOR_H] = {
    0xC000, /* 1100 0000 0000 */
    0xE000, /* 1110 0000 0000 */
    0xF000, /* 1111 0000 0000 */
    0xF800, /* 1111 1000 0000 */
    0xFC00, /* 1111 1100 0000 */
    0xFE00, /* 1111 1110 0000 */
    0xFF00, /* 1111 1111 0000 */
    0xF800, /* 1111 1000 0000 */
    0xDC00, /* 1101 1100 0000 */
    0x8C00, /* 1000 1100 0000 */
    0x0600, /* 0000 0110 0000 */
    0x0600  /* 0000 0110 0000 */
};

/* 1-bits = white interior, 0-bits inside mask = black border */
static const uint16_t s_cur_fill[CURSOR_H] = {
    0x0000, /* border */
    0x4000, /* 0100 */
    0x6000, /* 0110 */
    0x7000, /* 0111 */
    0x7800, /* 0111 1 */
    0x7C00, /* 0111 11 */
    0x7E00, /* 0111 111 */
    0x6000, /* 0110 */
    0x4800, /* 0100 1 */
    0x0400, /* 0000 01 */
    0x0000, /* border */
    0x0000  /* border */
};

/* =========================================================================
 * Low-level VRAM Blitters (CGA Mode 0x06 & VGA Mode 0x12 2x-Height)
 * ========================================================================= */
static void vga_setup_mono_write(void) {
    /* Sequencer Map Mask = 0x0F (write all 4 planes simultaneously) */
    vga_outb(0x03C4, 0x02);
    vga_outb(0x03C5, 0x0F);
    /* Graphics Controller: Write Mode 0, Enable Set/Reset = 0, Bit Mask = 0xFF */
    vga_outb(0x03CE, 0x01);
    vga_outb(0x03CF, 0x00);
    vga_outb(0x03CE, 0x03);
    vga_outb(0x03CF, 0x00);
    vga_outb(0x03CE, 0x05);
    vga_outb(0x03CF, 0x00);
    vga_outb(0x03CE, 0x08);
    vga_outb(0x03CF, 0xFF);
}

/* Blit byte-aligned rectangle [bx0..bx1] x [y0..y1] from fb to hardware VRAM */
static void blit_rect_to_vram(uint16_t bx0, uint16_t bx1, uint16_t y0, uint16_t y1) {
    const uint8_t __far *fb = (const uint8_t __far *)MK_FP(s_fb_seg, 0);
    uint16_t count;
    uint16_t y;

    if (bx1 >= GEOS_STRIDE) bx1 = GEOS_STRIDE - 1;
    if (y1 >= GEOS_H) y1 = GEOS_H - 1;
    if (bx0 > bx1 || y0 > y1) return;
    count = (uint16_t)(bx1 - bx0 + 1);

    if (g_video_mode == GEOS_VID_CGA) {
        uint8_t __far *vram = (uint8_t __far *)MK_FP(0xB800, 0);
        for (y = y0; y <= y1; y++) {
            uint16_t src_off = (uint16_t)((y << 6) + (y << 4) + bx0);
            uint16_t half = y >> 1;
            uint16_t dst_off = (uint16_t)((half << 6) + (half << 4) + bx0);
            if (y & 1) dst_off += 0x2000;
            g_fmemcpy(vram + dst_off, fb + src_off, count);
        }
    } else if (g_video_mode == GEOS_VID_VGA) {
        uint8_t __far *vram = (uint8_t __far *)MK_FP(0xA000, 0);
        vga_setup_mono_write();
        for (y = y0; y <= y1; y++) {
            uint16_t src_off = (uint16_t)((y << 6) + (y << 4) + bx0);
            /* Centered 640x400 in 640x480: hw_y = 40 + 2*y (offset = 3200 + 160*y) */
            uint16_t dst_off = (uint16_t)(3200 + (y << 7) + (y << 5) + bx0);
            g_fmemcpy(vram + dst_off, fb + src_off, count);
            g_fmemcpy(vram + dst_off + 80, fb + src_off, count);
        }
    }
}

/* Composite cursor (12x12 arrow or 24x21 dragged icon) directly onto VRAM */
static void cursor_stamp_vram(int16_t cx, int16_t cy) {
    const uint8_t __far *fb = (const uint8_t __far *)MK_FP(s_fb_seg, 0);
    uint8_t __far *vram_cga = (uint8_t __far *)MK_FP(0xB800, 0);
    uint8_t __far *vram_vga = (uint8_t __far *)MK_FP(0xA000, 0);
    uint16_t row;

    if (g_video_mode == GEOS_VID_VGA) {
        vga_setup_mono_write();
    }

    if (s_drag_icon) {
        for (row = 0; row < GEOS_ICON_H; row++) {
            int16_t py = cy + (int16_t)row;
            uint16_t bx, src_off;
            uint8_t bit_off, lm, rm;
            uint8_t p0, p1, p2;
            uint8_t d0, d1, d2, d3;
            const uint8_t *ir;

            if (py < 0 || py >= GEOS_H) continue;
            if (cx < 0 || cx >= GEOS_W) continue;

            bx = (uint16_t)(cx >> 3);
            bit_off = (uint8_t)(cx & 7);
            src_off = (uint16_t)(((uint16_t)py << 6) + ((uint16_t)py << 4) + bx);
            ir = s_drag_icon + row * 3;
            /* Convert icon ink (1=black, 0=white) to VRAM bits (1=white, 0=black) */
            p0 = (uint8_t)~ir[0];
            p1 = (uint8_t)~ir[1];
            p2 = (uint8_t)~ir[2];

            if (bit_off == 0) {
                d0 = p0; d1 = p1; d2 = p2;
                if (g_video_mode == GEOS_VID_CGA) {
                    uint16_t half = (uint16_t)py >> 1;
                    uint16_t dst = (uint16_t)((half << 6) + (half << 4) + bx);
                    if (py & 1) dst += 0x2000;
                    vram_cga[dst] = d0;
                    if (bx + 1 < GEOS_STRIDE) vram_cga[dst + 1] = d1;
                    if (bx + 2 < GEOS_STRIDE) vram_cga[dst + 2] = d2;
                } else if (g_video_mode == GEOS_VID_VGA) {
                    uint16_t dst = (uint16_t)(3200 + ((uint16_t)py << 7) + ((uint16_t)py << 5) + bx);
                    vram_vga[dst] = d0; vram_vga[dst + 80] = d0;
                    if (bx + 1 < GEOS_STRIDE) { vram_vga[dst + 1] = d1; vram_vga[dst + 81] = d1; }
                    if (bx + 2 < GEOS_STRIDE) { vram_vga[dst + 2] = d2; vram_vga[dst + 82] = d2; }
                }
            } else {
                uint8_t rsh = (uint8_t)(8 - bit_off);
                lm = (uint8_t)(0xFF >> bit_off);
                rm = (uint8_t)(0xFF << rsh);
                d0 = (uint8_t)((fb[src_off] & (uint8_t)~lm) | (p0 >> bit_off));
                d1 = (uint8_t)((p0 << rsh) | (p1 >> bit_off));
                d2 = (uint8_t)((p1 << rsh) | (p2 >> bit_off));
                d3 = (bx + 3 < GEOS_STRIDE) ?
                     (uint8_t)((fb[src_off + 3] & (uint8_t)~rm) | (p2 << rsh)) : 0;

                if (g_video_mode == GEOS_VID_CGA) {
                    uint16_t half = (uint16_t)py >> 1;
                    uint16_t dst = (uint16_t)((half << 6) + (half << 4) + bx);
                    if (py & 1) dst += 0x2000;
                    vram_cga[dst] = d0;
                    if (bx + 1 < GEOS_STRIDE) vram_cga[dst + 1] = d1;
                    if (bx + 2 < GEOS_STRIDE) vram_cga[dst + 2] = d2;
                    if (bx + 3 < GEOS_STRIDE) vram_cga[dst + 3] = d3;
                } else if (g_video_mode == GEOS_VID_VGA) {
                    uint16_t dst = (uint16_t)(3200 + ((uint16_t)py << 7) + ((uint16_t)py << 5) + bx);
                    vram_vga[dst] = d0; vram_vga[dst + 80] = d0;
                    if (bx + 1 < GEOS_STRIDE) { vram_vga[dst + 1] = d1; vram_vga[dst + 81] = d1; }
                    if (bx + 2 < GEOS_STRIDE) { vram_vga[dst + 2] = d2; vram_vga[dst + 82] = d2; }
                    if (bx + 3 < GEOS_STRIDE) { vram_vga[dst + 3] = d3; vram_vga[dst + 83] = d3; }
                }
            }
        }
        return;
    }

    for (row = 0; row < CURSOR_H; row++) {
        int16_t py = cy + (int16_t)row;
        uint16_t bx;
        uint8_t  bit_off;
        uint8_t  b0, b1, b2;
        uint16_t m16, f16;
        uint8_t  m0, m1, m2, f0, f1, f2;
        uint16_t src_off;

        if (py < 0 || py >= GEOS_H) continue;
        if (cx < 0 || cx >= GEOS_W) continue;

        bx = (uint16_t)(cx >> 3);
        bit_off = (uint8_t)(cx & 7);
        src_off = (uint16_t)(((uint16_t)py << 6) + ((uint16_t)py << 4) + bx);

        m16 = s_cur_mask[row];
        f16 = s_cur_fill[row];

        m0 = (uint8_t)((m16 >> 8) >> bit_off);
        m1 = (uint8_t)(((m16 >> bit_off) & 0xFF));
        m2 = (bit_off > 0) ? (uint8_t)((m16 << (8 - bit_off)) & 0xFF) : 0;

        f0 = (uint8_t)((f16 >> 8) >> bit_off);
        f1 = (uint8_t)(((f16 >> bit_off) & 0xFF));
        f2 = (bit_off > 0) ? (uint8_t)((f16 << (8 - bit_off)) & 0xFF) : 0;

        b0 = (uint8_t)((fb[src_off] & (uint8_t)~m0) | (f0 & m0));
        b1 = (bx + 1 < GEOS_STRIDE) ? (uint8_t)((fb[src_off + 1] & (uint8_t)~m1) | (f1 & m1)) : 0;
        b2 = (bx + 2 < GEOS_STRIDE) ? (uint8_t)((fb[src_off + 2] & (uint8_t)~m2) | (f2 & m2)) : 0;

        if (g_video_mode == GEOS_VID_CGA) {
            uint16_t half = (uint16_t)py >> 1;
            uint16_t dst = (uint16_t)((half << 6) + (half << 4) + bx);
            if (py & 1) dst += 0x2000;
            vram_cga[dst] = b0;
            if (bx + 1 < GEOS_STRIDE) vram_cga[dst + 1] = b1;
            if (bx + 2 < GEOS_STRIDE) vram_cga[dst + 2] = b2;
        } else if (g_video_mode == GEOS_VID_VGA) {
            uint16_t dst = (uint16_t)(3200 + ((uint16_t)py << 7) + ((uint16_t)py << 5) + bx);
            vram_vga[dst] = b0;
            vram_vga[dst + 80] = b0;
            if (bx + 1 < GEOS_STRIDE) {
                vram_vga[dst + 1] = b1;
                vram_vga[dst + 81] = b1;
            }
            if (bx + 2 < GEOS_STRIDE) {
                vram_vga[dst + 2] = b2;
                vram_vga[dst + 82] = b2;
            }
        }
    }
}

static void cursor_erase_vram(int16_t cx, int16_t cy) {
    uint16_t bx0, bx1, y0, y1;
    int16_t cw = s_drag_icon ? GEOS_ICON_W : CURSOR_W;
    int16_t ch = s_drag_icon ? GEOS_ICON_H : CURSOR_H;
    if (cx < 0) cx = 0;
    if (cy < 0) cy = 0;
    bx0 = (uint16_t)(cx >> 3);
    bx1 = (uint16_t)((cx + cw + 7) >> 3);
    y0  = (uint16_t)cy;
    y1  = (uint16_t)(cy + ch - 1);
    blit_rect_to_vram(bx0, bx1, y0, y1);
}

void geos_cursor_set_icon(const uint8_t *icon24x21) {
    uint8_t was_shown = g_input.cursor_shown;
    if (was_shown) geos_cursor_hide();
    s_drag_icon = icon24x21;
    if (was_shown) geos_cursor_show();
}

/* =========================================================================
 * Video Init / Shutdown / Re-enter
 * ========================================================================= */
static int enter_video_mode(void) {
    uint16_t vtype = os_video_type();
    if (vtype == VIDEO_TYPE_MDA || vtype == VIDEO_TYPE_UNKNOWN) {
        return -1;
    }
    if (!s_force_cga && vtype >= VIDEO_TYPE_VGA) {
        if (os_gfx_set_mode(OS_MODE_VGA_640x480) == 0) {
            g_video_mode = GEOS_VID_VGA;
            /* Clear top/bottom 40px letterbox borders to black */
            vga_setup_mono_write();
            g_fmemset(MK_FP(0xA000, 0), 0x00, 3200);
            g_fmemset(MK_FP(0xA000, 35200), 0x00, 3200);
            return 0;
        }
    }
    if (os_gfx_set_mode(OS_MODE_CGA_640x200) == 0) {
        g_video_mode = GEOS_VID_CGA;
        return 0;
    }
    return -1;
}

int geos_gfx_init(uint8_t force_cga) {
    uint16_t btns = 0;
    s_force_cga = force_cga;

    s_fb_seg = os_mem_alloc(GEOS_FB_PARAS);
    if (!s_fb_seg) return -1;
    s_bg_seg = os_mem_alloc(GEOS_FB_PARAS);
    if (!s_bg_seg) {
        os_mem_free(s_fb_seg);
        s_fb_seg = 0;
        return -1;
    }

    g_fmemset(MK_FP(s_fb_seg, 0), 0, GEOS_FB_BYTES);
    g_fmemset(MK_FP(s_bg_seg, 0), 0, GEOS_FB_BYTES);

    if (enter_video_mode() != 0) {
        os_mem_free(s_bg_seg);
        os_mem_free(s_fb_seg);
        s_bg_seg = 0;
        s_fb_seg = 0;
        return -2;
    }

    g_memset(&g_input, 0, sizeof(g_input));
    g_input.x = GEOS_W / 2;
    g_input.y = GEOS_H / 2;
    g_input.cursor_x = g_input.x;
    g_input.cursor_y = g_input.y;

    if (os_mouse_reset(&btns) == 0xFFFF) {
        g_input.has_hw_mouse = 1;
        os_mouse_hide(); /* Keep text-mode kernel cursor hidden */
        os_mouse_set_hlimits(0, GEOS_W - 1);
        os_mouse_set_vlimits(0, GEOS_H - 1);
        os_mouse_set_pos((uint16_t)g_input.x, (uint16_t)g_input.y);
    }

    os_set_break_mode(BREAK_MODE_RAW);
    geos_dirty_reset();
    return 0;
}

int geos_gfx_reenter(void) {
    uint16_t btns = 0;
    if (enter_video_mode() != 0) return -1;
    if (g_input.has_hw_mouse) {
        os_mouse_reset(&btns);
        os_mouse_hide();
        os_mouse_set_hlimits(0, GEOS_W - 1);
        os_mouse_set_vlimits(0, GEOS_H - 1);
        os_mouse_set_pos((uint16_t)g_input.x, (uint16_t)g_input.y);
    }
    os_set_break_mode(BREAK_MODE_RAW);
    geos_dirty_all();
    return 0;
}

void geos_gfx_shutdown(void) {
    os_set_break_mode(BREAK_MODE_NORMAL);
    if (g_video_mode != GEOS_VID_NONE) {
        os_gfx_set_mode(OS_MODE_TEXT_80x25);
        g_video_mode = GEOS_VID_NONE;
    }
    if (s_bg_seg) {
        os_mem_free(s_bg_seg);
        s_bg_seg = 0;
    }
    if (s_fb_seg) {
        os_mem_free(s_fb_seg);
        s_fb_seg = 0;
    }
}

uint8_t __far *geos_fb_ptr(void) {
    return (uint8_t __far *)MK_FP(s_fb_seg, 0);
}

uint8_t __far *geos_bg_ptr(void) {
    return (uint8_t __far *)MK_FP(s_bg_seg, 0);
}

/* =========================================================================
 * Dirty Rectangle Tracking & Flush
 * ========================================================================= */
void geos_dirty_reset(void) {
    s_dirty_valid = 0;
}

void geos_dirty_add(int16_t x, int16_t y, int16_t w, int16_t h) {
    int16_t x1, y1;
    if (w <= 0 || h <= 0) return;
    x1 = x + w - 1;
    y1 = y + h - 1;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 >= GEOS_W) x1 = GEOS_W - 1;
    if (y1 >= GEOS_H) y1 = GEOS_H - 1;
    if (x > x1 || y > y1) return;

    if (!s_dirty_valid) {
        s_dirty_x0 = x;
        s_dirty_y0 = y;
        s_dirty_x1 = x1;
        s_dirty_y1 = y1;
        s_dirty_valid = 1;
    } else {
        if (x  < s_dirty_x0) s_dirty_x0 = x;
        if (y  < s_dirty_y0) s_dirty_y0 = y;
        if (x1 > s_dirty_x1) s_dirty_x1 = x1;
        if (y1 > s_dirty_y1) s_dirty_y1 = y1;
    }
}

void geos_dirty_all(void) {
    s_dirty_x0 = 0;
    s_dirty_y0 = 0;
    s_dirty_x1 = GEOS_W - 1;
    s_dirty_y1 = GEOS_H - 1;
    s_dirty_valid = 1;
}

void geos_flush(void) {
    if (!s_dirty_valid) return;
    blit_rect_to_vram((uint16_t)(s_dirty_x0 >> 3),
                      (uint16_t)(s_dirty_x1 >> 3),
                      (uint16_t)s_dirty_y0,
                      (uint16_t)s_dirty_y1);
    s_dirty_valid = 0;
    if (g_input.cursor_shown) {
        cursor_stamp_vram(g_input.cursor_x, g_input.cursor_y);
    }
}

/* =========================================================================
 * Background Save-Under / RecoverRectangle
 * ========================================================================= */
void geos_bg_capture_all(void) {
    g_fmemcpy(MK_FP(s_bg_seg, 0), MK_FP(s_fb_seg, 0), GEOS_FB_BYTES);
}

void geos_bg_save_rect(int16_t x, int16_t y, int16_t w, int16_t h) {
    const uint8_t __far *fb = (const uint8_t __far *)MK_FP(s_fb_seg, 0);
    uint8_t __far *bg = (uint8_t __far *)MK_FP(s_bg_seg, 0);
    int16_t x1 = x + w - 1;
    int16_t y1 = y + h - 1;
    uint16_t bx0, bx1, cnt, yy;

    if (w <= 0 || h <= 0) return;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 >= GEOS_W) x1 = GEOS_W - 1;
    if (y1 >= GEOS_H) y1 = GEOS_H - 1;
    if (x > x1 || y > y1) return;

    bx0 = (uint16_t)(x >> 3);
    bx1 = (uint16_t)(x1 >> 3);
    cnt = (uint16_t)(bx1 - bx0 + 1);
    for (yy = (uint16_t)y; yy <= (uint16_t)y1; yy++) {
        uint16_t off = (uint16_t)((yy << 6) + (yy << 4) + bx0);
        g_fmemcpy(bg + off, fb + off, cnt);
    }
}

void geos_recover_rect(int16_t x, int16_t y, int16_t w, int16_t h) {
    uint8_t __far *fb = (uint8_t __far *)MK_FP(s_fb_seg, 0);
    const uint8_t __far *bg = (const uint8_t __far *)MK_FP(s_bg_seg, 0);
    int16_t x1 = x + w - 1;
    int16_t y1 = y + h - 1;
    uint16_t bx0, bx1, cnt, yy;

    if (w <= 0 || h <= 0) return;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 >= GEOS_W) x1 = GEOS_W - 1;
    if (y1 >= GEOS_H) y1 = GEOS_H - 1;
    if (x > x1 || y > y1) return;

    bx0 = (uint16_t)(x >> 3);
    bx1 = (uint16_t)(x1 >> 3);
    cnt = (uint16_t)(bx1 - bx0 + 1);
    for (yy = (uint16_t)y; yy <= (uint16_t)y1; yy++) {
        uint16_t off = (uint16_t)((yy << 6) + (yy << 4) + bx0);
        g_fmemcpy(fb + off, bg + off, cnt);
    }
    geos_dirty_add((int16_t)(bx0 << 3), y, (int16_t)(cnt << 3), (int16_t)(y1 - y + 1));
}

/* =========================================================================
 * 1-Bit Framebuffer Drawing Primitives
 * ========================================================================= */
void geos_putpixel(int16_t x, int16_t y, uint8_t val) {
    uint8_t __far *fb;
    uint16_t off;
    uint8_t mask;
    if (x < 0 || x >= GEOS_W || y < 0 || y >= GEOS_H) return;
    fb = (uint8_t __far *)MK_FP(s_fb_seg, 0);
    off = (uint16_t)(((uint16_t)y << 6) + ((uint16_t)y << 4) + ((uint16_t)x >> 3));
    mask = (uint8_t)(0x80 >> (x & 7));
    if (val) fb[off] |= mask;
    else     fb[off] &= (uint8_t)~mask;
    geos_dirty_add(x, y, 1, 1);
}

uint8_t geos_getpixel(int16_t x, int16_t y) {
    const uint8_t __far *fb;
    uint16_t off;
    uint8_t mask;
    if (x < 0 || x >= GEOS_W || y < 0 || y >= GEOS_H) return 0;
    fb = (const uint8_t __far *)MK_FP(s_fb_seg, 0);
    off = (uint16_t)(((uint16_t)y << 6) + ((uint16_t)y << 4) + ((uint16_t)x >> 3));
    mask = (uint8_t)(0x80 >> (x & 7));
    return (fb[off] & mask) ? 1 : 0;
}

void geos_line(int16_t x0, int16_t y0, int16_t x1, int16_t y1, uint8_t val) {
    int16_t dx = x1 - x0;
    int16_t dy = y1 - y0;
    int16_t sx = (dx >= 0) ? 1 : -1;
    int16_t sy = (dy >= 0) ? 1 : -1;
    int16_t err;
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;
    err = dx - dy;

    while (1) {
        geos_putpixel(x0, y0, val);
        if (x0 == x1 && y0 == y1) break;
        {
            int16_t e2 = err << 1;
            if (e2 > -dy) { err -= dy; x0 += sx; }
            if (e2 < dx)  { err += dx; y0 += sy; }
        }
    }
}

static uint8_t pattern_byte(uint8_t pat, uint16_t y) {
    switch (pat) {
    case PAT_BLACK:   return 0x00;
    case PAT_WHITE:   return 0xFF;
    case PAT_GRAY50:  return (y & 1) ? 0x55 : 0xAA;
    case PAT_GRAY25:  return (y & 1) ? 0xFF : 0xAA;
    case PAT_GRAY75:  return (y & 1) ? 0x00 : 0x55;
    case PAT_HSTRIPE: return (y & 1) ? 0xFF : 0x00;
    case PAT_DIAG:    return (uint8_t)(0x88 >> (y & 3)) | (uint8_t)(0x88 << (4 - (y & 3)));
    default:          return 0xFF;
    }
}

void geos_hline(int16_t x, int16_t y, int16_t w, uint8_t val) {
    geos_rect_fill(x, y, w, 1, val ? PAT_WHITE : PAT_BLACK);
}

void geos_vline(int16_t x, int16_t y, int16_t h, uint8_t val) {
    uint8_t __far *fb;
    uint8_t mask;
    int16_t yy, y1;
    if (x < 0 || x >= GEOS_W || h <= 0) return;
    y1 = y + h - 1;
    if (y < 0) y = 0;
    if (y1 >= GEOS_H) y1 = GEOS_H - 1;
    if (y > y1) return;

    fb = (uint8_t __far *)MK_FP(s_fb_seg, 0);
    mask = (uint8_t)(0x80 >> (x & 7));
    for (yy = y; yy <= y1; yy++) {
        uint16_t off = (uint16_t)(((uint16_t)yy << 6) + ((uint16_t)yy << 4) + ((uint16_t)x >> 3));
        if (val) fb[off] |= mask;
        else     fb[off] &= (uint8_t)~mask;
    }
    geos_dirty_add(x, y, 1, y1 - y + 1);
}

void geos_rect_fill(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t pat) {
    uint8_t __far *fb = (uint8_t __far *)MK_FP(s_fb_seg, 0);
    int16_t x1, y1, yy;
    uint16_t bx0, bx1;
    uint8_t lmask, rmask;

    if (w <= 0 || h <= 0) return;
    x1 = x + w - 1;
    y1 = y + h - 1;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 >= GEOS_W) x1 = GEOS_W - 1;
    if (y1 >= GEOS_H) y1 = GEOS_H - 1;
    if (x > x1 || y > y1) return;

    bx0 = (uint16_t)(x >> 3);
    bx1 = (uint16_t)(x1 >> 3);
    lmask = (uint8_t)(0xFF >> (x & 7));
    rmask = (uint8_t)(0xFF << (7 - (x1 & 7)));

    for (yy = y; yy <= y1; yy++) {
        uint8_t pbyte = pattern_byte(pat, (uint16_t)yy);
        uint16_t row_off = (uint16_t)(((uint16_t)yy << 6) + ((uint16_t)yy << 4));
        if (bx0 == bx1) {
            uint8_t m = (uint8_t)(lmask & rmask);
            fb[row_off + bx0] = (uint8_t)((fb[row_off + bx0] & (uint8_t)~m) | (pbyte & m));
        } else {
            uint16_t bx;
            fb[row_off + bx0] = (uint8_t)((fb[row_off + bx0] & (uint8_t)~lmask) | (pbyte & lmask));
            for (bx = bx0 + 1; bx < bx1; bx++) {
                fb[row_off + bx] = pbyte;
            }
            fb[row_off + bx1] = (uint8_t)((fb[row_off + bx1] & (uint8_t)~rmask) | (pbyte & rmask));
        }
    }
    geos_dirty_add(x, y, x1 - x + 1, y1 - y + 1);
}

void geos_rect_frame(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t val) {
    if (w <= 0 || h <= 0) return;
    geos_hline(x, y, w, val);
    if (h > 1) geos_hline(x, y + h - 1, w, val);
    geos_vline(x, y, h, val);
    if (w > 1) geos_vline(x + w - 1, y, h, val);
}

void geos_rect_invert(int16_t x, int16_t y, int16_t w, int16_t h) {
    uint8_t __far *fb = (uint8_t __far *)MK_FP(s_fb_seg, 0);
    int16_t x1, y1, yy;
    uint16_t bx0, bx1;
    uint8_t lmask, rmask;

    if (w <= 0 || h <= 0) return;
    x1 = x + w - 1;
    y1 = y + h - 1;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 >= GEOS_W) x1 = GEOS_W - 1;
    if (y1 >= GEOS_H) y1 = GEOS_H - 1;
    if (x > x1 || y > y1) return;

    bx0 = (uint16_t)(x >> 3);
    bx1 = (uint16_t)(x1 >> 3);
    lmask = (uint8_t)(0xFF >> (x & 7));
    rmask = (uint8_t)(0xFF << (7 - (x1 & 7)));

    for (yy = y; yy <= y1; yy++) {
        uint16_t row_off = (uint16_t)(((uint16_t)yy << 6) + ((uint16_t)yy << 4));
        if (bx0 == bx1) {
            fb[row_off + bx0] ^= (uint8_t)(lmask & rmask);
        } else {
            uint16_t bx;
            fb[row_off + bx0] ^= lmask;
            for (bx = bx0 + 1; bx < bx1; bx++) {
                fb[row_off + bx] ^= 0xFF;
            }
            fb[row_off + bx1] ^= rmask;
        }
    }
    geos_dirty_add(x, y, x1 - x + 1, y1 - y + 1);
}

void geos_rect_shadow(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t fill_pat) {
    /* Classic GEOS 3px right + 2px bottom drop shadow */
    geos_rect_fill(x + 3, y + h, w, 2, PAT_BLACK);
    geos_rect_fill(x + w, y + 2, 3, h, PAT_BLACK);
    geos_rect_fill(x, y, w, h, fill_pat);
    geos_rect_frame(x, y, w, h, 0);
}

void geos_blit_bitmap(int16_t x, int16_t y, int16_t w, int16_t h,
                      const uint8_t *bits, uint8_t mode) {
    uint8_t __far *fb = (uint8_t __far *)MK_FP(s_fb_seg, 0);
    uint16_t stride = (uint16_t)((w + 7) >> 3);
    int16_t r, c;

    for (r = 0; r < h; r++) {
        int16_t py = y + r;
        const uint8_t *srow;
        uint16_t row_off;
        if (py < 0 || py >= GEOS_H) continue;
        srow = bits + (uint16_t)r * stride;
        row_off = (uint16_t)(((uint16_t)py << 6) + ((uint16_t)py << 4));

        for (c = 0; c < w; c++) {
            int16_t px = x + c;
            uint8_t sbit, dmask;
            uint16_t doff;
            if (px < 0 || px >= GEOS_W) continue;
            sbit = (uint8_t)((srow[c >> 3] & (0x80 >> (c & 7))) ? 1 : 0);
            doff = (uint16_t)(row_off + ((uint16_t)px >> 3));
            dmask = (uint8_t)(0x80 >> (px & 7));

            if (mode == BLIT_COPY) {
                /* 1-bit in bitmap = black ink (0), 0-bit = white paper (1) */
                if (sbit) fb[doff] &= (uint8_t)~dmask;
                else      fb[doff] |= dmask;
            } else if (mode == BLIT_INV) {
                if (sbit) fb[doff] |= dmask;
                else      fb[doff] &= (uint8_t)~dmask;
            } else if (mode == BLIT_OR) {
                if (sbit) fb[doff] &= (uint8_t)~dmask;
            } else if (mode == BLIT_XOR) {
                if (sbit) fb[doff] ^= dmask;
            }
        }
    }
    geos_dirty_add(x, y, w, h);
}

/* =========================================================================
 * Proportional Bitmap Text Rendering
 * ========================================================================= */
void geos_draw_text_clip(int16_t x, int16_t y, int16_t max_w,
                         const char *s, uint8_t invert) {
    uint8_t __far *fb = (uint8_t __far *)MK_FP(s_fb_seg, 0);
    int16_t start_x = x;
    int16_t limit_x = (max_w > 0) ? (x + max_w) : GEOS_W;

    while (*s) {
        char ch = *s++;
        uint8_t idx;
        int16_t cw;
        int16_t r, c;

        if (ch < 32 || ch > 126) ch = '?';
        idx = (uint8_t)(ch - 32);
        cw = (int16_t)s_font_w[idx];
        if (x + cw > limit_x) break;

        for (r = 0; r < 8; r++) {
            int16_t py = y + r;
            uint8_t gbyte;
            uint16_t row_off;
            if (py < 0 || py >= GEOS_H) continue;
            gbyte = s_font_bits[idx][r];
            if (!gbyte) continue;
            row_off = (uint16_t)(((uint16_t)py << 6) + ((uint16_t)py << 4));
            for (c = 0; c < cw; c++) {
                if (gbyte & (0x80 >> c)) {
                    int16_t px = x + c;
                    if (px >= 0 && px < GEOS_W) {
                        uint16_t doff = (uint16_t)(row_off + ((uint16_t)px >> 3));
                        uint8_t dmask = (uint8_t)(0x80 >> (px & 7));
                        if (invert) fb[doff] |= dmask;
                        else        fb[doff] &= (uint8_t)~dmask;
                    }
                }
            }
        }
        x += cw;
    }
    if (x > start_x) {
        geos_dirty_add(start_x, y, x - start_x, 8);
    }
}

void geos_draw_text(int16_t x, int16_t y, const char *s, uint8_t invert) {
    geos_draw_text_clip(x, y, 0, s, invert);
}

/* =========================================================================
 * Software Mouse Cursor & Unified Input Polling (INT 0x33 + Keyboard)
 * ========================================================================= */
void geos_cursor_show(void) {
    if (!g_input.cursor_shown) {
        g_input.cursor_shown = 1;
        g_input.cursor_x = g_input.x;
        g_input.cursor_y = g_input.y;
        cursor_stamp_vram(g_input.cursor_x, g_input.cursor_y);
    }
}

void geos_cursor_hide(void) {
    if (g_input.cursor_shown) {
        cursor_erase_vram(g_input.cursor_x, g_input.cursor_y);
        g_input.cursor_shown = 0;
    }
}

void geos_cursor_move(int16_t nx, int16_t ny) {
    if (nx < 0) nx = 0;
    if (nx >= GEOS_W) nx = GEOS_W - 1;
    if (ny < 0) ny = 0;
    if (ny >= GEOS_H) ny = GEOS_H - 1;

    g_input.x = nx;
    g_input.y = ny;

    if (g_input.cursor_shown && (nx != g_input.cursor_x || ny != g_input.cursor_y)) {
        cursor_erase_vram(g_input.cursor_x, g_input.cursor_y);
        g_input.cursor_x = nx;
        g_input.cursor_y = ny;
        cursor_stamp_vram(g_input.cursor_x, g_input.cursor_y);
    }
}

void geos_input_poll(uint16_t *out_key, uint8_t *out_click, uint8_t *out_rclick) {
    static uint32_t s_emu_tick = 0;
    static uint8_t  s_emu_prev_dir = 0;
    uint16_t key = 0;
    uint8_t click = 0;
    uint8_t rclick = 0;
    uint8_t btns = 0;

    g_input.prev_buttons = g_input.buttons;

    if (g_input.has_hw_mouse) {
        uint16_t mx = 0, my = 0;
        btns = (uint8_t)(os_mouse_get_pos(&mx, &my) & 0x03);
        if ((int16_t)mx != g_input.x || (int16_t)my != g_input.y) {
            geos_cursor_move((int16_t)mx, (int16_t)my);
        }
    }

    if (os_kbhit()) {
        uint16_t raw = os_getc();
        uint8_t ascii = (uint8_t)(raw & 0xFF);
        /* Alt+M toggles keyboard mouse emulation on all keymaps (US/FR/BE), zero Enter collision */
        if (os_keyb_state(0x38) && (ascii == 'm' || ascii == 'M')) {
            g_input.emu_mouse ^= 1;
            s_emu_prev_dir = 0;
            key = 0;
        } else {
            /* Normalize ASCII keys (Enter/Esc/BS/Tab/printable) to 0x00XX;
             * keep extended keys (Arrows/F1..F10/PgUp/PgDn/Del) as 0xSS00. */
            key = ascii ? (uint16_t)ascii : raw;
        }
    }

    if (g_input.emu_mouse) {
        /* Live IRQ1 key-state polling: smooth 8-direction diagonals + simultaneous PgUp/PgDn drag! */
        uint8_t dir = 0;
        if (os_keyb_state(0x49)) btns |= 1; /* PgUp = Left mouse button */
        if (os_keyb_state(0x51)) btns |= 2; /* PgDn = Right mouse button */

        if (os_keyb_state(0x4B)) dir |= 1;  /* Left */
        if (os_keyb_state(0x4D)) dir |= 2;  /* Right */
        if (os_keyb_state(0x48)) dir |= 4;  /* Up */
        if (os_keyb_state(0x50)) dir |= 8;  /* Down */

        if (dir) {
            uint32_t now = geos_get_ticks();
            if (dir != s_emu_prev_dir || now != s_emu_tick) {
                uint8_t fine = (os_keyb_state(0x2A) || os_keyb_state(0x36)) ? 1 : 0;
                int16_t dx = fine ? 1 : 4;
                int16_t dy = fine ? 1 : 2;
                int16_t nx = g_input.x, ny = g_input.y;
                if (dir & 1) nx -= dx;
                if (dir & 2) nx += dx;
                if (dir & 4) ny -= dy;
                if (dir & 8) ny += dy;
                geos_cursor_move(nx, ny);
                s_emu_tick = now;
            }
        }
        s_emu_prev_dir = dir;

        /* Drain emulated arrow / PgUp / PgDn keys so keyboard buffer never overflows */
        if (key == KEY_UP || key == KEY_DOWN || key == KEY_LEFT || key == KEY_RIGHT ||
            key == KEY_PGUP || key == KEY_PGDN) {
            key = 0;
        }
    }

    g_input.buttons = btns;
    if ((g_input.buttons & 1) && !(g_input.prev_buttons & 1)) {
        click = 1;
    }
    if ((g_input.buttons & 2) && !(g_input.prev_buttons & 2)) {
        rclick = 1;
    }

    if (out_key)    *out_key = key;
    if (out_click)  *out_click = click;
    if (out_rclick) *out_rclick = rclick;
}
