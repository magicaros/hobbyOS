/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * hobbyOS GEOS deskTop (/GEOS/DESKTOP.GEO)
 * Standalone native .GEO application running on the resident INT 0x60
 * GEOS Kernal API (geos_api_t).
 */

#include "geos_api.h"

static const geos_api_t __far *g_api = 0;

/* Tiny local string/mem helpers (standalone .GEO binary, zero CRT) */
static uint16_t s_len(const char *s) { uint16_t n = 0; while (s[n]) n++; return n; }
static void s_cpy(char *d, const char *s) { while ((*d++ = *s++) != 0) {} }
static void s_ncpy(char *d, const char *s, uint16_t m) {
    uint16_t i = 0;
    if (!m) return;
    while (i + 1 < m && s[i]) { d[i] = s[i]; i++; }
    d[i] = '\0';
}
static void s_cat(char *d, const char *s) { while (*d) d++; while ((*d++ = *s++) != 0) {} }
static char s_up(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }
static int  s_cmp(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return (int)(uint8_t)*a - (int)(uint8_t)*b;
}
static int  s_icmp(const char *a, const char *b) {
    while (*a && s_up(*a) == s_up(*b)) { a++; b++; }
    return (int)(uint8_t)s_up(*a) - (int)(uint8_t)s_up(*b);
}
static void s_zero(void *p, uint16_t n) { uint8_t *b = (uint8_t *)p; while (n--) *b++ = 0; }
static void u16_str(uint16_t v, char *o) {
    char t[8]; uint16_t n = 0;
    if (!v) { o[0] = '0'; o[1] = '\0'; return; }
    while (v) { t[n++] = (char)('0' + (v % 10)); v /= 10; }
    while (n) *o++ = t[--n];
    *o = '\0';
}
static uint32_t u32_div10(uint32_t v, uint16_t *rem) {
    uint16_t hi = (uint16_t)(v >> 16), lo = (uint16_t)(v & 0xFFFF);
    uint16_t qhi = hi / 10, rhi = hi % 10;
    uint16_t pq = rhi * 6553, pr = rhi * 6;
    uint16_t lq = lo / 10, lr = lo % 10;
    uint16_t sr = pr + lr;
    *rem = sr % 10;
    return ((uint32_t)qhi << 16) | (uint32_t)(pq + lq + (sr / 10));
}
static void u32_str(uint32_t v, char *o) {
    char t[14]; uint16_t n = 0, rem;
    if (!v) { o[0] = '0'; o[1] = '\0'; return; }
    while (v) { v = u32_div10(v, &rem); t[n++] = (char)('0' + rem); }
    while (n) *o++ = t[--n];
    *o = '\0';
}

/* Command IDs */
#define CMD_ABOUT        101
#define CMD_APP_PAINT    102
#define CMD_APP_WRITE    103
#define CMD_DA_NOTEPAD   104
#define CMD_DA_CALC      105
#define CMD_DA_SYSINFO   106
#define CMD_QUIT         107

#define CMD_FILE_OPEN    201
#define CMD_FILE_INFO    202
#define CMD_FILE_COPY    203
#define CMD_FILE_RENAME  204
#define CMD_FILE_DELETE  205
#define CMD_FILE_MKDIR   206

#define CMD_VIEW_ICON    301
#define CMD_VIEW_NAME    302
#define CMD_VIEW_REFRESH 303

#define CMD_DISK_RESCAN  401
#define CMD_DISK_INFO    402

#define CMD_SCRAP_VIEW   501
#define CMD_SCRAP_CLEAR  502

static const geos_fmenu_item_t s_menu_os[] = {
    { "About GEOS...",  CMD_ABOUT,      1 },
    { 0,                0,              0 },
    { "Quit to Shell",  CMD_QUIT,       1 }
};

static const geos_fmenu_item_t s_menu_file[] = {
    { "Open",           CMD_FILE_OPEN,   1 },
    { "File Info",      CMD_FILE_INFO,   1 },
    { "Copy...",        CMD_FILE_COPY,   1 },
    { "Rename...",      CMD_FILE_RENAME, 1 },
    { "Delete",         CMD_FILE_DELETE, 1 },
    { 0,                0,               0 },
    { "New Folder...",  CMD_FILE_MKDIR,  1 }
};

static const geos_fmenu_item_t s_menu_view[] = {
    { "by Icon",        CMD_VIEW_ICON,    1 },
    { "by Name",        CMD_VIEW_NAME,    1 },
    { 0,                0,                0 },
    { "Refresh",        CMD_VIEW_REFRESH, 1 }
};

static const geos_fmenu_item_t s_menu_disk[] = {
    { "Disk Info",      CMD_DISK_INFO,   1 },
    { "Rescan Drives",  CMD_DISK_RESCAN, 1 }
};

static const geos_fmenu_item_t s_menu_scrap[] = {
    { "View Text Scrap", CMD_SCRAP_VIEW,  1 },
    { "Clear Scrap",     CMD_SCRAP_CLEAR, 1 }
};

static geos_fmenu_t s_menus[5] = {
    { "geos",  0, 0, 3, s_menu_os    },
    { "file",  0, 0, 7, s_menu_file  },
    { "view",  0, 0, 4, s_menu_view  },
    { "disk",  0, 0, 2, s_menu_disk  },
    { "scrap", 0, 0, 2, s_menu_scrap }
};

/* Layout constants (640x200) */
#define NP_X            14
#define NP_Y            20
#define NP_W            498
#define NP_H            142
#define NP_DOG_SZ       20
#define DRV_X           526
#define DRV_Y           20
#define DRV_W           100
#define DRV_H           100
#define TRASH_X         564
#define TRASH_Y         128
#define TRAY_X          14
#define TRAY_Y          168
#define TRAY_W          498
#define TRAY_H          26

#define MAX_FILES       96
#define MAX_DRIVES      12
#define DRIVES_PER_PAGE 3
#define ICONS_PER_PAGE  8
#define NAMES_PER_PAGE  10

static os_dir_entry_t s_files[MAX_FILES];
static uint16_t       s_file_count = 0;
static int16_t        s_sel_idx = -1;
static uint16_t       s_page = 0;
static uint8_t        s_view_mode = 0;
static char           s_cwd[80];
static char           s_status[80];

static os_vol_info_t  s_drives[MAX_DRIVES];
static uint8_t        s_drive_count = 0;
static uint8_t        s_drive_page = 0;

static int16_t        s_last_click_idx = -1;
static uint32_t       s_last_click_tick = 0;
static uint8_t        s_vlir_icon_buf[GEOS_ICON_BYTES];
static vlir_header_t  s_vlir_hdr;

static int pt_in(int16_t px, int16_t py, int16_t x, int16_t y, int16_t w, int16_t h) {
    return (px >= x && px < x + w && py >= y && py < y + h);
}

static int ends_with_ci(const char *s, const char *suffix) {
    uint16_t sl = s_len(s), xl = s_len(suffix);
    if (sl < xl) return 0;
    return s_icmp(s + (sl - xl), suffix) == 0;
}

static void build_full_path(const char *name, char *out, uint16_t max_len) {
    uint16_t clen = s_len(s_cwd);
    s_ncpy(out, s_cwd, max_len);
    if (clen > 0 && out[clen - 1] != '/' && out[clen - 1] != ':') s_cat(out, "/");
    s_cat(out, name);
}

static void save_session(void) {
    geos_session_t __far *sess = g_api->get_session();
    uint16_t i;
    if (!sess) return;
    for (i = 0; i < 79 && s_cwd[i]; i++) sess->cwd[i] = s_cwd[i];
    sess->cwd[i] = '\0';
    sess->page = s_page;
    sess->view_mode = s_view_mode;
    sess->drive_page = s_drive_page;
    sess->valid = 1;
}

static void load_drives(void) {
    uint8_t idx = 0, total = 0, i;
    os_vol_info_t all[16];

    s_drive_count = 0;
    while (total < 16 && idx < 16) {
        s_zero(&all[total], sizeof(all[total]));
        if (os_vol_info(idx, (os_vol_info_t __far *)&all[total]) != 0) break;
        total++;
        idx++;
    }
    for (i = 0; i < total && s_drive_count < MAX_DRIVES; i++) {
        if (s_icmp(all[i].name, "SYS") == 0) s_drives[s_drive_count++] = all[i];
    }
    for (i = 0; i < total && s_drive_count < MAX_DRIVES; i++) {
        if (s_icmp(all[i].name, "RAM") == 0) s_drives[s_drive_count++] = all[i];
    }
    for (i = 0; i < total && s_drive_count < MAX_DRIVES; i++) {
        if (s_icmp(all[i].name, "SYS") == 0 || s_icmp(all[i].name, "RAM") == 0) continue;
        if (!all[i].is_alias) s_drives[s_drive_count++] = all[i];
    }
    if (s_drive_count == 0) {
        s_drive_page = 0;
    } else {
        uint8_t dp = (uint8_t)((s_drive_count + DRIVES_PER_PAGE - 1) / DRIVES_PER_PAGE);
        if (s_drive_page >= dp) s_drive_page = 0;
    }
}

static void load_directory(uint8_t keep_page) {
    uint16_t idx = 0, i, j;
    os_dir_entry_t ent;

    if (os_getcwd((char __far *)s_cwd, sizeof(s_cwd)) != 0) s_cpy(s_cwd, "SYS:/");

    s_file_count = 0;
    while (s_file_count < MAX_FILES) {
        s_zero(&ent, sizeof(ent));
        if (os_dir_entry(idx, (os_dir_entry_t __far *)&ent) != 0) break;
        idx++;
        if (ent.name[0] == '\0' || s_cmp(ent.name, ".") == 0) continue;
        s_files[s_file_count++] = ent;
    }

    for (i = 1; i < s_file_count; i++) {
        os_dir_entry_t key = s_files[i];
        uint8_t kd = (key.attr & OS_ATTR_DIRECTORY) ? 1 : 0;
        j = i;
        while (j > 0) {
            uint8_t pd = (s_files[j - 1].attr & OS_ATTR_DIRECTORY) ? 1 : 0;
            if (pd < kd || (pd == kd && s_icmp(s_files[j - 1].name, key.name) > 0)) {
                s_files[j] = s_files[j - 1];
                j--;
            } else break;
        }
        s_files[j] = key;
    }

    if (!keep_page) s_page = 0;
    s_sel_idx = (s_file_count > 0) ? 0 : -1;
}

static uint16_t items_per_page(void) { return s_view_mode ? NAMES_PER_PAGE : ICONS_PER_PAGE; }
static uint16_t total_pages(void) {
    uint16_t ipp = items_per_page();
    return s_file_count ? (uint16_t)((s_file_count + ipp - 1) / ipp) : 1;
}

static const uint8_t __far *resolve_file_icon(const os_dir_entry_t *e) {
    if (!(e->attr & OS_ATTR_DIRECTORY) && ends_with_ci(e->name, ".VLR")) {
        char full[96];
        build_full_path(e->name, full, sizeof(full));
        if (g_api->vlir_read_header(full, (vlir_header_t __far *)&s_vlir_hdr) == 0) {
            uint16_t k;
            for (k = 0; k < GEOS_ICON_BYTES; k++) s_vlir_icon_buf[k] = s_vlir_hdr.icon[k];
            return (const uint8_t __far *)s_vlir_icon_buf;
        }
    }
    if (!(e->attr & OS_ATTR_DIRECTORY) && ends_with_ci(e->name, ".GEO")) {
        return g_api->get_icon(ICON_APP);
    }
    return g_api->get_icon(g_api->icon_for_file(e->name, e->attr));
}

static int16_t hit_notepad_item(int16_t mx, int16_t my) {
    uint16_t ipp = items_per_page(), start = s_page * ipp, i;
    if (!pt_in(mx, my, NP_X + 2, NP_Y + 15, NP_W - 4, NP_H - 16)) return -1;
    if (s_view_mode == 0) {
        for (i = 0; i < ICONS_PER_PAGE && (start + i) < s_file_count; i++) {
            int16_t ix = NP_X + 48 + (int16_t)(i & 3) * 116;
            int16_t iy = NP_Y + 26 + (int16_t)(i >> 2) * 52;
            if (pt_in(mx, my, ix - 22, iy - 2, 70, 38)) return (int16_t)(start + i);
        }
    } else {
        for (i = 0; i < NAMES_PER_PAGE && (start + i) < s_file_count; i++) {
            int16_t ry = NP_Y + 18 + (int16_t)i * 11;
            if (pt_in(mx, my, NP_X + 24, ry, NP_W - 32, 11)) return (int16_t)(start + i);
        }
    }
    return -1;
}

static int8_t hit_drive_item(int16_t mx, int16_t my) {
    uint8_t dstart = (uint8_t)(s_drive_page * DRIVES_PER_PAGE), i;
    if (!pt_in(mx, my, DRV_X, DRV_Y + 14, DRV_W, DRV_H - 14)) return -1;
    for (i = 0; i < DRIVES_PER_PAGE && (dstart + i) < s_drive_count; i++) {
        int16_t dy = DRV_Y + 18 + (int16_t)i * 26;
        if (pt_in(mx, my, DRV_X + 4, dy, DRV_W - 8, 24)) return (int8_t)(dstart + i);
    }
    return -1;
}

static void draw_single_item(int16_t fi, uint8_t sel) {
    uint16_t ipp = items_per_page(), start = s_page * ipp, i;
    if (fi < (int16_t)start || fi >= (int16_t)(start + ipp) || fi >= (int16_t)s_file_count) return;
    i = (uint16_t)(fi - (int16_t)start);
    if (s_view_mode == 0) {
        int16_t ix = NP_X + 48 + (int16_t)(i & 3) * 116;
        int16_t iy = NP_Y + 26 + (int16_t)(i >> 2) * 52;
        g_api->rect_fill(ix - 36, iy - 1, 96, GEOS_ICON_H + GEOS_FONT_H + 5, PAT_WHITE);
        g_api->draw_icon(ix, iy, resolve_file_icon(&s_files[fi]), s_files[fi].name, sel);
    } else {
        int16_t ry = NP_Y + 18 + (int16_t)i * 11;
        char sz[16];
        g_api->rect_fill(NP_X + 26, ry, NP_W - 34, 10, sel ? PAT_BLACK : PAT_WHITE);
        g_api->draw_text_clip(NP_X + 32, ry + 1, 200, s_files[fi].name, sel);
        if (s_files[fi].attr & OS_ATTR_DIRECTORY) s_cpy(sz, "<DIR>");
        else { u32_str(s_files[fi].size, sz); s_cat(sz, " B"); }
        g_api->draw_text(NP_X + NP_W - 96, ry + 1, sz, sel);
    }
}

static void sync_selected_session(void) {
    geos_session_t __far *sess = g_api->get_session();
    if (s_sel_idx >= 0 && s_sel_idx < (int16_t)s_file_count &&
        !(s_files[s_sel_idx].attr & OS_ATTR_DIRECTORY)) {
        char full[96];
        uint16_t i = 0;
        build_full_path(s_files[s_sel_idx].name, full, sizeof(full));
        while (i + 1 < sizeof(sess->selected_path) && full[i]) {
            sess->selected_path[i] = full[i];
            i++;
        }
        sess->selected_path[i] = '\0';
    } else {
        sess->selected_path[0] = '\0';
    }
}

static void update_selection_fast(int16_t new_sel) {
    int16_t old_sel = s_sel_idx;
    if (new_sel == old_sel) return;
    s_sel_idx = new_sel;
    sync_selected_session();
    if (old_sel >= 0) draw_single_item(old_sel, 0);
    if (new_sel >= 0) {
        draw_single_item(new_sel, 1);
        s_cpy(s_status, "Selected: ");
        s_cat(s_status, s_files[new_sel].name);
        g_api->rect_fill(TRAY_X + 6, TRAY_Y + 4, TRAY_W - 110, 10, PAT_WHITE);
        g_api->draw_text_clip(TRAY_X + 8, TRAY_Y + 5, TRAY_W - 110, s_status, 0);
    }
    g_api->flush();
}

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

static void draw_desktop_menu_bar(void) {
    uint8_t i;
    int16_t y, menu_end;

    g_api->menu_draw_bar(s_menus, 5, -1);

    /* Dotted vertical dividers between menu items + crisp right edge */
    for (i = 1; i < 5; i++) {
        int16_t dx = s_menus[i].x - 1;
        for (y = 2; y < GEOS_MENU_BAR_H - 2; y += 2) {
            g_api->putpixel(dx, y, 0);
        }
    }
    menu_end = s_menus[4].x + s_menus[4].w + 2;
    g_api->vline(menu_end, 0, GEOS_MENU_BAR_H, 0);

    /* Compact menu bar: fill remaining space up to [Tasks:N] with 50% gray */
    if (menu_end + 1 < 570) {
        g_api->rect_fill(menu_end + 1, 0, 570 - (menu_end + 1), GEOS_MENU_BAR_H, PAT_GRAY50);
    }
}

static void draw_desktop_all(void) {
    uint16_t ipp = items_per_page(), start = s_page * ipp, tp = total_pages(), i;
    char hdr[64], n1[8], n2[8];

    g_api->rect_fill(0, GEOS_MENU_BAR_H, GEOS_W, GEOS_H - GEOS_MENU_BAR_H, PAT_GRAY50);
    draw_desktop_menu_bar();

    /* Main Notepad Window */
    g_api->rect_shadow(NP_X, NP_Y, NP_W, NP_H, PAT_WHITE);
    g_api->rect_fill(NP_X + 1, NP_Y + 1, NP_W - 2, 13, PAT_BLACK);
    g_api->rect_fill(NP_X + 4, NP_Y + 2, 20, 11, PAT_WHITE);
    g_api->draw_text(NP_X + 9, NP_Y + 4, "..", 0);

    s_ncpy(hdr, s_cwd, 42);
    g_api->draw_text_clip(NP_X + 30, NP_Y + 4, 330, hdr, 1);

    s_cpy(hdr, "Page "); u16_str((uint16_t)(s_page + 1), n1); u16_str(tp, n2);
    s_cat(hdr, n1); s_cat(hdr, "/"); s_cat(hdr, n2);
    g_api->draw_text(NP_X + NP_W - g_api->text_width(hdr) - 8, NP_Y + 4, hdr, 1);

    if (s_file_count == 0) {
        g_api->draw_text(NP_X + 180, NP_Y + 68, "(Empty Folder)", 0);
    } else {
        for (i = 0; i < ipp && (start + i) < s_file_count; i++) {
            draw_single_item((int16_t)(start + i), (int16_t)(start + i) == s_sel_idx);
        }
    }
    draw_dog_ear(NP_X + 1, NP_Y + NP_H - NP_DOG_SZ - 1, NP_DOG_SZ);

    /* Drive Pad */
    g_api->rect_shadow(DRV_X, DRV_Y, DRV_W, DRV_H, PAT_WHITE);
    g_api->rect_fill(DRV_X + 1, DRV_Y + 1, DRV_W - 2, 12, PAT_BLACK);
    {
        uint8_t dp = s_drive_count ? (uint8_t)((s_drive_count + DRIVES_PER_PAGE - 1) / DRIVES_PER_PAGE) : 1;
        uint8_t ds = (uint8_t)(s_drive_page * DRIVES_PER_PAGE);
        if (dp > 1) {
            g_api->rect_fill(DRV_X + 3, DRV_Y + 2, 11, 10, PAT_WHITE);
            g_api->draw_text(DRV_X + 6, DRV_Y + 3, "<", 0);
            g_api->draw_text(DRV_X + 26, DRV_Y + 3, "Drives", 1);
            g_api->rect_fill(DRV_X + DRV_W - 14, DRV_Y + 2, 11, 10, PAT_WHITE);
            g_api->draw_text(DRV_X + DRV_W - 11, DRV_Y + 3, ">", 0);
        } else {
            g_api->draw_text(DRV_X + 28, DRV_Y + 3, "Drives", 1);
        }
        for (i = 0; i < DRIVES_PER_PAGE && (ds + i) < s_drive_count; i++) {
            int16_t dy = DRV_Y + 18 + (int16_t)i * 26;
            char dl[12];
            s_cpy(dl, s_drives[ds + i].name); s_cat(dl, ":");
            g_api->blit_bitmap(DRV_X + 10, dy, GEOS_ICON_W, GEOS_ICON_H,
                               g_api->get_icon(ICON_DRIVE), BLIT_COPY);
            g_api->draw_text(DRV_X + 40, dy + 7, dl, 0);
        }
    }

    /* Trash Can */
    g_api->rect_shadow(TRASH_X - 10, TRASH_Y - 2, 46, 36, PAT_WHITE);
    g_api->draw_icon(TRASH_X, TRASH_Y, g_api->get_icon(ICON_TRASH), "Trash", 0);

    /* Status Tray */
    g_api->rect_shadow(TRAY_X, TRAY_Y, TRAY_W, TRAY_H, PAT_WHITE);
    g_api->draw_text_clip(TRAY_X + 8, TRAY_Y + 5, TRAY_W - 110, s_status, 0);
    {
        char rb[24], num[8];
        u16_str(os_mem_avail() >> 6, num);
        s_cpy(rb, num); s_cat(rb, "K free");
        g_api->draw_text(TRAY_X + TRAY_W - g_api->text_width(rb) - 8, TRAY_Y + 5, rb, 0);
    }
    g_api->draw_text_clip(TRAY_X + 8, TRAY_Y + 15, TRAY_W - 16,
                          "F1:Note F2:Calc F3:Info F4:Paint F5:Write F9:Tasks F10:Menu", 0);

    g_api->bg_capture_all();
    g_api->flush();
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

static int launch_geo(const char *path, const char *args) {
    save_session();
    g_api->exec_geo(path, args);
    /* Resumed here after switching back from or closing the .GEO app! */
    load_drives();
    load_directory(1);
    draw_desktop_all();
    return 0;
}

static int launch_cli(const char *path, const char *args) {
    save_session();
    g_api->exec_cli(path, args);
    /* Resumed here after CLI app returns! */
    load_drives();
    load_directory(1);
    draw_desktop_all();
    return 0;
}

static int open_selected(void) {
    char full[96];
    const os_dir_entry_t *e;

    if (s_sel_idx < 0 || s_sel_idx >= (int16_t)s_file_count) return 0;
    e = &s_files[s_sel_idx];

    if (e->attr & OS_ATTR_DIRECTORY) {
        if (os_chdir(e->name) == 0) {
            load_directory(0);
            s_cpy(s_status, "Opened folder "); s_cat(s_status, e->name);
            draw_desktop_all();
        }
        return 0;
    }

    if (s_icmp(e->name, "KERNEL.BIN") == 0 || s_icmp(e->name, "BOOT.BIN") == 0) {
        g_api->dlg_alert("Protected File", "Cannot execute system file:", e->name);
        return 0;
    }

    build_full_path(e->name, full, sizeof(full));

    if (ends_with_ci(e->name, ".GEO") || ends_with_ci(e->name, ".DA")) {
        return launch_geo(full, "");
    } else if (ends_with_ci(e->name, ".VLR")) {
        if (g_api->vlir_read_header(full, (vlir_header_t __far *)&s_vlir_hdr) == 0) {
            char app[80];
            if (s_vlir_hdr.file_type == VLIR_TYPE_PAINT) {
                geos_path("APPS/GEOPAINT.GEO", app, sizeof(app));
                return launch_geo(app, full);
            }
            if (s_vlir_hdr.file_type == VLIR_TYPE_WRITE) {
                geos_path("APPS/GEOWRITE.GEO", app, sizeof(app));
                return launch_geo(app, full);
            }
            if (s_vlir_hdr.file_type == VLIR_TYPE_CALC) {
                geos_path("APPS/GEOCALC.GEO", app, sizeof(app));
                return launch_geo(app, full);
            }
            if (s_vlir_hdr.file_type == VLIR_TYPE_CHART) {
                geos_path("APPS/GEOCHART.GEO", app, sizeof(app));
                return launch_geo(app, full);
            }
        }
        g_api->da_notepad(full);
    } else if (ends_with_ci(e->name, ".TXT") || ends_with_ci(e->name, ".MD") ||
               ends_with_ci(e->name, ".C")   || ends_with_ci(e->name, ".H")  ||
               ends_with_ci(e->name, ".ASM") || ends_with_ci(e->name, ".SH") ||
               ends_with_ci(e->name, ".INC") || ends_with_ci(e->name, ".LOL")||
               ends_with_ci(e->name, ".SCR")) {
        g_api->da_view_text(full);
    } else if (ends_with_ci(e->name, ".COM")) {
        char extra[80], cpm_args[160], prompt[48];
        extra[0] = '\0';
        s_cpy(prompt, "Args for "); s_cat(prompt, e->name); s_cat(prompt, " (Enter = none):");
        if (g_api->dlg_input("Run CP/M Program", prompt, extra, sizeof(extra))) {
            s_ncpy(cpm_args, full, sizeof(cpm_args));
            if (extra[0]) { s_cat(cpm_args, " "); s_cat(cpm_args, extra); }
            return launch_cli("/BIN/CPM.BIN", cpm_args);
        }
    } else if (ends_with_ci(e->name, ".BAS")) {
        return launch_cli("/BIN/BASIC.EXE", full);
    } else if (ends_with_ci(e->name, ".IMF") || ends_with_ci(e->name, ".WAV")) {
        return launch_cli("/BIN/PLAY.BIN", full);
    } else if (ends_with_ci(e->name, ".CGA") || ends_with_ci(e->name, ".VGA") ||
               ends_with_ci(e->name, ".PCX")) {
        return launch_cli("/BIN/VIEW.BIN", full);
    } else if (ends_with_ci(e->name, ".BIN") || ends_with_ci(e->name, ".EXE")) {
        char extra[80], prompt[48];
        extra[0] = '\0';
        s_cpy(prompt, "Args for "); s_cat(prompt, e->name); s_cat(prompt, " (Enter = none):");
        if (g_api->dlg_input("Run Program", prompt, extra, sizeof(extra))) {
            return launch_cli(full, extra);
        }
    } else {
        g_api->da_view_text(full);
    }
    return 0;
}

static void do_delete_selected(void) {
    const os_dir_entry_t *e;
    if (s_sel_idx < 0 || s_sel_idx >= (int16_t)s_file_count) return;
    e = &s_files[s_sel_idx];
    if (s_cmp(e->name, "..") == 0) return;
    if (g_api->dlg_confirm("Delete", "Move to Trash & delete permanently?", e->name)) {
        int rc = (e->attr & OS_ATTR_DIRECTORY) ? os_rmdir(e->name) : os_file_delete(e->name);
        if (rc == 0) {
            s_cpy(s_status, "Deleted "); s_cat(s_status, e->name);
            load_directory(1);
            draw_desktop_all();
        } else {
            g_api->dlg_alert("Delete Failed", "Could not delete:", e->name);
        }
    }
}

static int dispatch_command(uint16_t cmd) {
    switch (cmd) {
    case CMD_ABOUT:
        g_api->dlg_alert("About hobbyOS GEOS",
                         "Resident INT 0x60 GEOS Kernal + DESKTOP.GEO",
                         "640x200 1-bit | VLIR | Scrap | EMS/XMS Swap");
        break;
    case CMD_APP_PAINT:
        { char app[80]; geos_path("APPS/GEOPAINT.GEO", app, sizeof(app)); return launch_geo(app, ""); }
    case CMD_APP_WRITE:
        { char app[80]; geos_path("APPS/GEOWRITE.GEO", app, sizeof(app)); return launch_geo(app, ""); }
    case CMD_DA_NOTEPAD:
        g_api->da_notepad(0);
        load_directory(1);
        draw_desktop_all();
        break;
    case CMD_DA_CALC:
        g_api->da_calculator();
        break;
    case CMD_DA_SYSINFO:
        g_api->da_sysinfo();
        break;
    case CMD_QUIT:
        if (g_api->dlg_confirm("Quit GEOS", "Return to hobbyOS command shell?", 0)) {
            g_api->request_quit();
            return 1;
        }
        break;
    case CMD_FILE_OPEN:
        return open_selected();
    case CMD_FILE_INFO:
        if (s_sel_idx >= 0 && s_sel_idx < (int16_t)s_file_count) {
            char l1[64], l2[64], num[16];
            const os_dir_entry_t *e = &s_files[s_sel_idx];
            s_cpy(l1, "Name: "); s_cat(l1, e->name);
            if (ends_with_ci(e->name, ".VLR")) {
                char full[96];
                build_full_path(e->name, full, sizeof(full));
                if (g_api->vlir_read_header(full, (vlir_header_t __far *)&s_vlir_hdr) == 0) {
                    s_cpy(l2, "VLIR recs: "); u16_str(s_vlir_hdr.rec_count, num);
                    s_cat(l2, num); s_cat(l2, " | "); s_cat(l2, s_vlir_hdr.info);
                    g_api->dlg_alert("VLIR File Info", l1, l2);
                    break;
                }
            }
            if (e->attr & OS_ATTR_DIRECTORY) s_cpy(l2, "Type: Directory");
            else { s_cpy(l2, "Size: "); u32_str(e->size, num); s_cat(l2, num); s_cat(l2, " bytes"); }
            g_api->dlg_alert("File Info", l1, l2);
        }
        break;
    case CMD_FILE_COPY:
        if (s_sel_idx >= 0 && s_sel_idx < (int16_t)s_file_count) {
            char dst[64];
            const os_dir_entry_t *e = &s_files[s_sel_idx];
            if (e->attr & OS_ATTR_DIRECTORY) {
                g_api->dlg_alert("Copy", "Cannot copy a directory directly.", 0);
                break;
            }
            s_ncpy(dst, e->name, sizeof(dst));
            if (g_api->dlg_input("Copy File", "Destination filename or path:", dst, sizeof(dst))) {
                if (os_file_copy(e->name, (const char __far *)dst, 0) == 0) {
                    s_cpy(s_status, "Copied to "); s_cat(s_status, dst);
                    load_directory(1); draw_desktop_all();
                } else g_api->dlg_alert("Copy Failed", "Could not copy to:", dst);
            }
        }
        break;
    case CMD_FILE_RENAME:
        if (s_sel_idx >= 0 && s_sel_idx < (int16_t)s_file_count) {
            char dst[32];
            const os_dir_entry_t *e = &s_files[s_sel_idx];
            if (s_cmp(e->name, "..") == 0) break;
            s_ncpy(dst, e->name, sizeof(dst));
            if (g_api->dlg_input("Rename", "New 8.3 name:", dst, sizeof(dst))) {
                if (os_file_rename(e->name, (const char __far *)dst) == 0) {
                    s_cpy(s_status, "Renamed to "); s_cat(s_status, dst);
                    load_directory(1); draw_desktop_all();
                } else g_api->dlg_alert("Rename Failed", "Could not rename to:", dst);
            }
        }
        break;
    case CMD_FILE_DELETE:
        do_delete_selected();
        break;
    case CMD_FILE_MKDIR:
        {
            char name[32]; name[0] = '\0';
            if (g_api->dlg_input("New Folder", "Enter 8.3 folder name:", name, sizeof(name))) {
                if (name[0] && os_mkdir(name) == 0) {
                    s_cpy(s_status, "Created folder "); s_cat(s_status, name);
                    load_directory(1); draw_desktop_all();
                } else g_api->dlg_alert("New Folder", "Could not create folder.", name);
            }
        }
        break;
    case CMD_VIEW_ICON: s_view_mode = 0; s_page = 0; draw_desktop_all(); break;
    case CMD_VIEW_NAME: s_view_mode = 1; s_page = 0; draw_desktop_all(); break;
    case CMD_VIEW_REFRESH: load_directory(1); draw_desktop_all(); break;
    case CMD_DISK_RESCAN:
        load_drives(); load_directory(1);
        s_cpy(s_status, "Drives rescanned."); draw_desktop_all();
        break;
    case CMD_DISK_INFO:
        if (s_drive_count > 0) {
            char l1[64], l2[64], n1[16], n2[16];
            s_cpy(l1, "Volume: "); s_cat(l1, s_drives[0].name);
            s_cat(l1, (s_drives[0].fat_type == FAT_TYPE_FAT12) ? ": (FAT12)" : ": (FAT16)");
            u16_str(s_drives[0].free_clusters, n1); u16_str(s_drives[0].total_clusters, n2);
            s_cpy(l2, "Clusters free: "); s_cat(l2, n1); s_cat(l2, " / "); s_cat(l2, n2);
            g_api->dlg_alert("Disk Info", l1, l2);
        }
        break;
    case CMD_SCRAP_VIEW:
        {
            char sp[56];
            g_api->scrap_get_dir(sp, sizeof(sp));
            s_cat(sp, "/TEXT.SCR");
            if (os_file_size(sp) > 0) g_api->da_view_text(sp);
            else g_api->dlg_alert("Text Scrap", "TEXT.SCR is currently empty.", 0);
        }
        break;
    case CMD_SCRAP_CLEAR:
        g_api->scrap_write_text("", 0);
        s_cpy(s_status, "Cleared TEXT.SCR."); draw_desktop_all();
        break;
    }
    return 0;
}

void app_main(void) {
#ifdef GEOS_SELF_TEST
    const char *args = os_get_args();
    uint8_t self_test = 0;
#endif
    geos_session_t __far *sess;

    g_api = geos_api_connect();
    if (!g_api) {
        os_puts("DESKTOP.GEO requires hobbyOS GEOS (run 'geos').\n");
        os_exit(1);
    }

#ifdef GEOS_SELF_TEST
    if (args && args[0] == '/' && (args[1] == 't' || args[1] == 'T')) {
        self_test = 1;
    }
#endif

    g_api->menu_layout(s_menus, 5);
    load_drives();

    sess = g_api->get_session();
    if (sess && sess->valid) {
        char saved_cwd[80];
        uint16_t k;
        for (k = 0; k < 79 && sess->cwd[k]; k++) saved_cwd[k] = sess->cwd[k];
        saved_cwd[k] = '\0';
        if (saved_cwd[0]) os_chdir(saved_cwd);
        s_view_mode = sess->view_mode;
        s_drive_page = sess->drive_page;
        s_page = sess->page;
        load_directory(1);
        if (s_page >= total_pages()) s_page = 0;
    } else {
        load_directory(0);
    }

    s_cpy(s_status, "hobbyOS GEOS deskTop ready.");
    draw_desktop_all();
    g_api->cursor_show();

#ifdef GEOS_SELF_TEST
    if (self_test) {
        g_api->cursor_hide();
        g_api->app_exit(0);
    }
#endif

    while (1) {
        uint16_t key = 0;
        uint8_t click = 0, rclick = 0, btns = 0;
        int16_t mx = 0, my = 0;

        g_api->input_poll(&key, &click, &rclick, &mx, &my, &btns);

        if (click || rclick) {
            if (click && my < GEOS_MENU_BAR_H) {
                uint8_t i;
                for (i = 0; i < 5; i++) {
                    if (mx >= s_menus[i].x && mx < s_menus[i].x + s_menus[i].w) {
                        uint16_t cmd = g_api->menu_track(s_menus, 5, (int8_t)i);
                        draw_desktop_menu_bar();
                        g_api->flush();
                        if (cmd && dispatch_command(cmd)) goto exit_desktop;
                        break;
                    }
                }
                continue;
            }
            if (pt_in(mx, my, NP_X + 4, NP_Y + 2, 20, 11)) {
                if (os_chdir("..") == 0) { load_directory(0); draw_desktop_all(); }
                continue;
            }
            if (pt_in(mx, my, NP_X + 1, NP_Y + NP_H - NP_DOG_SZ - 1, NP_DOG_SZ, NP_DOG_SZ)) {
                uint16_t tp = total_pages();
                if (rclick) s_page = s_page ? (uint16_t)(s_page - 1) : (uint16_t)(tp - 1);
                else        s_page = (uint16_t)((s_page + 1) % tp);
                draw_desktop_all();
                continue;
            }
            if (pt_in(mx, my, DRV_X, DRV_Y, DRV_W, 14)) {
                uint8_t dp = s_drive_count ? (uint8_t)((s_drive_count + DRIVES_PER_PAGE - 1) / DRIVES_PER_PAGE) : 1;
                if (dp > 1) {
                    if (mx < DRV_X + (DRV_W / 2)) s_drive_page = s_drive_page ? (uint8_t)(s_drive_page - 1) : (uint8_t)(dp - 1);
                    else                          s_drive_page = (uint8_t)((s_drive_page + 1) % dp);
                    draw_desktop_all();
                }
                continue;
            }
            if (pt_in(mx, my, DRV_X, DRV_Y + 14, DRV_W, DRV_H - 14)) {
                int8_t dh = hit_drive_item(mx, my);
                if (dh >= 0) {
                    char target[16];
                    s_cpy(target, s_drives[dh].name); s_cat(target, ":/");
                    if (os_chdir(target) == 0) {
                        load_directory(0);
                        s_cpy(s_status, "Switched to "); s_cat(s_status, target);
                        draw_desktop_all();
                    } else g_api->dlg_alert("Drive Error", "Cannot access volume:", target);
                }
                continue;
            }
            if (click && pt_in(mx, my, TRASH_X - 10, TRASH_Y - 2, 46, 36)) {
                do_delete_selected();
                continue;
            }
            if (rclick && pt_in(mx, my, NP_X + 2, NP_Y + 15, NP_W - 4, NP_H - 16)) {
                int16_t rh = hit_notepad_item(mx, my);
                if (rh >= 0 && (s_files[rh].attr & OS_ATTR_DIRECTORY)) {
                    if (os_chdir(s_files[rh].name) == 0) {
                        load_directory(0);
                        s_cpy(s_status, "Opened folder "); s_cat(s_status, s_cwd);
                        draw_desktop_all();
                    }
                }
                continue;
            }
            if (click && pt_in(mx, my, NP_X + 2, NP_Y + 15, NP_W - 4, NP_H - 16)) {
                int16_t hit = hit_notepad_item(mx, my);
                if (hit >= 0) {
                    uint32_t now = g_api->get_ticks();
                    if (hit == s_last_click_idx && (now - s_last_click_tick) <= 20) {
                        s_sel_idx = hit; s_last_click_idx = -1;
                        if (open_selected()) goto exit_desktop;
                    } else {
                        int16_t px = mx, py = my;
                        uint8_t dragging = 0;
                        char src_path[96], src_cwd[80], dname[16];
                        uint8_t is_dir = (s_files[hit].attr & OS_ATTR_DIRECTORY) ? 1 : 0;

                        build_full_path(s_files[hit].name, src_path, sizeof(src_path));
                        s_ncpy(src_cwd, s_cwd, sizeof(src_cwd));
                        s_ncpy(dname, s_files[hit].name, sizeof(dname));

                        update_selection_fast(hit);
                        s_last_click_idx = hit;
                        s_last_click_tick = g_api->get_ticks();

                        while (g_api->has_hw_mouse && (btns & 1)) {
                            uint8_t drc = 0;
                            int16_t dx, dy;
                            g_api->input_poll(0, 0, &drc, &mx, &my, &btns);
                            dx = mx - px; if (dx < 0) dx = -dx;
                            dy = my - py; if (dy < 0) dy = -dy;
                            if (!dragging && (dx > 6 || dy > 6) && s_cmp(dname, "..") != 0) {
                                dragging = 1;
                                s_last_click_idx = -1;
                                g_api->cursor_set_icon(resolve_file_icon(&s_files[hit]));
                                s_cpy(s_status, "Drag "); s_cat(s_status, dname);
                                s_cat(s_status, " (R-Click: open drive/folder)");
                                g_api->rect_fill(TRAY_X + 6, TRAY_Y + 4, TRAY_W - 110, 10, PAT_WHITE);
                                g_api->draw_text_clip(TRAY_X + 8, TRAY_Y + 5, TRAY_W - 110, s_status, 0);
                                g_api->flush();
                            }
                            if (dragging && drc) {
                                uint8_t nav = 0;
                                if (pt_in(mx, my, DRV_X, DRV_Y, DRV_W, 14)) {
                                    uint8_t dp = s_drive_count ? (uint8_t)((s_drive_count + DRIVES_PER_PAGE - 1) / DRIVES_PER_PAGE) : 1;
                                    if (dp > 1) {
                                        if (mx < DRV_X + (DRV_W / 2)) s_drive_page = s_drive_page ? (uint8_t)(s_drive_page - 1) : (uint8_t)(dp - 1);
                                        else                          s_drive_page = (uint8_t)((s_drive_page + 1) % dp);
                                        nav = 1;
                                    }
                                } else if (pt_in(mx, my, DRV_X, DRV_Y + 14, DRV_W, DRV_H - 14)) {
                                    int8_t dh = hit_drive_item(mx, my);
                                    if (dh >= 0) {
                                        char tgt[16]; s_cpy(tgt, s_drives[dh].name); s_cat(tgt, ":/");
                                        if (os_chdir(tgt) == 0) { load_directory(0); nav = 1; }
                                    }
                                } else if (pt_in(mx, my, NP_X + 4, NP_Y + 2, 20, 11)) {
                                    if (os_chdir("..") == 0) { load_directory(0); nav = 1; }
                                } else if (pt_in(mx, my, NP_X + 1, NP_Y + NP_H - NP_DOG_SZ - 1, NP_DOG_SZ, NP_DOG_SZ)) {
                                    s_page = (uint16_t)((s_page + 1) % total_pages()); nav = 1;
                                } else if (pt_in(mx, my, NP_X + 2, NP_Y + 15, NP_W - 4, NP_H - 16)) {
                                    int16_t fh = hit_notepad_item(mx, my);
                                    if (fh >= 0 && (s_files[fh].attr & OS_ATTR_DIRECTORY)) {
                                        if (os_chdir(s_files[fh].name) == 0) { load_directory(0); nav = 1; }
                                    }
                                }
                                if (nav) {
                                    s_cpy(s_status, "Drag "); s_cat(s_status, dname);
                                    s_cat(s_status, " -> "); s_cat(s_status, s_cwd);
                                    g_api->cursor_hide(); draw_desktop_all(); g_api->cursor_show();
                                }
                            }
                        }

                        if (dragging) {
                            uint8_t handled = 0;
                            g_api->cursor_set_icon(0);
                            if (pt_in(mx, my, TRASH_X - 10, TRASH_Y - 2, 46, 36)) {
                                handled = 1;
                                if (g_api->dlg_confirm("Delete", "Move to Trash & delete permanently?", src_path)) {
                                    int rc = is_dir ? os_rmdir(src_path) : os_file_delete(src_path);
                                    if (rc == 0) {
                                        s_cpy(s_status, "Deleted "); s_cat(s_status, dname);
                                        load_directory(1); draw_desktop_all();
                                    } else g_api->dlg_alert("Delete Failed", "Could not delete:", src_path);
                                }
                            } else if (pt_in(mx, my, DRV_X, DRV_Y + 14, DRV_W, DRV_H - 14)) {
                                int8_t dh = hit_drive_item(mx, my);
                                if (dh >= 0) {
                                    handled = 1;
                                    if (is_dir) g_api->dlg_alert("Drag Copy", "Cannot copy a folder directly.", 0);
                                    else {
                                        char dst[96];
                                        s_cpy(dst, s_drives[dh].name); s_cat(dst, ":/"); s_cat(dst, dname);
                                        if (os_file_copy(src_path, (const char __far *)dst, 0) == 0) {
                                            s_cpy(s_status, "Copied to "); s_cat(s_status, dst);
                                            load_directory(1); draw_desktop_all();
                                        } else g_api->dlg_alert("Copy Failed", "Could not copy to:", dst);
                                    }
                                }
                            } else if (pt_in(mx, my, NP_X + 2, NP_Y + 15, NP_W - 4, NP_H - 16)) {
                                int16_t th = hit_notepad_item(mx, my);
                                if (th >= 0 && (s_files[th].attr & OS_ATTR_DIRECTORY) && s_cmp(s_files[th].name, "..") != 0) {
                                    handled = 1;
                                    if (is_dir) g_api->dlg_alert("Drag Copy", "Cannot copy a folder directly.", 0);
                                    else {
                                        char dst[96];
                                        build_full_path(s_files[th].name, dst, sizeof(dst));
                                        s_cat(dst, "/"); s_cat(dst, dname);
                                        if (os_file_copy(src_path, (const char __far *)dst, 0) == 0) {
                                            s_cpy(s_status, "Copied into "); s_cat(s_status, dst);
                                            load_directory(1); draw_desktop_all();
                                        } else g_api->dlg_alert("Copy Failed", "Could not copy to:", dst);
                                    }
                                } else if (s_icmp(s_cwd, src_cwd) != 0) {
                                    handled = 1;
                                    if (is_dir) g_api->dlg_alert("Drag Copy", "Cannot copy a folder directly.", 0);
                                    else {
                                        char dst[96];
                                        build_full_path(dname, dst, sizeof(dst));
                                        if (os_file_copy(src_path, (const char __far *)dst, 0) == 0) {
                                            s_cpy(s_status, "Copied to "); s_cat(s_status, dst);
                                            load_directory(1); draw_desktop_all();
                                        } else g_api->dlg_alert("Copy Failed", "Could not copy to:", dst);
                                    }
                                }
                            }
                            if (!handled) {
                                s_cpy(s_status, "Ready.");
                                g_api->rect_fill(TRAY_X + 6, TRAY_Y + 4, TRAY_W - 110, 10, PAT_WHITE);
                                g_api->draw_text_clip(TRAY_X + 8, TRAY_Y + 5, TRAY_W - 110, s_status, 0);
                                g_api->flush();
                            }
                        }
                    }
                } else {
                    s_last_click_idx = -1;
                }
                continue;
            }
        }

        if (key) {
            uint16_t ipp = items_per_page(), tp = total_pages();
            if (key == KEY_ESC || key == 'q' || key == 'Q') {
                if (dispatch_command(CMD_QUIT)) break;
            } else if (key == KEY_F10 || key == 'm' || key == 'M') {
                uint16_t cmd = g_api->menu_track(s_menus, 5, 0);
                draw_desktop_menu_bar();
                g_api->flush();
                if (cmd && dispatch_command(cmd)) break;
            } else if (key == KEY_F1) { dispatch_command(CMD_DA_NOTEPAD); }
            else if (key == KEY_F2)   { dispatch_command(CMD_DA_CALC); }
            else if (key == KEY_F3)   { dispatch_command(CMD_DA_SYSINFO); }
            else if (key == KEY_F4)   { if (dispatch_command(CMD_APP_PAINT)) break; }
            else if (key == KEY_F5)   { if (dispatch_command(CMD_APP_WRITE)) break; }
            else if (key == KEY_ENTER){ if (open_selected()) break; }
            else if (key == KEY_BACKSPACE) {
                if (os_chdir("..") == 0) { load_directory(0); draw_desktop_all(); }
            } else if (key == KEY_DEL) { do_delete_selected(); }
            else if (key == KEY_PGDN) {
                s_page = (uint16_t)((s_page + 1) % tp);
                s_sel_idx = (int16_t)(s_page * ipp);
                if (s_sel_idx >= (int16_t)s_file_count) s_sel_idx = (int16_t)s_file_count - 1;
                draw_desktop_all();
            } else if (key == KEY_PGUP) {
                s_page = s_page ? (uint16_t)(s_page - 1) : (uint16_t)(tp - 1);
                s_sel_idx = (int16_t)(s_page * ipp);
                draw_desktop_all();
            } else if (key == KEY_RIGHT || key == KEY_DOWN) {
                if (s_file_count > 0) {
                    int16_t step = (key == KEY_DOWN && s_view_mode == 0) ? 4 : 1;
                    int16_t next = s_sel_idx + step;
                    uint16_t np;
                    if (next >= (int16_t)s_file_count) next = 0;
                    np = (uint16_t)(next / ipp);
                    if (np != s_page) { s_page = np; s_sel_idx = next; draw_desktop_all(); }
                    else              { update_selection_fast(next); }
                }
            } else if (key == KEY_LEFT || key == KEY_UP) {
                if (s_file_count > 0) {
                    int16_t step = (key == KEY_UP && s_view_mode == 0) ? 4 : 1;
                    int16_t next = s_sel_idx - step;
                    uint16_t np;
                    if (next < 0) next = (int16_t)s_file_count - 1;
                    np = (uint16_t)(next / ipp);
                    if (np != s_page) { s_page = np; s_sel_idx = next; draw_desktop_all(); }
                    else              { update_selection_fast(next); }
                }
            }
        }
    }

exit_desktop:
    save_session();
    g_api->cursor_hide();
    g_api->app_exit(0);
}
