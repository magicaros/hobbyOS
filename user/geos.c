/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * hobbyOS GEOS-Inspired Desktop Environment (/BIN/GEOS.EXE)
 * Classic 8-bit GEOS deskTop shell featuring:
 * - 640x200 1-bit logical canvas (CGA Mode 0x06 1:1 / VGA Mode 0x12 2x height)
 * - Stippled desktop, top pull-down menus, dog-eared notepad file browser
 * - Drive pad, Trash can, bottom Border/status tray
 * - VLIR container support, TEXT.SCR / PHOTO.SCR Scrap exchange
 * - Swap-on-Demand Desk Accessories (Note Pad, Calculator, System Info)
 */

#include "geos.h"

/* Command IDs for declarative menu bar */
#define CMD_ABOUT       101
#define CMD_DA_NOTEPAD  102
#define CMD_DA_CALC     103
#define CMD_DA_SYSINFO  104
#define CMD_QUIT        105

#define CMD_FILE_OPEN   201
#define CMD_FILE_INFO   202
#define CMD_FILE_COPY   203
#define CMD_FILE_RENAME 204
#define CMD_FILE_DELETE 205
#define CMD_FILE_MKDIR  206

#define CMD_VIEW_ICON   301
#define CMD_VIEW_NAME   302
#define CMD_VIEW_REFRESH 303

#define CMD_DISK_RESCAN 401
#define CMD_DISK_INFO   402

#define CMD_SCRAP_VIEW  501
#define CMD_SCRAP_CLEAR 502

static const geos_menu_item_t s_menu_os[] = {
    { "About GEOS...",  CMD_ABOUT,      1 },
    { 0,                0,              0 },
    { "Note Pad",       CMD_DA_NOTEPAD, 1 },
    { "Calculator",     CMD_DA_CALC,    1 },
    { "System Info",    CMD_DA_SYSINFO, 1 },
    { 0,                0,              0 },
    { "Quit to Shell",  CMD_QUIT,       1 }
};

static const geos_menu_item_t s_menu_file[] = {
    { "Open",           CMD_FILE_OPEN,   1 },
    { "File Info",      CMD_FILE_INFO,   1 },
    { "Copy...",        CMD_FILE_COPY,   1 },
    { "Rename...",      CMD_FILE_RENAME, 1 },
    { "Delete",         CMD_FILE_DELETE, 1 },
    { 0,                0,               0 },
    { "New Folder...",  CMD_FILE_MKDIR,  1 }
};

static const geos_menu_item_t s_menu_view[] = {
    { "by Icon",        CMD_VIEW_ICON,    1 },
    { "by Name",        CMD_VIEW_NAME,    1 },
    { 0,                0,                0 },
    { "Refresh",        CMD_VIEW_REFRESH, 1 }
};

static const geos_menu_item_t s_menu_disk[] = {
    { "Disk Info",      CMD_DISK_INFO,   1 },
    { "Rescan Drives",  CMD_DISK_RESCAN, 1 }
};

static const geos_menu_item_t s_menu_scrap[] = {
    { "View Text Scrap", CMD_SCRAP_VIEW,  1 },
    { "Clear Scrap",     CMD_SCRAP_CLEAR, 1 }
};

static geos_menu_t s_menus[5] = {
    { "hobbyOS", 0, 0, 7, s_menu_os    },
    { "File",    0, 0, 7, s_menu_file  },
    { "View",    0, 0, 4, s_menu_view  },
    { "Disk",    0, 0, 2, s_menu_disk  },
    { "Scrap",   0, 0, 2, s_menu_scrap }
};

/* Layout constants (640x200) */
#define NP_X        14
#define NP_Y        20
#define NP_W        498
#define NP_H        142
#define NP_DOG_SZ   20

#define DRV_X       526
#define DRV_Y       20
#define DRV_W       100
#define DRV_H       100

#define TRASH_X     564
#define TRASH_Y     128

#define TRAY_X      14
#define TRAY_Y      168
#define TRAY_W      498
#define TRAY_H      26

/* Directory listing state */
#define MAX_FILES   96
#define MAX_DRIVES  12
#define DRIVES_PER_PAGE 3
#define ICONS_PER_PAGE 8
#define NAMES_PER_PAGE 10

static os_dir_entry_t s_files[MAX_FILES];
static uint16_t       s_file_count = 0;
static int16_t        s_sel_idx = -1;
static uint16_t       s_page = 0;
static uint8_t        s_view_mode = 0; /* 0 = Icon, 1 = Name */
static char           s_cwd[80];
static char           s_status[80];

/* Mounted drives */
static os_vol_info_t  s_drives[MAX_DRIVES];
static uint8_t        s_drive_count = 0;
static uint8_t        s_drive_page = 0;

/* Double-click tracking */
static int16_t        s_last_click_idx = -1;
static uint32_t       s_last_click_tick = 0;

static int pt_in(int16_t px, int16_t py, int16_t x, int16_t y, int16_t w, int16_t h) {
    return (px >= x && px < x + w && py >= y && py < y + h);
}

static int ends_with_ci(const char *s, const char *suffix) {
    uint16_t sl = g_strlen(s);
    uint16_t xl = g_strlen(suffix);
    if (sl < xl) return 0;
    return g_stricmp(s + (sl - xl), suffix) == 0;
}

static void build_full_path(const char *name, char *out, uint16_t max_len) {
    uint16_t clen = g_strlen(s_cwd);
    g_strncpy(out, s_cwd, max_len);
    if (clen > 0 && out[clen - 1] != '/' && out[clen - 1] != ':') {
        g_strcat(out, "/");
    }
    g_strcat(out, name);
}

/* =========================================================================
 * Directory & Volume Loading
 * ========================================================================= */
static void load_drives(void) {
    uint8_t idx = 0;
    os_vol_info_t all[16];
    uint8_t total = 0;
    uint8_t i;

    s_drive_count = 0;
    while (total < 16 && idx < 16) {
        g_memset(&all[total], 0, sizeof(all[total]));
        if (os_vol_info(idx, (os_vol_info_t __far *)&all[total]) != 0) break;
        total++;
        idx++;
    }

    /* Pass 1: Put SYS: and RAM: first if present */
    for (i = 0; i < total && s_drive_count < MAX_DRIVES; i++) {
        if (g_stricmp(all[i].name, "SYS") == 0) {
            s_drives[s_drive_count++] = all[i];
        }
    }
    for (i = 0; i < total && s_drive_count < MAX_DRIVES; i++) {
        if (g_stricmp(all[i].name, "RAM") == 0) {
            s_drives[s_drive_count++] = all[i];
        }
    }
    /* Pass 2: All non-alias physical volumes (FD0, FD1, HD0A, HD1A, etc.) */
    for (i = 0; i < total && s_drive_count < MAX_DRIVES; i++) {
        if (g_stricmp(all[i].name, "SYS") == 0 || g_stricmp(all[i].name, "RAM") == 0) continue;
        if (!all[i].is_alias) {
            s_drives[s_drive_count++] = all[i];
        }
    }

    if (s_drive_count == 0) {
        s_drive_page = 0;
    } else {
        uint8_t dpages = (uint8_t)((s_drive_count + DRIVES_PER_PAGE - 1) / DRIVES_PER_PAGE);
        if (s_drive_page >= dpages) s_drive_page = 0;
    }
}

static void load_directory(void) {
    uint16_t idx = 0;
    os_dir_entry_t ent;
    uint16_t i, j;

    if (os_getcwd((char __far *)s_cwd, sizeof(s_cwd)) != 0) {
        g_strcpy(s_cwd, "SYS:/");
    }

    s_file_count = 0;
    while (s_file_count < MAX_FILES) {
        g_memset(&ent, 0, sizeof(ent));
        if (os_dir_entry(idx, (os_dir_entry_t __far *)&ent) != 0) break;
        idx++;
        if (ent.name[0] == '\0') continue;
        if (g_strcmp(ent.name, ".") == 0) continue;
        s_files[s_file_count++] = ent;
    }

    /* Simple insertion sort: directories first, then alphabetical */
    for (i = 1; i < s_file_count; i++) {
        os_dir_entry_t key = s_files[i];
        uint8_t key_dir = (key.attr & OS_ATTR_DIRECTORY) ? 1 : 0;
        j = i;
        while (j > 0) {
            uint8_t prev_dir = (s_files[j - 1].attr & OS_ATTR_DIRECTORY) ? 1 : 0;
            if (prev_dir < key_dir ||
                (prev_dir == key_dir && g_stricmp(s_files[j - 1].name, key.name) > 0)) {
                s_files[j] = s_files[j - 1];
                j--;
            } else {
                break;
            }
        }
        s_files[j] = key;
    }

    s_page = 0;
    s_sel_idx = (s_file_count > 0) ? 0 : -1;
}

static uint16_t items_per_page(void) {
    return s_view_mode ? NAMES_PER_PAGE : ICONS_PER_PAGE;
}

static uint16_t total_pages(void) {
    uint16_t ipp = items_per_page();
    if (s_file_count == 0) return 1;
    return (uint16_t)((s_file_count + ipp - 1) / ipp);
}

/* =========================================================================
 * Desktop Rendering
 * ========================================================================= */
static void draw_dog_ear_main(int16_t x, int16_t y, int16_t sz) {
    int16_t i;
    geos_rect_fill(x, y, sz, sz, PAT_WHITE);
    geos_hline(x, y, sz, 0);
    geos_vline(x + sz - 1, y, sz, 0);
    for (i = 0; i < sz; i++) {
        geos_putpixel(x + i, y + i, 0);
        if (i + 1 < sz) {
            geos_hline(x, y + i + 1, i + 1, 0);
        }
    }
    /* Tiny page-flip arrow */
    geos_hline(x + sz - 8, y + 4, 5, 0);
    geos_vline(x + sz - 6, y + 2, 5, 0);
}

static int16_t hit_notepad_item(int16_t mx, int16_t my) {
    uint16_t ipp = items_per_page();
    uint16_t start = s_page * ipp;
    uint16_t i;

    if (!pt_in(mx, my, NP_X + 2, NP_Y + 15, NP_W - 4, NP_H - 16)) return -1;
    if (s_view_mode == 0) {
        for (i = 0; i < ICONS_PER_PAGE && (start + i) < s_file_count; i++) {
            uint16_t row = i >> 2;
            uint16_t col = i & 3;
            int16_t ix = NP_X + 48 + (int16_t)col * 116;
            int16_t iy = NP_Y + 26 + (int16_t)row * 52;
            if (pt_in(mx, my, ix - 22, iy - 2, 70, 38)) {
                return (int16_t)(start + i);
            }
        }
    } else {
        for (i = 0; i < NAMES_PER_PAGE && (start + i) < s_file_count; i++) {
            int16_t ry = NP_Y + 18 + (int16_t)i * 11;
            if (pt_in(mx, my, NP_X + 24, ry, NP_W - 32, 11)) {
                return (int16_t)(start + i);
            }
        }
    }
    return -1;
}

static int8_t hit_drive_item(int16_t mx, int16_t my) {
    uint8_t dstart = (uint8_t)(s_drive_page * DRIVES_PER_PAGE);
    uint8_t i;
    if (!pt_in(mx, my, DRV_X, DRV_Y + 14, DRV_W, DRV_H - 14)) return -1;
    for (i = 0; i < DRIVES_PER_PAGE && (dstart + i) < s_drive_count; i++) {
        int16_t dy = DRV_Y + 18 + (int16_t)i * 26;
        if (pt_in(mx, my, DRV_X + 4, dy, DRV_W - 8, 24)) {
            return (int8_t)(dstart + i);
        }
    }
    return -1;
}

static void draw_single_item(int16_t fi, uint8_t sel) {
    uint16_t ipp = items_per_page();
    uint16_t start = s_page * ipp;
    uint16_t i;

    if (fi < (int16_t)start || fi >= (int16_t)(start + ipp) || fi >= (int16_t)s_file_count) {
        return;
    }
    i = (uint16_t)(fi - (int16_t)start);

    if (s_view_mode == 0) {
        uint16_t row = i >> 2;
        uint16_t col = i & 3;
        int16_t ix = NP_X + 48 + (int16_t)col * 116;
        int16_t iy = NP_Y + 26 + (int16_t)row * 52;
        uint8_t icon_id = geos_icon_for_file(s_files[fi].name, s_files[fi].attr);
        const uint8_t *bits = geos_get_icon(icon_id);
        geos_rect_fill(ix - 36, iy - 1, 96, GEOS_ICON_H + GEOS_FONT_H + 5, PAT_WHITE);
        geos_draw_icon(ix, iy, bits, s_files[fi].name, sel);
    } else {
        int16_t ry = NP_Y + 18 + (int16_t)i * 11;
        char sz_str[16];
        geos_rect_fill(NP_X + 26, ry, NP_W - 34, 10, sel ? PAT_BLACK : PAT_WHITE);
        geos_draw_text_clip(NP_X + 32, ry + 1, 200, s_files[fi].name, sel);
        if (s_files[fi].attr & OS_ATTR_DIRECTORY) {
            g_strcpy(sz_str, "<DIR>");
        } else {
            g_u32_to_str(s_files[fi].size, sz_str);
            g_strcat(sz_str, " B");
        }
        geos_draw_text(NP_X + NP_W - 96, ry + 1, sz_str, sel);
    }
}

static void update_selection_fast(int16_t new_sel) {
    int16_t old_sel = s_sel_idx;
    if (new_sel == old_sel) return;
    s_sel_idx = new_sel;
    if (old_sel >= 0) draw_single_item(old_sel, 0);
    if (new_sel >= 0) {
        draw_single_item(new_sel, 1);
        g_strcpy(s_status, "Selected: ");
        g_strcat(s_status, s_files[new_sel].name);
        geos_rect_fill(TRAY_X + 6, TRAY_Y + 4, TRAY_W - 110, 10, PAT_WHITE);
        geos_draw_text_clip(TRAY_X + 8, TRAY_Y + 5, TRAY_W - 110, s_status, 0);
    }
    geos_flush();
}

static void draw_desktop_all(void) {
    uint16_t ipp = items_per_page();
    uint16_t start = s_page * ipp;
    uint16_t tp = total_pages();
    char hdr[64], n1[8], n2[8];
    uint16_t i;

    /* 1. Classic GEOS 50% checkerboard stippled background */
    geos_rect_fill(0, GEOS_MENU_BAR_H, GEOS_W, GEOS_H - GEOS_MENU_BAR_H, PAT_GRAY50);

    /* 2. Top menu bar */
    geos_menu_draw_bar(s_menus, 5, -1);

    /* 3. Main GEOS Notepad Window */
    geos_rect_shadow(NP_X, NP_Y, NP_W, NP_H, PAT_WHITE);
    /* Title bar strip */
    geos_rect_fill(NP_X + 1, NP_Y + 1, NP_W - 2, 13, PAT_BLACK);
    /* Up-folder [..] button */
    geos_rect_fill(NP_X + 4, NP_Y + 2, 20, 11, PAT_WHITE);
    geos_draw_text(NP_X + 9, NP_Y + 4, "..", 0);

    g_strncpy(hdr, s_cwd, 42);
    geos_draw_text_clip(NP_X + 30, NP_Y + 4, 330, hdr, 1);

    g_strcpy(hdr, "Page ");
    g_u16_to_str((uint16_t)(s_page + 1), n1);
    g_u16_to_str(tp, n2);
    g_strcat(hdr, n1);
    g_strcat(hdr, "/");
    g_strcat(hdr, n2);
    geos_draw_text(NP_X + NP_W - geos_text_width(hdr) - 8, NP_Y + 4, hdr, 1);

    /* File items */
    if (s_file_count == 0) {
        geos_draw_text(NP_X + 180, NP_Y + 68, "(Empty Folder)", 0);
    } else if (s_view_mode == 0) {
        /* Icon view: 2 rows x 4 cols */
        for (i = 0; i < ICONS_PER_PAGE && (start + i) < s_file_count; i++) {
            uint16_t fi = start + i;
            uint16_t row = i >> 2;
            uint16_t col = i & 3;
            int16_t ix = NP_X + 48 + (int16_t)col * 116;
            int16_t iy = NP_Y + 26 + (int16_t)row * 52;
            uint8_t icon_id = geos_icon_for_file(s_files[fi].name, s_files[fi].attr);
            const uint8_t *bits = geos_get_icon(icon_id);
            geos_draw_icon(ix, iy, bits, s_files[fi].name, (int16_t)fi == s_sel_idx);
        }
    } else {
        /* Name view: 10 compact rows */
        for (i = 0; i < NAMES_PER_PAGE && (start + i) < s_file_count; i++) {
            uint16_t fi = start + i;
            int16_t ry = NP_Y + 18 + (int16_t)i * 11;
            uint8_t sel = ((int16_t)fi == s_sel_idx) ? 1 : 0;
            char sz_str[16];

            if (sel) {
                geos_rect_fill(NP_X + 26, ry, NP_W - 34, 10, PAT_BLACK);
            }
            geos_draw_text_clip(NP_X + 32, ry + 1, 200, s_files[fi].name, sel);
            if (s_files[fi].attr & OS_ATTR_DIRECTORY) {
                g_strcpy(sz_str, "<DIR>");
            } else {
                g_u32_to_str(s_files[fi].size, sz_str);
                g_strcat(sz_str, " B");
            }
            geos_draw_text(NP_X + NP_W - 96, ry + 1, sz_str, sel);
        }
    }

    /* Dog-eared curled page corner in bottom-left */
    draw_dog_ear_main(NP_X + 1, NP_Y + NP_H - NP_DOG_SZ - 1, NP_DOG_SZ);

    /* 4. Right-Side Drive Pad (with pager when > 3 drives) */
    geos_rect_shadow(DRV_X, DRV_Y, DRV_W, DRV_H, PAT_WHITE);
    geos_rect_fill(DRV_X + 1, DRV_Y + 1, DRV_W - 2, 12, PAT_BLACK);
    {
        uint8_t dpages = (s_drive_count > 0) ?
            (uint8_t)((s_drive_count + DRIVES_PER_PAGE - 1) / DRIVES_PER_PAGE) : 1;
        uint8_t dstart = (uint8_t)(s_drive_page * DRIVES_PER_PAGE);
        if (dpages > 1) {
            /* [<] Drives [>] pager buttons in title bar */
            geos_rect_fill(DRV_X + 3, DRV_Y + 2, 11, 10, PAT_WHITE);
            geos_draw_text(DRV_X + 6, DRV_Y + 3, "<", 0);
            geos_draw_text(DRV_X + 26, DRV_Y + 3, "Drives", 1);
            geos_rect_fill(DRV_X + DRV_W - 14, DRV_Y + 2, 11, 10, PAT_WHITE);
            geos_draw_text(DRV_X + DRV_W - 11, DRV_Y + 3, ">", 0);
        } else {
            geos_draw_text(DRV_X + 28, DRV_Y + 3, "Drives", 1);
        }
        for (i = 0; i < DRIVES_PER_PAGE && (dstart + i) < s_drive_count; i++) {
            uint8_t di = (uint8_t)(dstart + i);
            int16_t dx = DRV_X + 10;
            int16_t dy = DRV_Y + 18 + (int16_t)i * 26;
            char dlabel[12];
            g_strcpy(dlabel, s_drives[di].name);
            g_strcat(dlabel, ":");
            geos_blit_bitmap(dx, dy, GEOS_ICON_W, GEOS_ICON_H, geos_get_icon(ICON_DRIVE), BLIT_COPY);
            geos_draw_text(dx + 30, dy + 7, dlabel, 0);
        }
    }

    /* 5. Trash Can Icon */
    geos_rect_shadow(TRASH_X - 10, TRASH_Y - 2, 46, 36, PAT_WHITE);
    geos_draw_icon(TRASH_X, TRASH_Y, geos_get_icon(ICON_TRASH), "Trash", 0);

    /* 6. Bottom Border / Status Tray */
    geos_rect_shadow(TRAY_X, TRAY_Y, TRAY_W, TRAY_H, PAT_WHITE);
    geos_draw_text_clip(TRAY_X + 8, TRAY_Y + 5, TRAY_W - 110, s_status, 0);
    {
        char rbuf[24], num[8];
        uint16_t ram_kb = os_mem_avail() >> 6;
        g_u16_to_str(ram_kb, num);
        g_strcpy(rbuf, num);
        g_strcat(rbuf, "K free");
        geos_draw_text(TRAY_X + TRAY_W - geos_text_width(rbuf) - 8, TRAY_Y + 5, rbuf, 0);
    }
    geos_draw_text_clip(TRAY_X + 8, TRAY_Y + 15, TRAY_W - 16,
                        "F1:NotePad  F2:Calc  F3:SysInfo  F10:Menu  PgUp/Dn:Flip  Enter:Open", 0);

    geos_bg_capture_all();
    geos_flush();
}

/* =========================================================================
 * File Operations & Application Launching
 * ========================================================================= */
static void exec_external_app(const char *prog, const char *args) {
    /* Leave graphics mode cleanly while child program runs */
    geos_cursor_hide();
    os_set_break_mode(BREAK_MODE_NORMAL);
    os_gfx_set_mode(OS_MODE_TEXT_80x25);
    os_cls(ATTR_DEFAULT);

    os_exec(prog, args);

    os_puts("\n[Press any key to return to GEOS deskTop...]");
    os_getc();

    geos_gfx_reenter();
    load_drives();
    load_directory();
    draw_desktop_all();
    geos_cursor_show();
}

static void open_selected(void) {
    char full[96];
    const os_dir_entry_t *e;

    if (s_sel_idx < 0 || s_sel_idx >= (int16_t)s_file_count) return;
    e = &s_files[s_sel_idx];

    if (e->attr & OS_ATTR_DIRECTORY) {
        if (os_chdir(e->name) == 0) {
            load_directory();
            g_strcpy(s_status, "Opened folder ");
            g_strcat(s_status, e->name);
            draw_desktop_all();
        }
        return;
    }

    /* Safeguard: never execute KERNEL.BIN or BOOT.BIN */
    if (g_stricmp(e->name, "KERNEL.BIN") == 0 || g_stricmp(e->name, "BOOT.BIN") == 0) {
        geos_dlg_alert("Protected File", "Cannot execute system file:", e->name);
        return;
    }

    build_full_path(e->name, full, sizeof(full));

    if (ends_with_ci(e->name, ".VLR") || ends_with_ci(e->name, ".GEO")) {
        geos_da_notepad(full);
    } else if (ends_with_ci(e->name, ".TXT") || ends_with_ci(e->name, ".MD") ||
               ends_with_ci(e->name, ".C")   || ends_with_ci(e->name, ".H")  ||
               ends_with_ci(e->name, ".ASM") || ends_with_ci(e->name, ".SH") ||
               ends_with_ci(e->name, ".INC") || ends_with_ci(e->name, ".LOL")||
               ends_with_ci(e->name, ".SCR")) {
        geos_da_view_text(full);
    } else if (ends_with_ci(e->name, ".COM")) {
        char extra[80], cpm_args[160], prompt[48];
        extra[0] = '\0';
        g_strcpy(prompt, "Args for ");
        g_strcat(prompt, e->name);
        g_strcat(prompt, " (Enter = none):");
        if (geos_dlg_input("Run CP/M Program", prompt, extra, sizeof(extra))) {
            g_strncpy(cpm_args, full, sizeof(cpm_args));
            if (extra[0]) {
                g_strcat(cpm_args, " ");
                g_strcat(cpm_args, extra);
            }
            exec_external_app("/BIN/CPM.BIN", cpm_args);
        }
    } else if (ends_with_ci(e->name, ".BAS")) {
        exec_external_app("/BIN/BASIC.EXE", full);
    } else if (ends_with_ci(e->name, ".IMF") || ends_with_ci(e->name, ".WAV")) {
        exec_external_app("/BIN/PLAY.BIN", full);
    } else if (ends_with_ci(e->name, ".CGA") || ends_with_ci(e->name, ".VGA") ||
               ends_with_ci(e->name, ".PCX")) {
        exec_external_app("/BIN/VIEW.BIN", full);
    } else if (ends_with_ci(e->name, ".BIN") || ends_with_ci(e->name, ".EXE")) {
        char extra[80], prompt[48];
        extra[0] = '\0';
        g_strcpy(prompt, "Args for ");
        g_strcat(prompt, e->name);
        g_strcat(prompt, " (Enter = none):");
        if (geos_dlg_input("Run Program", prompt, extra, sizeof(extra))) {
            exec_external_app(full, extra);
        }
    } else {
        geos_da_view_text(full);
    }
}

static void show_file_info(void) {
    char l1[64], l2[64], num[16];
    const os_dir_entry_t *e;

    if (s_sel_idx < 0 || s_sel_idx >= (int16_t)s_file_count) {
        geos_dlg_alert("File Info", "No file selected.", 0);
        return;
    }
    e = &s_files[s_sel_idx];
    g_strcpy(l1, "Name: ");
    g_strcat(l1, e->name);

    if (ends_with_ci(e->name, ".VLR") || ends_with_ci(e->name, ".GEO")) {
        static vlir_header_t hdr;
        char full[96];
        build_full_path(e->name, full, sizeof(full));
        if (vlir_read_header(full, &hdr) == 0) {
            g_strcpy(l2, "VLIR records: ");
            g_u16_to_str(hdr.rec_count, num);
            g_strcat(l2, num);
            g_strcat(l2, " | ");
            g_strcat(l2, hdr.info);
            geos_dlg_alert("VLIR File Info", l1, l2);
            return;
        }
    }

    if (e->attr & OS_ATTR_DIRECTORY) {
        g_strcpy(l2, "Type: Directory");
    } else {
        g_strcpy(l2, "Size: ");
        g_u32_to_str(e->size, num);
        g_strcat(l2, num);
        g_strcat(l2, " bytes");
    }
    geos_dlg_alert("File Info", l1, l2);
}

static void do_delete_selected(void) {
    const os_dir_entry_t *e;
    if (s_sel_idx < 0 || s_sel_idx >= (int16_t)s_file_count) return;
    e = &s_files[s_sel_idx];
    if (g_strcmp(e->name, "..") == 0) return;

    if (geos_dlg_confirm("Delete", "Move to Trash & delete permanently?", e->name)) {
        int rc;
        if (e->attr & OS_ATTR_DIRECTORY) rc = os_rmdir(e->name);
        else                             rc = os_file_delete(e->name);
        if (rc == 0) {
            g_strcpy(s_status, "Deleted ");
            g_strcat(s_status, e->name);
            load_directory();
            draw_desktop_all();
        } else {
            geos_dlg_alert("Delete Failed", "Could not delete item:", e->name);
        }
    }
}

static void do_copy_selected(void) {
    char dst[64];
    const os_dir_entry_t *e;
    if (s_sel_idx < 0 || s_sel_idx >= (int16_t)s_file_count) return;
    e = &s_files[s_sel_idx];
    if (e->attr & OS_ATTR_DIRECTORY) {
        geos_dlg_alert("Copy", "Cannot copy a directory directly.", 0);
        return;
    }
    g_strncpy(dst, e->name, sizeof(dst));
    if (geos_dlg_input("Copy File", "Destination filename or path:", dst, sizeof(dst))) {
        if (os_file_copy(e->name, (const char __far *)dst, 0) == 0) {
            g_strcpy(s_status, "Copied to ");
            g_strcat(s_status, dst);
            load_directory();
            draw_desktop_all();
        } else {
            geos_dlg_alert("Copy Failed", "Could not copy file to:", dst);
        }
    }
}

static void do_rename_selected(void) {
    char dst[32];
    const os_dir_entry_t *e;
    if (s_sel_idx < 0 || s_sel_idx >= (int16_t)s_file_count) return;
    e = &s_files[s_sel_idx];
    if (g_strcmp(e->name, "..") == 0) return;

    g_strncpy(dst, e->name, sizeof(dst));
    if (geos_dlg_input("Rename", "New 8.3 name:", dst, sizeof(dst))) {
        if (os_file_rename(e->name, (const char __far *)dst) == 0) {
            g_strcpy(s_status, "Renamed to ");
            g_strcat(s_status, dst);
            load_directory();
            draw_desktop_all();
        } else {
            geos_dlg_alert("Rename Failed", "Could not rename to:", dst);
        }
    }
}

static void do_mkdir(void) {
    char name[32];
    name[0] = '\0';
    if (geos_dlg_input("New Folder", "Enter 8.3 folder name:", name, sizeof(name))) {
        if (name[0] && os_mkdir(name) == 0) {
            g_strcpy(s_status, "Created folder ");
            g_strcat(s_status, name);
            load_directory();
            draw_desktop_all();
        } else {
            geos_dlg_alert("New Folder", "Could not create folder.", name);
        }
    }
}

static void do_disk_info(void) {
    char l1[64], l2[64], n1[16], n2[16];
    if (s_drive_count == 0) return;
    g_strcpy(l1, "Volume: ");
    g_strcat(l1, s_drives[0].name);
    g_strcat(l1, ": (");
    g_strcat(l1, (s_drives[0].fat_type == FAT_TYPE_FAT12) ? "FAT12)" : "FAT16)");
    g_u16_to_str(s_drives[0].free_clusters, n1);
    g_u16_to_str(s_drives[0].total_clusters, n2);
    g_strcpy(l2, "Clusters free: ");
    g_strcat(l2, n1);
    g_strcat(l2, " / ");
    g_strcat(l2, n2);
    geos_dlg_alert("Disk Info", l1, l2);
}

static int dispatch_command(uint16_t cmd) {
    switch (cmd) {
    case CMD_ABOUT:
        geos_dlg_alert("About hobbyOS GEOS",
                       "8-bit GEOS-inspired Desktop for hobbyOS",
                       "640x200 1-bit | VLIR | Scrap | EMS DA Swap");
        break;
    case CMD_DA_NOTEPAD:
        geos_da_notepad(0);
        load_directory();
        draw_desktop_all();
        break;
    case CMD_DA_CALC:
        geos_da_calculator();
        break;
    case CMD_DA_SYSINFO:
        geos_da_sysinfo();
        break;
    case CMD_QUIT:
        if (geos_dlg_confirm("Quit GEOS", "Return to hobbyOS command shell?", 0)) {
            return 1;
        }
        break;
    case CMD_FILE_OPEN:   open_selected(); break;
    case CMD_FILE_INFO:   show_file_info(); break;
    case CMD_FILE_COPY:   do_copy_selected(); break;
    case CMD_FILE_RENAME: do_rename_selected(); break;
    case CMD_FILE_DELETE: do_delete_selected(); break;
    case CMD_FILE_MKDIR:  do_mkdir(); break;
    case CMD_VIEW_ICON:
        s_view_mode = 0; s_page = 0;
        draw_desktop_all();
        break;
    case CMD_VIEW_NAME:
        s_view_mode = 1; s_page = 0;
        draw_desktop_all();
        break;
    case CMD_VIEW_REFRESH:
        load_directory();
        draw_desktop_all();
        break;
    case CMD_DISK_RESCAN:
        load_drives();
        load_directory();
        g_strcpy(s_status, "Drives rescanned.");
        draw_desktop_all();
        break;
    case CMD_DISK_INFO:
        do_disk_info();
        break;
    case CMD_SCRAP_VIEW:
        {
            char spath[56];
            geos_scrap_get_dir(spath, sizeof(spath));
            g_strcat(spath, "/TEXT.SCR");
            if (os_file_size(spath) > 0) {
                geos_da_view_text(spath);
            } else {
                geos_dlg_alert("Text Scrap", "TEXT.SCR is currently empty.", 0);
            }
        }
        break;
    case CMD_SCRAP_CLEAR:
        geos_scrap_write_text("", 0);
        g_strcpy(s_status, "Cleared TEXT.SCR.");
        draw_desktop_all();
        break;
    }
    return 0;
}

/* =========================================================================
 * Automated Headless Self-Test (/t or /test)
 * ========================================================================= */
static int run_self_test(uint8_t force_cga) {
    static const char *tpath = "SYS:/GEOS/TEST.VLR";
    static char rbuf[64];
    static uint8_t pbits[8] = { 0xAA, 0x55, 0xAA, 0x55, 0xFF, 0x00, 0xF0, 0x0F };
    static uint8_t pcheck[8];
    uint16_t pw = 0, ph = 0;
    geos_swap_t sw;
    int rc;

    os_puts("GEOS: Running Phase 1 self-test...\n");

    rc = geos_gfx_init(force_cga);
    if (rc != 0) {
        os_puts("GEOS TEST FAIL: graphics init\n");
        return 1;
    }

    geos_menu_layout(s_menus, 5);
    load_drives();
    load_directory();
    g_strcpy(s_status, "GEOS Phase 1 Self-Test");
    draw_desktop_all();
    geos_cursor_show();
    geos_cursor_move(100, 50);
    geos_cursor_hide();

    /* 1. VLIR create + write 2 records + read back */
    os_mkdir("SYS:/GEOS");
    if (vlir_create(tpath, VLIR_TYPE_NOTE, "Test", "Self-Test VLIR", 0) != 0) {
        geos_gfx_shutdown();
        os_puts("GEOS TEST FAIL: vlir_create\n");
        return 1;
    }
    if (vlir_write_record(tpath, 0, (const void __far *)"PageZero", 8) != 0 ||
        vlir_write_record(tpath, 5, (const void __far *)"PageFive123", 11) != 0) {
        geos_gfx_shutdown();
        os_puts("GEOS TEST FAIL: vlir_write_record\n");
        return 1;
    }
    g_memset(rbuf, 0, sizeof(rbuf));
    if (vlir_read_record(tpath, 5, (void __far *)rbuf, sizeof(rbuf) - 1) != 11 ||
        g_strcmp(rbuf, "PageFive123") != 0) {
        geos_gfx_shutdown();
        os_puts("GEOS TEST FAIL: vlir_read_record\n");
        return 1;
    }
    os_file_delete(tpath);

    /* 2. Scrap TEXT.SCR & PHOTO.SCR round-trip */
    if (geos_scrap_write_text("Hello GEOS Scrap!", 17) != 0) {
        geos_gfx_shutdown();
        os_puts("GEOS TEST FAIL: scrap_write_text\n");
        return 1;
    }
    g_memset(rbuf, 0, sizeof(rbuf));
    if (geos_scrap_read_text(rbuf, sizeof(rbuf)) != 17 ||
        g_strcmp(rbuf, "Hello GEOS Scrap!") != 0) {
        geos_gfx_shutdown();
        os_puts("GEOS TEST FAIL: scrap_read_text\n");
        return 1;
    }
    if (geos_scrap_write_photo(16, 4, (const uint8_t __far *)pbits, 8) != 0 ||
        geos_scrap_read_photo(&pw, &ph, (uint8_t __far *)pcheck, 8) != 8 ||
        pw != 16 || ph != 4 || pcheck[0] != 0xAA || pcheck[7] != 0x0F) {
        geos_gfx_shutdown();
        os_puts("GEOS TEST FAIL: scrap_photo\n");
        return 1;
    }

    /* 3. Swap-on-Demand save + mutate + restore */
    if (geos_swap_save(&sw) != 0) {
        geos_gfx_shutdown();
        os_puts("GEOS TEST FAIL: swap_save\n");
        return 1;
    }
    geos_rect_fill(0, 0, 640, 200, PAT_BLACK);
    geos_swap_restore(&sw);

    geos_gfx_shutdown();
    os_puts("GEOS: ALL PHASE 1 TESTS PASSED! (Gfx/DirtyRect/VLIR/Scrap/Swap)\n");
    return 0;
}

/* =========================================================================
 * Main Entry Point (app_main)
 * ========================================================================= */
void app_main(void) {
    const char *args = os_get_args();
    uint8_t force_cga = 0;
    uint8_t self_test = 0;
    int rc;

    /* Parse CLI flags (/t, /test, /cga) */
    if (args) {
        const char *p = args;
        while (*p) {
            if ((*p == '/' || *p == '-') && (p[1] == 't' || p[1] == 'T')) {
                self_test = 1;
            } else if ((*p == '/' || *p == '-') && (p[1] == 'c' || p[1] == 'C')) {
                force_cga = 1;
            }
            p++;
        }
    }

    if (self_test) {
        os_exit((uint8_t)run_self_test(force_cga));
    }

    rc = geos_gfx_init(force_cga);
    if (rc == -2) {
        os_puts("GEOS requires CGA, EGA, or VGA graphics.\n");
        os_exit(1);
    } else if (rc != 0) {
        os_puts("GEOS: Out of conventional memory for framebuffer.\n");
        os_exit(1);
    }

    geos_menu_layout(s_menus, 5);
    load_drives();
    load_directory();
    g_strcpy(s_status, "hobbyOS GEOS deskTop ready.");
    draw_desktop_all();
    geos_cursor_show();

    while (1) {
        uint16_t key = 0;
        uint8_t click = 0, rclick = 0;

        geos_input_poll(&key, &click, &rclick);

        /* Mouse click dispatch */
        if (click || rclick) {
            int16_t mx = g_input.x, my = g_input.y;

            /* Top menu bar */
            if (click && my < GEOS_MENU_BAR_H) {
                uint8_t i;
                for (i = 0; i < 5; i++) {
                    if (mx >= s_menus[i].x && mx < s_menus[i].x + s_menus[i].w) {
                        uint16_t cmd = geos_menu_track(s_menus, 5, (int8_t)i);
                        if (cmd && dispatch_command(cmd)) goto quit_geos;
                        break;
                    }
                }
                continue;
            }

            /* Parent [..] button (left or right click) */
            if (pt_in(mx, my, NP_X + 4, NP_Y + 2, 20, 11)) {
                if (os_chdir("..") == 0) {
                    load_directory();
                    draw_desktop_all();
                }
                continue;
            }

            /* Dog-eared page flip corner */
            if (pt_in(mx, my, NP_X + 1, NP_Y + NP_H - NP_DOG_SZ - 1, NP_DOG_SZ, NP_DOG_SZ)) {
                uint16_t tp = total_pages();
                if (rclick) s_page = (s_page > 0) ? (uint16_t)(s_page - 1) : (uint16_t)(tp - 1);
                else        s_page = (uint16_t)((s_page + 1) % tp);
                draw_desktop_all();
                continue;
            }

            /* Drive Pad header pager [<] [>] */
            if (pt_in(mx, my, DRV_X, DRV_Y, DRV_W, 14)) {
                uint8_t dpages = (s_drive_count > 0) ?
                    (uint8_t)((s_drive_count + DRIVES_PER_PAGE - 1) / DRIVES_PER_PAGE) : 1;
                if (dpages > 1) {
                    if (mx < DRV_X + (DRV_W / 2)) {
                        s_drive_page = (s_drive_page > 0) ? (uint8_t)(s_drive_page - 1) : (uint8_t)(dpages - 1);
                    } else {
                        s_drive_page = (uint8_t)((s_drive_page + 1) % dpages);
                    }
                    draw_desktop_all();
                }
                continue;
            }

            /* Drive icons (left-click OR right-click switches drive) */
            if (pt_in(mx, my, DRV_X, DRV_Y + 14, DRV_W, DRV_H - 14)) {
                int8_t dhit = hit_drive_item(mx, my);
                if (dhit >= 0) {
                    char target[16];
                    g_strcpy(target, s_drives[dhit].name);
                    g_strcat(target, ":/");
                    if (os_chdir(target) == 0) {
                        load_directory();
                        g_strcpy(s_status, "Switched to ");
                        g_strcat(s_status, target);
                        draw_desktop_all();
                    } else {
                        geos_dlg_alert("Drive Error", "Cannot access volume:", target);
                    }
                }
                continue;
            }

            /* Trash Can */
            if (click && pt_in(mx, my, TRASH_X - 10, TRASH_Y - 2, 46, 36)) {
                do_delete_selected();
                continue;
            }

            /* Right-click on a Folder inside Notepad enters it directly */
            if (rclick && pt_in(mx, my, NP_X + 2, NP_Y + 15, NP_W - 4, NP_H - 16)) {
                int16_t rhit = hit_notepad_item(mx, my);
                if (rhit >= 0 && (s_files[rhit].attr & OS_ATTR_DIRECTORY)) {
                    if (os_chdir(s_files[rhit].name) == 0) {
                        load_directory();
                        g_strcpy(s_status, "Opened folder ");
                        g_strcat(s_status, s_cwd);
                        draw_desktop_all();
                    }
                }
                continue;
            }

            /* Left-click / Double-click / Drag-and-Drop inside Notepad window */
            if (click && pt_in(mx, my, NP_X + 2, NP_Y + 15, NP_W - 4, NP_H - 16)) {
                int16_t hit = hit_notepad_item(mx, my);

                if (hit >= 0) {
                    uint32_t now = geos_get_ticks();
                    if (hit == s_last_click_idx && (now - s_last_click_tick) <= 20) {
                        s_sel_idx = hit;
                        s_last_click_idx = -1;
                        open_selected();
                    } else {
                        int16_t press_x = mx, press_y = my;
                        uint8_t dragging = 0;
                        char drag_src_path[96];
                        char drag_src_cwd[80];
                        char drag_name[16];
                        uint8_t drag_is_dir = (s_files[hit].attr & OS_ATTR_DIRECTORY) ? 1 : 0;

                        build_full_path(s_files[hit].name, drag_src_path, sizeof(drag_src_path));
                        g_strncpy(drag_src_cwd, s_cwd, sizeof(drag_src_cwd));
                        g_strncpy(drag_name, s_files[hit].name, sizeof(drag_name));

                        update_selection_fast(hit);
                        s_last_click_idx = hit;
                        s_last_click_tick = geos_get_ticks();

                        /* Classic GEOS Drag-and-Drop with live Right-Click navigation! */
                        while (g_input.has_hw_mouse && (g_input.buttons & 1)) {
                            uint8_t drag_rc = 0;
                            int16_t dx, dy;
                            geos_input_poll(0, 0, &drag_rc);
                            dx = g_input.x - press_x; if (dx < 0) dx = -dx;
                            dy = g_input.y - press_y; if (dy < 0) dy = -dy;
                            if (!dragging && (dx > 6 || dy > 6) &&
                                g_strcmp(drag_name, "..") != 0) {
                                uint8_t iid = geos_icon_for_file(drag_name, s_files[hit].attr);
                                dragging = 1;
                                s_last_click_idx = -1;
                                geos_cursor_set_icon(geos_get_icon(iid));
                                g_strcpy(s_status, "Drag ");
                                g_strcat(s_status, drag_name);
                                g_strcat(s_status, " (R-Click: open drive/folder)");
                                geos_rect_fill(TRAY_X + 6, TRAY_Y + 4, TRAY_W - 110, 10, PAT_WHITE);
                                geos_draw_text_clip(TRAY_X + 8, TRAY_Y + 5, TRAY_W - 110, s_status, 0);
                                geos_flush();
                            }

                            /* Right-click while dragging navigates drives/folders/pages! */
                            if (dragging && drag_rc) {
                                int16_t rx = g_input.x, ry = g_input.y;
                                uint8_t navigated = 0;

                                /* Drive Pad pager */
                                if (pt_in(rx, ry, DRV_X, DRV_Y, DRV_W, 14)) {
                                    uint8_t dpages = (s_drive_count > 0) ?
                                        (uint8_t)((s_drive_count + DRIVES_PER_PAGE - 1) / DRIVES_PER_PAGE) : 1;
                                    if (dpages > 1) {
                                        if (rx < DRV_X + (DRV_W / 2))
                                            s_drive_page = (s_drive_page > 0) ? (uint8_t)(s_drive_page - 1) : (uint8_t)(dpages - 1);
                                        else
                                            s_drive_page = (uint8_t)((s_drive_page + 1) % dpages);
                                        navigated = 1;
                                    }
                                }
                                /* Drive icon -> switch drive while holding dragged file */
                                else if (pt_in(rx, ry, DRV_X, DRV_Y + 14, DRV_W, DRV_H - 14)) {
                                    int8_t dhit = hit_drive_item(rx, ry);
                                    if (dhit >= 0) {
                                        char target[16];
                                        g_strcpy(target, s_drives[dhit].name);
                                        g_strcat(target, ":/");
                                        if (os_chdir(target) == 0) {
                                            load_directory();
                                            navigated = 1;
                                        }
                                    }
                                }
                                /* Parent [..] button */
                                else if (pt_in(rx, ry, NP_X + 4, NP_Y + 2, 20, 11)) {
                                    if (os_chdir("..") == 0) {
                                        load_directory();
                                        navigated = 1;
                                    }
                                }
                                /* Dog-eared page corner */
                                else if (pt_in(rx, ry, NP_X + 1, NP_Y + NP_H - NP_DOG_SZ - 1, NP_DOG_SZ, NP_DOG_SZ)) {
                                    uint16_t tp = total_pages();
                                    s_page = (uint16_t)((s_page + 1) % tp);
                                    navigated = 1;
                                }
                                /* Folder icon inside Notepad -> enter subfolder */
                                else if (pt_in(rx, ry, NP_X + 2, NP_Y + 15, NP_W - 4, NP_H - 16)) {
                                    int16_t fhit = hit_notepad_item(rx, ry);
                                    if (fhit >= 0 && (s_files[fhit].attr & OS_ATTR_DIRECTORY)) {
                                        if (os_chdir(s_files[fhit].name) == 0) {
                                            load_directory();
                                            navigated = 1;
                                        }
                                    }
                                }

                                if (navigated) {
                                    g_strcpy(s_status, "Drag ");
                                    g_strcat(s_status, drag_name);
                                    g_strcat(s_status, " -> ");
                                    g_strcat(s_status, s_cwd);
                                    geos_cursor_hide();
                                    draw_desktop_all();
                                    geos_cursor_show();
                                }
                            }
                        }

                        if (dragging) {
                            int16_t drop_x = g_input.x, drop_y = g_input.y;
                            uint8_t handled = 0;
                            geos_cursor_set_icon(0);

                            /* 1. Dropped on Trash Can -> confirm & delete source */
                            if (pt_in(drop_x, drop_y, TRASH_X - 10, TRASH_Y - 2, 46, 36)) {
                                handled = 1;
                                if (geos_dlg_confirm("Delete", "Move to Trash & delete permanently?", drag_src_path)) {
                                    int drc = drag_is_dir ? os_rmdir(drag_src_path) : os_file_delete(drag_src_path);
                                    if (drc == 0) {
                                        g_strcpy(s_status, "Deleted ");
                                        g_strcat(s_status, drag_name);
                                        load_directory();
                                        draw_desktop_all();
                                    } else {
                                        geos_dlg_alert("Delete Failed", "Could not delete item:", drag_src_path);
                                    }
                                }
                            }
                            /* 2. Dropped on a Drive in Drive Pad -> copy to <DRV>:/<NAME> */
                            else if (pt_in(drop_x, drop_y, DRV_X, DRV_Y + 14, DRV_W, DRV_H - 14)) {
                                int8_t dhit = hit_drive_item(drop_x, drop_y);
                                if (dhit >= 0) {
                                    handled = 1;
                                    if (drag_is_dir) {
                                        geos_dlg_alert("Drag Copy", "Cannot copy a folder directly.", 0);
                                    } else {
                                        char dst[96];
                                        g_strcpy(dst, s_drives[dhit].name);
                                        g_strcat(dst, ":/");
                                        g_strcat(dst, drag_name);
                                        if (os_file_copy(drag_src_path, (const char __far *)dst, 0) == 0) {
                                            g_strcpy(s_status, "Copied to ");
                                            g_strcat(s_status, dst);
                                            load_directory();
                                            draw_desktop_all();
                                        } else {
                                            geos_dlg_alert("Copy Failed", "Could not copy file to:", dst);
                                        }
                                    }
                                }
                            }
                            /* 3. Dropped inside Notepad -> Folder icon OR current navigated dir */
                            else if (pt_in(drop_x, drop_y, NP_X + 2, NP_Y + 15, NP_W - 4, NP_H - 16)) {
                                int16_t thit = hit_notepad_item(drop_x, drop_y);
                                if (thit >= 0 && (s_files[thit].attr & OS_ATTR_DIRECTORY) &&
                                    g_strcmp(s_files[thit].name, "..") != 0) {
                                    handled = 1;
                                    if (drag_is_dir) {
                                        geos_dlg_alert("Drag Copy", "Cannot copy a folder directly.", 0);
                                    } else {
                                        char dst[96];
                                        build_full_path(s_files[thit].name, dst, sizeof(dst));
                                        g_strcat(dst, "/");
                                        g_strcat(dst, drag_name);
                                        if (os_file_copy(drag_src_path, (const char __far *)dst, 0) == 0) {
                                            g_strcpy(s_status, "Copied into ");
                                            g_strcat(s_status, dst);
                                            load_directory();
                                            draw_desktop_all();
                                        } else {
                                            geos_dlg_alert("Copy Failed", "Could not copy file to:", dst);
                                        }
                                    }
                                } else if (g_stricmp(s_cwd, drag_src_cwd) != 0) {
                                    /* Dropped directly into a different navigated directory! */
                                    handled = 1;
                                    if (drag_is_dir) {
                                        geos_dlg_alert("Drag Copy", "Cannot copy a folder directly.", 0);
                                    } else {
                                        char dst[96];
                                        build_full_path(drag_name, dst, sizeof(dst));
                                        if (os_file_copy(drag_src_path, (const char __far *)dst, 0) == 0) {
                                            g_strcpy(s_status, "Copied to ");
                                            g_strcat(s_status, dst);
                                            load_directory();
                                            draw_desktop_all();
                                        } else {
                                            geos_dlg_alert("Copy Failed", "Could not copy file to:", dst);
                                        }
                                    }
                                }
                            }

                            if (!handled) {
                                g_strcpy(s_status, "Ready.");
                                geos_rect_fill(TRAY_X + 6, TRAY_Y + 4, TRAY_W - 110, 10, PAT_WHITE);
                                geos_draw_text_clip(TRAY_X + 8, TRAY_Y + 5, TRAY_W - 110, s_status, 0);
                                geos_flush();
                            }
                        }
                    }
                } else {
                    s_last_click_idx = -1;
                }
                continue;
            }
        }

        /* Keyboard navigation & shortcuts */
        if (key) {
            uint16_t ipp = items_per_page();
            uint16_t tp = total_pages();

            if (key == KEY_ESC || key == 'q' || key == 'Q') {
                if (dispatch_command(CMD_QUIT)) break;
            } else if (key == KEY_F10 || key == 'm' || key == 'M') {
                uint16_t cmd = geos_menu_track(s_menus, 5, 0);
                if (cmd && dispatch_command(cmd)) break;
            } else if (key == KEY_F1) {
                dispatch_command(CMD_DA_NOTEPAD);
            } else if (key == KEY_F2) {
                dispatch_command(CMD_DA_CALC);
            } else if (key == KEY_F3) {
                dispatch_command(CMD_DA_SYSINFO);
            } else if (key == KEY_ENTER) {
                open_selected();
            } else if (key == KEY_BACKSPACE) {
                if (os_chdir("..") == 0) {
                    load_directory();
                    draw_desktop_all();
                }
            } else if (key == KEY_DEL) {
                do_delete_selected();
            } else if (key == KEY_PGDN) {
                s_page = (uint16_t)((s_page + 1) % tp);
                s_sel_idx = (int16_t)(s_page * ipp);
                if (s_sel_idx >= (int16_t)s_file_count) s_sel_idx = (int16_t)s_file_count - 1;
                draw_desktop_all();
            } else if (key == KEY_PGUP) {
                s_page = (s_page > 0) ? (uint16_t)(s_page - 1) : (uint16_t)(tp - 1);
                s_sel_idx = (int16_t)(s_page * ipp);
                draw_desktop_all();
            } else if (key == KEY_RIGHT || key == KEY_DOWN) {
                if (s_file_count > 0) {
                    int16_t step = (key == KEY_DOWN && s_view_mode == 0) ? 4 : 1;
                    s_sel_idx += step;
                    if (s_sel_idx >= (int16_t)s_file_count) s_sel_idx = 0;
                    s_page = (uint16_t)(s_sel_idx / ipp);
                    draw_desktop_all();
                }
            } else if (key == KEY_LEFT || key == KEY_UP) {
                if (s_file_count > 0) {
                    int16_t step = (key == KEY_UP && s_view_mode == 0) ? 4 : 1;
                    s_sel_idx -= step;
                    if (s_sel_idx < 0) s_sel_idx = (int16_t)s_file_count - 1;
                    s_page = (uint16_t)(s_sel_idx / ipp);
                    draw_desktop_all();
                }
            }
        }
    }

quit_geos:
    geos_cursor_hide();
    geos_gfx_shutdown();
    os_exit(0);
}
