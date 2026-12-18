/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * hobbyOS geoChart (/GEOS/APPS/GEOCHART.GEO)
 * Authentic C64 GEOS geoChart-inspired 1-bit Charting Application running on
 * the resident INT 0x60 GEOS API.
 * Features:
 * - Parses tabular data pasted from TEXT.SCR (exported from geoCalc / NotePad)
 * - Data Mode (toggle Series by Columns/Rows, enable/disable up to 4 series)
 * - Chart Mode with all 8 classic geoChart types:
 *     Column, Bar, Line, Point, Area, Pie, Unibar, Scatter
 * - Pure 16-bit 8088 fixed-point math (hundredths, zero Watcom 32-bit helpers)
 * - Copy rendered chart to PHOTO.SCR (256x80, fits geoWrite & geoPaint)
 * - VLIR (.VLR, VLIR_TYPE_CHART) save/load with 24x21 chart icon
 */

#include "geos_api.h"

static const geos_api_t __far *g_api = 0;
static uint8_t __far *s_fb = 0;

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

static uint32_t u32_mul10(uint32_t v)  { return (v << 3) + (v << 1); }
static uint32_t u32_mul100(uint32_t v) { return (v << 6) + (v << 5) + (v << 2); }

/* 64-bit unsigned (a * b) / den where b is 16-bit */
static uint32_t u32_mul16_div32(uint32_t a, uint16_t b, uint32_t den) {
    uint32_t p_hi = 0, p_lo = 0;
    uint32_t a_hi = 0, a_lo = a;
    uint32_t q = 0, rem = 0;
    uint8_t i;

    if (den == 0UL || b == 0) return 0UL;
    for (i = 0; i < 16; i++) {
        if (b & 1) {
            uint32_t nlo = p_lo + a_lo;
            p_hi += a_hi + ((nlo < p_lo) ? 1UL : 0UL);
            p_lo = nlo;
        }
        a_hi = (a_hi << 1) | ((a_lo & 0x80000000UL) ? 1UL : 0UL);
        a_lo <<= 1;
        b >>= 1;
    }
    /* Round half up (+den/2) */
    {
        uint32_t half = den >> 1;
        uint32_t nlo = p_lo + half;
        if (nlo < p_lo) p_hi++;
        p_lo = nlo;
    }
    for (i = 0; i < 64; i++) {
        uint32_t top = (p_hi & 0x80000000UL) ? 1UL : 0UL;
        p_hi = (p_hi << 1) | ((p_lo & 0x80000000UL) ? 1UL : 0UL);
        p_lo <<= 1;
        rem = (rem << 1) | top;
        q <<= 1;
        if (rem >= den) {
            rem -= den;
            q |= 1UL;
        }
    }
    return q;
}

static int16_t scale_val_px(int32_t val, int32_t vmin, int32_t vmax, int16_t span) {
    uint32_t range, dist, px;
    if (vmax <= vmin || span <= 0) return 0;
    if (val <= vmin) return 0;
    if (val >= vmax) return span;
    range = (uint32_t)(vmax - vmin);
    dist  = (uint32_t)(val - vmin);
    px = u32_mul16_div32(dist, (uint16_t)span, range);
    if (px > (uint32_t)span) px = (uint32_t)span;
    return (int16_t)px;
}

/* Parse decimal string ($123.45, ($200.00), -45.6, 50%, 1,234) into hundredths */
static int parse_fp_number(const char *s, int32_t *out_val) {
    uint8_t neg = 0, seen = 0, pct = 0, paren = 0;
    uint32_t whole = 0, frac = 0;
    uint8_t fd = 0;

    while (*s == ' ' || *s == '"') s++;
    if (*s == '(') { paren = 1; neg = 1; s++; }
    if (*s == '-') { neg ^= 1; s++; }
    else if (*s == '+') { s++; }
    if (*s == '$') { s++; }

    while ((*s >= '0' && *s <= '9') || *s == ',') {
        if (*s == ',') { s++; continue; }
        seen = 1;
        if (whole < 20000000UL) whole = u32_mul10(whole) + (uint32_t)(*s - '0');
        s++;
    }
    if (*s == '.') {
        s++;
        while (*s >= '0' && *s <= '9') {
            seen = 1;
            if (fd < 2) { frac = u32_mul10(frac) + (uint32_t)(*s - '0'); fd++; }
            else if (fd == 2 && *s >= '5') { frac++; fd++; }
            s++;
        }
    }
    if (*s == '%') { pct = 1; s++; }
    if (paren && *s == ')') s++;
    while (*s == ' ' || *s == '"') s++;
    if (!seen || *s != '\0') return 0;

    if (fd == 1) frac = u32_mul10(frac);
    {
        uint32_t v = u32_mul100(whole) + frac;
        if (pct) v = u32_divmod(v + 50UL, 100UL, 0);
        *out_val = neg ? -(int32_t)v : (int32_t)v;
    }
    return 1;
}

#define FMT_GENERAL  0
#define FMT_CURRENCY 1
#define FMT_INT      2
#define FMT_PERCENT  3

static void format_fp_val(int32_t v, uint8_t fmt, char *out) {
    uint8_t neg = 0;
    uint32_t uv, whole, frac;
    char tmp[16];
    uint16_t n = 0;
    char *p = out;

    if (fmt == FMT_PERCENT) {
        if (v < 0) { neg = 1; uv = u32_mul100((uint32_t)(-v)); }
        else       { uv = u32_mul100((uint32_t)v); }
    } else {
        if (v < 0) { neg = 1; uv = (uint32_t)(-v); }
        else       { uv = (uint32_t)v; }
    }

    if (fmt == FMT_INT || fmt == FMT_PERCENT) {
        whole = u32_divmod(uv + 50UL, 100UL, 0);
        frac = 0;
    } else {
        whole = u32_divmod(uv, 100UL, &frac);
    }

    if (neg) *p++ = '-';
    if (fmt == FMT_CURRENCY) *p++ = '$';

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

    if (fmt == FMT_CURRENCY || (fmt == FMT_GENERAL && frac != 0UL)) {
        uint32_t d1, d2;
        d1 = u32_divmod(frac, 10UL, &d2);
        *p++ = '.';
        *p++ = (char)('0' + (uint8_t)d1);
        *p++ = (char)('0' + (uint8_t)d2);
    }
    if (fmt == FMT_PERCENT) *p++ = '%';
    *p = '\0';
}

/* 64-step integer cosine table (cos(2*pi*k/64) * 256) for Pie chart */
static const int16_t s_cos64[64] = {
     256,  255,  251,  245,  237,  226,  213,  198,
     181,  162,  142,  121,   98,   74,   50,   25,
       0,  -25,  -50,  -74,  -98, -121, -142, -162,
    -181, -198, -213, -226, -237, -245, -251, -255,
    -256, -255, -251, -245, -237, -226, -213, -198,
    -181, -162, -142, -121,  -98,  -74,  -50,  -25,
       0,   25,   50,   74,   98,  121,  142,  162,
     181,  198,  213,  226,  237,  245,  251,  255
};

static int16_t sin64(uint8_t a) { return s_cos64[(a - 16) & 63]; }
static int16_t cos64(uint8_t a) { return s_cos64[a & 63]; }

/* 8 distinct 8x8 1-bit GEOS chart fill patterns (1 = black ink) */
static const uint8_t s_pat8[8][8] = {
    { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF }, /* 0: Solid black */
    { 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55, 0xAA, 0x55 }, /* 1: 50% Gray */
    { 0x88, 0x44, 0x22, 0x11, 0x88, 0x44, 0x22, 0x11 }, /* 2: Diagonal / */
    { 0x88, 0x00, 0x22, 0x00, 0x88, 0x00, 0x22, 0x00 }, /* 3: Light stipple */
    { 0xFF, 0x00, 0xFF, 0x00, 0xFF, 0x00, 0xFF, 0x00 }, /* 4: Horizontal stripes */
    { 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC }, /* 5: Vertical stripes */
    { 0x81, 0x42, 0x24, 0x18, 0x18, 0x24, 0x42, 0x81 }, /* 6: Diamond hatch */
    { 0x11, 0x22, 0x44, 0x88, 0x11, 0x22, 0x44, 0x88 }  /* 7: Diagonal \ */
};

static void pat_pixel(int16_t x, int16_t y, uint8_t pat_idx) {
    uint8_t bits;
    uint16_t off;
    if (x < 0 || x >= GEOS_W || y < 0 || y >= GEOS_H) return;
    bits = s_pat8[pat_idx & 7][y & 7];
    off = (uint16_t)(((uint16_t)y << 6) + ((uint16_t)y << 4) + ((uint16_t)x >> 3));
    if (bits & (0x80 >> (x & 7))) {
        s_fb[off] &= (uint8_t)~(0x80 >> (x & 7)); /* black ink */
    } else {
        s_fb[off] |= (uint8_t)(0x80 >> (x & 7));  /* white */
    }
}

static void fill_pat_rect(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t pat_idx) {
    int16_t r, c, x1, y1;
    if (w <= 0 || h <= 0) return;
    x1 = x + w; y1 = y + h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 > GEOS_W) x1 = GEOS_W;
    if (y1 > GEOS_H) y1 = GEOS_H;
    for (r = y; r < y1; r++) {
        uint8_t pat = s_pat8[pat_idx & 7][r & 7];
        uint16_t row_off = (uint16_t)(((uint16_t)r << 6) + ((uint16_t)r << 4));
        for (c = x; c < x1; c++) {
            uint8_t m = (uint8_t)(0x80 >> (c & 7));
            if (pat & m) s_fb[row_off + ((uint16_t)c >> 3)] &= (uint8_t)~m;
            else         s_fb[row_off + ((uint16_t)c >> 3)] |= m;
        }
    }
    g_api->dirty_add(x, y, x1 - x, y1 - y);
}

static void draw_marker(int16_t cx, int16_t cy, uint8_t idx) {
    switch (idx & 3) {
    case 0: /* Plus + */
        g_api->hline(cx - 3, cy, 7, 0);
        g_api->vline(cx, cy - 3, 7, 0);
        break;
    case 1: /* Hollow square / circle */
        g_api->rect_fill(cx - 2, cy - 2, 5, 5, PAT_WHITE);
        g_api->rect_frame(cx - 2, cy - 2, 5, 5, 0);
        break;
    case 2: /* Solid square */
        g_api->rect_fill(cx - 2, cy - 2, 5, 5, PAT_BLACK);
        break;
    default: /* Hollow diamond / triangle */
        g_api->line(cx, cy - 3, cx + 3, cy + 2, 0);
        g_api->line(cx + 3, cy + 2, cx - 3, cy + 2, 0);
        g_api->line(cx - 3, cy + 2, cx, cy - 3, 0);
        break;
    }
}

/* =========================================================================
 * Chart Data Table & State
 * ========================================================================= */
#define MAX_TROWS  20
#define MAX_TCOLS  8
#define MAX_SERIES 4

#define CHART_COLUMN  0
#define CHART_BAR     1
#define CHART_LINE    2
#define CHART_POINT   3
#define CHART_AREA    4
#define CHART_PIE     5
#define CHART_UNIBAR  6
#define CHART_SCATTER 7

#define MODE_CHART    0
#define MODE_DATA     1

static uint8_t  s_nrows = 0;           /* data rows (categories when by_rows=0) */
static uint8_t  s_ncols = 0;           /* data cols (series when by_rows=0) */
static char     s_row_lbl[MAX_TROWS][14];
static char     s_col_lbl[MAX_TCOLS][14];
static int32_t  s_vals[MAX_TROWS][MAX_TCOLS];
static uint8_t  s_has_val[MAX_TROWS][MAX_TCOLS];

static char     s_title[40];
static uint8_t  s_chart_type = CHART_COLUMN;
static uint8_t  s_mode = MODE_CHART;
static uint8_t  s_by_rows = 0;         /* 0 = cols are series, 1 = rows are series */
static uint8_t  s_show_grid = 1;
static uint8_t  s_num_fmt = FMT_GENERAL;
static uint8_t  s_auto_range = 1;
static int32_t  s_user_min = 0;
static int32_t  s_user_max = 100000L;
static uint8_t  s_ser_mask = 0x0F;     /* bitmask of active series (up to 4) */
static uint8_t  s_single_ser = 0;      /* active single series for Pie / Unibar */
static uint8_t  s_dirty = 0;
static char     s_doc_path[80];
static char     s_doc_title[24];

/* Scratch I/O buffer (4 KB) for TEXT.SCR / VLIR / PHOTO.SCR */
static uint8_t  s_io_buf[3072];

/* Layout Constants (640x200) */
#define CH_TOP_Y    15
#define CH_BOT_Y    186
#define BOT_Y       187
#define BOT_H       13

#define PLOT_X      68
#define PLOT_Y      34
#define PLOT_W      432
#define PLOT_H      130
#define LEG_X       512
#define LEG_Y       34
#define LEG_W       122
#define LEG_H       130

/* =========================================================================
 * Series / Category Abstraction (handles Series by Columns vs Series by Rows)
 * ========================================================================= */
static uint8_t total_series_avail(void) {
    return s_by_rows ? s_nrows : s_ncols;
}

static uint8_t total_cats_avail(void) {
    return s_by_rows ? s_ncols : s_nrows;
}

static const char *series_name(uint8_t s) {
    return s_by_rows ? s_row_lbl[s] : s_col_lbl[s];
}

static const char *cat_name(uint8_t k) {
    return s_by_rows ? s_col_lbl[k] : s_row_lbl[k];
}

static int32_t data_val(uint8_t s, uint8_t k) {
    return s_by_rows ? s_vals[s][k] : s_vals[k][s];
}

/* Collect up to 4 active series indices into out_ser[]; returns count */
static uint8_t collect_active_series(uint8_t out_ser[MAX_SERIES]) {
    uint8_t avail = total_series_avail();
    uint8_t i, n = 0;
    for (i = 0; i < avail && i < 8 && n < MAX_SERIES; i++) {
        if (s_ser_mask & (1U << i)) out_ser[n++] = i;
    }
    if (n == 0 && avail > 0) {
        out_ser[0] = 0;
        n = 1;
    }
    return n;
}

/* =========================================================================
 * TSV / CSV Text Scrap Parser (matches C64 geoChart Chapter 3 format)
 * ========================================================================= */
static void clear_table(void) {
    s_nrows = 0;
    s_ncols = 0;
    s_zero(s_row_lbl, sizeof(s_row_lbl));
    s_zero(s_col_lbl, sizeof(s_col_lbl));
    s_zero(s_vals, sizeof(s_vals));
    s_zero(s_has_val, sizeof(s_has_val));
    s_title[0] = '\0';
}

/* Raw tokenized grid during parsing (up to 21 rows x 9 cols) */
static char     s_tok[MAX_TROWS + 1][MAX_TCOLS + 1][20];
static uint8_t  s_tok_cols[MAX_TROWS + 1];

static int parse_text_table(const char *txt, uint16_t len) {
    uint8_t tr = 0, tc = 0, max_c = 0;
    uint16_t i = 0;
    uint8_t clen = 0;
    uint8_t has_tab = 0;
    char delim;

    /* Auto-detect tab vs comma delimiter */
    for (i = 0; i < len; i++) {
        if (txt[i] == '\t') { has_tab = 1; break; }
    }
    delim = has_tab ? '\t' : ',';

    s_zero(s_tok, sizeof(s_tok));
    s_zero(s_tok_cols, sizeof(s_tok_cols));

    for (i = 0; i < len && tr <= MAX_TROWS; i++) {
        char ch = txt[i];
        if (ch == '\r') continue;
        if (ch == delim || ch == '\n') {
            if (tc <= MAX_TCOLS) s_tok[tr][tc][clen] = '\0';
            if (ch == delim) {
                tc++;
                clen = 0;
            } else {
                if (tc > 0 || clen > 0) {
                    s_tok_cols[tr] = (uint8_t)(tc + 1);
                    if (s_tok_cols[tr] > max_c) max_c = s_tok_cols[tr];
                    tr++;
                }
                tc = 0;
                clen = 0;
            }
        } else if (tc <= MAX_TCOLS && clen < 19) {
            if (ch != '"') s_tok[tr][tc][clen++] = ch;
        }
    }
    if ((tc > 0 || clen > 0) && tr <= MAX_TROWS) {
        if (tc <= MAX_TCOLS) s_tok[tr][tc][clen] = '\0';
        s_tok_cols[tr] = (uint8_t)(tc + 1);
        if (s_tok_cols[tr] > max_c) max_c = s_tok_cols[tr];
        tr++;
    }

    if (tr == 0 || max_c == 0) return -1;

    clear_table();

    /* Detect header row (row 0 has non-numeric labels in cols 1..max_c-1) */
    {
        uint8_t has_col_hdr = 0, has_row_hdr = 0;
        uint8_t r0 = 0, c0 = 0;
        uint8_t r, c;
        int32_t tmp;

        if (tr > 1) {
            uint8_t num_in_r0 = 0, non_empty_r0 = 0;
            for (c = 1; c < max_c && c <= MAX_TCOLS; c++) {
                if (s_tok[0][c][0]) {
                    non_empty_r0++;
                    if (parse_fp_number(s_tok[0][c], &tmp)) num_in_r0++;
                }
            }
            if (non_empty_r0 > 0 && num_in_r0 == 0) has_col_hdr = 1;
            else if (max_c == 1 && s_tok[0][0][0] && !parse_fp_number(s_tok[0][0], &tmp)) has_col_hdr = 1;
        }

        if (max_c > 1) {
            uint8_t num_in_c0 = 0, non_empty_c0 = 0;
            uint8_t start_r = has_col_hdr ? 1 : 0;
            for (r = start_r; r < tr; r++) {
                if (s_tok[r][0][0]) {
                    non_empty_c0++;
                    if (parse_fp_number(s_tok[r][0], &tmp)) num_in_c0++;
                }
            }
            if (non_empty_c0 > 0 && num_in_c0 == 0) has_row_hdr = 1;
        }

        /* Upper-left non-numeric cell -> Chart Title */
        if (has_col_hdr && has_row_hdr && s_tok[0][0][0] && !parse_fp_number(s_tok[0][0], &tmp)) {
            s_ncpy(s_title, s_tok[0][0], sizeof(s_title));
        } else {
            s_cpy(s_title, "Chart");
        }

        r0 = has_col_hdr ? 1 : 0;
        c0 = has_row_hdr ? 1 : 0;
        s_nrows = (uint8_t)(tr - r0);
        if (s_nrows > MAX_TROWS) s_nrows = MAX_TROWS;
        s_ncols = (uint8_t)(max_c - c0);
        if (s_ncols > MAX_TCOLS) s_ncols = MAX_TCOLS;
        if (s_nrows == 0 || s_ncols == 0) return -1;

        for (c = 0; c < s_ncols; c++) {
            if (has_col_hdr && s_tok[0][c0 + c][0]) {
                s_ncpy(s_col_lbl[c], s_tok[0][c0 + c], sizeof(s_col_lbl[c]));
            } else {
                char nb[6];
                s_cpy(s_col_lbl[c], "Ser ");
                u16_str((uint16_t)(c + 1), nb);
                s_cat(s_col_lbl[c], nb);
            }
        }
        for (r = 0; r < s_nrows; r++) {
            if (has_row_hdr && s_tok[r0 + r][0][0]) {
                s_ncpy(s_row_lbl[r], s_tok[r0 + r][0], sizeof(s_row_lbl[r]));
            } else {
                char nb[6];
                s_cpy(s_row_lbl[r], "Cat ");
                u16_str((uint16_t)(r + 1), nb);
                s_cat(s_row_lbl[r], nb);
            }
            for (c = 0; c < s_ncols; c++) {
                int32_t v = 0;
                if (parse_fp_number(s_tok[r0 + r][c0 + c], &v)) {
                    s_vals[r][c] = v;
                    s_has_val[r][c] = 1;
                }
            }
        }
    }

    s_ser_mask = 0x0F;
    s_single_ser = 0;
    s_auto_range = 1;
    return 0;
}

static void load_demo_chart(void) {
    static const char demo[] =
        "Widgets\tJan\tFeb\tMar\tApr\n"
        "TurboWidg\t123\t456\t789\t612\n"
        "SuperWidg\t321\t654\t987\t845\n"
        "WidgXL\t213\t546\t879\t730\n";
    parse_text_table(demo, s_len(demo));
    s_chart_type = CHART_COLUMN;
    s_mode = MODE_CHART;
    s_by_rows = 0;
    s_show_grid = 1;
    s_num_fmt = FMT_INT;
    s_auto_range = 1;
    s_doc_path[0] = '\0';
    s_cpy(s_doc_title, "Widgets");
    s_dirty = 0;
}

/* =========================================================================
 * VLIR Save/Load (.VLR, VLIR_TYPE_CHART) + PHOTO.SCR Export
 * ========================================================================= */
static const uint8_t s_chart_icon[GEOS_ICON_BYTES] = {
    0x7F,0xFF,0xFE, 0x40,0x00,0x02, 0x40,0x00,0x02, 0x40,0x01,0xC2,
    0x40,0x01,0xC2, 0x40,0x1D,0xC2, 0x40,0x1D,0xC2, 0x41,0xDD,0xC2,
    0x41,0xDD,0xC2, 0x41,0xDD,0xC2, 0x4D,0xDD,0xC2, 0x4D,0xDD,0xC2,
    0x4D,0xDD,0xC2, 0x4F,0xFF,0xE2, 0x40,0x00,0x02, 0x40,0x00,0x02,
    0x7F,0xFF,0xFE, 0x3F,0xFF,0xFE, 0x00,0x00,0x00, 0x00,0x00,0x00,
    0x00,0x00,0x00
};

#pragma pack(push, 1)
typedef struct {
    char     magic[4];   /* "GCHT" */
    uint8_t  chart_type;
    uint8_t  by_rows;
    uint8_t  show_grid;
    uint8_t  num_fmt;
    uint8_t  auto_range;
    uint8_t  ser_mask;
    uint8_t  single_ser;
    uint8_t  pad;
    int32_t  user_min;
    int32_t  user_max;
    char     title[40];
} gchart_hdr_t;
#pragma pack(pop)

static uint16_t serialize_table_tsv(char *out, uint16_t cap) {
    uint16_t pos = 0;
    uint8_t r, c;
    char num[20];

    /* Header row: title \t col_lbl[0] \t ... */
    {
        uint16_t k = 0;
        while (s_title[k] && pos + 2 < cap) out[pos++] = s_title[k++];
        for (c = 0; c < s_ncols; c++) {
            if (pos + 2 < cap) out[pos++] = '\t';
            k = 0;
            while (s_col_lbl[c][k] && pos + 2 < cap) out[pos++] = s_col_lbl[c][k++];
        }
        if (pos + 2 < cap) out[pos++] = '\n';
    }
    for (r = 0; r < s_nrows; r++) {
        uint16_t k = 0;
        while (s_row_lbl[r][k] && pos + 2 < cap) out[pos++] = s_row_lbl[r][k++];
        for (c = 0; c < s_ncols; c++) {
            if (pos + 2 < cap) out[pos++] = '\t';
            format_fp_val(s_vals[r][c], FMT_GENERAL, num);
            k = 0;
            while (num[k] && pos + 2 < cap) out[pos++] = num[k++];
        }
        if (pos + 2 < cap) out[pos++] = '\n';
    }
    return pos;
}

static int save_vlir_chart(const char *path) {
    gchart_hdr_t hdr;
    uint16_t tsv_len;

    if (g_api->vlir_create(path, VLIR_TYPE_CHART, "geoChart", "geoChart Document",
                           (const uint8_t __far *)s_chart_icon) != 0) {
        return -1;
    }
    s_zero(&hdr, sizeof(hdr));
    hdr.magic[0] = 'G'; hdr.magic[1] = 'C'; hdr.magic[2] = 'H'; hdr.magic[3] = 'T';
    hdr.chart_type = s_chart_type;
    hdr.by_rows    = s_by_rows;
    hdr.show_grid  = s_show_grid;
    hdr.num_fmt    = s_num_fmt;
    hdr.auto_range = s_auto_range;
    hdr.ser_mask   = s_ser_mask;
    hdr.single_ser = s_single_ser;
    hdr.user_min   = s_user_min;
    hdr.user_max   = s_user_max;
    s_ncpy(hdr.title, s_title, sizeof(hdr.title));

    {
        uint16_t k;
        const uint8_t *hp = (const uint8_t *)&hdr;
        for (k = 0; k < sizeof(hdr); k++) s_io_buf[k] = hp[k];
    }
    tsv_len = serialize_table_tsv((char *)(s_io_buf + sizeof(hdr)),
                                  (uint16_t)(sizeof(s_io_buf) - sizeof(hdr)));
    return g_api->vlir_write_record(path, 0, (const void __far *)s_io_buf,
                                    (uint16_t)(sizeof(hdr) + tsv_len));
}

static int load_vlir_chart(const char *path) {
    int rd = g_api->vlir_read_record(path, 0, (void __far *)s_io_buf, sizeof(s_io_buf));
    const gchart_hdr_t *hdr;

    if (rd < (int)sizeof(gchart_hdr_t)) return -1;
    hdr = (const gchart_hdr_t *)s_io_buf;
    if (hdr->magic[0] != 'G' || hdr->magic[1] != 'C' ||
        hdr->magic[2] != 'H' || hdr->magic[3] != 'T') return -1;

    parse_text_table((const char *)(s_io_buf + sizeof(gchart_hdr_t)),
                     (uint16_t)(rd - (int)sizeof(gchart_hdr_t)));
    s_chart_type = hdr->chart_type;
    s_by_rows    = hdr->by_rows;
    s_show_grid  = hdr->show_grid;
    s_num_fmt    = hdr->num_fmt;
    s_auto_range = hdr->auto_range;
    s_ser_mask   = hdr->ser_mask;
    s_single_ser = hdr->single_ser;
    s_user_min   = hdr->user_min;
    s_user_max   = hdr->user_max;
    s_ncpy(s_title, hdr->title, sizeof(s_title));
    s_ncpy(s_doc_path, path, sizeof(s_doc_path));
    s_mode = MODE_CHART;
    s_dirty = 0;
    return 0;
}

/* Downsample chart canvas (512x160 @ x=64..575, y=16..175) -> 256x80 (2,560 B) PHOTO.SCR */
static int copy_chart_to_photo_scrap(void) {
    const uint16_t pw = 256, ph = 80, stride = 32;
    uint16_t bytes = stride * ph; /* 2,560 B — fits geoWrite (2,600) & geoPaint (2,800) */
    uint16_t r, bx;

    s_zero(s_io_buf, bytes);
    for (r = 0; r < ph; r++) {
        uint16_t sy = (uint16_t)(16 + (r << 1));
        uint16_t off0 = (uint16_t)((sy << 6) + (sy << 4) + 8);         /* x = 64 -> byte 8 */
        uint16_t off1 = (uint16_t)(((sy + 1) << 6) + ((sy + 1) << 4) + 8);
        uint16_t dst_off = r * stride;
        /* Each 2 source bytes (16 px) -> 1 dest byte (8 px) via 2x2 OR-box */
        for (bx = 0; bx < stride; bx++) {
            /* Invert fb (0=black, 1=white) so 1=black ink */
            uint8_t s0 = (uint8_t)(~s_fb[off0 + (bx << 1)]) | (uint8_t)(~s_fb[off1 + (bx << 1)]);
            uint8_t s1 = (uint8_t)(~s_fb[off0 + (bx << 1) + 1]) | (uint8_t)(~s_fb[off1 + (bx << 1) + 1]);
            uint8_t out = 0;
            if (s0 & 0xC0) out |= 0x80;
            if (s0 & 0x30) out |= 0x40;
            if (s0 & 0x0C) out |= 0x20;
            if (s0 & 0x03) out |= 0x10;
            if (s1 & 0xC0) out |= 0x08;
            if (s1 & 0x30) out |= 0x04;
            if (s1 & 0x0C) out |= 0x02;
            if (s1 & 0x03) out |= 0x01;
            s_io_buf[dst_off + bx] = out;
        }
    }
    return g_api->scrap_write_photo(pw, ph, (const uint8_t __far *)s_io_buf, bytes);
}

/* =========================================================================
 * Authentic C64 geoChart Menus (geos | file | edit | chart | mode)
 * ========================================================================= */
#define CMD_ABOUT       101
#define CMD_QUIT        102

#define CMD_FILE_NEW    201
#define CMD_FILE_OPEN   202
#define CMD_FILE_SAVE   203
#define CMD_FILE_SAVEAS 204

#define CMD_EDIT_COPYP  301
#define CMD_EDIT_PASTET 302
#define CMD_EDIT_TITLE  303
#define CMD_EDIT_RANGE  304
#define CMD_EDIT_GRID   305
#define CMD_EDIT_FMT    306

#define CMD_CH_COL      401
#define CMD_CH_BAR      402
#define CMD_CH_LINE     403
#define CMD_CH_POINT    404
#define CMD_CH_AREA     405
#define CMD_CH_PIE      406
#define CMD_CH_UNIBAR   407
#define CMD_CH_SCATTER  408

#define CMD_MODE_CHART  501
#define CMD_MODE_DATA   502
#define CMD_MODE_COLS   503
#define CMD_MODE_ROWS   504

static const geos_fmenu_item_t s_m_app[] = {
    { "About geoChart",   CMD_ABOUT,       1 },
    { 0,                  0,               0 },
    { "Quit to deskTop",  CMD_QUIT,        1 }
};

static const geos_fmenu_item_t s_m_file[] = {
    { "New Demo Chart",   CMD_FILE_NEW,    1 },
    { "Open .VLR...",     CMD_FILE_OPEN,   1 },
    { "Save",             CMD_FILE_SAVE,   1 },
    { "Save As...",       CMD_FILE_SAVEAS, 1 },
    { 0,                  0,               0 },
    { "Quit to deskTop",  CMD_QUIT,        1 }
};

static const geos_fmenu_item_t s_m_edit[] = {
    { "Copy Photo (Ctrl+C)", CMD_EDIT_COPYP,  1 },
    { "Paste Text (Ctrl+V)", CMD_EDIT_PASTET, 1 },
    { 0,                     0,               0 },
    { "Change Title...",     CMD_EDIT_TITLE,  1 },
    { "Change Range...",     CMD_EDIT_RANGE,  1 },
    { "Grid Lines ON/OFF",   CMD_EDIT_GRID,   1 },
    { "Cycle Number Format", CMD_EDIT_FMT,    1 }
};

static const geos_fmenu_item_t s_m_chart[] = {
    { "Column (Vertical)",   CMD_CH_COL,     1 },
    { "Bar (Horizontal)",    CMD_CH_BAR,     1 },
    { "Line",                CMD_CH_LINE,    1 },
    { "Point",               CMD_CH_POINT,   1 },
    { "Area",                CMD_CH_AREA,    1 },
    { "Pie",                 CMD_CH_PIE,     1 },
    { "Unibar",              CMD_CH_UNIBAR,  1 },
    { "Scatter",             CMD_CH_SCATTER, 1 }
};

static const geos_fmenu_item_t s_m_mode[] = {
    { "Chart Mode",          CMD_MODE_CHART, 1 },
    { "Data Mode",           CMD_MODE_DATA,  1 },
    { 0,                     0,              0 },
    { "Series by Columns",   CMD_MODE_COLS,  1 },
    { "Series by Rows",      CMD_MODE_ROWS,  1 }
};

#define MENU_COUNT 5
static geos_fmenu_t s_menus[MENU_COUNT] = {
    { "geos",  0, 0, 3, s_m_app   },
    { "file",  0, 0, 6, s_m_file  },
    { "edit",  0, 0, 7, s_m_edit  },
    { "chart", 0, 0, 8, s_m_chart },
    { "mode",  0, 0, 5, s_m_mode  }
};

/* =========================================================================
 * Chrome, Data Mode & 8 Chart Type Renderers
 * ========================================================================= */
static const char *doc_title_short(void) {
    const char *p = s_doc_path, *last = s_doc_path;
    if (!s_doc_path[0]) return s_title[0] ? s_title : (s_doc_title[0] ? s_doc_title : "Chart");
    while (*p) {
        if (*p == '/' || *p == ':') last = p + 1;
        p++;
    }
    return last[0] ? last : "Chart";
}

static void draw_top_bar_chrome(void) {
    int16_t menu_end, y;
    uint8_t i;

    g_api->menu_draw_bar(s_menus, MENU_COUNT, -1);
    for (i = 1; i < MENU_COUNT; i++) {
        int16_t dx = s_menus[i].x - 1;
        for (y = 2; y < GEOS_MENU_BAR_H - 2; y += 2) g_api->putpixel(dx, y, 0);
    }
    menu_end = s_menus[MENU_COUNT - 1].x + s_menus[MENU_COUNT - 1].w + 2;
    g_api->vline(menu_end, 0, GEOS_MENU_BAR_H, 0);
    if (menu_end + 1 < 570) {
        g_api->rect_fill(menu_end + 1, 0, 570 - (menu_end + 1), GEOS_MENU_BAR_H, PAT_GRAY50);
    }

    /* Classic GEOS chamfered striped title tab */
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

static void compute_min_max(const uint8_t *sers, uint8_t nser, uint8_t ncat,
                            int32_t *out_min, int32_t *out_max) {
    int32_t mn = 0, mx = 0;
    uint8_t first = 1, s, k;

    if (!s_auto_range && s_user_max > s_user_min) {
        *out_min = s_user_min;
        *out_max = s_user_max;
        return;
    }

    for (s = 0; s < nser; s++) {
        for (k = 0; k < ncat; k++) {
            int32_t v = data_val(sers[s], k);
            if (first) { mn = mx = v; first = 0; }
            else {
                if (v < mn) mn = v;
                if (v > mx) mx = v;
            }
        }
    }
    if (s_chart_type == CHART_COLUMN || s_chart_type == CHART_BAR || s_chart_type == CHART_AREA) {
        if (mn > 0) mn = 0;
        if (mx < 0) mx = 0;
    }
    if (mn == mx) {
        mx = mn + 1000L;
    } else {
        /* Add ~10% headroom on top */
        int32_t pad = (int32_t)u32_divmod((uint32_t)(mx - mn), 10UL, 0);
        if (pad < 100L) pad = 100L;
        mx += pad;
    }
    *out_min = mn;
    *out_max = mx;
}

static void draw_legend_series(const uint8_t *sers, uint8_t nser, uint8_t use_markers) {
    uint8_t i;
    g_api->rect_fill(LEG_X, LEG_Y, LEG_W, (int16_t)(16 + nser * 16), PAT_WHITE);
    g_api->rect_frame(LEG_X, LEG_Y, LEG_W, (int16_t)(16 + nser * 16), 0);
    g_api->draw_text_clip(LEG_X + 6, LEG_Y + 4, LEG_W - 12, "Legend", 0);
    g_api->hline(LEG_X + 2, LEG_Y + 14, LEG_W - 4, 0);

    for (i = 0; i < nser; i++) {
        int16_t iy = LEG_Y + 18 + (int16_t)i * 15;
        if (use_markers) {
            draw_marker(LEG_X + 11, iy + 4, i);
        } else {
            fill_pat_rect(LEG_X + 6, iy, 12, 9, i);
            g_api->rect_frame(LEG_X + 6, iy, 12, 9, 0);
        }
        g_api->draw_text_clip(LEG_X + 22, iy + 1, LEG_W - 26, series_name(sers[i]), 0);
    }
}

static void draw_legend_cats(uint8_t ncat) {
    uint8_t i, show = (ncat > 8) ? 8 : ncat;
    int16_t lh = (int16_t)(16 + show * 14);
    g_api->rect_fill(LEG_X, LEG_Y, LEG_W, lh, PAT_WHITE);
    g_api->rect_frame(LEG_X, LEG_Y, LEG_W, lh, 0);
    g_api->draw_text_clip(LEG_X + 6, LEG_Y + 4, LEG_W - 12, series_name(s_single_ser), 0);
    g_api->hline(LEG_X + 2, LEG_Y + 14, LEG_W - 4, 0);

    for (i = 0; i < show; i++) {
        int16_t iy = LEG_Y + 17 + (int16_t)i * 14;
        fill_pat_rect(LEG_X + 6, iy, 12, 9, i);
        g_api->rect_frame(LEG_X + 6, iy, 12, 9, 0);
        g_api->draw_text_clip(LEG_X + 22, iy + 1, LEG_W - 26, cat_name(i), 0);
    }
}

static void draw_y_axis_and_grid(int32_t vmin, int32_t vmax) {
    uint8_t t;
    char lbl[20];
    int16_t lw;

    g_api->rect_frame(PLOT_X, PLOT_Y, PLOT_W, PLOT_H, 0);
    for (t = 0; t <= 4; t++) {
        int16_t ty = PLOT_Y + PLOT_H - (int16_t)(((int16_t)t * PLOT_H) >> 2);
        int32_t tv = vmin + (int32_t)u32_mul16_div32((uint32_t)(vmax - vmin), t, 4UL);
        format_fp_val(tv, s_num_fmt, lbl);
        lw = g_api->text_width(lbl);
        g_api->draw_text_clip((PLOT_X - lw - 5 > 2) ? (PLOT_X - lw - 5) : 2,
                              ty - 4, PLOT_X - 6, lbl, 0);
        g_api->hline(PLOT_X - 3, ty, 4, 0);
        if (s_show_grid && t > 0 && t < 4) {
            int16_t gx;
            for (gx = PLOT_X + 2; gx < PLOT_X + PLOT_W - 1; gx += 4) {
                g_api->putpixel(gx, ty, 0);
            }
        }
    }
}

static void draw_chart_mode(void) {
    uint8_t sers[MAX_SERIES];
    uint8_t nser = collect_active_series(sers);
    uint8_t ncat = total_cats_avail();
    int32_t vmin = 0, vmax = 1000L;

    g_api->rect_fill(0, CH_TOP_Y, GEOS_W, CH_BOT_Y - CH_TOP_Y + 1, PAT_WHITE);

    /* Centered Chart Title */
    if (s_title[0]) {
        int16_t tw = g_api->text_width(s_title);
        int16_t tx = (GEOS_W - tw) >> 1;
        if (tx < 8) tx = 8;
        g_api->draw_text_clip(tx, CH_TOP_Y + 4, GEOS_W - 16, s_title, 0);
    }

    if (ncat == 0 || total_series_avail() == 0) {
        g_api->draw_text_clip(180, 95, 300, "No data. Use Edit -> Paste Text Scrap (Ctrl+V).", 0);
        g_api->dirty_add(0, CH_TOP_Y, GEOS_W, CH_BOT_Y - CH_TOP_Y + 1);
        return;
    }

    if (s_single_ser >= total_series_avail()) s_single_ser = 0;

    /* ---- 1. COLUMN (VERTICAL BARS) ---- */
    if (s_chart_type == CHART_COLUMN) {
        int16_t zero_y, group_w, bar_w;
        uint8_t k, s;
        compute_min_max(sers, nser, ncat, &vmin, &vmax);
        draw_y_axis_and_grid(vmin, vmax);
        draw_legend_series(sers, nser, 0);

        zero_y = PLOT_Y + PLOT_H - scale_val_px(0, vmin, vmax, PLOT_H);
        g_api->hline(PLOT_X, zero_y, PLOT_W, 0);

        group_w = PLOT_W / (int16_t)ncat;
        bar_w = (group_w - 8) / (int16_t)nser;
        if (bar_w < 4) bar_w = 4;
        if (bar_w > 28) bar_w = 28;

        for (k = 0; k < ncat; k++) {
            int16_t gx = PLOT_X + (int16_t)k * group_w;
            int16_t total_bw = bar_w * (int16_t)nser;
            int16_t bx0 = gx + ((group_w - total_bw) >> 1);
            int16_t lw = g_api->text_width(cat_name(k));
            int16_t lx = gx + ((group_w - lw) >> 1);
            if (lx < PLOT_X) lx = PLOT_X;
            g_api->draw_text_clip(lx, PLOT_Y + PLOT_H + 5, group_w, cat_name(k), 0);

            for (s = 0; s < nser; s++) {
                int32_t v = data_val(sers[s], k);
                int16_t vy = PLOT_Y + PLOT_H - scale_val_px(v, vmin, vmax, PLOT_H);
                int16_t bx = bx0 + (int16_t)s * bar_w;
                int16_t top = (vy < zero_y) ? vy : zero_y;
                int16_t bh  = (vy < zero_y) ? (zero_y - vy) : (vy - zero_y);
                if (bh > 0) {
                    fill_pat_rect(bx, top, bar_w - 1, bh, s);
                    g_api->rect_frame(bx, top, bar_w - 1, bh, 0);
                }
            }
        }
    }
    /* ---- 2. BAR (HORIZONTAL BARS) ---- */
    else if (s_chart_type == CHART_BAR) {
        int16_t zero_x, group_h, bar_h;
        uint8_t k, s, t;
        char lbl[20];
        compute_min_max(sers, nser, ncat, &vmin, &vmax);
        g_api->rect_frame(PLOT_X, PLOT_Y, PLOT_W, PLOT_H, 0);
        draw_legend_series(sers, nser, 0);

        /* X-axis ticks along bottom */
        for (t = 0; t <= 4; t++) {
            int16_t tx = PLOT_X + (int16_t)(((int16_t)t * PLOT_W) >> 2);
            int32_t tv = vmin + (int32_t)u32_mul16_div32((uint32_t)(vmax - vmin), t, 4UL);
            int16_t lw;
            format_fp_val(tv, s_num_fmt, lbl);
            lw = g_api->text_width(lbl);
            g_api->vline(tx, PLOT_Y + PLOT_H, 3, 0);
            g_api->draw_text_clip(tx - (lw >> 1), PLOT_Y + PLOT_H + 5, 64, lbl, 0);
            if (s_show_grid && t > 0 && t < 4) {
                int16_t gy;
                for (gy = PLOT_Y + 2; gy < PLOT_Y + PLOT_H - 1; gy += 4) g_api->putpixel(tx, gy, 0);
            }
        }

        zero_x = PLOT_X + scale_val_px(0, vmin, vmax, PLOT_W);
        g_api->vline(zero_x, PLOT_Y, PLOT_H, 0);

        group_h = PLOT_H / (int16_t)ncat;
        bar_h = (group_h - 4) / (int16_t)nser;
        if (bar_h < 3) bar_h = 3;
        if (bar_h > 14) bar_h = 14;

        for (k = 0; k < ncat; k++) {
            int16_t gy = PLOT_Y + (int16_t)k * group_h;
            int16_t total_bh = bar_h * (int16_t)nser;
            int16_t by0 = gy + ((group_h - total_bh) >> 1);
            int16_t lw = g_api->text_width(cat_name(k));
            g_api->draw_text_clip((PLOT_X - lw - 5 > 2) ? (PLOT_X - lw - 5) : 2,
                                  gy + (group_h >> 1) - 4, PLOT_X - 6, cat_name(k), 0);

            for (s = 0; s < nser; s++) {
                int32_t v = data_val(sers[s], k);
                int16_t vx = PLOT_X + scale_val_px(v, vmin, vmax, PLOT_W);
                int16_t by = by0 + (int16_t)s * bar_h;
                int16_t left = (vx < zero_x) ? vx : zero_x;
                int16_t bw   = (vx < zero_x) ? (zero_x - vx) : (vx - zero_x);
                if (bw > 0) {
                    fill_pat_rect(left, by, bw, bar_h - 1, s);
                    g_api->rect_frame(left, by, bw, bar_h - 1, 0);
                }
            }
        }
    }
    /* ---- 3. LINE & 4. POINT ---- */
    else if (s_chart_type == CHART_LINE || s_chart_type == CHART_POINT) {
        uint8_t k, s;
        int16_t step_x = (ncat > 1) ? ((PLOT_W - 24) / (int16_t)(ncat - 1)) : 0;
        compute_min_max(sers, nser, ncat, &vmin, &vmax);
        draw_y_axis_and_grid(vmin, vmax);
        draw_legend_series(sers, nser, 1);

        for (k = 0; k < ncat; k++) {
            int16_t px = (ncat > 1) ? (PLOT_X + 12 + (int16_t)k * step_x) : (PLOT_X + (PLOT_W >> 1));
            int16_t lw = g_api->text_width(cat_name(k));
            g_api->vline(px, PLOT_Y + PLOT_H, 3, 0);
            g_api->draw_text_clip(px - (lw >> 1), PLOT_Y + PLOT_H + 5, 56, cat_name(k), 0);
        }

        for (s = 0; s < nser; s++) {
            int16_t prev_x = 0, prev_y = 0;
            for (k = 0; k < ncat; k++) {
                int16_t px = (ncat > 1) ? (PLOT_X + 12 + (int16_t)k * step_x) : (PLOT_X + (PLOT_W >> 1));
                int16_t py = PLOT_Y + PLOT_H - scale_val_px(data_val(sers[s], k), vmin, vmax, PLOT_H);
                if (s_chart_type == CHART_LINE && k > 0) {
                    g_api->line(prev_x, prev_y, px, py, 0);
                }
                draw_marker(px, py, s);
                prev_x = px; prev_y = py;
            }
        }
    }
    /* ---- 5. AREA ---- */
    else if (s_chart_type == CHART_AREA) {
        uint8_t k, s;
        int16_t zero_y;
        int16_t step_x = (ncat > 1) ? ((PLOT_W - 16) / (int16_t)(ncat - 1)) : 0;
        compute_min_max(sers, nser, ncat, &vmin, &vmax);
        draw_y_axis_and_grid(vmin, vmax);
        draw_legend_series(sers, nser, 0);

        zero_y = PLOT_Y + PLOT_H - scale_val_px(0, vmin, vmax, PLOT_H);
        for (k = 0; k < ncat; k++) {
            int16_t px = (ncat > 1) ? (PLOT_X + 8 + (int16_t)k * step_x) : (PLOT_X + (PLOT_W >> 1));
            int16_t lw = g_api->text_width(cat_name(k));
            g_api->draw_text_clip(px - (lw >> 1), PLOT_Y + PLOT_H + 5, 56, cat_name(k), 0);
        }

        /* Draw back-to-front so lower series remain visible */
        for (s = nser; s > 0; s--) {
            uint8_t si = (uint8_t)(s - 1);
            for (k = 0; k + 1 < ncat; k++) {
                int16_t x0 = PLOT_X + 8 + (int16_t)k * step_x;
                int16_t x1 = PLOT_X + 8 + (int16_t)(k + 1) * step_x;
                int16_t y0 = PLOT_Y + PLOT_H - scale_val_px(data_val(sers[si], k), vmin, vmax, PLOT_H);
                int16_t y1 = PLOT_Y + PLOT_H - scale_val_px(data_val(sers[si], (uint8_t)(k + 1)), vmin, vmax, PLOT_H);
                int16_t x;
                for (x = x0; x <= x1; x++) {
                    int16_t dy = y1 - y0;
                    uint16_t ady = (uint16_t)(dy < 0 ? -dy : dy);
                    uint16_t step = (x1 > x0) ? (uint16_t)((ady * (uint16_t)(x - x0)) / (uint16_t)(x1 - x0)) : 0;
                    int16_t y = (dy < 0) ? (int16_t)(y0 - (int16_t)step) : (int16_t)(y0 + (int16_t)step);
                    int16_t yt = (y < zero_y) ? y : zero_y;
                    int16_t yb = (y < zero_y) ? zero_y : y;
                    int16_t yy;
                    for (yy = yt; yy <= yb; yy++) pat_pixel(x, yy, si);
                }
                g_api->line(x0, y0, x1, y1, 0);
            }
        }
        g_api->rect_frame(PLOT_X, PLOT_Y, PLOT_W, PLOT_H, 0);
    }
    /* ---- 6. PIE (SINGLE SERIES, 2:1 ASPECT CORRECTED) ---- */
    else if (s_chart_type == CHART_PIE) {
        uint32_t sum = 0;
        uint8_t k, neg = 0;
        uint8_t ang[MAX_TROWS + 1];
        int16_t cx = 250, cy = 104, rx = 112, ry = 56;

        for (k = 0; k < ncat; k++) {
            int32_t v = data_val(s_single_ser, k);
            if (v < 0) { neg = 1; break; }
            sum += (uint32_t)v;
        }
        draw_legend_cats(ncat);
        if (neg || sum == 0UL) {
            g_api->draw_text_clip(110, 96, 360,
                neg ? "Pie chart cannot plot negative values." : "All values are zero.", 0);
            g_api->dirty_add(0, CH_TOP_Y, GEOS_W, CH_BOT_Y - CH_TOP_Y + 1);
            return;
        }

        /* Compute cumulative slice angles in 0..64 */
        {
            uint32_t acc = 0;
            ang[0] = 0;
            for (k = 0; k < ncat; k++) {
                acc += (uint32_t)data_val(s_single_ser, k);
                ang[k + 1] = (uint8_t)u32_mul16_div32(acc, 64, sum);
                if (ang[k + 1] > 64) ang[k + 1] = 64;
            }
            ang[ncat] = 64;
        }

        /* Fill each pie wedge using triangles from center to 64-gon perimeter */
        for (k = 0; k < ncat; k++) {
            uint8_t a;
            for (a = ang[k]; a < ang[k + 1]; a++) {
                int16_t x1 = cx + (int16_t)((cos64(a) * rx) >> 8);
                int16_t y1 = cy + (int16_t)((sin64(a) * ry) >> 8);
                int16_t x2 = cx + (int16_t)((cos64((uint8_t)(a + 1)) * rx) >> 8);
                int16_t y2 = cy + (int16_t)((sin64((uint8_t)(a + 1)) * ry) >> 8);
                /* Simple bounding-box scanline triangle fill (pure 16-bit!) */
                int16_t miny = cy, maxy = cy, yy;
                if (y1 < miny) miny = y1;
                if (y2 < miny) miny = y2;
                if (y1 > maxy) maxy = y1;
                if (y2 > maxy) maxy = y2;
                for (yy = miny; yy <= maxy; yy++) {
                    int16_t lx = 9999, rx_e = -9999;
                    int16_t vx[3], vy[3];
                    uint8_t e;
                    vx[0] = cx; vy[0] = cy;
                    vx[1] = x1; vy[1] = y1;
                    vx[2] = x2; vy[2] = y2;
                    for (e = 0; e < 3; e++) {
                        uint8_t ne = (uint8_t)((e + 1) % 3);
                        int16_t ay = vy[e], by = vy[ne];
                        if ((ay <= yy && by >= yy) || (by <= yy && ay >= yy)) {
                            int16_t ix;
                            if (ay == by) {
                                if (vx[e] < lx) lx = vx[e];
                                if (vx[e] > rx_e) rx_e = vx[e];
                                ix = vx[ne];
                            } else {
                                ix = vx[e] + (int16_t)(((int16_t)(vx[ne] - vx[e]) * (yy - ay)) / (by - ay));
                            }
                            if (ix < lx) lx = ix;
                            if (ix > rx_e) rx_e = ix;
                        }
                    }
                    for (; lx <= rx_e; lx++) pat_pixel(lx, yy, k);
                }
            }
        }
        /* Crisp outer ellipse outline + radial slice dividers + % labels */
        {
            uint8_t a;
            for (a = 0; a < 64; a++) {
                int16_t x1 = cx + (int16_t)((cos64(a) * rx) >> 8);
                int16_t y1 = cy + (int16_t)((sin64(a) * ry) >> 8);
                int16_t x2 = cx + (int16_t)((cos64((uint8_t)(a + 1)) * rx) >> 8);
                int16_t y2 = cy + (int16_t)((sin64((uint8_t)(a + 1)) * ry) >> 8);
                g_api->line(x1, y1, x2, y2, 0);
            }
            for (k = 0; k < ncat; k++) {
                uint8_t a0 = ang[k], mid = (uint8_t)((ang[k] + ang[k + 1]) >> 1);
                int16_t ex = cx + (int16_t)((cos64(a0) * rx) >> 8);
                int16_t ey = cy + (int16_t)((sin64(a0) * ry) >> 8);
                g_api->line(cx, cy, ex, ey, 0);
                if (ang[k + 1] > ang[k] + 2) {
                    uint16_t pct = (uint16_t)u32_mul16_div32((uint32_t)data_val(s_single_ser, k), 100, sum);
                    char pb[8];
                    int16_t lx = cx + (int16_t)((cos64(mid) * (rx + 28)) >> 8) - 10;
                    int16_t ly = cy + (int16_t)((sin64(mid) * (ry + 12)) >> 8) - 4;
                    u16_str(pct, pb); s_cat(pb, "%");
                    if (lx < 4) lx = 4;
                    if (lx > LEG_X - 30) lx = LEG_X - 30;
                    if (ly < CH_TOP_Y + 14) ly = CH_TOP_Y + 14;
                    if (ly > CH_BOT_Y - 12) ly = CH_BOT_Y - 12;
                    g_api->draw_text_clip(lx, ly, 34, pb, 0);
                }
            }
        }
    }
    /* ---- 7. UNIBAR (100% STACKED SINGLE SERIES) ---- */
    else if (s_chart_type == CHART_UNIBAR) {
        uint32_t sum = 0, acc = 0;
        uint8_t k, neg = 0;
        int16_t ux = 44, uy = 76, uw = 448, uh = 46;

        for (k = 0; k < ncat; k++) {
            int32_t v = data_val(s_single_ser, k);
            if (v < 0) { neg = 1; break; }
            sum += (uint32_t)v;
        }
        draw_legend_cats(ncat);
        if (neg || sum == 0UL) {
            g_api->draw_text_clip(110, 96, 360,
                neg ? "Unibar cannot plot negative values." : "All values are zero.", 0);
            g_api->dirty_add(0, CH_TOP_Y, GEOS_W, CH_BOT_Y - CH_TOP_Y + 1);
            return;
        }

        g_api->rect_frame(ux, uy, uw, uh, 0);
        for (k = 0; k < ncat; k++) {
            uint32_t v = (uint32_t)data_val(s_single_ser, k);
            int16_t x0 = ux + (int16_t)u32_mul16_div32(acc, (uint16_t)uw, sum);
            int16_t x1;
            acc += v;
            x1 = (k + 1 == ncat) ? (ux + uw) : (ux + (int16_t)u32_mul16_div32(acc, (uint16_t)uw, sum));
            if (x1 > x0) {
                uint16_t pct = (uint16_t)u32_mul16_div32(v, 100, sum);
                char pb[8];
                fill_pat_rect(x0, uy, x1 - x0, uh, k);
                g_api->rect_frame(x0, uy, x1 - x0, uh, 0);
                if (x1 - x0 >= 22) {
                    int16_t ly = (k & 1) ? (uy + uh + 6) : (uy - 13);
                    u16_str(pct, pb); s_cat(pb, "%");
                    g_api->draw_text_clip(x0 + ((x1 - x0 - g_api->text_width(pb)) >> 1), ly, 36, pb, 0);
                }
            }
        }
    }
    /* ---- 8. SCATTER (SERIES 0 = X, SERIES 1..3 = Y) ---- */
    else if (s_chart_type == CHART_SCATTER) {
        int32_t xmin = 0, xmax = 1000L;
        uint8_t s, k, t;
        uint8_t ysers[MAX_SERIES];
        uint8_t ny = 0;
        char lbl[20];

        if (nser >= 2) {
            for (s = 1; s < nser; s++) ysers[ny++] = sers[s];
            compute_min_max(&sers[0], 1, ncat, &xmin, &xmax);
            compute_min_max(ysers, ny, ncat, &vmin, &vmax);
        } else {
            ysers[0] = sers[0]; ny = 1;
            xmin = 0; xmax = (int32_t)u32_mul100((uint32_t)(ncat > 1 ? ncat - 1 : 1));
            compute_min_max(ysers, 1, ncat, &vmin, &vmax);
        }

        draw_y_axis_and_grid(vmin, vmax);
        draw_legend_series(ysers, ny, 1);

        /* X-axis ticks */
        for (t = 0; t <= 4; t++) {
            int16_t tx = PLOT_X + (int16_t)(((int16_t)t * PLOT_W) >> 2);
            int32_t tv = xmin + (int32_t)u32_mul16_div32((uint32_t)(xmax - xmin), t, 4UL);
            int16_t lw;
            format_fp_val(tv, s_num_fmt, lbl);
            lw = g_api->text_width(lbl);
            g_api->vline(tx, PLOT_Y + PLOT_H, 3, 0);
            g_api->draw_text_clip(tx - (lw >> 1), PLOT_Y + PLOT_H + 5, 64, lbl, 0);
        }

        for (s = 0; s < ny; s++) {
            int16_t prev_x = 0, prev_y = 0;
            for (k = 0; k < ncat; k++) {
                int32_t xv = (nser >= 2) ? data_val(sers[0], k) : (int32_t)u32_mul100((uint32_t)k);
                int32_t yv = data_val(ysers[s], k);
                int16_t px = PLOT_X + scale_val_px(xv, xmin, xmax, PLOT_W);
                int16_t py = PLOT_Y + PLOT_H - scale_val_px(yv, vmin, vmax, PLOT_H);
                if (k > 0) g_api->line(prev_x, prev_y, px, py, 0);
                draw_marker(px, py, s);
                prev_x = px; prev_y = py;
            }
        }
    }

    g_api->dirty_add(0, CH_TOP_Y, GEOS_W, CH_BOT_Y - CH_TOP_Y + 1);
}

/* Data Mode Grid (toggle Series by Columns/Rows & select active series) */
static void draw_data_mode(void) {
    uint8_t r, c;
    uint8_t max_r = (s_nrows > 10) ? 10 : s_nrows;
    uint8_t max_c = (s_ncols > 7) ? 7 : s_ncols;
    int16_t gx = 12, gy = 40, cw = 76, ch = 12;

    g_api->rect_fill(0, CH_TOP_Y, GEOS_W, CH_BOT_Y - CH_TOP_Y + 1, PAT_WHITE);

    /* Mode toolbar */
    g_api->draw_text_clip(12, 21, 140, "Data Mode — Series:", 0);
    g_api->draw_button(142, 18, 84, 14, "By Columns", (uint8_t)(s_by_rows == 0));
    g_api->draw_button(232, 18, 72, 14, "By Rows",    (uint8_t)(s_by_rows == 1));
    g_api->draw_button(318, 18, 108, 14, "Paste TEXT.SCR", 0);
    g_api->draw_button(536, 18, 92, 14, "View Chart", 1);

    /* Table header row */
    g_api->rect_frame(gx, gy, (int16_t)((max_c + 1) * cw), (int16_t)((max_r + 1) * ch), 0);
    g_api->draw_text_clip(gx + 3, gy + 2, cw - 6, s_title, 0);
    for (c = 0; c < max_c; c++) {
        int16_t cx = gx + (int16_t)(c + 1) * cw;
        char hdr[20];
        g_api->vline(cx, gy, (int16_t)((max_r + 1) * ch), 0);
        if (!s_by_rows) {
            uint8_t on = (uint8_t)((s_ser_mask & (1U << c)) != 0);
            hdr[0] = '['; hdr[1] = on ? 'x' : ' '; hdr[2] = ']'; hdr[3] = ' '; hdr[4] = '\0';
            s_cat(hdr, s_col_lbl[c]);
        } else {
            s_ncpy(hdr, s_col_lbl[c], sizeof(hdr));
        }
        g_api->draw_text_clip(cx + 3, gy + 2, cw - 5, hdr, 0);
        if (!s_by_rows && c == s_single_ser && (s_chart_type == CHART_PIE || s_chart_type == CHART_UNIBAR)) {
            g_api->rect_invert(cx + 1, gy + 1, cw - 2, ch - 2);
        }
    }
    g_api->hline(gx, gy + ch, (int16_t)((max_c + 1) * cw), 0);

    for (r = 0; r < max_r; r++) {
        int16_t ry = gy + (int16_t)(r + 1) * ch;
        char rlbl[20];
        if (s_by_rows) {
            uint8_t on = (uint8_t)((s_ser_mask & (1U << r)) != 0);
            rlbl[0] = '['; rlbl[1] = on ? 'x' : ' '; rlbl[2] = ']'; rlbl[3] = ' '; rlbl[4] = '\0';
            s_cat(rlbl, s_row_lbl[r]);
        } else {
            s_ncpy(rlbl, s_row_lbl[r], sizeof(rlbl));
        }
        g_api->draw_text_clip(gx + 3, ry + 2, cw - 5, rlbl, 0);
        if (s_by_rows && r == s_single_ser && (s_chart_type == CHART_PIE || s_chart_type == CHART_UNIBAR)) {
            g_api->rect_invert(gx + 1, ry + 1, cw - 2, ch - 2);
        }
        for (c = 0; c < max_c; c++) {
            int16_t cx = gx + (int16_t)(c + 1) * cw;
            char nb[18];
            format_fp_val(s_vals[r][c], s_num_fmt, nb);
            g_api->draw_text_clip(cx + 3, ry + 2, cw - 5, nb, 0);
        }
        g_api->hline(gx, ry + ch, (int16_t)((max_c + 1) * cw), 0);
    }

    g_api->draw_text_clip(12, 174, 616,
        "Click [x] header to toggle series (Pie/Unibar uses clicked series). Click View Chart to plot.", 0);
    g_api->dirty_add(0, CH_TOP_Y, GEOS_W, CH_BOT_Y - CH_TOP_Y + 1);
}

static void draw_bottom_bar(void) {
    static const char *ch_names[8] = {
        "Column", "Bar", "Line", "Point", "Area", "Pie", "Unibar", "Scatter"
    };
    char info[64], nb[8];

    g_api->rect_fill(0, BOT_Y, GEOS_W, BOT_H, PAT_WHITE);
    g_api->hline(0, BOT_Y, GEOS_W, 0);

    g_api->draw_button(4,   BOT_Y + 1, 32, 11, "Col",   (uint8_t)(s_mode == MODE_CHART && s_chart_type == CHART_COLUMN));
    g_api->draw_button(38,  BOT_Y + 1, 32, 11, "Bar",   (uint8_t)(s_mode == MODE_CHART && s_chart_type == CHART_BAR));
    g_api->draw_button(72,  BOT_Y + 1, 34, 11, "Line",  (uint8_t)(s_mode == MODE_CHART && s_chart_type == CHART_LINE));
    g_api->draw_button(108, BOT_Y + 1, 30, 11, "Pie",   (uint8_t)(s_mode == MODE_CHART && s_chart_type == CHART_PIE));
    g_api->draw_button(142, BOT_Y + 1, 38, 11, "Data",  (uint8_t)(s_mode == MODE_DATA));

    s_cpy(info, ch_names[s_chart_type & 7]);
    s_cat(info, " | ");
    u16_str(total_series_avail(), nb); s_cat(info, nb);
    s_cat(info, " ser x ");
    u16_str(total_cats_avail(), nb); s_cat(info, nb);
    s_cat(info, " cat | Ctrl+V=Paste Ctrl+C=Photo");
    g_api->draw_text_clip(188, BOT_Y + 3, 354, info, 0);

    g_api->draw_button(546, BOT_Y + 1, 44, 11, "Paste", 0);
    g_api->draw_button(592, BOT_Y + 1, 44, 11, "Photo", 0);
}

static void draw_all(void) {
    draw_top_bar_chrome();
    if (s_mode == MODE_DATA) draw_data_mode();
    else                     draw_chart_mode();
    draw_bottom_bar();
    g_api->bg_capture_all();
    g_api->flush();
}

/* =========================================================================
 * Command Dispatcher
 * ========================================================================= */
static int dispatch_cmd(uint16_t cmd) {
    switch (cmd) {
    case CMD_ABOUT:
        g_api->dlg_alert("About geoChart",
                         "hobbyOS GEOS 1-Bit Charting App (INT 0x60)",
                         "8 Chart Types | TEXT.SCR -> Chart -> PHOTO.SCR");
        break;
    case CMD_QUIT:
        return 1;
    case CMD_FILE_NEW:
        load_demo_chart();
        draw_all();
        break;
    case CMD_FILE_OPEN:
        {
            char p[80];
            if (s_doc_path[0]) s_ncpy(p, s_doc_path, sizeof(p));
            else geos_path("CHART.VLR", p, sizeof(p));
            if (g_api->dlg_input("Open Chart", "VLIR (.VLR) path:", p, sizeof(p)) && p[0]) {
                if (load_vlir_chart(p) == 0) draw_all();
                else g_api->dlg_alert("Open Failed", "Not a valid geoChart .VLR:", p);
            }
        }
        break;
    case CMD_FILE_SAVE:
        if (!s_doc_path[0]) {
            geos_path("CHART.VLR", s_doc_path, sizeof(s_doc_path));
            if (!g_api->dlg_input("Save Chart", "Save as (.VLR):", s_doc_path, sizeof(s_doc_path))) {
                s_doc_path[0] = '\0';
                break;
            }
        }
        if (save_vlir_chart(s_doc_path) == 0) {
            s_dirty = 0; draw_all();
            g_api->dlg_alert("Saved", "Saved geoChart VLIR document:", s_doc_path);
        } else g_api->dlg_alert("Save Failed", "Could not write file:", s_doc_path);
        break;
    case CMD_FILE_SAVEAS:
        {
            char p[80];
            if (s_doc_path[0]) s_ncpy(p, s_doc_path, sizeof(p));
            else geos_path("CHART.VLR", p, sizeof(p));
            if (g_api->dlg_input("Save As", "VLIR (.VLR) path:", p, sizeof(p)) && p[0]) {
                s_ncpy(s_doc_path, p, sizeof(s_doc_path));
                if (save_vlir_chart(s_doc_path) == 0) {
                    s_dirty = 0; draw_all();
                    g_api->dlg_alert("Saved", "Saved geoChart VLIR document:", s_doc_path);
                } else g_api->dlg_alert("Save Failed", "Could not write file:", s_doc_path);
            }
        }
        break;
    case CMD_EDIT_COPYP:
        if (s_mode != MODE_CHART) { s_mode = MODE_CHART; draw_all(); }
        if (copy_chart_to_photo_scrap() == 0) {
            g_api->dlg_alert("Photo Scrap", "Copied 256x80 chart to PHOTO.SCR.",
                             "Paste into geoWrite or geoPaint.");
        } else {
            g_api->dlg_alert("Photo Scrap", "Could not write PHOTO.SCR.", 0);
        }
        break;
    case CMD_EDIT_PASTET:
        {
            int rd = g_api->scrap_read_text((char __far *)s_io_buf, sizeof(s_io_buf) - 1);
            if (rd > 0) {
                s_io_buf[rd] = '\0';
                if (parse_text_table((const char *)s_io_buf, (uint16_t)rd) == 0) {
                    s_mode = MODE_DATA;
                    s_dirty = 1;
                    draw_all();
                } else {
                    g_api->dlg_alert("Bad Format", "Could not parse TEXT.SCR table.",
                                     "Copy a range in geoCalc -> Copy Text Scrap.");
                }
            } else {
                g_api->dlg_alert("Text Scrap Empty", "TEXT.SCR has no data.",
                                 "Copy a range in geoCalc or NotePad first.");
            }
        }
        break;
    case CMD_EDIT_TITLE:
        if (g_api->dlg_input("Change Title", "Chart title:", s_title, sizeof(s_title))) {
            s_dirty = 1; draw_all();
        }
        break;
    case CMD_EDIT_RANGE:
        {
            char bmin[20], bmax[20];
            int32_t mn = 0, mx = 0;
            if (s_auto_range) { s_cpy(bmin, "auto"); s_cpy(bmax, "auto"); }
            else {
                format_fp_val(s_user_min, FMT_GENERAL, bmin);
                format_fp_val(s_user_max, FMT_GENERAL, bmax);
            }
            if (g_api->dlg_input("Axis Range", "Min value (or blank for auto):", bmin, sizeof(bmin))) {
                if (!bmin[0] || bmin[0] == 'a' || bmin[0] == 'A') {
                    s_auto_range = 1;
                } else if (parse_fp_number(bmin, &mn) &&
                           g_api->dlg_input("Axis Range", "Max value:", bmax, sizeof(bmax)) &&
                           parse_fp_number(bmax, &mx) && mx > mn) {
                    s_user_min = mn; s_user_max = mx; s_auto_range = 0;
                }
                s_dirty = 1; draw_all();
            }
        }
        break;
    case CMD_EDIT_GRID:
        s_show_grid ^= 1; s_dirty = 1; draw_all();
        break;
    case CMD_EDIT_FMT:
        s_num_fmt = (uint8_t)((s_num_fmt + 1) & 3); s_dirty = 1; draw_all();
        break;
    case CMD_CH_COL:     s_chart_type = CHART_COLUMN;  s_mode = MODE_CHART; s_dirty = 1; draw_all(); break;
    case CMD_CH_BAR:     s_chart_type = CHART_BAR;     s_mode = MODE_CHART; s_dirty = 1; draw_all(); break;
    case CMD_CH_LINE:    s_chart_type = CHART_LINE;    s_mode = MODE_CHART; s_dirty = 1; draw_all(); break;
    case CMD_CH_POINT:   s_chart_type = CHART_POINT;   s_mode = MODE_CHART; s_dirty = 1; draw_all(); break;
    case CMD_CH_AREA:    s_chart_type = CHART_AREA;    s_mode = MODE_CHART; s_dirty = 1; draw_all(); break;
    case CMD_CH_PIE:     s_chart_type = CHART_PIE;     s_mode = MODE_CHART; s_dirty = 1; draw_all(); break;
    case CMD_CH_UNIBAR:  s_chart_type = CHART_UNIBAR;  s_mode = MODE_CHART; s_dirty = 1; draw_all(); break;
    case CMD_CH_SCATTER: s_chart_type = CHART_SCATTER; s_mode = MODE_CHART; s_dirty = 1; draw_all(); break;
    case CMD_MODE_CHART: s_mode = MODE_CHART; draw_all(); break;
    case CMD_MODE_DATA:  s_mode = MODE_DATA;  draw_all(); break;
    case CMD_MODE_COLS:  s_by_rows = 0; s_single_ser = 0; s_dirty = 1; draw_all(); break;
    case CMD_MODE_ROWS:  s_by_rows = 1; s_single_ser = 0; s_dirty = 1; draw_all(); break;
    }
    return 0;
}

/* =========================================================================
 * Entry Point
 * ========================================================================= */
void app_main(void) {
    const char *args = os_get_args();
#ifdef GEOS_SELF_TEST
    uint8_t self_test = 0;
#endif

    g_api = geos_api_connect();
    if (!g_api) {
        os_puts("GEOCHART.GEO requires hobbyOS GEOS (run 'geos').\n");
        os_exit(1);
    }
    s_fb = g_api->fb_ptr();

#ifdef GEOS_SELF_TEST
    if (args && args[0] == '/' && (args[1] == 't' || args[1] == 'T')) {
        self_test = 1;
        load_demo_chart();
    } else
#endif
    if (args && args[0]) {
        if (load_vlir_chart(args) != 0) load_demo_chart();
    } else {
        load_demo_chart();
    }

    g_api->menu_layout(s_menus, MENU_COUNT);
    draw_all();
    g_api->cursor_show();

#ifdef GEOS_SELF_TEST
    if (self_test) {
        static const char tsv[] =
            "Sales\tQ1\tQ2\tQ3\n"
            "North\t$120.50\t$240.00\t$310.25\n"
            "South\t$95.00\t$180.75\t$265.00\n";
        char tp[80];
        uint8_t ct;
        uint16_t pw = 0, ph = 0;

        /* 1. Verify TEXT.SCR round-trip parse */
        if (g_api->scrap_write_text(tsv, s_len(tsv)) != 0) {
            os_puts("GEOCHART TEST FAIL: write TEXT.SCR\n");
            g_api->app_exit(1);
        }
        {
            int rd = g_api->scrap_read_text((char __far *)s_io_buf, sizeof(s_io_buf) - 1);
            if (rd <= 0 || parse_text_table((const char *)s_io_buf, (uint16_t)rd) != 0 ||
                s_nrows != 2 || s_ncols != 3 || s_vals[0][0] != 12050L || s_vals[1][2] != 26500L) {
                os_puts("GEOCHART TEST FAIL: parse TEXT.SCR\n");
                g_api->app_exit(2);
            }
        }
        /* 2. Render Data Mode + all 8 Chart types */
        s_mode = MODE_DATA; draw_data_mode();
        s_mode = MODE_CHART;
        for (ct = 0; ct < 8; ct++) {
            s_chart_type = ct;
            draw_chart_mode();
        }
        /* 3. Verify PHOTO.SCR export (256x80) */
        s_chart_type = CHART_COLUMN; draw_chart_mode(); g_api->flush();
        if (copy_chart_to_photo_scrap() != 0 ||
            g_api->scrap_read_photo(&pw, &ph, (uint8_t __far *)s_io_buf, sizeof(s_io_buf)) <= 0 ||
            pw != 256 || ph != 80) {
            os_puts("GEOCHART TEST FAIL: PHOTO.SCR\n");
            g_api->app_exit(3);
        }
        /* 4. Verify VLIR save/reload */
        geos_path("GCTEST.VLR", tp, sizeof(tp));
        if (save_vlir_chart(tp) != 0) {
            os_puts("GEOCHART TEST FAIL: save VLIR\n");
            g_api->app_exit(4);
        }
        load_demo_chart();
        if (load_vlir_chart(tp) != 0 || s_vals[0][0] != 12050L || s_ncols != 3) {
            os_file_delete(tp);
            os_puts("GEOCHART TEST FAIL: load VLIR\n");
            g_api->app_exit(5);
        }
        os_file_delete(tp);

        os_puts("GEOCHART SELF-TEST: ALL 8 CHARTS + SCRAP + VLIR PASS!\n");
        g_api->cursor_hide();
        g_api->app_exit(0);
    }
#endif

    while (1) {
        uint16_t key = 0;
        uint8_t click = 0, rclick = 0, btns = 0;
        int16_t mx = 0, my = 0;

        g_api->input_poll(&key, &click, &rclick, &mx, &my, &btns);

        if (key == KEY_ESC) break;
        if (key == KEY_F10) {
            uint16_t cmd = g_api->menu_track(s_menus, MENU_COUNT, 0);
            draw_top_bar_chrome(); g_api->flush();
            if (cmd && dispatch_cmd(cmd)) break;
        } else if (key == KEY_CTRL_C) { dispatch_cmd(CMD_EDIT_COPYP); }
        else if (key == KEY_CTRL_V)   { dispatch_cmd(CMD_EDIT_PASTET); }
        else if (key >= '1' && key <= '8') {
            s_chart_type = (uint8_t)(key - '1');
            s_mode = MODE_CHART;
            draw_all();
        } else if (key == 'd' || key == 'D') {
            s_mode = (uint8_t)(s_mode == MODE_CHART ? MODE_DATA : MODE_CHART);
            draw_all();
        }

        if (click) {
            /* 1. Top Menu Bar */
            if (my < GEOS_MENU_BAR_H) {
                uint8_t i;
                for (i = 0; i < MENU_COUNT; i++) {
                    if (mx >= s_menus[i].x && mx < s_menus[i].x + s_menus[i].w) {
                        uint16_t cmd = g_api->menu_track(s_menus, MENU_COUNT, (int8_t)i);
                        draw_top_bar_chrome(); g_api->flush();
                        if (cmd && dispatch_cmd(cmd)) goto quit_chart;
                        break;
                    }
                }
                continue;
            }
            /* 2. Data Mode Controls */
            if (s_mode == MODE_DATA && my >= CH_TOP_Y && my < BOT_Y) {
                if (pt_in(mx, my, 142, 18, 84, 14)) { dispatch_cmd(CMD_MODE_COLS); continue; }
                if (pt_in(mx, my, 232, 18, 72, 14)) { dispatch_cmd(CMD_MODE_ROWS); continue; }
                if (pt_in(mx, my, 318, 18, 108, 14)) { dispatch_cmd(CMD_EDIT_PASTET); continue; }
                if (pt_in(mx, my, 536, 18, 92, 14)) { dispatch_cmd(CMD_MODE_CHART); continue; }
                /* Click column headers when Series by Columns */
                if (!s_by_rows && my >= 40 && my < 52 && mx >= 88) {
                    uint8_t c = (uint8_t)((mx - 88) / 76);
                    if (c < s_ncols && c < 8) {
                        s_ser_mask ^= (uint8_t)(1U << c);
                        s_single_ser = c;
                        s_dirty = 1;
                        draw_all();
                    }
                    continue;
                }
                /* Click row headers when Series by Rows */
                if (s_by_rows && mx >= 12 && mx < 88 && my >= 52) {
                    uint8_t r = (uint8_t)((my - 52) / 12);
                    if (r < s_nrows && r < 8) {
                        s_ser_mask ^= (uint8_t)(1U << r);
                        s_single_ser = r;
                        s_dirty = 1;
                        draw_all();
                    }
                    continue;
                }
            }
            /* 3. Bottom Quick Bar */
            if (my >= BOT_Y) {
                if (pt_in(mx, my, 4,   BOT_Y, 32, BOT_H)) dispatch_cmd(CMD_CH_COL);
                else if (pt_in(mx, my, 38,  BOT_Y, 32, BOT_H)) dispatch_cmd(CMD_CH_BAR);
                else if (pt_in(mx, my, 72,  BOT_Y, 34, BOT_H)) dispatch_cmd(CMD_CH_LINE);
                else if (pt_in(mx, my, 108, BOT_Y, 30, BOT_H)) dispatch_cmd(CMD_CH_PIE);
                else if (pt_in(mx, my, 142, BOT_Y, 38, BOT_H)) {
                    s_mode = (uint8_t)(s_mode == MODE_CHART ? MODE_DATA : MODE_CHART);
                    draw_all();
                } else if (pt_in(mx, my, 546, BOT_Y, 44, BOT_H)) dispatch_cmd(CMD_EDIT_PASTET);
                else if (pt_in(mx, my, 592, BOT_Y, 44, BOT_H)) dispatch_cmd(CMD_EDIT_COPYP);
                continue;
            }
        }
    }

quit_chart:
    g_api->cursor_hide();
    g_api->app_exit(0);
}
