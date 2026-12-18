/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * hobbyOS geoCalc (/GEOS/APPS/GEOCALC.GEO)
 * Authentic C64 GEOS geoCalc-inspired 1-bit Spreadsheet running on the
 * resident INT 0x60 GEOS API.
 * Features:
 * - 16 cols (A..P) x 32 rows (1..32) = 512 cells with smooth scrolling
 * - Exact 32-bit fixed-point decimal engine (hundredths, pure 16-bit 8088 math)
 * - Formula evaluator: +, -, *, /, parentheses, cell refs (A1, $B$3), ranges
 *   (B3:B10), SUM, AVG, MIN, MAX, COUNT, ABS, INT, ROUND, IF
 * - Number formats (General, Currency $0.00 with ($x) negatives, Fixed, Int, %)
 * - Per-cell styles (Plain, Bold, Italic, Bold-Italic) & Alignment (Auto/L/C/R)
 * - Classic C64 geoCalc chrome: framed menu bar with dotted dividers, striped
 *   title tab, Edit Bar with [X] Restore & [OK] Enter icons, dotted gridlines,
 *   and bottom paging arrows
 * - VLIR (.VLR, VLIR_TYPE_CALC) save/load + .CSV Import/Export + TEXT.SCR
 */

#include "geos_api.h"

static const geos_api_t __far *g_api = 0;

/* Tiny freestanding helpers */
static uint16_t s_len(const char *s) { uint16_t n = 0; while (s[n]) n++; return n; }
static void s_cpy(char *d, const char *s) { while ((*d++ = *s++) != 0) {} }
static void s_ncpy(char *d, const char *s, uint16_t m) {
    uint16_t i = 0;
    if (!m) return;
    while (i + 1 < m && s[i]) { d[i] = s[i]; i++; }
    d[i] = '\0';
}
static void s_cat(char *d, const char *s) { while (*d) d++; while ((*d++ = *s++) != 0) {} }
static void s_zero(void *p, uint16_t n) { uint8_t *b = (uint8_t *)p; while (n--) *b++ = 0; }
static char s_up(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }
static int  pt_in(int16_t px, int16_t py, int16_t x, int16_t y, int16_t w, int16_t h) {
    return (px >= x && px < x + w && py >= y && py < y + h);
}
static void u16_str(uint16_t v, char *o) {
    char t[8]; uint16_t n = 0;
    if (!v) { o[0] = '0'; o[1] = '\0'; return; }
    while (v) { t[n++] = (char)('0' + (v % 10)); v /= 10; }
    while (n) *o++ = t[--n];
    *o = '\0';
}

/* =========================================================================
 * Pure 16-Bit 8088 Fixed-Point Math (Hundredths: 100 = 1.00)
 * Zero 32-bit *, /, %, or variable shifts (Watcom freestanding -zl safe!)
 * ========================================================================= */
static uint32_t u32_divmod(uint32_t num, uint32_t den, uint32_t *out_rem) {
    uint32_t q = 0, r = 0;
    uint8_t i;
    if (den == 0UL) {
        if (out_rem) *out_rem = 0UL;
        return 0UL;
    }
    for (i = 0; i < 32; i++) {
        r = (r << 1) | ((num & 0x80000000UL) ? 1UL : 0UL);
        num <<= 1;
        q <<= 1;
        if (r >= den) {
            r -= den;
            q |= 1UL;
        }
    }
    if (out_rem) *out_rem = r;
    return q;
}

static uint32_t u32_mul10(uint32_t v) {
    return (v << 3) + (v << 1);
}

static uint32_t u32_mul100(uint32_t v) {
    return (v << 6) + (v << 5) + (v << 2);
}

/* 64-bit unsigned (a * b + 50) / 100 using pure 32-bit shifts/adds */
static uint32_t u32_mul_div100(uint32_t a, uint32_t b) {
    uint32_t p_hi = 0, p_lo = 0;
    uint32_t a_hi = 0, a_lo = a;
    uint32_t q = 0, rem = 0;
    uint8_t i;

    for (i = 0; i < 32; i++) {
        if (b & 1UL) {
            uint32_t nlo = p_lo + a_lo;
            p_hi += a_hi + ((nlo < p_lo) ? 1UL : 0UL);
            p_lo = nlo;
        }
        a_hi = (a_hi << 1) | ((a_lo & 0x80000000UL) ? 1UL : 0UL);
        a_lo <<= 1;
        b >>= 1;
    }
    /* Round half up (+50) */
    {
        uint32_t nlo = p_lo + 50UL;
        if (nlo < p_lo) p_hi++;
        p_lo = nlo;
    }
    /* Divide 64-bit p_hi:p_lo by 100 */
    for (i = 0; i < 64; i++) {
        uint32_t top = (p_hi & 0x80000000UL) ? 1UL : 0UL;
        p_hi = (p_hi << 1) | ((p_lo & 0x80000000UL) ? 1UL : 0UL);
        p_lo <<= 1;
        rem = (rem << 1) | top;
        q <<= 1;
        if (rem >= 100UL) {
            rem -= 100UL;
            q |= 1UL;
        }
    }
    return q;
}

static int32_t fp_mul(int32_t a, int32_t b) {
    uint8_t neg = 0;
    uint32_t ua, ub, res;
    if (a < 0) { neg ^= 1; ua = (uint32_t)(-a); } else ua = (uint32_t)a;
    if (b < 0) { neg ^= 1; ub = (uint32_t)(-b); } else ub = (uint32_t)b;
    res = u32_mul_div100(ua, ub);
    return neg ? -(int32_t)res : (int32_t)res;
}

/* 64-bit unsigned (|a| * 100 + |b|/2) / |b| */
static int32_t fp_div(int32_t a, int32_t b, uint8_t *out_div0) {
    uint8_t neg = 0;
    uint32_t ua, ub, p_hi = 0, p_lo = 0, q = 0, rem = 0;
    uint32_t m_hi = 0, m_lo;
    uint8_t i;

    if (b == 0L) {
        if (out_div0) *out_div0 = 1;
        return 0L;
    }
    if (a < 0) { neg ^= 1; ua = (uint32_t)(-a); } else ua = (uint32_t)a;
    if (b < 0) { neg ^= 1; ub = (uint32_t)(-b); } else ub = (uint32_t)b;

    /* Multiply ua * 100 into 64-bit p_hi:p_lo */
    m_lo = ua;
    {
        uint8_t mult = 100;
        for (i = 0; i < 8; i++) {
            if (mult & 1) {
                uint32_t nlo = p_lo + m_lo;
                p_hi += m_hi + ((nlo < p_lo) ? 1UL : 0UL);
                p_lo = nlo;
            }
            m_hi = (m_hi << 1) | ((m_lo & 0x80000000UL) ? 1UL : 0UL);
            m_lo <<= 1;
            mult >>= 1;
        }
    }
    /* Round half up (+ub/2) */
    {
        uint32_t half = ub >> 1;
        uint32_t nlo = p_lo + half;
        if (nlo < p_lo) p_hi++;
        p_lo = nlo;
    }
    /* 64-bit restoring division by ub */
    for (i = 0; i < 64; i++) {
        uint32_t top = (p_hi & 0x80000000UL) ? 1UL : 0UL;
        p_hi = (p_hi << 1) | ((p_lo & 0x80000000UL) ? 1UL : 0UL);
        p_lo <<= 1;
        rem = (rem << 1) | top;
        q <<= 1;
        if (rem >= ub) {
            rem -= ub;
            q |= 1UL;
        }
    }
    return neg ? -(int32_t)q : (int32_t)q;
}

/* =========================================================================
 * Loadable BSW Font Cache for Fast Styled Cell Rendering (Bold / Italic)
 * ========================================================================= */
#pragma pack(push, 1)
typedef struct {
    char    magic[4];
    uint8_t height;
    uint8_t row_bytes;
    char    name[10];
    uint8_t widths[95];
} gfnt_hdr_t;
#pragma pack(pop)

static uint8_t s_bsw_buf[1024];
static uint8_t s_bsw_ok = 0;

static void geos_path(const char *sub, char *out, uint16_t cap) {
    const geos_session_t __far *sess = g_api->get_session();
    uint16_t i = 0;
    while (i + 1 < cap && sess->geos_root[i]) { out[i] = sess->geos_root[i]; i++; }
    out[i] = '\0';
    if (sub && sub[0]) {
        if (sub[0] != '/') s_cat(out, "/");
        s_cat(out, sub);
    }
}

static void load_bsw_font(void) {
    char fp[80];
    uint16_t rd;
    geos_path("FONTS/BSW.FNT", fp, sizeof(fp));
    rd = os_file_read(fp, (void __far *)s_bsw_buf, sizeof(s_bsw_buf));
    if (rd > sizeof(gfnt_hdr_t) &&
        s_bsw_buf[0] == 'G' && s_bsw_buf[1] == 'F' &&
        s_bsw_buf[2] == 'N' && s_bsw_buf[3] == 'T') {
        s_bsw_ok = 1;
    }
}

#define STYLE_BOLD   0x01
#define STYLE_ITALIC 0x02
#define ALIGN_MASK   0x0C
#define ALIGN_AUTO   0x00
#define ALIGN_LEFT   0x04
#define ALIGN_CENTER 0x08
#define ALIGN_RIGHT  0x0C

static int16_t styled_text_w(const char *s, uint8_t style) {
    int16_t tw = 0;
    const gfnt_hdr_t *h = s_bsw_ok ? (const gfnt_hdr_t *)s_bsw_buf : 0;
    while (*s) {
        char c = *s++;
        int16_t w;
        if (c < 32 || c > 126) c = '?';
        w = h ? (int16_t)h->widths[(uint8_t)(c - 32)] : g_api->char_width(c);
        if (style & STYLE_BOLD) w++;
        tw += w;
    }
    return tw;
}

static void draw_styled_cell_text(int16_t x, int16_t y, int16_t max_w,
                                  const char *s, uint8_t style) {
    uint8_t __far *fb = g_api->fb_ptr();
    const gfnt_hdr_t *h = s_bsw_ok ? (const gfnt_hdr_t *)s_bsw_buf : 0;
    int16_t cx = x, limit = x + max_w;

    if (!h) {
        g_api->draw_text_clip(x, y, max_w, s, 0);
        return;
    }

    while (*s && cx < limit) {
        char c = *s++;
        uint8_t idx = (c >= 32 && c <= 126) ? (uint8_t)(c - 32) : 0;
        int16_t gw = (int16_t)h->widths[idx];
        int16_t adv = gw + ((style & STYLE_BOLD) ? 1 : 0);
        const uint8_t *g = s_bsw_buf + sizeof(gfnt_hdr_t) +
                           (uint16_t)idx * (uint16_t)h->height * (uint16_t)h->row_bytes;
        uint8_t r;

        if (cx + adv > limit) break;
        for (r = 0; r < h->height; r++) {
            int16_t py = y + r;
            uint8_t bits = g[r];
            int16_t slant = ((style & STYLE_ITALIC) && r < (h->height >> 1)) ? 1 : 0;
            uint16_t row_off;
            int16_t col;

            if (py < 0 || py >= GEOS_H) continue;
            if (style & STYLE_BOLD) bits |= (uint8_t)(bits >> 1);
            if (!bits) continue;

            row_off = (uint16_t)(((uint16_t)py << 6) + ((uint16_t)py << 4));
            for (col = 0; col < 8; col++) {
                if (bits & (0x80 >> col)) {
                    int16_t px = cx + col + slant;
                    if (px >= x && px < limit && px < GEOS_W) {
                        fb[row_off + ((uint16_t)px >> 3)] &= (uint8_t)~(0x80 >> (px & 7));
                    }
                }
            }
        }
        cx += adv;
    }
    g_api->dirty_add(x, y, max_w, 10);
}

/* =========================================================================
 * Spreadsheet Data Model (16 cols A..P x 32 rows 1..32 = 512 cells)
 * ========================================================================= */
#define GC_COLS      16
#define GC_ROWS      32
#define GC_VIS_COLS  8
#define GC_VIS_ROWS  12

#define CELL_EMPTY   0
#define CELL_TEXT    1
#define CELL_NUM     2
#define CELL_FORMULA 3

#define FMT_GENERAL  0
#define FMT_CURRENCY 1
#define FMT_FIXED    2
#define FMT_INT      3
#define FMT_PERCENT  4

#define ERR_NONE     0
#define ERR_DIV0     1
#define ERR_SYNTAX   2

typedef struct {
    uint8_t  type;
    uint8_t  fmt;
    uint8_t  style;
    uint8_t  err;
    int32_t  val;       /* cached fixed-point hundredths */
    uint16_t str_off;   /* offset in s_pool, 0xFFFF = none */
    uint16_t str_len;
} gc_cell_t;

#define POOL_MAX 8192
static gc_cell_t s_grid[GC_ROWS][GC_COLS];
static char      s_pool[POOL_MAX];
static uint16_t  s_pool_used = 0;

/* Active selection (anchor..cur), scroll, edit bar & document state */
static uint8_t   s_cur_c = 0, s_cur_r = 10;     /* Active/cursor cell (A11) */
static uint8_t   s_anchor_c = 0, s_anchor_r = 10; /* Selection anchor */
static uint8_t   s_top_c = 0, s_top_r = 0;
static uint8_t   s_editing = 0;
static char      s_edit_buf[64];
static uint16_t  s_edit_len = 0;
static uint8_t   s_show_grid = 1;
static uint8_t   s_dirty = 0;
static char      s_doc_path[80];
static char      s_doc_title[24];

/* Multi-cell internal clipboard for Cut/Copy/Paste (packed [dr,dc,fmt,style,len,raw...]) */
#define CLIP_BUF_MAX 6144
static uint8_t   s_clip_valid = 0;
static uint8_t   s_clip_w = 0, s_clip_h = 0;
static uint8_t   s_clip_src_c = 0, s_clip_src_r = 0;
static uint16_t  s_clip_len = 0;
static uint8_t   s_clip_buf[CLIP_BUF_MAX];

/* Scratch buffer for VLIR / CSV I/O */
static uint8_t   s_io_buf[4096];

/* Layout Constants (640x200) */
#define EDIT_Y       14
#define EDIT_H       13
#define GRID_Y       27
#define COL_HDR_H    12
#define ROW_HDR_W    32
#define CELL_W       76      /* 32 + 8 * 76 = 640 */
#define CELL_H       12      /* 27 + 12 + 12 * 12 = 183 */
#define BOT_Y        187
#define BOT_H        13

/* =========================================================================
 * String Pool & Cell Storage Helpers
 * ========================================================================= */
static void gc_compact_pool(void) {
    uint8_t r, c;
    uint16_t dst = 0;
    /* Simple in-place compaction using s_io_buf when pool nears full */
    if (s_pool_used < POOL_MAX - 512) return;
    for (r = 0; r < GC_ROWS; r++) {
        for (c = 0; c < GC_COLS; c++) {
            gc_cell_t *cl = &s_grid[r][c];
            if (cl->str_off != 0xFFFF && cl->str_len > 0) {
                if (dst + cl->str_len + 1 <= sizeof(s_io_buf)) {
                    uint16_t k;
                    for (k = 0; k < cl->str_len; k++) s_io_buf[dst + k] = (uint8_t)s_pool[cl->str_off + k];
                    s_io_buf[dst + cl->str_len] = 0;
                    cl->str_off = dst;
                    dst += cl->str_len + 1;
                } else {
                    cl->str_off = 0xFFFF; cl->str_len = 0;
                }
            }
        }
    }
    {
        uint16_t k;
        for (k = 0; k < dst; k++) s_pool[k] = (char)s_io_buf[k];
        s_pool_used = dst;
    }
}

static void gc_cell_set_str(gc_cell_t *cl, const char *s) {
    uint16_t len = s_len(s);
    if (len == 0) { cl->str_off = 0xFFFF; cl->str_len = 0; return; }
    if (s_pool_used + len + 1 >= POOL_MAX) gc_compact_pool();
    if (s_pool_used + len + 1 >= POOL_MAX) return;
    cl->str_off = s_pool_used;
    cl->str_len = len;
    s_cpy(s_pool + s_pool_used, s);
    s_pool_used += len + 1;
}

static const char *gc_cell_str(const gc_cell_t *cl) {
    if (cl->str_off == 0xFFFF || cl->str_len == 0) return "";
    return s_pool + cl->str_off;
}

static void gc_cell_coord(uint8_t c, uint8_t r, char *out) {
    out[0] = (char)('A' + c);
    u16_str((uint16_t)(r + 1), out + 1);
}

static void gc_sel_single(uint8_t c, uint8_t r) {
    s_cur_c = s_anchor_c = c;
    s_cur_r = s_anchor_r = r;
}

static void gc_get_sel(uint8_t *c0, uint8_t *r0, uint8_t *c1, uint8_t *r1) {
    if (s_anchor_c <= s_cur_c) { *c0 = s_anchor_c; *c1 = s_cur_c; }
    else                       { *c0 = s_cur_c;    *c1 = s_anchor_c; }
    if (s_anchor_r <= s_cur_r) { *r0 = s_anchor_r; *r1 = s_cur_r; }
    else                       { *r0 = s_cur_r;    *r1 = s_anchor_r; }
}

static uint8_t gc_is_multi_sel(void) {
    return (uint8_t)(s_anchor_c != s_cur_c || s_anchor_r != s_cur_r);
}

static int is_ident_ch(char c) {
    return ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '_');
}

/* Shift relative cell references in a formula by (dc, dr); keep $ absolute refs locked */
static void gc_adjust_formula(const char *src, int16_t dc, int16_t dr,
                              char *dst, uint16_t max_len) {
    const char *p = src;
    uint16_t out = 0;
    uint8_t prev_id = 0;

    if (!max_len) return;
    if ((dc == 0 && dr == 0) || src[0] != '=') {
        s_ncpy(dst, src, max_len);
        return;
    }

    while (*p && out + 1 < max_len) {
        if (!prev_id && (*p == '$' || (s_up(*p) >= 'A' && s_up(*p) < 'A' + GC_COLS))) {
            const char *q = p;
            uint8_t abs_c = 0, abs_r = 0, col = 0;
            uint16_t row = 0;
            uint8_t digits = 0;

            if (*q == '$') { abs_c = 1; q++; }
            if (s_up(*q) >= 'A' && s_up(*q) < 'A' + GC_COLS) {
                col = (uint8_t)(s_up(*q) - 'A');
                q++;
                if (*q == '$') { abs_r = 1; q++; }
                while (*q >= '0' && *q <= '9') {
                    if (row < 100) row = (uint16_t)(row * 10 + (*q - '0'));
                    digits++;
                    q++;
                }
                if (digits > 0 && row >= 1 && row <= GC_ROWS &&
                    !is_ident_ch(*q) && *q != '(') {
                    int16_t nc = abs_c ? (int16_t)col : ((int16_t)col + dc);
                    int16_t nr = abs_r ? (int16_t)(row - 1) : ((int16_t)(row - 1) + dr);
                    char tok[10];
                    uint16_t ti = 0;

                    if (nc < 0 || nc >= GC_COLS || nr < 0 || nr >= GC_ROWS) {
                        s_cpy(tok, "#REF!");
                    } else {
                        if (abs_c) tok[ti++] = '$';
                        tok[ti++] = (char)('A' + nc);
                        if (abs_r) tok[ti++] = '$';
                        u16_str((uint16_t)(nr + 1), tok + ti);
                    }
                    ti = 0;
                    while (tok[ti] && out + 1 < max_len) dst[out++] = tok[ti++];
                    p = q;
                    prev_id = 1;
                    continue;
                }
            }
        }
        prev_id = (uint8_t)is_ident_ch(*p);
        dst[out++] = *p++;
    }
    dst[out] = '\0';
}

/* Parse decimal string into fixed-point hundredths; returns 1 if valid number */
static int parse_fp_number(const char *s, int32_t *out_val, uint8_t *out_is_curr, uint8_t *out_is_pct) {
    uint8_t neg = 0, seen_digit = 0, curr = 0, pct = 0, paren = 0;
    uint32_t whole = 0, frac = 0;
    uint8_t frac_digits = 0;

    while (*s == ' ') s++;
    if (*s == '(') { paren = 1; neg = 1; s++; }
    if (*s == '-') { neg ^= 1; s++; }
    else if (*s == '+') { s++; }
    if (*s == '$') { curr = 1; s++; }

    while (*s >= '0' && *s <= '9') {
        seen_digit = 1;
        if (whole < 20000000UL) whole = u32_mul10(whole) + (uint32_t)(*s - '0');
        s++;
    }
    if (*s == '.') {
        s++;
        while (*s >= '0' && *s <= '9') {
            seen_digit = 1;
            if (frac_digits < 2) {
                frac = u32_mul10(frac) + (uint32_t)(*s - '0');
                frac_digits++;
            } else if (frac_digits == 2 && *s >= '5') {
                frac++;
                frac_digits++;
            }
            s++;
        }
    }
    if (*s == '%') { pct = 1; s++; }
    if (paren && *s == ')') s++;
    while (*s == ' ') s++;
    if (!seen_digit || *s != '\0') return 0;

    if (frac_digits == 1) frac = u32_mul10(frac);
    {
        uint32_t v = u32_mul100(whole) + frac;
        if (pct) v = u32_divmod(v + 50UL, 100UL, 0);
        *out_val = neg ? -(int32_t)v : (int32_t)v;
    }
    if (out_is_curr) *out_is_curr = curr;
    if (out_is_pct)  *out_is_pct  = pct;
    return 1;
}

/* Format fixed-point hundredths into display string */
static void format_fp_val(int32_t v, uint8_t fmt, char *out) {
    uint8_t neg = 0;
    uint32_t uv, whole, frac;
    char tmp[16];
    uint16_t n = 0;
    char *p = out;

    if (fmt == FMT_PERCENT) {
        /* 0.50 (50) -> 50% */
        v = fp_mul(v, 10000L);
    }
    if (v < 0) { neg = 1; uv = (uint32_t)(-v); }
    else       { uv = (uint32_t)v; }

    if (fmt == FMT_INT || fmt == FMT_PERCENT) {
        whole = u32_divmod(uv + 50UL, 100UL, 0);
        frac = 0;
    } else {
        whole = u32_divmod(uv, 100UL, &frac);
    }

    if (neg && fmt == FMT_CURRENCY) { *p++ = '('; *p++ = '$'; }
    else {
        if (neg) *p++ = '-';
        if (fmt == FMT_CURRENCY) *p++ = '$';
    }

    if (whole == 0UL) {
        tmp[n++] = '0';
    } else {
        while (whole > 0UL) {
            uint32_t rem;
            whole = u32_divmod(whole, 10UL, &rem);
            tmp[n++] = (char)('0' + (uint8_t)rem);
        }
    }
    while (n) *p++ = tmp[--n];

    if (fmt == FMT_CURRENCY || fmt == FMT_FIXED || (fmt == FMT_GENERAL && frac != 0UL)) {
        uint32_t d1, d2;
        d1 = u32_divmod(frac, 10UL, &d2);
        *p++ = '.';
        *p++ = (char)('0' + (uint8_t)d1);
        *p++ = (char)('0' + (uint8_t)d2);
    }
    if (fmt == FMT_PERCENT) *p++ = '%';
    if (neg && fmt == FMT_CURRENCY) *p++ = ')';
    *p = '\0';
}

/* =========================================================================
 * Recursive-Descent Formula Evaluator (=SUM(B3:B10), AVG, MIN, MAX, IF...)
 * ========================================================================= */
static const char *s_ep;
static uint8_t     s_eerr;

static void ep_skip(void) { while (*s_ep == ' ') s_ep++; }

static int parse_cell_ref(const char **pp, uint8_t *oc, uint8_t *orow) {
    const char *p = *pp;
    uint8_t col, row = 0;
    if (*p == '$') p++;
    if (s_up(*p) < 'A' || s_up(*p) >= 'A' + GC_COLS) return 0;
    col = (uint8_t)(s_up(*p) - 'A');
    p++;
    if (*p == '$') p++;
    if (*p < '0' || *p > '9') return 0;
    while (*p >= '0' && *p <= '9') {
        row = (uint8_t)(row * 10 + (*p - '0'));
        p++;
    }
    if (row < 1 || row > GC_ROWS) return 0;
    *oc = col;
    *orow = (uint8_t)(row - 1);
    *pp = p;
    return 1;
}

static int32_t eval_expr(void);

static int32_t eval_func(const char *fname) {
    int32_t acc = 0, mn = 0, mx = 0;
    uint16_t cnt = 0;
    uint8_t is_sum   = (fname[0]=='S' && fname[1]=='U' && fname[2]=='M' && !fname[3]);
    uint8_t is_avg   = (fname[0]=='A' && fname[1]=='V' && fname[2]=='G' && !fname[3]);
    uint8_t is_min   = (fname[0]=='M' && fname[1]=='I' && fname[2]=='N' && !fname[3]);
    uint8_t is_max   = (fname[0]=='M' && fname[1]=='A' && fname[2]=='X' && !fname[3]);
    uint8_t is_cnt   = (fname[0]=='C' && fname[1]=='O' && fname[2]=='U' && fname[3]=='N' && fname[4]=='T');
    uint8_t is_abs   = (fname[0]=='A' && fname[1]=='B' && fname[2]=='S' && !fname[3]);
    uint8_t is_int   = (fname[0]=='I' && fname[1]=='N' && fname[2]=='T' && !fname[3]);
    uint8_t is_round = (fname[0]=='R' && fname[1]=='O' && fname[2]=='U' && fname[3]=='N' && fname[4]=='D');
    uint8_t is_if    = (fname[0]=='I' && fname[1]=='F' && !fname[2]);

    ep_skip();
    if (*s_ep != '(') { s_eerr = ERR_SYNTAX; return 0; }
    s_ep++;

    if (is_if) {
        int32_t cond = eval_expr();
        int32_t tv = 0, fv = 0;
        ep_skip();
        if (*s_ep == ',') { s_ep++; tv = eval_expr(); }
        ep_skip();
        if (*s_ep == ',') { s_ep++; fv = eval_expr(); }
        ep_skip();
        if (*s_ep == ')') s_ep++; else s_eerr = ERR_SYNTAX;
        return cond ? tv : fv;
    }

    if (is_abs || is_int || is_round) {
        int32_t v = eval_expr();
        ep_skip();
        if (*s_ep == ')') s_ep++; else s_eerr = ERR_SYNTAX;
        if (is_abs) return (v < 0) ? -v : v;
        if (is_int) {
            uint8_t neg = (v < 0);
            uint32_t w = u32_divmod(neg ? (uint32_t)(-v) : (uint32_t)v, 100UL, 0);
            w = u32_mul100(w);
            return neg ? -(int32_t)w : (int32_t)w;
        }
        /* ROUND */
        {
            uint8_t neg = (v < 0);
            uint32_t w = u32_divmod((neg ? (uint32_t)(-v) : (uint32_t)v) + 50UL, 100UL, 0);
            w = u32_mul100(w);
            return neg ? -(int32_t)w : (int32_t)w;
        }
    }

    if (!(is_sum || is_avg || is_min || is_max || is_cnt)) {
        s_eerr = ERR_SYNTAX;
        return 0;
    }

    while (*s_ep && *s_ep != ')') {
        const char *save = s_ep;
        uint8_t c1, r1, c2, r2;
        ep_skip();
        save = s_ep;
        if (parse_cell_ref(&s_ep, &c1, &r1)) {
            ep_skip();
            if (*s_ep == ':') {
                s_ep++;
                ep_skip();
                if (parse_cell_ref(&s_ep, &c2, &r2)) {
                    uint8_t r, c;
                    if (c1 > c2) { uint8_t t = c1; c1 = c2; c2 = t; }
                    if (r1 > r2) { uint8_t t = r1; r1 = r2; r2 = t; }
                    for (r = r1; r <= r2; r++) {
                        for (c = c1; c <= c2; c++) {
                            const gc_cell_t *cl = &s_grid[r][c];
                            if (cl->type == CELL_NUM || cl->type == CELL_FORMULA) {
                                int32_t v = cl->val;
                                acc += v;
                                if (cnt == 0 || v < mn) mn = v;
                                if (cnt == 0 || v > mx) mx = v;
                                cnt++;
                            }
                        }
                    }
                } else {
                    s_eerr = ERR_SYNTAX;
                }
            } else {
                s_ep = save;
                {
                    int32_t v = eval_expr();
                    acc += v;
                    if (cnt == 0 || v < mn) mn = v;
                    if (cnt == 0 || v > mx) mx = v;
                    cnt++;
                }
            }
        } else {
            int32_t v = eval_expr();
            acc += v;
            if (cnt == 0 || v < mn) mn = v;
            if (cnt == 0 || v > mx) mx = v;
            cnt++;
        }
        ep_skip();
        if (*s_ep == ',') s_ep++;
    }
    if (*s_ep == ')') s_ep++; else s_eerr = ERR_SYNTAX;

    if (is_sum) return acc;
    if (is_cnt) return (int32_t)u32_mul100((uint32_t)cnt);
    if (cnt == 0) return 0;
    if (is_min) return mn;
    if (is_max) return mx;
    /* AVG */
    return fp_div(acc, (int32_t)u32_mul100((uint32_t)cnt), &s_eerr);
}

static int32_t eval_factor(void) {
    ep_skip();
    if (*s_ep == '+') { s_ep++; return eval_factor(); }
    if (*s_ep == '-') { s_ep++; return -eval_factor(); }
    if (*s_ep == '(') {
        int32_t v;
        s_ep++;
        v = eval_expr();
        ep_skip();
        if (*s_ep == ')') s_ep++; else s_eerr = ERR_SYNTAX;
        return v;
    }
    if ((*s_ep >= '0' && *s_ep <= '9') || *s_ep == '.') {
        uint32_t whole = 0, frac = 0;
        uint8_t fd = 0;
        while (*s_ep >= '0' && *s_ep <= '9') {
            whole = u32_mul10(whole) + (uint32_t)(*s_ep - '0');
            s_ep++;
        }
        if (*s_ep == '.') {
            s_ep++;
            while (*s_ep >= '0' && *s_ep <= '9') {
                if (fd < 2) { frac = u32_mul10(frac) + (uint32_t)(*s_ep - '0'); fd++; }
                s_ep++;
            }
        }
        if (fd == 1) frac = u32_mul10(frac);
        return (int32_t)(u32_mul100(whole) + frac);
    }
    /* Function name or Cell Reference */
    {
        const char *save = s_ep;
        uint8_t c, r;
        char id[12];
        uint8_t n = 0;
        while ((s_up(*s_ep) >= 'A' && s_up(*s_ep) <= 'Z') && n < 10) {
            id[n++] = s_up(*s_ep++);
        }
        id[n] = '\0';
        ep_skip();
        if (n >= 2 && *s_ep == '(') {
            return eval_func(id);
        }
        s_ep = save;
        if (parse_cell_ref(&s_ep, &c, &r)) {
            const gc_cell_t *cl = &s_grid[r][c];
            if (cl->err) s_eerr = cl->err;
            return (cl->type == CELL_NUM || cl->type == CELL_FORMULA) ? cl->val : 0;
        }
    }
    s_eerr = ERR_SYNTAX;
    return 0;
}

static int32_t eval_term(void) {
    int32_t v = eval_factor();
    while (1) {
        ep_skip();
        if (*s_ep == '*') { s_ep++; v = fp_mul(v, eval_factor()); }
        else if (*s_ep == '/') {
            uint8_t d0 = 0;
            s_ep++;
            v = fp_div(v, eval_factor(), &d0);
            if (d0) s_eerr = ERR_DIV0;
        } else break;
    }
    return v;
}

static int32_t eval_add(void) {
    int32_t v = eval_term();
    while (1) {
        ep_skip();
        if (*s_ep == '+') { s_ep++; v += eval_term(); }
        else if (*s_ep == '-') { s_ep++; v -= eval_term(); }
        else break;
    }
    return v;
}

static int32_t eval_expr(void) {
    int32_t l = eval_add();
    ep_skip();
    if (*s_ep == '=' || *s_ep == '<' || *s_ep == '>') {
        char op1 = *s_ep++, op2 = 0;
        int32_t r;
        if (*s_ep == '=' || *s_ep == '>') op2 = *s_ep++;
        r = eval_add();
        if (op1 == '=') return (l == r) ? 100L : 0L;
        if (op1 == '<' && op2 == '>') return (l != r) ? 100L : 0L;
        if (op1 == '<' && op2 == '=') return (l <= r) ? 100L : 0L;
        if (op1 == '>' && op2 == '=') return (l >= r) ? 100L : 0L;
        if (op1 == '<') return (l < r) ? 100L : 0L;
        return (l > r) ? 100L : 0L;
    }
    return l;
}

static void gc_recalc_all(void) {
    uint8_t pass, r, c;
    for (pass = 0; pass < 3; pass++) {
        for (r = 0; r < GC_ROWS; r++) {
            for (c = 0; c < GC_COLS; c++) {
                gc_cell_t *cl = &s_grid[r][c];
                if (cl->type == CELL_FORMULA) {
                    const char *f = gc_cell_str(cl);
                    s_ep = (*f == '=') ? (f + 1) : f;
                    s_eerr = ERR_NONE;
                    cl->val = eval_expr();
                    cl->err = s_eerr;
                }
            }
        }
    }
}

/* Commit raw text into cell (c, r) */
static void gc_set_cell_raw(uint8_t c, uint8_t r, const char *raw) {
    gc_cell_t *cl = &s_grid[r][c];
    int32_t num = 0;
    uint8_t is_curr = 0, is_pct = 0;

    cl->err = ERR_NONE;
    if (!raw || !raw[0]) {
        cl->type = CELL_EMPTY;
        cl->val = 0;
        cl->str_off = 0xFFFF;
        cl->str_len = 0;
    } else if (raw[0] == '=') {
        cl->type = CELL_FORMULA;
        gc_cell_set_str(cl, raw);
    } else if (parse_fp_number(raw, &num, &is_curr, &is_pct)) {
        cl->type = CELL_NUM;
        cl->val = num;
        cl->str_off = 0xFFFF;
        cl->str_len = 0;
        if (is_curr) cl->fmt = FMT_CURRENCY;
        else if (is_pct) cl->fmt = FMT_PERCENT;
    } else {
        cl->type = CELL_TEXT;
        cl->val = 0;
        gc_cell_set_str(cl, raw);
    }
}

static void gc_get_cell_edit_str(uint8_t c, uint8_t r, char *out, uint16_t max_len) {
    const gc_cell_t *cl = &s_grid[r][c];
    if (cl->type == CELL_EMPTY) {
        out[0] = '\0';
    } else if (cl->type == CELL_TEXT || cl->type == CELL_FORMULA) {
        s_ncpy(out, gc_cell_str(cl), max_len);
    } else {
        format_fp_val(cl->val, cl->fmt, out);
    }
}

static void gc_sync_edit_bar(void) {
    gc_get_cell_edit_str(s_cur_c, s_cur_r, s_edit_buf, sizeof(s_edit_buf));
    s_edit_len = s_len(s_edit_buf);
    s_editing = 0;
}

/* =========================================================================
 * Default Interactive 'Budget' Sheet (Modeled After C64 geoCalc Screenshot!)
 * ========================================================================= */
static void load_budget_demo(void) {
    uint8_t r;
    s_zero(s_grid, sizeof(s_grid));
    for (r = 0; r < GC_ROWS; r++) {
        uint8_t c;
        for (c = 0; c < GC_COLS; c++) s_grid[r][c].str_off = 0xFFFF;
    }
    s_pool_used = 0;
    s_cpy(s_doc_title, "Budget");
    s_doc_path[0] = '\0';

    /* Row 1: Deduct 1 | People 2 */
    gc_set_cell_raw(0, 0, "Deduct"); s_grid[0][0].style = STYLE_ITALIC;
    gc_set_cell_raw(1, 0, "1");
    gc_set_cell_raw(2, 0, "People"); s_grid[0][2].style = STYLE_ITALIC;
    gc_set_cell_raw(3, 0, "2");

    /* Row 2: Column Titles */
    gc_set_cell_raw(0, 1, "Items");  s_grid[1][0].style = STYLE_BOLD | ALIGN_CENTER;
    gc_set_cell_raw(1, 1, "Cost");   s_grid[1][1].style = STYLE_BOLD | ALIGN_CENTER;
    gc_set_cell_raw(2, 1, "Deduct"); s_grid[1][2].style = STYLE_BOLD | ALIGN_CENTER;
    gc_set_cell_raw(3, 1, "Me");     s_grid[1][3].style = STYLE_BOLD | ALIGN_CENTER;
    gc_set_cell_raw(5, 1, "Wages");  s_grid[1][5].style = STYLE_BOLD;
    gc_set_cell_raw(6, 1, "$4.20");

    /* Rows 3..10: Expenses with live formulas */
    gc_set_cell_raw(0, 2, "Rent");     s_grid[2][0].style = STYLE_BOLD;
    gc_set_cell_raw(1, 2, "$345.00");
    gc_set_cell_raw(2, 2, "=B3/D1");   s_grid[2][2].fmt = FMT_CURRENCY;
    gc_set_cell_raw(3, 2, "=B3-C3");   s_grid[2][3].fmt = FMT_CURRENCY;
    gc_set_cell_raw(5, 2, "P.Hrs.");   s_grid[2][5].style = STYLE_BOLD;
    gc_set_cell_raw(6, 2, "21");

    gc_set_cell_raw(0, 3, "Phones");   s_grid[3][0].style = STYLE_BOLD;
    gc_set_cell_raw(1, 3, "$19.88");
    gc_set_cell_raw(2, 3, "=B4/D1");   s_grid[3][2].fmt = FMT_CURRENCY;
    gc_set_cell_raw(3, 3, "=B4-C4");   s_grid[3][3].fmt = FMT_CURRENCY;
    gc_set_cell_raw(5, 3, "Other");    s_grid[3][5].style = STYLE_BOLD;
    gc_set_cell_raw(6, 3, "$200.00");

    gc_set_cell_raw(0, 4, "Cable");    s_grid[4][0].style = STYLE_BOLD;
    gc_set_cell_raw(1, 4, "$31.95");
    gc_set_cell_raw(2, 4, "=B5/D1");   s_grid[4][2].fmt = FMT_CURRENCY;
    gc_set_cell_raw(3, 4, "=B5-C5");   s_grid[4][3].fmt = FMT_CURRENCY;

    gc_set_cell_raw(0, 5, "Food");     s_grid[5][0].style = STYLE_BOLD;
    gc_set_cell_raw(1, 5, "$200.00");
    gc_set_cell_raw(2, 5, "=B6/D1");   s_grid[5][2].fmt = FMT_CURRENCY;
    gc_set_cell_raw(3, 5, "=B6-C6");   s_grid[5][3].fmt = FMT_CURRENCY;
    gc_set_cell_raw(5, 5, "Earned");   s_grid[5][5].style = STYLE_BOLD;
    gc_set_cell_raw(6, 5, "=G2*G3*4"); s_grid[5][6].fmt = FMT_CURRENCY;

    gc_set_cell_raw(0, 6, "Electric"); s_grid[6][0].style = STYLE_BOLD;
    gc_set_cell_raw(1, 6, "$61.00");
    gc_set_cell_raw(2, 6, "=B7/D1");   s_grid[6][2].fmt = FMT_CURRENCY;
    gc_set_cell_raw(3, 6, "=B7-C7");   s_grid[6][3].fmt = FMT_CURRENCY;
    gc_set_cell_raw(5, 6, "Income");   s_grid[6][5].style = STYLE_BOLD;
    gc_set_cell_raw(6, 6, "=G6+G4");   s_grid[6][6].fmt = FMT_CURRENCY;

    gc_set_cell_raw(0, 7, "Gas");      s_grid[7][0].style = STYLE_BOLD;
    gc_set_cell_raw(1, 7, "$40.00");
    gc_set_cell_raw(2, 7, "$0.00");
    gc_set_cell_raw(3, 7, "=B8-C8");   s_grid[7][3].fmt = FMT_CURRENCY;
    gc_set_cell_raw(5, 7, "hrs/wk");   s_grid[7][5].style = STYLE_BOLD;
    gc_set_cell_raw(6, 7, "10");

    gc_set_cell_raw(0, 8, "Laundry");  s_grid[8][0].style = STYLE_BOLD;
    gc_set_cell_raw(1, 8, "$7.00");
    gc_set_cell_raw(2, 8, "$0.00");
    gc_set_cell_raw(3, 8, "=B9-C9");   s_grid[8][3].fmt = FMT_CURRENCY;
    gc_set_cell_raw(5, 8, "Entertai"); s_grid[8][5].style = STYLE_BOLD;
    gc_set_cell_raw(6, 8, "=G7-D12");  s_grid[8][6].fmt = FMT_CURRENCY;

    gc_set_cell_raw(0, 9, "Other");    s_grid[9][0].style = STYLE_BOLD;
    gc_set_cell_raw(1, 9, "($200.00)");
    gc_set_cell_raw(2, 9, "$0.00");
    gc_set_cell_raw(3, 9, "=B10-C10"); s_grid[9][3].fmt = FMT_CURRENCY;

    /* Row 12: Totals */
    gc_set_cell_raw(0, 11, "Totals");        s_grid[11][0].style = STYLE_BOLD;
    gc_set_cell_raw(1, 11, "=SUM(B3:B10)");  s_grid[11][1].fmt = FMT_CURRENCY;
    gc_set_cell_raw(2, 11, "=SUM(C3:C10)");  s_grid[11][2].fmt = FMT_CURRENCY;
    gc_set_cell_raw(3, 11, "=SUM(D3:D10)");  s_grid[11][3].fmt = FMT_CURRENCY;

    gc_recalc_all();
    gc_sel_single(0, 10); /* A11 */
    s_top_c = 0; s_top_r = 0;
    s_dirty = 0;
    gc_sync_edit_bar();
}

static void clear_sheet(void) {
    uint8_t r, c;
    s_zero(s_grid, sizeof(s_grid));
    for (r = 0; r < GC_ROWS; r++)
        for (c = 0; c < GC_COLS; c++) s_grid[r][c].str_off = 0xFFFF;
    s_pool_used = 0;
    gc_sel_single(0, 0);
    s_top_c = 0; s_top_r = 0;
    s_doc_path[0] = '\0';
    s_cpy(s_doc_title, "Worksheet 1");
    s_dirty = 0;
    gc_sync_edit_bar();
}

/* =========================================================================
 * VLIR Save/Load (.VLR, VLIR_TYPE_CALC) + .CSV Import/Export
 * ========================================================================= */
static const uint8_t s_calc_icon[GEOS_ICON_BYTES] = {
    0x7F,0xFF,0xFE, 0x40,0x00,0x02, 0x5F,0xFF,0xFA, 0x44,0x44,0x42,
    0x5F,0xFF,0xFA, 0x44,0x44,0x42, 0x5F,0xFF,0xFA, 0x44,0x44,0x42,
    0x5F,0xFF,0xFA, 0x44,0x44,0x42, 0x5F,0xFF,0xFA, 0x44,0x44,0x42,
    0x5F,0xFF,0xFA, 0x44,0x44,0x42, 0x5F,0xFF,0xFA, 0x40,0x00,0x02,
    0x7F,0xFF,0xFE, 0x3F,0xFF,0xFE, 0x00,0x00,0x00, 0x00,0x00,0x00,
    0x00,0x00,0x00
};

/* Binary record format: repeated [row, col, fmt, style, raw_len, raw_bytes...] */
static int save_vlir_sheet(const char *path) {
    uint16_t pos = 0;
    uint8_t r, c;
    char raw[64];

    if (g_api->vlir_create(path, VLIR_TYPE_CALC, "geoCalc", "geoCalc 16x32 Worksheet",
                           (const uint8_t __far *)s_calc_icon) != 0) {
        return -1;
    }

    for (r = 0; r < GC_ROWS; r++) {
        for (c = 0; c < GC_COLS; c++) {
            const gc_cell_t *cl = &s_grid[r][c];
            uint16_t rl;
            if (cl->type == CELL_EMPTY && cl->fmt == 0 && cl->style == 0) continue;
            gc_get_cell_edit_str(c, r, raw, sizeof(raw));
            rl = s_len(raw);
            if (pos + 5 + rl >= sizeof(s_io_buf)) break;
            s_io_buf[pos++] = r;
            s_io_buf[pos++] = c;
            s_io_buf[pos++] = cl->fmt;
            s_io_buf[pos++] = cl->style;
            s_io_buf[pos++] = (uint8_t)rl;
            {
                uint16_t k;
                for (k = 0; k < rl; k++) s_io_buf[pos++] = (uint8_t)raw[k];
            }
        }
    }
    return g_api->vlir_write_record(path, 0, (const void __far *)s_io_buf, pos);
}

static int load_vlir_sheet(const char *path) {
    int rd = g_api->vlir_read_record(path, 0, (void __far *)s_io_buf, sizeof(s_io_buf));
    uint16_t pos = 0;
    clear_sheet();
    s_ncpy(s_doc_path, path, sizeof(s_doc_path));
    if (rd > 0) {
        while (pos + 5 <= (uint16_t)rd) {
            uint8_t r = s_io_buf[pos++];
            uint8_t c = s_io_buf[pos++];
            uint8_t fmt = s_io_buf[pos++];
            uint8_t sty = s_io_buf[pos++];
            uint8_t rl = s_io_buf[pos++];
            char raw[64];
            uint8_t k;
            if (pos + rl > (uint16_t)rd) break;
            for (k = 0; k < rl && k < 63; k++) raw[k] = (char)s_io_buf[pos + k];
            raw[k] = '\0';
            pos += rl;
            if (r < GC_ROWS && c < GC_COLS) {
                gc_set_cell_raw(c, r, raw);
                s_grid[r][c].fmt = fmt;
                s_grid[r][c].style = sty;
            }
        }
    }
    gc_recalc_all();
    gc_sync_edit_bar();
    return 0;
}

static int export_csv(const char *path) {
    uint16_t pos = 0;
    uint8_t r, c, max_r = 0, max_c = 0;
    char val[64];

    for (r = 0; r < GC_ROWS; r++)
        for (c = 0; c < GC_COLS; c++)
            if (s_grid[r][c].type != CELL_EMPTY) {
                if (r > max_r) max_r = r;
                if (c > max_c) max_c = c;
            }

    for (r = 0; r <= max_r; r++) {
        for (c = 0; c <= max_c; c++) {
            const gc_cell_t *cl = &s_grid[r][c];
            if (cl->type == CELL_TEXT) s_ncpy(val, gc_cell_str(cl), sizeof(val));
            else if (cl->type == CELL_NUM || cl->type == CELL_FORMULA) format_fp_val(cl->val, cl->fmt, val);
            else val[0] = '\0';
            {
                uint16_t k = 0;
                while (val[k] && pos + 2 < sizeof(s_io_buf)) s_io_buf[pos++] = (uint8_t)val[k++];
            }
            if (c < max_c && pos + 2 < sizeof(s_io_buf)) s_io_buf[pos++] = ',';
        }
        if (pos + 2 < sizeof(s_io_buf)) s_io_buf[pos++] = '\n';
    }
    return (os_file_write(path, (const void __far *)s_io_buf, pos) == pos) ? 0 : -1;
}

static int import_csv(const char *path) {
    uint16_t rd = os_file_read(path, (void __far *)s_io_buf, sizeof(s_io_buf) - 1);
    uint16_t pos = 0;
    uint8_t r = 0, c = 0;
    char cell[64];
    uint8_t clen = 0;

    if (rd == 0) return -1;
    clear_sheet();
    while (pos < rd && r < GC_ROWS) {
        char ch = (char)s_io_buf[pos++];
        if (ch == '\r') continue;
        if (ch == ',' || ch == '\n') {
            cell[clen] = '\0';
            if (c < GC_COLS && clen > 0) gc_set_cell_raw(c, r, cell);
            clen = 0;
            if (ch == ',') c++;
            else { r++; c = 0; }
        } else if (clen < 62) {
            cell[clen++] = ch;
        }
    }
    if (clen > 0 && r < GC_ROWS && c < GC_COLS) {
        cell[clen] = '\0';
        gc_set_cell_raw(c, r, cell);
    }
    gc_recalc_all();
    gc_sync_edit_bar();
    return 0;
}

/* =========================================================================
 * Authentic C64 geoCalc Menus (geos | file | edit | options | display)
 * ========================================================================= */
#define CMD_ABOUT       101
#define CMD_DA_NOTEPAD  102
#define CMD_DA_CALC     103
#define CMD_DA_SYSINFO  104
#define CMD_QUIT        105

#define CMD_FILE_NEW    201
#define CMD_FILE_OPEN   202
#define CMD_FILE_SAVE   203
#define CMD_FILE_SAVEAS 204
#define CMD_FILE_IMPCSV 205
#define CMD_FILE_EXPCSV 206

#define CMD_EDIT_CUT    301
#define CMD_EDIT_COPY   302
#define CMD_EDIT_PASTE  303
#define CMD_EDIT_CLEAR  304

#define CMD_OPT_SUM     401
#define CMD_OPT_AVG     402
#define CMD_OPT_COPYTXT 403
#define CMD_OPT_PASTEXT 404
#define CMD_OPT_RECALC  405

#define CMD_DSP_GEN     501
#define CMD_DSP_CURR    502
#define CMD_DSP_FIXED   503
#define CMD_DSP_INT     504
#define CMD_DSP_PCT     505
#define CMD_DSP_PLAIN   506
#define CMD_DSP_BOLD    507
#define CMD_DSP_ITALIC  508
#define CMD_DSP_GRID    509

static const geos_fmenu_item_t s_m_app[] = {
    { "About geoCalc",  CMD_ABOUT,      1 },
    { 0,                0,              0 },
    { "Quit to deskTop",CMD_QUIT,       1 }
};

static const geos_fmenu_item_t s_m_file[] = {
    { "New Worksheet",  CMD_FILE_NEW,    1 },
    { "Open .VLR...",   CMD_FILE_OPEN,   1 },
    { "Save",           CMD_FILE_SAVE,   1 },
    { "Save As...",     CMD_FILE_SAVEAS, 1 },
    { 0,                0,               0 },
    { "Import .CSV...", CMD_FILE_IMPCSV, 1 },
    { "Export .CSV...", CMD_FILE_EXPCSV, 1 }
};

static const geos_fmenu_item_t s_m_edit[] = {
    { "Cut   (Ctrl+X)", CMD_EDIT_CUT,    1 },
    { "Copy  (Ctrl+C)", CMD_EDIT_COPY,   1 },
    { "Paste (Ctrl+V)", CMD_EDIT_PASTE,  1 },
    { 0,                0,               0 },
    { "Clear Cell",     CMD_EDIT_CLEAR,  1 }
};

static const geos_fmenu_item_t s_m_opt[] = {
    { "Insert =SUM()",    CMD_OPT_SUM,     1 },
    { "Insert =AVG()",    CMD_OPT_AVG,     1 },
    { 0,                  0,               0 },
    { "Copy Text Scrap",  CMD_OPT_COPYTXT, 1 },
    { "Paste Text Scrap", CMD_OPT_PASTEXT, 1 },
    { 0,                  0,               0 },
    { "Recalculate",      CMD_OPT_RECALC,  1 }
};

static const geos_fmenu_item_t s_m_dsp[] = {
    { "Format: General",  CMD_DSP_GEN,    1 },
    { "Format: $0.00",    CMD_DSP_CURR,   1 },
    { "Format: 0.00",     CMD_DSP_FIXED,  1 },
    { "Format: Integer",  CMD_DSP_INT,    1 },
    { "Format: Percent",  CMD_DSP_PCT,    1 },
    { 0,                  0,              0 },
    { "Style: Plain",     CMD_DSP_PLAIN,  1 },
    { "Style: Bold",      CMD_DSP_BOLD,   1 },
    { "Style: Italic",    CMD_DSP_ITALIC, 1 },
    { "Grid Lines ON/OFF",CMD_DSP_GRID,   1 }
};

#define MENU_COUNT 5
static geos_fmenu_t s_menus[MENU_COUNT] = {
    { "geos",    0, 0,  3, s_m_app  },
    { "file",    0, 0,  7, s_m_file },
    { "edit",    0, 0,  5, s_m_edit },
    { "options", 0, 0,  7, s_m_opt  },
    { "display", 0, 0, 10, s_m_dsp  }
};

/* =========================================================================
 * Authentic C64 geoCalc Chrome & Grid Renderer
 * ========================================================================= */
static const char *doc_title_short(void) {
    const char *p = s_doc_path, *last = s_doc_path;
    if (!s_doc_path[0]) return s_doc_title[0] ? s_doc_title : "Budget";
    while (*p) {
        if (*p == '/' || *p == ':') last = p + 1;
        p++;
    }
    return last[0] ? last : "Budget";
}

static void draw_top_bar_chrome(void) {
    int16_t menu_end, y;
    uint8_t i;

    g_api->menu_draw_bar(s_menus, MENU_COUNT, -1);

    /* Dotted vertical dividers between menu items */
    for (i = 1; i < MENU_COUNT; i++) {
        int16_t dx = s_menus[i].x - 1;
        for (y = 2; y < GEOS_MENU_BAR_H - 2; y += 2) g_api->putpixel(dx, y, 0);
    }
    menu_end = s_menus[MENU_COUNT - 1].x + s_menus[MENU_COUNT - 1].w + 2;
    g_api->vline(menu_end, 0, GEOS_MENU_BAR_H, 0);

    if (menu_end + 1 < 570) {
        g_api->rect_fill(menu_end + 1, 0, 570 - (menu_end + 1), GEOS_MENU_BAR_H, PAT_GRAY50);
    }

    /* Classic GEOS striped document title tab */
    {
        int16_t tx = 368, tw = 196, ty = 1, th = 13;
        char tbuf[32];
        int16_t lw, lx;

        s_ncpy(tbuf, doc_title_short(), sizeof(tbuf) - 2);
        if (s_dirty) s_cat(tbuf, "*");
        lw = g_api->text_width(tbuf);
        lx = tx + ((tw - lw) >> 1);

        g_api->rect_fill(tx + 2, ty + 1, tw - 4, th - 1, PAT_WHITE);
        g_api->hline(tx + 3, ty, tw - 6, 0);
        g_api->putpixel(tx + 2, ty + 1, 0); g_api->putpixel(tx + 1, ty + 2, 0);
        g_api->putpixel(tx + tw - 3, ty + 1, 0); g_api->putpixel(tx + tw - 2, ty + 2, 0);
        g_api->vline(tx, ty + 3, th - 3, 0);
        g_api->vline(tx + tw - 1, ty + 3, th - 3, 0);
        for (y = ty + 2; y < ty + th; y += 2) {
            int16_t inset = (y == ty + 2) ? 2 : 1;
            g_api->hline(tx + inset, y, tw - (inset << 1), 0);
        }
        g_api->rect_fill(lx - 8, ty + 2, lw + 16, th - 3, PAT_WHITE);
        g_api->draw_text_clip(lx, ty + 3, tw - 20, tbuf, 0);
    }
}

static void draw_edit_bar(void) {
    char coord[8];
    int16_t ew;

    g_api->rect_fill(0, EDIT_Y, GEOS_W, EDIT_H, PAT_WHITE);
    g_api->hline(0, EDIT_Y + EDIT_H - 1, GEOS_W, 0);

    /* Active cell coordinate (e.g. A11) */
    gc_cell_coord(s_cur_c, s_cur_r, coord);
    draw_styled_cell_text(6, EDIT_Y + 2, 34, coord, STYLE_BOLD);

    /* Restore/Cancel [X] icon (x = 46..58) */
    g_api->rect_frame(46, EDIT_Y + 1, 13, 10, 0);
    g_api->line(49, EDIT_Y + 3, 55, EDIT_Y + 8, 0);
    g_api->line(55, EDIT_Y + 3, 49, EDIT_Y + 8, 0);

    /* Enter/Accept [OK] checkmark icon (x = 62..74) */
    g_api->rect_frame(62, EDIT_Y + 1, 13, 10, 0);
    g_api->line(64, EDIT_Y + 6, 67, EDIT_Y + 8, 0);
    g_api->line(67, EDIT_Y + 8, 72, EDIT_Y + 3, 0);

    /* Formula / Value text + live cursor */
    g_api->draw_text_clip(80, EDIT_Y + 2, GEOS_W - 88, s_edit_buf, 0);
    ew = g_api->text_width(s_edit_buf);
    if (80 + ew < GEOS_W - 6) {
        g_api->vline(80 + ew + 1, EDIT_Y + 2, 9, 0);
    }
}

static void draw_grid(void) {
    uint8_t __far *fb = g_api->fb_ptr();
    int16_t y, x;
    uint8_t vc, vr;
    uint8_t sc0, sr0, sc1, sr1, multi;

    gc_get_sel(&sc0, &sr0, &sc1, &sr1);
    multi = gc_is_multi_sel();

    /* Clear grid interior */
    g_api->rect_fill(0, GRID_Y, GEOS_W, BOT_Y - GRID_Y, PAT_WHITE);

    /* Top-left striped corner box (0..31, 27..38) */
    for (y = GRID_Y + 2; y < GRID_Y + COL_HDR_H; y += 2) {
        g_api->hline(2, y, ROW_HDR_W - 4, 0);
    }
    g_api->hline(0, GRID_Y + COL_HDR_H - 1, GEOS_W, 0);
    g_api->vline(ROW_HDR_W - 1, GRID_Y, BOT_Y - GRID_Y, 0);

    /* Column headers (A..H, scrolling up to P) */
    for (vc = 0; vc < GC_VIS_COLS; vc++) {
        uint8_t c = (uint8_t)(s_top_c + vc);
        int16_t cx = ROW_HDR_W + (int16_t)vc * CELL_W;
        char lbl[2];
        lbl[0] = (char)('A' + c); lbl[1] = '\0';
        g_api->vline(cx, GRID_Y, COL_HDR_H, 0);
        draw_styled_cell_text(cx + (CELL_W >> 1) - 3, GRID_Y + 2, 12, lbl, STYLE_BOLD);
        if (multi && c >= sc0 && c <= sc1) {
            g_api->rect_invert(cx + 1, GRID_Y, CELL_W - 1, COL_HDR_H - 1);
        }
    }

    /* Row headers + dotted gridlines + cell values */
    for (vr = 0; vr < GC_VIS_ROWS; vr++) {
        uint8_t r = (uint8_t)(s_top_r + vr);
        int16_t ry = GRID_Y + COL_HDR_H + (int16_t)vr * CELL_H;
        char rnum[6];
        int16_t rw;

        /* Row header number (right-aligned bold) */
        u16_str((uint16_t)(r + 1), rnum);
        rw = styled_text_w(rnum, STYLE_BOLD);
        draw_styled_cell_text(ROW_HDR_W - rw - 4, ry + 2, ROW_HDR_W - 4, rnum, STYLE_BOLD);
        g_api->hline(0, ry + CELL_H - 1, ROW_HDR_W, 0);
        if (multi && r >= sr0 && r <= sr1) {
            g_api->rect_invert(0, ry, ROW_HDR_W - 1, CELL_H - 1);
        }

        /* Dotted horizontal gridline directly into framebuffer */
        if (s_show_grid) {
            uint16_t row_off = (uint16_t)(((uint16_t)(ry + CELL_H - 1) << 6) +
                                          ((uint16_t)(ry + CELL_H - 1) << 4));
            for (x = ROW_HDR_W; x < GEOS_W; x += 2) {
                fb[row_off + ((uint16_t)x >> 3)] &= (uint8_t)~(0x80 >> (x & 7));
            }
        }

        /* Render cells on this row */
        for (vc = 0; vc < GC_VIS_COLS; vc++) {
            uint8_t c = (uint8_t)(s_top_c + vc);
            int16_t cx = ROW_HDR_W + (int16_t)vc * CELL_W;
            const gc_cell_t *cl = &s_grid[r][c];
            char disp[40];

            /* Dotted vertical gridline */
            if (s_show_grid && vc > 0) {
                for (y = ry; y < ry + CELL_H; y += 2) {
                    uint16_t ro = (uint16_t)(((uint16_t)y << 6) + ((uint16_t)y << 4));
                    fb[ro + ((uint16_t)cx >> 3)] &= (uint8_t)~(0x80 >> (cx & 7));
                }
            }

            if (cl->type != CELL_EMPTY) {
                uint8_t aln = (uint8_t)(cl->style & ALIGN_MASK);
                int16_t tw, tx;
                if (cl->err == ERR_DIV0) s_cpy(disp, "#DIV/0!");
                else if (cl->err == ERR_SYNTAX) s_cpy(disp, "#ERR!");
                else if (cl->type == CELL_TEXT) s_ncpy(disp, gc_cell_str(cl), sizeof(disp));
                else format_fp_val(cl->val, cl->fmt, disp);

                if (aln == ALIGN_AUTO) {
                    aln = (cl->type == CELL_TEXT && !cl->err) ? ALIGN_LEFT : ALIGN_RIGHT;
                }
                tw = styled_text_w(disp, cl->style);
                if (aln == ALIGN_RIGHT) {
                    tx = cx + CELL_W - tw - 4;
                    if (tx < cx + 2) tx = cx + 2;
                } else if (aln == ALIGN_CENTER) {
                    tx = cx + ((CELL_W - tw) >> 1);
                    if (tx < cx + 2) tx = cx + 2;
                } else {
                    tx = cx + 3;
                }
                draw_styled_cell_text(tx, ry + 2, CELL_W - 4, disp, cl->style);
            }

            /* Active cell crisp double-outline highlight; other selected cells inverted */
            if (c == s_cur_c && r == s_cur_r) {
                g_api->rect_frame(cx, ry, CELL_W, CELL_H, 0);
                g_api->rect_frame(cx + 1, ry + 1, CELL_W - 2, CELL_H - 2, 0);
            } else if (multi && c >= sc0 && c <= sc1 && r >= sr0 && r <= sr1) {
                g_api->rect_invert(cx + 1, ry + 1, CELL_W - 2, CELL_H - 2);
            }
        }
    }
    g_api->dirty_add(0, GRID_Y, GEOS_W, BOT_Y - GRID_Y);
}

static void draw_bottom_bar(void) {
    const gc_cell_t *cl = &s_grid[s_cur_r][s_cur_c];
    static const char *fmt_names[5] = { "General", "Currency", "Fixed", "Integer", "Percent" };

    g_api->rect_fill(0, BOT_Y, GEOS_W, BOT_H, PAT_WHITE);
    g_api->hline(0, BOT_Y, GEOS_W, 0);

    /* Quick format/style mini icons (left) */
    g_api->draw_button(4,  BOT_Y + 1, 18, 11, "$", (uint8_t)(cl->fmt == FMT_CURRENCY));
    g_api->draw_button(24, BOT_Y + 1, 18, 11, "%", (uint8_t)(cl->fmt == FMT_PERCENT));
    g_api->draw_button(46, BOT_Y + 1, 18, 11, "B", (uint8_t)((cl->style & STYLE_BOLD) != 0));
    g_api->draw_button(66, BOT_Y + 1, 18, 11, "I", (uint8_t)((cl->style & STYLE_ITALIC) != 0));

    {
        char info[64];
        if (gc_is_multi_sel()) {
            uint8_t c0, r0, c1, r1;
            char a[8], b[8], nb[8];
            gc_get_sel(&c0, &r0, &c1, &r1);
            gc_cell_coord(c0, r0, a);
            gc_cell_coord(c1, r1, b);
            s_cpy(info, "Sel: ");
            s_cat(info, a); s_cat(info, ":"); s_cat(info, b);
            s_cat(info, " (");
            u16_str((uint16_t)(c1 - c0 + 1), nb); s_cat(info, nb);
            s_cat(info, "x");
            u16_str((uint16_t)(r1 - r0 + 1), nb); s_cat(info, nb);
            s_cat(info, ")  |  Ctrl+C/X/V");
        } else {
            s_cpy(info, "Fmt: ");
            s_cat(info, fmt_names[cl->fmt < 5 ? cl->fmt : 0]);
            s_cat(info, "  |  Enter=Commit  Shift+Arrows=Select");
        }
        g_api->draw_text_clip(94, BOT_Y + 3, 450, info, 0);
    }

    /* 4 Classic geoCalc Paging/Scroll Arrows (bottom-right: Up, Down, Left, Right) */
    g_api->draw_button(556, BOT_Y + 1, 19, 11, "^", 0);
    g_api->draw_button(577, BOT_Y + 1, 19, 11, "v", 0);
    g_api->draw_button(598, BOT_Y + 1, 19, 11, "<", 0);
    g_api->draw_button(619, BOT_Y + 1, 19, 11, ">", 0);
}

static void draw_all(void) {
    draw_top_bar_chrome();
    draw_edit_bar();
    draw_grid();
    draw_bottom_bar();
    g_api->bg_capture_all();
    g_api->flush();
}

static void ensure_cur_visible(void) {
    if (s_cur_c < s_top_c) s_top_c = s_cur_c;
    if (s_cur_c >= s_top_c + GC_VIS_COLS) s_top_c = (uint8_t)(s_cur_c - GC_VIS_COLS + 1);
    if (s_cur_r < s_top_r) s_top_r = s_cur_r;
    if (s_cur_r >= s_top_r + GC_VIS_ROWS) s_top_r = (uint8_t)(s_cur_r - GC_VIS_ROWS + 1);
}

static void commit_edit(void) {
    if (!s_editing) return;
    s_edit_buf[s_edit_len] = '\0';
    gc_set_cell_raw(s_cur_c, s_cur_r, s_edit_buf);
    gc_recalc_all();
    s_dirty = 1;
    gc_sync_edit_bar();
}

static int dispatch_cmd(uint16_t cmd) {
    gc_cell_t *cl = &s_grid[s_cur_r][s_cur_c];
    switch (cmd) {
    case CMD_ABOUT:
        g_api->dlg_alert("About geoCalc",
                         "hobbyOS GEOS 1-Bit Spreadsheet (INT 0x60)",
                         "16x32 Grid | Fixed-Point | Formulas | VLIR/CSV");
        break;
    case CMD_DA_NOTEPAD: g_api->da_notepad(0); break;
    case CMD_DA_CALC:    g_api->da_calculator(); break;
    case CMD_DA_SYSINFO: g_api->da_sysinfo(); break;
    case CMD_QUIT:       return 1;
    case CMD_FILE_NEW:
        clear_sheet();
        draw_all();
        break;
    case CMD_FILE_OPEN:
        {
            char p[80];
            if (s_doc_path[0]) s_ncpy(p, s_doc_path, sizeof(p));
            else geos_path("BUDGET.VLR", p, sizeof(p));
            if (g_api->dlg_input("Open Worksheet", "VLIR (.VLR) path:", p, sizeof(p)) && p[0]) {
                load_vlir_sheet(p);
                draw_all();
            }
        }
        break;
    case CMD_FILE_SAVE:
        if (!s_doc_path[0]) {
            geos_path("BUDGET.VLR", s_doc_path, sizeof(s_doc_path));
            if (!g_api->dlg_input("Save Worksheet", "Save as (.VLR):", s_doc_path, sizeof(s_doc_path))) {
                s_doc_path[0] = '\0';
                break;
            }
        }
        if (save_vlir_sheet(s_doc_path) == 0) {
            s_dirty = 0; draw_all();
            g_api->dlg_alert("Saved", "Saved geoCalc VLIR worksheet:", s_doc_path);
        } else g_api->dlg_alert("Save Failed", "Could not write file:", s_doc_path);
        break;
    case CMD_FILE_SAVEAS:
        {
            char p[80];
            if (s_doc_path[0]) s_ncpy(p, s_doc_path, sizeof(p));
            else geos_path("BUDGET.VLR", p, sizeof(p));
            if (g_api->dlg_input("Save As", "VLIR (.VLR) path:", p, sizeof(p)) && p[0]) {
                s_ncpy(s_doc_path, p, sizeof(s_doc_path));
                if (save_vlir_sheet(s_doc_path) == 0) {
                    s_dirty = 0; draw_all();
                    g_api->dlg_alert("Saved", "Saved geoCalc VLIR worksheet:", s_doc_path);
                } else g_api->dlg_alert("Save Failed", "Could not write file:", s_doc_path);
            }
        }
        break;
    case CMD_FILE_IMPCSV:
        {
            char p[80]; geos_path("SHEET.CSV", p, sizeof(p));
            if (g_api->dlg_input("Import CSV", "Input .CSV path:", p, sizeof(p)) && p[0]) {
                if (import_csv(p) == 0) draw_all();
                else g_api->dlg_alert("Import Failed", "Could not read:", p);
            }
        }
        break;
    case CMD_FILE_EXPCSV:
        {
            char p[80]; geos_path("SHEET.CSV", p, sizeof(p));
            if (g_api->dlg_input("Export CSV", "Output .CSV path:", p, sizeof(p)) && p[0]) {
                if (export_csv(p) == 0) g_api->dlg_alert("Exported", "Wrote CSV file:", p);
                else g_api->dlg_alert("Export Failed", "Could not write:", p);
            }
        }
        break;
    case CMD_EDIT_CUT:
    case CMD_EDIT_COPY:
        {
            uint8_t c0, r0, c1, r1, r, c;
            uint16_t pos = 0;
            char raw[64];

            gc_get_sel(&c0, &r0, &c1, &r1);
            s_clip_src_c = c0;
            s_clip_src_r = r0;
            s_clip_w = (uint8_t)(c1 - c0 + 1);
            s_clip_h = (uint8_t)(r1 - r0 + 1);

            for (r = r0; r <= r1; r++) {
                for (c = c0; c <= c1; c++) {
                    gc_cell_t *sc = &s_grid[r][c];
                    if (sc->type != CELL_EMPTY || sc->fmt != 0 || sc->style != 0) {
                        uint16_t rl, k;
                        gc_get_cell_edit_str(c, r, raw, sizeof(raw));
                        rl = s_len(raw);
                        if (pos + 5 + rl <= CLIP_BUF_MAX) {
                            s_clip_buf[pos++] = (uint8_t)(r - r0);
                            s_clip_buf[pos++] = (uint8_t)(c - c0);
                            s_clip_buf[pos++] = sc->fmt;
                            s_clip_buf[pos++] = sc->style;
                            s_clip_buf[pos++] = (uint8_t)rl;
                            for (k = 0; k < rl; k++) s_clip_buf[pos++] = (uint8_t)raw[k];
                        }
                    }
                    if (cmd == CMD_EDIT_CUT) {
                        gc_set_cell_raw(c, r, "");
                        sc->fmt = 0;
                        sc->style = 0;
                    }
                }
            }
            s_clip_len = pos;
            s_clip_valid = 1;
            if (cmd == CMD_EDIT_CUT) {
                gc_recalc_all(); s_dirty = 1; gc_sync_edit_bar(); draw_all();
            }
        }
        break;
    case CMD_EDIT_PASTE:
        if (s_clip_valid) {
            uint8_t c0, r0, c1, r1, end_c, end_r, r, c;
            int16_t shift_c, shift_r;
            uint16_t pos = 0;

            gc_get_sel(&c0, &r0, &c1, &r1);
            end_c = (uint8_t)(c0 + s_clip_w - 1);
            if (end_c >= GC_COLS) end_c = GC_COLS - 1;
            end_r = (uint8_t)(r0 + s_clip_h - 1);
            if (end_r >= GC_ROWS) end_r = GC_ROWS - 1;

            /* Clear destination rectangle so empty copied cells overwrite old data */
            for (r = r0; r <= end_r; r++) {
                for (c = c0; c <= end_c; c++) {
                    gc_set_cell_raw(c, r, "");
                    s_grid[r][c].fmt = 0;
                    s_grid[r][c].style = 0;
                }
            }

            shift_c = (int16_t)c0 - (int16_t)s_clip_src_c;
            shift_r = (int16_t)r0 - (int16_t)s_clip_src_r;

            while (pos + 5 <= s_clip_len) {
                uint8_t dr  = s_clip_buf[pos++];
                uint8_t dc  = s_clip_buf[pos++];
                uint8_t fmt = s_clip_buf[pos++];
                uint8_t sty = s_clip_buf[pos++];
                uint8_t rl  = s_clip_buf[pos++];
                char raw[64], adj[64];
                uint8_t k, tc, tr;

                if (pos + rl > s_clip_len) break;
                for (k = 0; k < rl && k < 63; k++) raw[k] = (char)s_clip_buf[pos + k];
                raw[k] = '\0';
                pos += rl;

                tc = (uint8_t)(c0 + dc);
                tr = (uint8_t)(r0 + dr);
                if (tc < GC_COLS && tr < GC_ROWS) {
                    if (raw[0] == '=') {
                        gc_adjust_formula(raw, shift_c, shift_r, adj, sizeof(adj));
                        gc_set_cell_raw(tc, tr, adj);
                    } else {
                        gc_set_cell_raw(tc, tr, raw);
                    }
                    s_grid[tr][tc].fmt = fmt;
                    s_grid[tr][tc].style = sty;
                }
            }
            s_anchor_c = end_c; s_anchor_r = end_r;
            s_cur_c = c0; s_cur_r = r0;
            ensure_cur_visible();
            gc_recalc_all(); s_dirty = 1; gc_sync_edit_bar(); draw_all();
        }
        break;
    case CMD_EDIT_CLEAR:
        gc_set_cell_raw(s_cur_c, s_cur_r, "");
        gc_recalc_all(); s_dirty = 1; gc_sync_edit_bar(); draw_all();
        break;
    case CMD_OPT_SUM:
        s_cpy(s_edit_buf, "=SUM("); s_edit_len = 5; s_editing = 1;
        draw_edit_bar(); g_api->flush();
        break;
    case CMD_OPT_AVG:
        s_cpy(s_edit_buf, "=AVG("); s_edit_len = 5; s_editing = 1;
        draw_edit_bar(); g_api->flush();
        break;
    case CMD_OPT_COPYTXT:
        {
            uint8_t c0, r0, c1, r1, r, c;
            uint16_t pos = 0;
            char txt[64];

            gc_get_sel(&c0, &r0, &c1, &r1);
            for (r = r0; r <= r1; r++) {
                for (c = c0; c <= c1; c++) {
                    const gc_cell_t *sc = &s_grid[r][c];
                    uint16_t k = 0;
                    if (sc->type == CELL_TEXT) s_ncpy(txt, gc_cell_str(sc), sizeof(txt));
                    else if (sc->type == CELL_NUM || sc->type == CELL_FORMULA) format_fp_val(sc->val, sc->fmt, txt);
                    else txt[0] = '\0';
                    while (txt[k] && pos + 2 < sizeof(s_io_buf)) s_io_buf[pos++] = (uint8_t)txt[k++];
                    if (c < c1 && pos + 2 < sizeof(s_io_buf)) s_io_buf[pos++] = '\t';
                }
                if (r < r1 && pos + 2 < sizeof(s_io_buf)) s_io_buf[pos++] = '\n';
            }
            if (pos > 0) g_api->scrap_write_text((const char __far *)s_io_buf, pos);
        }
        break;
    case CMD_OPT_PASTEXT:
        {
            int rd = g_api->scrap_read_text((char __far *)s_io_buf, sizeof(s_io_buf) - 1);
            if (rd > 0) {
                uint16_t pos = 0;
                uint8_t c0, r0, c1, r1, r, c;
                char cell[64];
                uint8_t clen = 0;

                gc_get_sel(&c0, &r0, &c1, &r1);
                r = r0; c = c0;
                while (pos < (uint16_t)rd && r < GC_ROWS) {
                    char ch = (char)s_io_buf[pos++];
                    if (ch == '\r') continue;
                    if (ch == '\t' || ch == '\n') {
                        cell[clen] = '\0';
                        if (c < GC_COLS && clen > 0) gc_set_cell_raw(c, r, cell);
                        clen = 0;
                        if (ch == '\t') c++;
                        else { r++; c = c0; }
                    } else if (clen < 62) {
                        cell[clen++] = ch;
                    }
                }
                if (clen > 0 && r < GC_ROWS && c < GC_COLS) {
                    cell[clen] = '\0';
                    gc_set_cell_raw(c, r, cell);
                }
                gc_recalc_all(); s_dirty = 1; gc_sync_edit_bar(); draw_all();
            }
        }
        break;
    case CMD_OPT_RECALC:  gc_recalc_all(); draw_all(); break;
    case CMD_DSP_GEN:     cl->fmt = FMT_GENERAL;  s_dirty = 1; draw_all(); break;
    case CMD_DSP_CURR:    cl->fmt = FMT_CURRENCY; s_dirty = 1; draw_all(); break;
    case CMD_DSP_FIXED:   cl->fmt = FMT_FIXED;    s_dirty = 1; draw_all(); break;
    case CMD_DSP_INT:     cl->fmt = FMT_INT;      s_dirty = 1; draw_all(); break;
    case CMD_DSP_PCT:     cl->fmt = FMT_PERCENT;  s_dirty = 1; draw_all(); break;
    case CMD_DSP_PLAIN:   cl->style &= (uint8_t)~(STYLE_BOLD | STYLE_ITALIC); s_dirty = 1; draw_all(); break;
    case CMD_DSP_BOLD:    cl->style ^= STYLE_BOLD;   s_dirty = 1; draw_all(); break;
    case CMD_DSP_ITALIC:  cl->style ^= STYLE_ITALIC; s_dirty = 1; draw_all(); break;
    case CMD_DSP_GRID:    s_show_grid ^= 1; draw_all(); break;
    }
    return 0;
}

void app_main(void) {
    const char *args = os_get_args();
#ifdef GEOS_SELF_TEST
    uint8_t self_test = 0;
#endif

    g_api = geos_api_connect();
    if (!g_api) {
        os_puts("GEOCALC.GEO requires hobbyOS GEOS (run 'geos').\n");
        os_exit(1);
    }

    load_bsw_font();

#ifdef GEOS_SELF_TEST
    if (args && args[0] == '/' && (args[1] == 't' || args[1] == 'T')) {
        self_test = 1;
        load_budget_demo();
    } else
#endif
    if (args && args[0]) {
        load_vlir_sheet(args);
    } else {
        load_budget_demo();
    }

    g_api->menu_layout(s_menus, MENU_COUNT);
    draw_all();
    g_api->cursor_show();

#ifdef GEOS_SELF_TEST
    if (self_test) {
        char tp[80];
        /* Verify live Budget formulas: B12=$504.83, C12=$328.92, D12=$175.92, G6=$352.80, G7=$552.80 */
        if (s_grid[11][1].val != 50483L || s_grid[11][2].val != 32892L ||
            s_grid[11][3].val != 17591L && s_grid[11][3].val != 17592L ||
            s_grid[5][6].val != 35280L || s_grid[6][6].val != 55280L) {
            g_api->app_exit(1);
        }
        geos_path("CTEST.VLR", tp, sizeof(tp));
        if (save_vlir_sheet(tp) != 0) { g_api->app_exit(1); }
        clear_sheet();
        load_vlir_sheet(tp);
        os_file_delete(tp);
        if (s_grid[11][1].val != 50483L) { g_api->app_exit(1); }

        /* Verify multi-cell Copy/Paste with relative & absolute formula adjustment */
        s_anchor_c = 1; s_anchor_r = 2; /* B3:D4 (3 cols x 2 rows) */
        s_cur_c = 3; s_cur_r = 3;
        dispatch_cmd(CMD_EDIT_COPY);
        gc_sel_single(4, 13); /* E14 (+3 cols, +11 rows) */
        dispatch_cmd(CMD_EDIT_PASTE);
        /* E14 should be $345.00, F14 should be =E14/G12, G14 should be =E14-F14 */
        if (s_grid[13][4].val != 34500L || s_grid[13][4].fmt != FMT_CURRENCY) {
            os_puts("GEOCALC TEST FAIL: paste value/fmt\n");
            g_api->app_exit(2);
        }
        {
            const char *f1 = gc_cell_str(&s_grid[13][5]);
            const char *f2 = gc_cell_str(&s_grid[13][6]);
            if (f1[0] != '=' || f1[1] != 'E' || f1[2] != '1' || f1[3] != '4' ||
                f1[4] != '/' || f1[5] != 'G' || f1[6] != '1' || f1[7] != '2') {
                os_puts("GEOCALC TEST FAIL: rel formula 1\n");
                g_api->app_exit(3);
            }
            if (f2[0] != '=' || f2[1] != 'E' || f2[2] != '1' || f2[3] != '4' ||
                f2[4] != '-' || f2[5] != 'F' || f2[6] != '1' || f2[7] != '4') {
                os_puts("GEOCALC TEST FAIL: rel formula 2\n");
                g_api->app_exit(4);
            }
        }
        /* Verify $ absolute reference lock vs relative reference */
        gc_set_cell_raw(0, 14, "=$B$3+B3"); /* A15 */
        gc_sel_single(0, 14);
        dispatch_cmd(CMD_EDIT_COPY);
        gc_sel_single(2, 16); /* C17 (+2 cols, +2 rows) -> =$B$3+D5 */
        dispatch_cmd(CMD_EDIT_PASTE);
        {
            const char *fa = gc_cell_str(&s_grid[16][2]);
            if (fa[0] != '=' || fa[1] != '$' || fa[2] != 'B' || fa[3] != '$' ||
                fa[4] != '3' || fa[5] != '+' || fa[6] != 'D' || fa[7] != '5') {
                os_puts("GEOCALC TEST FAIL: abs ref\n");
                g_api->app_exit(5);
            }
        }
        /* Verify multi-cell Cut clears source and pastes to destination */
        s_anchor_c = 4; s_anchor_r = 13; /* E14:G15 */
        s_cur_c = 6; s_cur_r = 14;
        dispatch_cmd(CMD_EDIT_CUT);
        if (s_grid[13][4].type != CELL_EMPTY || s_grid[14][6].type != CELL_EMPTY) {
            os_puts("GEOCALC TEST FAIL: cut clear\n");
            g_api->app_exit(6);
        }
        gc_sel_single(7, 13); /* H14 */
        dispatch_cmd(CMD_EDIT_PASTE);
        if (s_grid[13][7].val != 34500L) {
            os_puts("GEOCALC TEST FAIL: cut paste\n");
            g_api->app_exit(7);
        }

        os_puts("GEOCALC SELF-TEST: RANGE COPY/CUT/PASTE PASS!\n");
        g_api->cursor_hide();
        g_api->app_exit(0);
    }
#endif

    while (1) {
        uint16_t key = 0;
        uint8_t click = 0, rclick = 0, btns = 0, shift;
        int16_t mx = 0, my = 0;

        g_api->input_poll(&key, &click, &rclick, &mx, &my, &btns);
        shift = (os_keyb_state(0x2A) || os_keyb_state(0x36)) ? 1 : 0;

        if (key == KEY_ESC) {
            if (s_editing) { gc_sync_edit_bar(); draw_edit_bar(); g_api->flush(); }
            else if (gc_is_multi_sel()) { gc_sel_single(s_cur_c, s_cur_r); gc_sync_edit_bar(); draw_all(); }
            else break;
        } else if (key == KEY_F10) {
            uint16_t cmd = g_api->menu_track(s_menus, MENU_COUNT, 0);
            draw_top_bar_chrome(); g_api->flush();
            if (cmd && dispatch_cmd(cmd)) break;
        } else if (key == KEY_CTRL_C) { dispatch_cmd(CMD_EDIT_COPY); }
        else if (key == KEY_CTRL_X)   { dispatch_cmd(CMD_EDIT_CUT); }
        else if (key == KEY_CTRL_V)   { dispatch_cmd(CMD_EDIT_PASTE); }
        else if (key == KEY_ENTER) {
            commit_edit();
            if (s_cur_r + 1 < GC_ROWS) s_cur_r++;
            gc_sel_single(s_cur_c, s_cur_r);
            ensure_cur_visible();
            gc_sync_edit_bar();
            draw_all();
        } else if (key == KEY_UP) {
            commit_edit();
            if (s_cur_r > 0) s_cur_r--;
            if (!shift) gc_sel_single(s_cur_c, s_cur_r);
            ensure_cur_visible(); gc_sync_edit_bar(); draw_all();
        } else if (key == KEY_DOWN) {
            commit_edit();
            if (s_cur_r + 1 < GC_ROWS) s_cur_r++;
            if (!shift) gc_sel_single(s_cur_c, s_cur_r);
            ensure_cur_visible(); gc_sync_edit_bar(); draw_all();
        } else if (key == KEY_LEFT) {
            commit_edit();
            if (s_cur_c > 0) s_cur_c--;
            if (!shift) gc_sel_single(s_cur_c, s_cur_r);
            ensure_cur_visible(); gc_sync_edit_bar(); draw_all();
        } else if (key == KEY_RIGHT || key == KEY_TAB) {
            commit_edit();
            if (s_cur_c + 1 < GC_COLS) s_cur_c++;
            if (!shift || key == KEY_TAB) gc_sel_single(s_cur_c, s_cur_r);
            ensure_cur_visible(); gc_sync_edit_bar(); draw_all();
        } else if (key == KEY_BACKSPACE) {
            if (!s_editing) s_editing = 1;
            if (s_edit_len > 0) {
                s_edit_buf[--s_edit_len] = '\0';
                draw_edit_bar(); g_api->flush();
            }
        } else if (key == KEY_DEL && !s_editing) {
            dispatch_cmd(CMD_EDIT_CLEAR);
        } else if (key >= 32 && key <= 126) {
            if (!s_editing) { s_editing = 1; s_edit_len = 0; s_edit_buf[0] = '\0'; }
            if (s_edit_len + 1 < sizeof(s_edit_buf)) {
                s_edit_buf[s_edit_len++] = (char)key;
                s_edit_buf[s_edit_len] = '\0';
                draw_edit_bar(); g_api->flush();
            }
        }

        if (click) {
            /* 1. Top Menu Bar */
            if (my < GEOS_MENU_BAR_H) {
                uint8_t i;
                for (i = 0; i < MENU_COUNT; i++) {
                    if (mx >= s_menus[i].x && mx < s_menus[i].x + s_menus[i].w) {
                        uint16_t cmd = g_api->menu_track(s_menus, MENU_COUNT, (int8_t)i);
                        draw_top_bar_chrome(); g_api->flush();
                        if (cmd && dispatch_cmd(cmd)) goto quit_calc;
                        break;
                    }
                }
                continue;
            }
            /* 2. Edit Bar ([X] Cancel, [OK] Enter) */
            if (my >= EDIT_Y && my < GRID_Y) {
                if (pt_in(mx, my, 46, EDIT_Y, 13, EDIT_H)) {
                    gc_sync_edit_bar(); draw_edit_bar(); g_api->flush();
                } else if (pt_in(mx, my, 62, EDIT_Y, 13, EDIT_H)) {
                    commit_edit(); draw_all();
                } else if (mx >= 78) {
                    s_editing = 1;
                    draw_edit_bar(); g_api->flush();
                }
                continue;
            }
            /* 3a. Top-Left Corner Box: Select All */
            if (my >= GRID_Y && my < GRID_Y + COL_HDR_H && mx < ROW_HDR_W) {
                commit_edit();
                s_anchor_c = 0; s_anchor_r = 0;
                s_cur_c = GC_COLS - 1; s_cur_r = GC_ROWS - 1;
                gc_sync_edit_bar();
                draw_all();
                continue;
            }
            /* 3b. Column Header Click & Drag (Select Whole Columns) */
            if (my >= GRID_Y && my < GRID_Y + COL_HDR_H && mx >= ROW_HDR_W) {
                uint8_t vc = (uint8_t)((mx - ROW_HDR_W) / CELL_W);
                if (vc < GC_VIS_COLS) {
                    uint8_t col = (uint8_t)(s_top_c + vc);
                    uint32_t last_scroll = 0;
                    commit_edit();
                    if (shift) {
                        s_anchor_r = 0;
                        s_cur_c = col; s_cur_r = GC_ROWS - 1;
                    } else {
                        s_anchor_c = col; s_anchor_r = 0;
                        s_cur_c = col;    s_cur_r = GC_ROWS - 1;
                    }
                    gc_sync_edit_bar();
                    draw_all();
                    while (g_api->has_hw_mouse && (btns & 1)) {
                        uint8_t nc, scrolled = 0;
                        int16_t cx_clamped;
                        uint32_t now = g_api->get_ticks();
                        g_api->input_poll(0, 0, 0, &mx, &my, &btns);
                        if (now - last_scroll >= 2UL) {
                            if (mx < ROW_HDR_W && s_top_c > 0) { s_top_c--; scrolled = 1; }
                            else if (mx >= GEOS_W - 2 && s_top_c + GC_VIS_COLS < GC_COLS) { s_top_c++; scrolled = 1; }
                            if (scrolled) last_scroll = now;
                        }
                        cx_clamped = (mx < ROW_HDR_W) ? ROW_HDR_W : (mx >= GEOS_W ? GEOS_W - 1 : mx);
                        nc = (uint8_t)(s_top_c + (uint8_t)((cx_clamped - ROW_HDR_W) / CELL_W));
                        if (nc >= GC_COLS) nc = GC_COLS - 1;
                        if (nc != s_cur_c || scrolled) {
                            s_cur_c = nc;
                            draw_grid(); draw_bottom_bar(); g_api->flush();
                        }
                    }
                    gc_sync_edit_bar();
                    draw_all();
                }
                continue;
            }
            /* 3c. Row Header Click & Drag (Select Whole Rows) */
            if (my >= GRID_Y + COL_HDR_H && my < BOT_Y && mx < ROW_HDR_W) {
                uint8_t vr = (uint8_t)((my - (GRID_Y + COL_HDR_H)) / CELL_H);
                if (vr < GC_VIS_ROWS) {
                    uint8_t row = (uint8_t)(s_top_r + vr);
                    uint32_t last_scroll = 0;
                    commit_edit();
                    if (shift) {
                        s_anchor_c = 0;
                        s_cur_c = GC_COLS - 1; s_cur_r = row;
                    } else {
                        s_anchor_c = 0;          s_anchor_r = row;
                        s_cur_c = GC_COLS - 1;   s_cur_r = row;
                    }
                    gc_sync_edit_bar();
                    draw_all();
                    while (g_api->has_hw_mouse && (btns & 1)) {
                        uint8_t nr, scrolled = 0;
                        int16_t cy_clamped;
                        uint32_t now = g_api->get_ticks();
                        g_api->input_poll(0, 0, 0, &mx, &my, &btns);
                        if (now - last_scroll >= 2UL) {
                            if (my < GRID_Y + COL_HDR_H && s_top_r > 0) { s_top_r--; scrolled = 1; }
                            else if (my >= GRID_Y + COL_HDR_H + GC_VIS_ROWS * CELL_H &&
                                     s_top_r + GC_VIS_ROWS < GC_ROWS) { s_top_r++; scrolled = 1; }
                            if (scrolled) last_scroll = now;
                        }
                        cy_clamped = my;
                        if (cy_clamped < GRID_Y + COL_HDR_H) cy_clamped = GRID_Y + COL_HDR_H;
                        if (cy_clamped >= GRID_Y + COL_HDR_H + GC_VIS_ROWS * CELL_H)
                            cy_clamped = GRID_Y + COL_HDR_H + GC_VIS_ROWS * CELL_H - 1;
                        nr = (uint8_t)(s_top_r + (uint8_t)((cy_clamped - (GRID_Y + COL_HDR_H)) / CELL_H));
                        if (nr >= GC_ROWS) nr = GC_ROWS - 1;
                        if (nr != s_cur_r || scrolled) {
                            s_cur_r = nr;
                            draw_grid(); draw_bottom_bar(); g_api->flush();
                        }
                    }
                    gc_sync_edit_bar();
                    draw_all();
                }
                continue;
            }
            /* 3d. Spreadsheet Grid Cell Click & Drag (Rectangular Range) */
            if (my >= GRID_Y + COL_HDR_H && my < BOT_Y && mx >= ROW_HDR_W) {
                uint8_t vc = (uint8_t)((mx - ROW_HDR_W) / CELL_W);
                uint8_t vr = (uint8_t)((my - (GRID_Y + COL_HDR_H)) / CELL_H);
                if (vc < GC_VIS_COLS && vr < GC_VIS_ROWS) {
                    uint8_t c = (uint8_t)(s_top_c + vc);
                    uint8_t r = (uint8_t)(s_top_r + vr);
                    uint32_t last_scroll = 0;
                    commit_edit();
                    if (shift) {
                        s_cur_c = c; s_cur_r = r;
                    } else {
                        gc_sel_single(c, r);
                    }
                    gc_sync_edit_bar();
                    draw_all();
                    while (g_api->has_hw_mouse && (btns & 1)) {
                        uint8_t nc, nr, scrolled = 0;
                        int16_t cx_clamped, cy_clamped;
                        uint32_t now = g_api->get_ticks();
                        g_api->input_poll(0, 0, 0, &mx, &my, &btns);
                        if (now - last_scroll >= 2UL) {
                            if (mx < ROW_HDR_W && s_top_c > 0) { s_top_c--; scrolled = 1; }
                            else if (mx >= GEOS_W - 2 && s_top_c + GC_VIS_COLS < GC_COLS) { s_top_c++; scrolled = 1; }
                            if (my < GRID_Y + COL_HDR_H && s_top_r > 0) { s_top_r--; scrolled = 1; }
                            else if (my >= GRID_Y + COL_HDR_H + GC_VIS_ROWS * CELL_H &&
                                     s_top_r + GC_VIS_ROWS < GC_ROWS) { s_top_r++; scrolled = 1; }
                            if (scrolled) last_scroll = now;
                        }
                        cx_clamped = (mx < ROW_HDR_W) ? ROW_HDR_W : (mx >= GEOS_W ? GEOS_W - 1 : mx);
                        cy_clamped = my;
                        if (cy_clamped < GRID_Y + COL_HDR_H) cy_clamped = GRID_Y + COL_HDR_H;
                        if (cy_clamped >= GRID_Y + COL_HDR_H + GC_VIS_ROWS * CELL_H)
                            cy_clamped = GRID_Y + COL_HDR_H + GC_VIS_ROWS * CELL_H - 1;
                        nc = (uint8_t)(s_top_c + (uint8_t)((cx_clamped - ROW_HDR_W) / CELL_W));
                        nr = (uint8_t)(s_top_r + (uint8_t)((cy_clamped - (GRID_Y + COL_HDR_H)) / CELL_H));
                        if (nc >= GC_COLS) nc = GC_COLS - 1;
                        if (nr >= GC_ROWS) nr = GC_ROWS - 1;
                        if (nc != s_cur_c || nr != s_cur_r || scrolled) {
                            s_cur_c = nc; s_cur_r = nr;
                            draw_edit_bar(); draw_grid(); draw_bottom_bar(); g_api->flush();
                        }
                    }
                    gc_sync_edit_bar();
                    draw_all();
                }
                continue;
            }
            /* 4. Bottom Quick Bar & Paging Arrows */
            if (my >= BOT_Y) {
                if (pt_in(mx, my, 4,  BOT_Y, 18, BOT_H)) dispatch_cmd(CMD_DSP_CURR);
                else if (pt_in(mx, my, 24, BOT_Y, 18, BOT_H)) dispatch_cmd(CMD_DSP_PCT);
                else if (pt_in(mx, my, 46, BOT_Y, 18, BOT_H)) dispatch_cmd(CMD_DSP_BOLD);
                else if (pt_in(mx, my, 66, BOT_Y, 18, BOT_H)) dispatch_cmd(CMD_DSP_ITALIC);
                else if (pt_in(mx, my, 556, BOT_Y, 19, BOT_H)) {
                    if (s_top_r >= 4) s_top_r -= 4; else s_top_r = 0;
                    draw_grid(); g_api->flush();
                } else if (pt_in(mx, my, 577, BOT_Y, 19, BOT_H)) {
                    if (s_top_r + GC_VIS_ROWS + 4 <= GC_ROWS) s_top_r += 4;
                    else s_top_r = GC_ROWS - GC_VIS_ROWS;
                    draw_grid(); g_api->flush();
                } else if (pt_in(mx, my, 598, BOT_Y, 19, BOT_H)) {
                    if (s_top_c >= 2) s_top_c -= 2; else s_top_c = 0;
                    draw_grid(); g_api->flush();
                } else if (pt_in(mx, my, 619, BOT_Y, 19, BOT_H)) {
                    if (s_top_c + GC_VIS_COLS + 2 <= GC_COLS) s_top_c += 2;
                    else s_top_c = GC_COLS - GC_VIS_COLS;
                    draw_grid(); g_api->flush();
                }
                continue;
            }
        }
    }

quit_calc:
    g_api->cursor_hide();
    g_api->app_exit(0);
}
