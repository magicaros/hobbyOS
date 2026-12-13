/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * hobbyOS geoWrite (/GEOS/APPS/GEOWRITE.GEO)
 * Native multi-page GEOS Word Processor & Desktop Publisher running on
 * the resident INT 0x60 GEOS Kernal API.
 * Features:
 * - Loadable proportional/fixed fonts (/GEOS/FONTS/{BSW,ROMA,MONO,TITLE}.FNT)
 * - Per-character font & algorithmic styles (Plain, Bold, Italic, Underline)
 * - Left / Center alignment, text selection, Ctrl+A/C/X/V (TEXT.SCR)
 * - Inline PHOTO.SCR bitmap embedding per page (persisted in VLIR!)
 * - 16-page VLIR (.VLR, VLIR_TYPE_WRITE) documents + Plain .TXT Import/Export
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
static void u16_str(uint16_t v, char *o) {
    char t[8]; uint16_t n = 0;
    if (!v) { o[0] = '0'; o[1] = '\0'; return; }
    while (v) { t[n++] = (char)('0' + (v % 10)); v /= 10; }
    while (n) *o++ = t[--n];
    *o = '\0';
}
static int pt_in(int16_t px, int16_t py, int16_t x, int16_t y, int16_t w, int16_t h) {
    return (px >= x && px < x + w && py >= y && py < y + h);
}

/* =========================================================================
 * Loadable .FNT Font Subsystem (4 fonts cached in DGROUP)
 * ========================================================================= */
#define FONT_BSW    0
#define FONT_ROMA   1
#define FONT_MONO   2
#define FONT_TITLE  3
#define FONT_COUNT  4

#define STYLE_BOLD   0x04
#define STYLE_ITALIC 0x08
#define STYLE_UNDER  0x10
#define ALIGN_CENTER 0x20

#define ATTR_FONT(a) ((uint8_t)((a) & 0x03))

#pragma pack(push, 1)
typedef struct {
    char    magic[4];   /* "GFNT" */
    uint8_t height;     /* 8..16 */
    uint8_t row_bytes;  /* 1 or 2 */
    char    name[10];
    uint8_t widths[95];
} gfnt_hdr_t;
#pragma pack(pop)

/* Static storage for all 4 loaded fonts (~5.7 KB total) */
static uint8_t s_fnt_small[3][1024];  /* BSW, ROMA, MONO (966 B each) */
static uint8_t s_fnt_title[2848];     /* TITLE (2,771 B) */
static uint8_t s_fnt_loaded[FONT_COUNT];

static const char *s_fnt_paths[FONT_COUNT] = {
    "/GEOS/FONTS/BSW.FNT",
    "/GEOS/FONTS/ROMA.FNT",
    "/GEOS/FONTS/MONO.FNT",
    "/GEOS/FONTS/TITLE.FNT"
};

static const char *s_fnt_names[FONT_COUNT] = {
    "BSW", "Roma", "Mono", "Title"
};

static const gfnt_hdr_t *get_font_hdr(uint8_t fid) {
    if (fid >= FONT_COUNT) fid = FONT_BSW;
    if (!s_fnt_loaded[fid]) return 0;
    return (fid == FONT_TITLE) ? (const gfnt_hdr_t *)s_fnt_title
                               : (const gfnt_hdr_t *)s_fnt_small[fid];
}

static void load_all_fonts(void) {
    uint8_t i;
    for (i = 0; i < FONT_COUNT; i++) {
        uint8_t *dst = (i == FONT_TITLE) ? s_fnt_title : s_fnt_small[i];
        uint16_t cap = (i == FONT_TITLE) ? sizeof(s_fnt_title) : sizeof(s_fnt_small[0]);
        uint16_t rd = os_file_read(s_fnt_paths[i], (void __far *)dst, cap);
        const gfnt_hdr_t *h = (const gfnt_hdr_t *)dst;
        if (rd >= sizeof(gfnt_hdr_t) &&
            h->magic[0] == 'G' && h->magic[1] == 'F' &&
            h->magic[2] == 'N' && h->magic[3] == 'T') {
            s_fnt_loaded[i] = 1;
        } else {
            s_fnt_loaded[i] = 0;
        }
    }
}

static int16_t fnt_char_w(uint8_t attr, char c) {
    const gfnt_hdr_t *h = get_font_hdr(ATTR_FONT(attr));
    int16_t w;
    if (c < 32 || c > 126) c = '?';
    if (!h) w = g_api->char_width(c);
    else    w = (int16_t)h->widths[(uint8_t)(c - 32)];
    if (attr & STYLE_BOLD) w += 1;
    return w;
}

static int16_t fnt_height(uint8_t attr) {
    const gfnt_hdr_t *h = get_font_hdr(ATTR_FONT(attr));
    return h ? (int16_t)h->height : GEOS_FONT_H;
}

static void fnt_draw_glyph(int16_t x, int16_t y, uint8_t attr, char c, uint8_t invert) {
    const gfnt_hdr_t *h = get_font_hdr(ATTR_FONT(attr));
    uint8_t idx;
    int16_t cw = fnt_char_w(attr, c);
    int16_t fh = fnt_height(attr);
    uint8_t __far *fb = g_api->fb_ptr();
    const uint8_t *gdata;
    int16_t r, col;

    if (c < 32 || c > 126) c = '?';
    if (invert) {
        g_api->rect_fill(x, y, cw, fh + 1, PAT_BLACK);
    }

    if (!h) {
        char tmp[2]; tmp[0] = c; tmp[1] = '\0';
        g_api->draw_text(x, y, tmp, invert);
        return;
    }

    idx = (uint8_t)(c - 32);
    gdata = ((const uint8_t *)h) + sizeof(gfnt_hdr_t) + (uint16_t)idx * (uint16_t)h->height * (uint16_t)h->row_bytes;

    for (r = 0; r < (int16_t)h->height; r++) {
        int16_t py = y + r;
        uint16_t row_bits;
        int16_t shear = ((attr & STYLE_ITALIC) && r < (fh >> 1)) ? 1 : 0;
        uint16_t row_off;

        if (py < 0 || py >= GEOS_H) continue;
        if (h->row_bytes == 1) {
            row_bits = (uint16_t)gdata[r] << 8;
        } else {
            row_bits = ((uint16_t)gdata[r * 2] << 8) | (uint16_t)gdata[r * 2 + 1];
        }
        if (attr & STYLE_BOLD) row_bits |= (row_bits >> 1);
        if (!row_bits) continue;

        row_off = (uint16_t)(((uint16_t)py << 6) + ((uint16_t)py << 4));
        for (col = 0; col < 16; col++) {
            if (row_bits & (0x8000U >> col)) {
                int16_t px = x + col + shear;
                if (px >= 0 && px < GEOS_W) {
                    uint16_t off = (uint16_t)(row_off + ((uint16_t)px >> 3));
                    uint8_t mask = (uint8_t)(0x80 >> (px & 7));
                    if (invert) fb[off] |= mask;
                    else        fb[off] &= (uint8_t)~mask;
                }
            }
        }
    }

    if (attr & STYLE_UNDER) {
        g_api->hline(x, y + fh - 1, cw, invert ? 1 : 0);
    }
    g_api->dirty_add(x, y, cw + 1, fh + 1);
}

/* =========================================================================
 * Document & Page State (16 VLIR pages, parallel text + attr + inline photo)
 * ========================================================================= */
#define GW_MAX_CHARS    1024
#define GW_MAX_PAGES    16
#define GW_PHOTO_MAX    2600

#define PG_X            14
#define PG_Y            34
#define PG_W            612
#define PG_H            160
#define PG_DOG_SZ       18
#define TXT_X           24
#define TXT_Y           40
#define TXT_W           592
#define TXT_H           144

static char     s_text[GW_MAX_CHARS];
static uint8_t  s_attr[GW_MAX_CHARS];
static uint16_t s_len_doc = 0;
static uint16_t s_cur = 0;
static uint16_t s_anchor = 0;
static uint8_t  s_cur_attr = FONT_BSW;
static uint8_t  s_page = 0;
static uint8_t  s_dirty = 0;
static char     s_doc_path[80];

/* Inline PHOTO.SCR graphic embedded on current page */
static uint16_t s_photo_w = 0;
static uint16_t s_photo_h = 0;
static uint16_t s_photo_bytes = 0;
static uint8_t  s_photo_bits[GW_PHOTO_MAX];

/* Scratch buffer for VLIR page serialization */
static uint8_t  s_io_buf[GW_MAX_CHARS * 2 + 4];

/* Menus */
#define CMD_ABOUT       101
#define CMD_DA_NOTEPAD  102
#define CMD_DA_CALC     103
#define CMD_DA_SYSINFO  104
#define CMD_QUIT        105

#define CMD_FILE_NEW    201
#define CMD_FILE_OPEN   202
#define CMD_FILE_SAVE   203
#define CMD_FILE_SAVEAS 204
#define CMD_FILE_EXPTXT 205
#define CMD_FILE_IMPTXT 206

#define CMD_EDIT_CUT    301
#define CMD_EDIT_COPY   302
#define CMD_EDIT_PASTE  303
#define CMD_EDIT_PPHOTO 304
#define CMD_EDIT_CPHOTO 305
#define CMD_EDIT_SELALL 306

#define CMD_FNT_BSW     401
#define CMD_FNT_ROMA    402
#define CMD_FNT_MONO    403
#define CMD_FNT_TITLE   404

#define CMD_STY_PLAIN   501
#define CMD_STY_BOLD    502
#define CMD_STY_ITALIC  503
#define CMD_STY_UNDER   504
#define CMD_ALN_LEFT    505
#define CMD_ALN_CENTER  506

static const geos_fmenu_item_t s_m_app[] = {
    { "About geoWrite", CMD_ABOUT,      1 },
    { 0,                0,              0 },
    { "Note Pad",       CMD_DA_NOTEPAD, 1 },
    { "Calculator",     CMD_DA_CALC,    1 },
    { "System Info",    CMD_DA_SYSINFO, 1 },
    { 0,                0,              0 },
    { "Quit to deskTop",CMD_QUIT,       1 }
};

static const geos_fmenu_item_t s_m_file[] = {
    { "New Document",   CMD_FILE_NEW,    1 },
    { "Open .VLR...",   CMD_FILE_OPEN,   1 },
    { "Save",           CMD_FILE_SAVE,   1 },
    { "Save As...",     CMD_FILE_SAVEAS, 1 },
    { 0,                0,               0 },
    { "Import .TXT...", CMD_FILE_IMPTXT, 1 },
    { "Export .TXT...", CMD_FILE_EXPTXT, 1 }
};

static const geos_fmenu_item_t s_m_edit[] = {
    { "Cut  (Ctrl+X)",   CMD_EDIT_CUT,    1 },
    { "Copy (Ctrl+C)",   CMD_EDIT_COPY,   1 },
    { "Paste (Ctrl+V)",  CMD_EDIT_PASTE,  1 },
    { "Select All",      CMD_EDIT_SELALL, 1 },
    { 0,                 0,               0 },
    { "Paste PHOTO.SCR", CMD_EDIT_PPHOTO, 1 },
    { "Clear Photo",     CMD_EDIT_CPHOTO, 1 }
};

static const geos_fmenu_item_t s_m_font[] = {
    { "BSW   (9pt Sans)",  CMD_FNT_BSW,   1 },
    { "Roma  (9pt Serif)", CMD_FNT_ROMA,  1 },
    { "Mono  (9pt Fixed)", CMD_FNT_MONO,  1 },
    { "Title (14pt Bold)", CMD_FNT_TITLE, 1 }
};

static const geos_fmenu_item_t s_m_style[] = {
    { "Plain",          CMD_STY_PLAIN,  1 },
    { "Bold",           CMD_STY_BOLD,   1 },
    { "Italic",         CMD_STY_ITALIC, 1 },
    { "Underline",      CMD_STY_UNDER,  1 },
    { 0,                0,              0 },
    { "Align Left",     CMD_ALN_LEFT,   1 },
    { "Align Center",   CMD_ALN_CENTER, 1 }
};

static geos_fmenu_t s_menus[5] = {
    { "geoWrite", 0, 0, 7, s_m_app   },
    { "File",     0, 0, 7, s_m_file  },
    { "Edit",     0, 0, 7, s_m_edit  },
    { "Font",     0, 0, 4, s_m_font  },
    { "Style",    0, 0, 7, s_m_style }
};

/* =========================================================================
 * VLIR Page Serialization (Rec page*2 = Text+Attrs, Rec page*2+1 = Photo)
 * ========================================================================= */
static int save_page_to_vlir(const char *path, uint8_t pg) {
    uint16_t i, off = 0;

    if (os_file_size(path) < VLIR_HDR_SIZE) {
        if (g_api->vlir_create(path, VLIR_TYPE_WRITE, "geoWrite",
                               "geoWrite Rich VLIR Document",
                               g_api->get_icon(ICON_TEXT)) != 0) {
            return -1;
        }
    }

    s_io_buf[0] = (uint8_t)(s_len_doc & 0xFF);
    s_io_buf[1] = (uint8_t)(s_len_doc >> 8);
    off = 2;
    for (i = 0; i < s_len_doc; i++) s_io_buf[off++] = (uint8_t)s_text[i];
    for (i = 0; i < s_len_doc; i++) s_io_buf[off++] = s_attr[i];

    if (g_api->vlir_write_record(path, (uint8_t)(pg * 2), (const void __far *)s_io_buf, off) != 0) {
        return -1;
    }

    if (s_photo_w > 0 && s_photo_h > 0 && s_photo_bytes > 0) {
        uint8_t hdr[4];
        hdr[0] = (uint8_t)(s_photo_w & 0xFF); hdr[1] = (uint8_t)(s_photo_w >> 8);
        hdr[2] = (uint8_t)(s_photo_h & 0xFF); hdr[3] = (uint8_t)(s_photo_h >> 8);
        /* Pack header + bits into s_io_buf if fits, else truncate safely */
        {
            uint16_t pb = s_photo_bytes;
            if (pb + 4 > sizeof(s_io_buf)) pb = (uint16_t)(sizeof(s_io_buf) - 4);
            for (i = 0; i < 4; i++) s_io_buf[i] = hdr[i];
            for (i = 0; i < pb; i++) s_io_buf[4 + i] = s_photo_bits[i];
            g_api->vlir_write_record(path, (uint8_t)(pg * 2 + 1),
                                     (const void __far *)s_io_buf, (uint16_t)(4 + pb));
        }
    } else {
        g_api->vlir_write_record(path, (uint8_t)(pg * 2 + 1), (const void __far *)s_io_buf, 0);
    }
    return 0;
}

static void load_page_from_vlir(const char *path, uint8_t pg) {
    int rd;
    uint16_t i;

    s_len_doc = 0; s_cur = 0; s_anchor = 0;
    s_photo_w = 0; s_photo_h = 0; s_photo_bytes = 0;

    if (!path || !path[0] || os_file_size(path) < VLIR_HDR_SIZE) return;

    rd = g_api->vlir_read_record(path, (uint8_t)(pg * 2), (void __far *)s_io_buf, sizeof(s_io_buf));
    if (rd >= 2) {
        uint16_t n = (uint16_t)s_io_buf[0] | ((uint16_t)s_io_buf[1] << 8);
        if (n >= GW_MAX_CHARS) n = GW_MAX_CHARS - 1;
        if ((int)(2 + n * 2) <= rd) {
            s_len_doc = n;
            for (i = 0; i < n; i++) s_text[i] = (char)s_io_buf[2 + i];
            for (i = 0; i < n; i++) s_attr[i] = s_io_buf[2 + n + i];
            s_text[n] = '\0';
            s_cur = n;
            s_anchor = n;
        }
    }

    rd = g_api->vlir_read_record(path, (uint8_t)(pg * 2 + 1), (void __far *)s_io_buf, sizeof(s_io_buf));
    if (rd > 4) {
        s_photo_w = (uint16_t)s_io_buf[0] | ((uint16_t)s_io_buf[1] << 8);
        s_photo_h = (uint16_t)s_io_buf[2] | ((uint16_t)s_io_buf[3] << 8);
        s_photo_bytes = (uint16_t)(rd - 4);
        if (s_photo_bytes > GW_PHOTO_MAX) s_photo_bytes = GW_PHOTO_MAX;
        for (i = 0; i < s_photo_bytes; i++) s_photo_bits[i] = s_io_buf[4 + i];
    }
}

/* =========================================================================
 * Editing & Formatting Helpers
 * ========================================================================= */
static void gw_delete_selection(void) {
    uint16_t s0 = (s_cur < s_anchor) ? s_cur : s_anchor;
    uint16_t s1 = (s_cur > s_anchor) ? s_cur : s_anchor;
    uint16_t diff = s1 - s0;
    uint16_t i;
    if (!diff) return;
    for (i = s0; i + diff <= s_len_doc; i++) {
        s_text[i] = s_text[i + diff];
        s_attr[i] = s_attr[i + diff];
    }
    s_len_doc -= diff;
    s_cur = s0;
    s_anchor = s0;
    s_dirty = 1;
}

static void gw_insert_char(char ch, uint8_t attr) {
    uint16_t i;
    if (s_cur != s_anchor) gw_delete_selection();
    if (s_len_doc + 1 >= GW_MAX_CHARS) return;
    for (i = s_len_doc + 1; i > s_cur; i--) {
        s_text[i] = s_text[i - 1];
        s_attr[i] = s_attr[i - 1];
    }
    s_text[s_cur] = ch;
    s_attr[s_cur] = attr;
    s_cur++;
    s_len_doc++;
    s_anchor = s_cur;
    s_dirty = 1;
}

static void gw_apply_font(uint8_t fid) {
    s_cur_attr = (uint8_t)((s_cur_attr & ~0x03) | (fid & 0x03));
    if (s_cur != s_anchor) {
        uint16_t s0 = (s_cur < s_anchor) ? s_cur : s_anchor;
        uint16_t s1 = (s_cur > s_anchor) ? s_cur : s_anchor;
        uint16_t i;
        for (i = s0; i < s1; i++) {
            s_attr[i] = (uint8_t)((s_attr[i] & ~0x03) | (fid & 0x03));
        }
        s_dirty = 1;
    }
}

static void gw_toggle_style(uint8_t bit) {
    if (bit == 0) {
        s_cur_attr &= (uint8_t)~(STYLE_BOLD | STYLE_ITALIC | STYLE_UNDER);
    } else {
        s_cur_attr ^= bit;
    }
    if (s_cur != s_anchor) {
        uint16_t s0 = (s_cur < s_anchor) ? s_cur : s_anchor;
        uint16_t s1 = (s_cur > s_anchor) ? s_cur : s_anchor;
        uint16_t i;
        for (i = s0; i < s1; i++) {
            if (bit == 0) s_attr[i] &= (uint8_t)~(STYLE_BOLD | STYLE_ITALIC | STYLE_UNDER);
            else          s_attr[i] = (uint8_t)((s_attr[i] & ~bit) | (s_cur_attr & bit));
        }
        s_dirty = 1;
    }
}

static void gw_set_align(uint8_t center) {
    if (center) s_cur_attr |= ALIGN_CENTER;
    else        s_cur_attr &= (uint8_t)~ALIGN_CENTER;
    if (s_cur != s_anchor) {
        uint16_t s0 = (s_cur < s_anchor) ? s_cur : s_anchor;
        uint16_t s1 = (s_cur > s_anchor) ? s_cur : s_anchor;
        uint16_t i;
        for (i = s0; i < s1; i++) {
            if (center) s_attr[i] |= ALIGN_CENTER;
            else        s_attr[i] &= (uint8_t)~ALIGN_CENTER;
        }
        s_dirty = 1;
    }
}

/* =========================================================================
 * Multi-Font Document Rendering & Mouse Hit-Testing
 * ========================================================================= */
static void draw_dog_ear(int16_t x, int16_t y, int16_t sz) {
    int16_t i;
    g_api->rect_fill(x, y, sz, sz, PAT_WHITE);
    g_api->hline(x, y, sz, 0);
    g_api->vline(x + sz - 1, y, sz, 0);
    for (i = 0; i < sz; i++) {
        g_api->putpixel(x + i, y + i, 0);
        if (i + 1 < sz) g_api->hline(x, y + i + 1, i + 1, 0);
    }
    g_api->hline(x + sz - 8, y + 4, 5, 0);
    g_api->vline(x + sz - 6, y + 2, 5, 0);
}

/* Measure one visual line starting at idx; returns end index and line width/height */
static uint16_t measure_line(uint16_t start, int16_t *out_w, int16_t *out_h) {
    int16_t lw = 0, lh = 9;
    uint16_t i = start;
    while (i < s_len_doc) {
        char c = s_text[i];
        int16_t cw, ch;
        if (c == '\n') { i++; break; }
        cw = fnt_char_w(s_attr[i], c);
        ch = fnt_height(s_attr[i]);
        if (lw + cw > TXT_W && i > start) break;
        lw += cw;
        if (ch > lh) lh = ch;
        i++;
    }
    *out_w = lw;
    *out_h = lh;
    return i;
}

static uint16_t gw_hit_char(int16_t mx, int16_t my) {
    int16_t cy = TXT_Y;
    uint16_t idx = 0;
    while (idx < s_len_doc && cy < TXT_Y + TXT_H) {
        int16_t lw, lh, cx;
        uint16_t end = measure_line(idx, &lw, &lh);
        uint8_t centered = (idx < s_len_doc && (s_attr[idx] & ALIGN_CENTER)) ? 1 : 0;
        cx = centered ? (TXT_X + (TXT_W - lw) / 2) : TXT_X;
        if (my < cy + lh + 2) {
            uint16_t i;
            for (i = idx; i < end; i++) {
                if (s_text[i] == '\n') return i;
                {
                    int16_t cw = fnt_char_w(s_attr[i], s_text[i]);
                    if (mx < cx + (cw >> 1)) return i;
                    cx += cw;
                }
            }
            return (end > idx && s_text[end - 1] == '\n') ? (end - 1) : end;
        }
        cy += lh + 2;
        idx = end;
    }
    return s_len_doc;
}

static void render_page_body(void) {
    int16_t cy = TXT_Y;
    int16_t caret_x = TXT_X, caret_y = TXT_Y, caret_h = fnt_height(s_cur_attr);
    uint16_t s0 = (s_cur < s_anchor) ? s_cur : s_anchor;
    uint16_t s1 = (s_cur > s_anchor) ? s_cur : s_anchor;
    uint16_t idx = 0;
    uint8_t caret_placed = 0;

    g_api->rect_fill(PG_X + 2, PG_Y + 2, PG_W - 4, PG_H - 4, PAT_WHITE);

    while (idx < s_len_doc && cy + 9 <= TXT_Y + TXT_H) {
        int16_t lw, lh, cx;
        uint16_t end = measure_line(idx, &lw, &lh);
        uint8_t centered = (s_attr[idx] & ALIGN_CENTER) ? 1 : 0;
        uint16_t i;

        cx = centered ? (TXT_X + (TXT_W - lw) / 2) : TXT_X;
        for (i = idx; i < end; i++) {
            if (i == s_cur) {
                caret_x = cx;
                caret_y = cy;
                caret_h = lh;
                caret_placed = 1;
            }
            if (s_text[i] == '\n') continue;
            {
                int16_t cw = fnt_char_w(s_attr[i], s_text[i]);
                int16_t ch = fnt_height(s_attr[i]);
                /* Baseline align smaller fonts with taller Title headings */
                int16_t gy = cy + (lh - ch);
                uint8_t inv = (i >= s0 && i < s1) ? 1 : 0;
                fnt_draw_glyph(cx, gy, s_attr[i], s_text[i], inv);
                cx += cw;
            }
        }
        if (end == s_len_doc && s_cur == s_len_doc && !caret_placed) {
            if (s_len_doc > 0 && s_text[s_len_doc - 1] == '\n') {
                caret_x = (s_cur_attr & ALIGN_CENTER) ? (TXT_X + TXT_W / 2) : TXT_X;
                caret_y = cy + lh + 2;
                caret_h = fnt_height(s_cur_attr);
            } else {
                caret_x = cx;
                caret_y = cy;
                caret_h = lh;
            }
            caret_placed = 1;
        }
        cy += lh + 2;
        idx = end;
    }

    if (s0 == s1 && caret_y + caret_h <= TXT_Y + TXT_H + 4) {
        g_api->vline(caret_x, caret_y, caret_h, 0);
    }

    /* Draw inline PHOTO.SCR graphic below text if embedded on this page */
    if (s_photo_w > 0 && s_photo_h > 0 && cy + 4 < PG_Y + PG_H - 6) {
        int16_t avail_h = (PG_Y + PG_H - 6) - (cy + 2);
        int16_t ph = ((int16_t)s_photo_h > avail_h) ? avail_h : (int16_t)s_photo_h;
        int16_t pw = ((int16_t)s_photo_w > TXT_W - 24) ? (TXT_W - 24) : (int16_t)s_photo_w;
        int16_t px = TXT_X + (TXT_W - pw) / 2;
        if (ph > 4 && pw > 4) {
            g_api->rect_frame(px - 1, cy + 1, pw + 2, ph + 2, 0);
            g_api->blit_bitmap(px, cy + 2, pw, ph, (const uint8_t __far *)s_photo_bits, BLIT_COPY);
        }
    }

    draw_dog_ear(PG_X + 1, PG_Y + PG_H - PG_DOG_SZ - 1, PG_DOG_SZ);
    g_api->flush();
}

static void draw_all(void) {
    int i;
    char info[48], num[8];
    uint8_t fid = ATTR_FONT(s_cur_attr);

    g_api->rect_fill(0, GEOS_MENU_BAR_H, GEOS_W, GEOS_H - GEOS_MENU_BAR_H, PAT_GRAY50);
    g_api->menu_draw_bar(s_menus, 5, -1);

    /* Formatting Ruler / Toolbar (y=14..30) */
    g_api->rect_fill(0, 14, GEOS_W, 17, PAT_WHITE);
    g_api->hline(0, 30, GEOS_W, 0);
    for (i = 0; i < FONT_COUNT; i++) {
        g_api->draw_button(6 + i * 44, 16, 42, 13, s_fnt_names[i], (uint8_t)(fid == i));
    }
    g_api->draw_button(190, 16, 18, 13, "B", (uint8_t)((s_cur_attr & STYLE_BOLD) != 0));
    g_api->draw_button(210, 16, 18, 13, "I", (uint8_t)((s_cur_attr & STYLE_ITALIC) != 0));
    g_api->draw_button(230, 16, 18, 13, "U", (uint8_t)((s_cur_attr & STYLE_UNDER) != 0));
    g_api->draw_button(256, 16, 18, 13, "L", (uint8_t)((s_cur_attr & ALIGN_CENTER) == 0));
    g_api->draw_button(276, 16, 18, 13, "C", (uint8_t)((s_cur_attr & ALIGN_CENTER) != 0));

    s_cpy(info, "Pg "); u16_str((uint16_t)(s_page + 1), num); s_cat(info, num);
    s_cat(info, "/16 | ");
    s_cat(info, s_doc_path[0] ? s_doc_path : "Untitled.VLR");
    if (s_dirty) s_cat(info, "*");
    g_api->draw_text_clip(304, 19, 330, info, 0);

    /* Shadowed Page Sheet */
    g_api->rect_shadow(PG_X, PG_Y, PG_W, PG_H, PAT_WHITE);
    render_page_body();
    g_api->bg_capture_all();
    g_api->flush();
}

static int dispatch_cmd(uint16_t cmd) {
    switch (cmd) {
    case CMD_ABOUT:
        g_api->dlg_alert("About geoWrite",
                         "Native .GEO Word Processor (INT 0x60)",
                         "4 Fonts | Styles | VLIR Pages | PHOTO.SCR");
        break;
    case CMD_DA_NOTEPAD: g_api->da_notepad(0); break;
    case CMD_DA_CALC:    g_api->da_calculator(); break;
    case CMD_DA_SYSINFO: g_api->da_sysinfo(); break;
    case CMD_QUIT:       return 1;
    case CMD_FILE_NEW:
        s_len_doc = 0; s_cur = 0; s_anchor = 0;
        s_photo_w = 0; s_photo_h = 0; s_photo_bytes = 0;
        s_doc_path[0] = '\0'; s_page = 0; s_dirty = 0;
        draw_all();
        break;
    case CMD_FILE_OPEN:
        {
            char p[80];
            s_ncpy(p, s_doc_path[0] ? s_doc_path : "SYS:/GEOS/DOC.VLR", sizeof(p));
            if (g_api->dlg_input("Open Document", "VLIR (.VLR) path:", p, sizeof(p)) && p[0]) {
                s_ncpy(s_doc_path, p, sizeof(s_doc_path));
                s_page = 0; s_dirty = 0;
                load_page_from_vlir(s_doc_path, s_page);
                draw_all();
            }
        }
        break;
    case CMD_FILE_SAVE:
        if (!s_doc_path[0]) {
            s_cpy(s_doc_path, "SYS:/GEOS/DOC.VLR");
            if (!g_api->dlg_input("Save Document", "Save as (.VLR):", s_doc_path, sizeof(s_doc_path))) {
                s_doc_path[0] = '\0';
                break;
            }
        }
        if (save_page_to_vlir(s_doc_path, s_page) == 0) {
            s_dirty = 0;
            draw_all();
            g_api->dlg_alert("Saved", "Saved VLIR document page:", s_doc_path);
        } else g_api->dlg_alert("Save Failed", "Could not write file:", s_doc_path);
        break;
    case CMD_FILE_SAVEAS:
        {
            char p[80];
            s_ncpy(p, s_doc_path[0] ? s_doc_path : "SYS:/GEOS/DOC.VLR", sizeof(p));
            if (g_api->dlg_input("Save As", "VLIR (.VLR) path:", p, sizeof(p)) && p[0]) {
                s_ncpy(s_doc_path, p, sizeof(s_doc_path));
                if (save_page_to_vlir(s_doc_path, s_page) == 0) {
                    s_dirty = 0; draw_all();
                    g_api->dlg_alert("Saved", "Saved VLIR document:", s_doc_path);
                } else g_api->dlg_alert("Save Failed", "Could not write file:", s_doc_path);
            }
        }
        break;
    case CMD_FILE_EXPTXT:
        {
            char p[80]; s_cpy(p, "SYS:/GEOS/DOC.TXT");
            if (g_api->dlg_input("Export Plain Text", "Output .TXT path:", p, sizeof(p)) && p[0]) {
                if (os_file_write(p, (const void __far *)s_text, s_len_doc) == s_len_doc)
                    g_api->dlg_alert("Exported", "Wrote plain text file:", p);
                else g_api->dlg_alert("Export Failed", "Could not write:", p);
            }
        }
        break;
    case CMD_FILE_IMPTXT:
        {
            char p[80]; s_cpy(p, "SYS:/GEOS/DOC.TXT");
            if (g_api->dlg_input("Import Plain Text", "Input .TXT path:", p, sizeof(p)) && p[0]) {
                uint16_t rd = os_file_read(p, (void __far *)s_text, GW_MAX_CHARS - 1);
                uint16_t i;
                s_len_doc = rd;
                s_text[rd] = '\0';
                for (i = 0; i < rd; i++) s_attr[i] = s_cur_attr;
                s_cur = rd; s_anchor = rd; s_dirty = 1;
                draw_all();
            }
        }
        break;
    case CMD_EDIT_CUT:
    case CMD_EDIT_COPY:
        {
            uint16_t s0 = (s_cur < s_anchor) ? s_cur : s_anchor;
            uint16_t s1 = (s_cur > s_anchor) ? s_cur : s_anchor;
            if (s0 == s1) { s0 = 0; s1 = s_len_doc; }
            if (s1 > s0) {
                g_api->scrap_write_text(s_text + s0, (uint16_t)(s1 - s0));
                if (cmd == CMD_EDIT_CUT) {
                    s_anchor = s0; s_cur = s1;
                    gw_delete_selection();
                    render_page_body();
                }
            }
        }
        break;
    case CMD_EDIT_PASTE:
        {
            char tmp[256];
            int rd = g_api->scrap_read_text(tmp, sizeof(tmp));
            if (rd > 0) {
                int j;
                for (j = 0; j < rd; j++) gw_insert_char(tmp[j], s_cur_attr);
                render_page_body();
            }
        }
        break;
    case CMD_EDIT_SELALL:
        s_anchor = 0; s_cur = s_len_doc;
        render_page_body();
        break;
    case CMD_EDIT_PPHOTO:
        {
            uint16_t pw = 0, ph = 0;
            int rd = g_api->scrap_read_photo(&pw, &ph, (uint8_t __far *)s_photo_bits, GW_PHOTO_MAX);
            if (rd > 0 && pw > 0 && ph > 0) {
                s_photo_w = pw; s_photo_h = ph; s_photo_bytes = (uint16_t)rd;
                s_dirty = 1;
                render_page_body();
            } else {
                g_api->dlg_alert("PHOTO.SCR", "PHOTO.SCR is empty.", "Copy a graphic in geoPaint first!");
            }
        }
        break;
    case CMD_EDIT_CPHOTO:
        s_photo_w = 0; s_photo_h = 0; s_photo_bytes = 0;
        s_dirty = 1;
        render_page_body();
        break;
    case CMD_FNT_BSW:   gw_apply_font(FONT_BSW);   draw_all(); break;
    case CMD_FNT_ROMA:  gw_apply_font(FONT_ROMA);  draw_all(); break;
    case CMD_FNT_MONO:  gw_apply_font(FONT_MONO);  draw_all(); break;
    case CMD_FNT_TITLE: gw_apply_font(FONT_TITLE); draw_all(); break;
    case CMD_STY_PLAIN: gw_toggle_style(0);            draw_all(); break;
    case CMD_STY_BOLD:  gw_toggle_style(STYLE_BOLD);   draw_all(); break;
    case CMD_STY_ITALIC:gw_toggle_style(STYLE_ITALIC); draw_all(); break;
    case CMD_STY_UNDER: gw_toggle_style(STYLE_UNDER);  draw_all(); break;
    case CMD_ALN_LEFT:  gw_set_align(0); draw_all(); break;
    case CMD_ALN_CENTER:gw_set_align(1); draw_all(); break;
    }
    return 0;
}

static void flip_page(int8_t delta) {
    if (s_dirty && s_doc_path[0]) {
        save_page_to_vlir(s_doc_path, s_page);
        s_dirty = 0;
    }
    if (delta > 0) s_page = (uint8_t)((s_page + 1) % GW_MAX_PAGES);
    else           s_page = s_page ? (uint8_t)(s_page - 1) : (GW_MAX_PAGES - 1);
    load_page_from_vlir(s_doc_path, s_page);
    draw_all();
}

void app_main(void) {
    const char *args = os_get_args();
    uint8_t self_test = 0;

    g_api = geos_api_connect();
    if (!g_api) {
        os_puts("GEOWRITE.GEO requires hobbyOS GEOS (run 'geos').\n");
        os_exit(1);
    }

    load_all_fonts();
    s_doc_path[0] = '\0';

    if (args && args[0] == '/' && (args[1] == 't' || args[1] == 'T')) {
        self_test = 1;
    } else if (args && args[0]) {
        s_ncpy(s_doc_path, args, sizeof(s_doc_path));
        load_page_from_vlir(s_doc_path, 0);
    } else {
        /* Default welcome page showcasing all 4 fonts & styles! */
        const char *h1 = "hobbyOS geoWrite\n";
        const char *b1 = "Desktop publishing in 16-bit real mode.\n";
        const char *b2 = "Mix BSW, Roma serif, Mono code, and Title headings!\n";
        const char *b3 = "Paste PHOTO.SCR artwork from geoPaint (F9 to switch).";
        uint16_t i;
        for (i = 0; h1[i]; i++) gw_insert_char(h1[i], FONT_TITLE | ALIGN_CENTER);
        for (i = 0; b1[i]; i++) gw_insert_char(b1[i], FONT_ROMA | STYLE_ITALIC);
        for (i = 0; b2[i]; i++) gw_insert_char(b2[i], FONT_BSW);
        for (i = 0; b3[i]; i++) gw_insert_char(b3[i], FONT_MONO);
        s_dirty = 0;
    }

    g_api->menu_layout(s_menus, 5);
    draw_all();
    g_api->cursor_show();

    if (self_test) {
        static const char *tp = "SYS:/GEOS/WTEST.VLR";
        uint8_t f;
        for (f = 0; f < FONT_COUNT; f++) {
            if (!s_fnt_loaded[f]) { g_api->app_exit(1); }
        }
        os_mkdir("SYS:/GEOS");
        gw_insert_char('H', FONT_TITLE | STYLE_BOLD);
        gw_insert_char('i', FONT_ROMA | STYLE_ITALIC);
        gw_insert_char('!', FONT_MONO | STYLE_UNDER);
        render_page_body();
        if (save_page_to_vlir(tp, 0) != 0) { g_api->app_exit(1); }
        s_len_doc = 0;
        load_page_from_vlir(tp, 0);
        os_file_delete(tp);
        if (s_len_doc != 3 || s_text[0] != 'H' || s_text[2] != '!') {
            g_api->app_exit(1);
        }
        g_api->cursor_hide();
        g_api->app_exit(0);
    }

    while (1) {
        uint16_t key = 0;
        uint8_t click = 0, rclick = 0, btns = 0, shift;
        int16_t mx = 0, my = 0;

        g_api->input_poll(&key, &click, &rclick, &mx, &my, &btns);
        shift = (os_keyb_state(0x2A) || os_keyb_state(0x36)) ? 1 : 0;

        if (key == KEY_ESC) break;
        if (key == KEY_F10) {
            uint16_t cmd = g_api->menu_track(s_menus, 5, 0);
            if (cmd && dispatch_cmd(cmd)) break;
        } else if (key == KEY_CTRL_A) { dispatch_cmd(CMD_EDIT_SELALL); }
        else if (key == KEY_CTRL_C)   { dispatch_cmd(CMD_EDIT_COPY); }
        else if (key == KEY_CTRL_X)   { dispatch_cmd(CMD_EDIT_CUT); }
        else if (key == KEY_CTRL_V)   { dispatch_cmd(CMD_EDIT_PASTE); }
        else if (key == KEY_PGDN)     { flip_page(1); }
        else if (key == KEY_PGUP)     { flip_page(-1); }
        else if (key == KEY_LEFT) {
            if (s_cur > 0) s_cur--;
            if (!shift) s_anchor = s_cur;
            render_page_body();
        } else if (key == KEY_RIGHT) {
            if (s_cur < s_len_doc) s_cur++;
            if (!shift) s_anchor = s_cur;
            render_page_body();
        } else if (key == KEY_HOME) {
            s_cur = 0;
            if (!shift) s_anchor = s_cur;
            render_page_body();
        } else if (key == KEY_END) {
            s_cur = s_len_doc;
            if (!shift) s_anchor = s_cur;
            render_page_body();
        } else if (key == KEY_BACKSPACE) {
            if (s_cur != s_anchor) {
                gw_delete_selection();
                render_page_body();
            } else if (s_cur > 0) {
                uint16_t i;
                for (i = s_cur - 1; i < s_len_doc; i++) {
                    s_text[i] = s_text[i + 1];
                    s_attr[i] = s_attr[i + 1];
                }
                s_cur--; s_len_doc--; s_anchor = s_cur; s_dirty = 1;
                render_page_body();
            }
        } else if (key == KEY_DEL) {
            if (s_cur != s_anchor) {
                gw_delete_selection();
                render_page_body();
            } else if (s_cur < s_len_doc) {
                uint16_t i;
                for (i = s_cur; i < s_len_doc; i++) {
                    s_text[i] = s_text[i + 1];
                    s_attr[i] = s_attr[i + 1];
                }
                s_len_doc--; s_dirty = 1;
                render_page_body();
            }
        } else if (key == KEY_ENTER) {
            gw_insert_char('\n', s_cur_attr);
            render_page_body();
        } else if (key >= 32 && key <= 126) {
            gw_insert_char((char)key, s_cur_attr);
            render_page_body();
        }

        if (click || rclick) {
            if (click && my < GEOS_MENU_BAR_H) {
                uint8_t i;
                for (i = 0; i < 5; i++) {
                    if (mx >= s_menus[i].x && mx < s_menus[i].x + s_menus[i].w) {
                        uint16_t cmd = g_api->menu_track(s_menus, 5, (int8_t)i);
                        if (cmd && dispatch_cmd(cmd)) goto quit_write;
                        break;
                    }
                }
                continue;
            }
            /* Formatting Toolbar */
            if (click && my >= 14 && my <= 30) {
                int i;
                for (i = 0; i < FONT_COUNT; i++) {
                    if (pt_in(mx, my, 6 + i * 44, 16, 42, 13)) {
                        gw_apply_font((uint8_t)i); draw_all(); break;
                    }
                }
                if (pt_in(mx, my, 190, 16, 18, 13)) { gw_toggle_style(STYLE_BOLD);   draw_all(); }
                if (pt_in(mx, my, 210, 16, 18, 13)) { gw_toggle_style(STYLE_ITALIC); draw_all(); }
                if (pt_in(mx, my, 230, 16, 18, 13)) { gw_toggle_style(STYLE_UNDER);  draw_all(); }
                if (pt_in(mx, my, 256, 16, 18, 13)) { gw_set_align(0); draw_all(); }
                if (pt_in(mx, my, 276, 16, 18, 13)) { gw_set_align(1); draw_all(); }
                continue;
            }
            /* Dog-ear page flip corner */
            if (pt_in(mx, my, PG_X + 1, PG_Y + PG_H - PG_DOG_SZ - 1, PG_DOG_SZ, PG_DOG_SZ)) {
                flip_page(rclick ? -1 : 1);
                continue;
            }
            /* Click & drag inside page sheet to place caret / select text */
            if (click && pt_in(mx, my, PG_X + 2, PG_Y + 2, PG_W - 4, PG_H - 4)) {
                s_cur = gw_hit_char(mx, my);
                s_anchor = s_cur;
                render_page_body();
                while (g_api->has_hw_mouse && (btns & 1)) {
                    uint16_t ncur;
                    g_api->input_poll(0, 0, 0, &mx, &my, &btns);
                    ncur = gw_hit_char(mx, my);
                    if (ncur != s_cur) {
                        s_cur = ncur;
                        render_page_body();
                    }
                }
            }
        }
    }

quit_write:
    g_api->cursor_hide();
    g_api->app_exit(0);
}
