/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * hobbyOS Resident GEOS Kernal (/BIN/GEOS.EXE) — Phase 2B:
 * - INT 0x60 resident geos_api_t with stack-switching 8086 thunks
 * - Built-in MZ loader for native .GEO apps inside a fixed 64 KB App Slot
 * - Cooperative Task Switcher (up to 4 concurrent .GEO tasks) swapping live
 *   RAM + 16 KB screen to Lo-tech EMS -> XMS 2.0 (286+) -> Disk swap file
 * - Zero video-mode flicker between .GEO apps + global [Tasks: N] / F9 UI
 */

#include "geos_api.h"

/* Marshaling scratch buffers + 4 KB API stack in GEOS.EXE DGROUP */
static uint8_t       s_api_stack[4096];
static char          s_str1[128];
static char          s_str2[128];
static char          s_str3[128];
static uint8_t       s_icon_copy[GEOS_ICON_BYTES];
static uint8_t       s_drag_icon_copy[GEOS_ICON_BYTES];
static uint8_t       s_bmp_copy[256];

/* Marshaled menu tables for cross-segment DoMenu */
static geos_menu_t      s_m_hdrs[GEOS_MAX_MENUS];
static geos_menu_item_t s_m_items[GEOS_MAX_MENUS][GEOS_MAX_MENU_ITEMS];
static char             s_m_titles[GEOS_MAX_MENUS][20];
static char             s_m_labels[GEOS_MAX_MENUS][GEOS_MAX_MENU_ITEMS][28];

/* Resident desktop session & handoff state */
static geos_session_t s_session;
static char           s_next_path[96];
static char           s_next_args[160];
static uint8_t        s_quit_requested = 0;

/* =========================================================================
 * Cooperative Task Switcher State (Fixed 64 KB App Slot + 4 Task Slots)
 * ========================================================================= */
#define GEOS_MAX_TASKS    4
#define GEOS_SLOT_PARAS   4096  /* 64 KB fixed-segment slot for active .GEO app */
#define TASK_BADGE_X      572

typedef struct {
    uint8_t         active;
    char            name[16];
    char            path[80];
    uint16_t        used_paras;
    geos_task_ctx_t ctx;
    uint8_t         swap_mode;     /* 0=resident, 1=EMS, 2=XMS, 3=Disk */
    uint8_t         ems_count;     /* up to 5 pages (<=4 mem + 1 fb) */
    int16_t         ems_pages[5];
    uint16_t        xms_handle;
} geos_task_t;

static uint16_t    s_slot_seg = 0;
static geos_task_t s_tasks[GEOS_MAX_TASKS];
static int8_t      s_cur_task = -1;
static uint8_t     s_in_task  = 0;
static uint8_t     s_in_da    = 0;

/* Auto-discovered Desk Accessories in <geos_root>/DA/*.DA */
#define GEOS_MAX_DAS  6
#define CMD_DA_BASE   0xFF00U
static uint8_t s_da_count = 0;
static char    s_da_names[GEOS_MAX_DAS][18];
static char    s_da_paths[GEOS_MAX_DAS][64];
static char    s_geos_root[40] = "SYS:/GEOS";

static void build_geos_path(const char *sub, char *out, uint16_t max_len) {
    g_strncpy(out, s_geos_root, max_len);
    if (sub && sub[0]) {
        if (sub[0] != '/') g_strcat(out, "/");
        g_strcat(out, sub);
    }
}

/* Auto-detect GEOS root from override, current directory/volume, or SYS:/GEOS fallback */
static void detect_geos_root(const char *opt_root) {
    char cwd[80], probe[96], vol[16];
    uint16_t i;

    if (opt_root && opt_root[0]) {
        uint16_t n = g_strlen(opt_root);
        g_strncpy(s_geos_root, opt_root, sizeof(s_geos_root));
        while (n > 1 && s_geos_root[n - 1] == '/') s_geos_root[--n] = '\0';
        geos_scrap_set_root(s_geos_root);
        return;
    }

    cwd[0] = '\0';
    if (os_getcwd(cwd, sizeof(cwd)) == 0 && cwd[0]) {
        /* 1. Check if already inside a GEOS directory (<cwd>/DESKTOP.GEO) */
        uint16_t clen = g_strlen(cwd);
        while (clen > 1 && cwd[clen - 1] == '/') cwd[--clen] = '\0';
        g_strncpy(probe, cwd, sizeof(probe));
        g_strcat(probe, "/DESKTOP.GEO");
        if (os_file_size(probe) > 0) {
            g_strncpy(s_geos_root, cwd, sizeof(s_geos_root));
            geos_scrap_set_root(s_geos_root);
            return;
        }
        /* 2. Check <current_volume>/GEOS/DESKTOP.GEO */
        for (i = 0; cwd[i] && cwd[i] != ':' && i + 2 < sizeof(vol); i++) {
            vol[i] = cwd[i];
        }
        if (cwd[i] == ':') {
            vol[i] = ':'; vol[i + 1] = '\0';
            g_strcpy(probe, vol);
            g_strcat(probe, "/GEOS/DESKTOP.GEO");
            if (os_file_size(probe) > 0) {
                g_strcpy(s_geos_root, vol);
                g_strcat(s_geos_root, "/GEOS");
                geos_scrap_set_root(s_geos_root);
                return;
            }
        }
    }

    /* 3. Fallback to boot volume SYS:/GEOS */
    g_strcpy(s_geos_root, "SYS:/GEOS");
    geos_scrap_set_root(s_geos_root);
}

static int ends_with_da(const char *p) {
    uint16_t n = g_strlen(p);
    if (n < 3) return 0;
    return (p[n - 3] == '.' &&
            (p[n - 2] == 'd' || p[n - 2] == 'D') &&
            (p[n - 1] == 'a' || p[n - 1] == 'A'));
}

static void format_da_label(const char *fname, char *out) {
    uint16_t n = 0;
    if (g_stricmp(fname, "NOTEPAD.DA") == 0) { g_strcpy(out, "Note Pad"); return; }
    if (g_stricmp(fname, "CALC.DA") == 0)    { g_strcpy(out, "Calculator"); return; }
    if (g_stricmp(fname, "SYSINFO.DA") == 0) { g_strcpy(out, "System Info"); return; }
    if (g_stricmp(fname, "MUSIC.DA") == 0)   { g_strcpy(out, "Music Player"); return; }
    while (fname[n] && fname[n] != '.' && n < 15) {
        char c = fname[n];
        if (n == 0) {
            if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        } else {
            if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        }
        out[n++] = c;
    }
    out[n] = '\0';
}

static void scan_da_dir(void) {
    char old_cwd[80], da_dir[56];
    os_dir_entry_t ent;
    uint16_t idx = 0;
    s_da_count = 0;
    old_cwd[0] = '\0';
    os_getcwd(old_cwd, sizeof(old_cwd));
    build_geos_path("DA", da_dir, sizeof(da_dir));
    if (os_chdir(da_dir) != 0) return;
    while (s_da_count < GEOS_MAX_DAS && os_dir_entry(idx, &ent) == 0) {
        idx++;
        if (ent.attr & OS_ATTR_DIRECTORY) continue;
        if (!ends_with_da(ent.name)) continue;
        format_da_label(ent.name, s_da_names[s_da_count]);
        g_strncpy(s_da_paths[s_da_count], da_dir, sizeof(s_da_paths[0]));
        g_strcat(s_da_paths[s_da_count], "/");
        g_strcat(s_da_paths[s_da_count], ent.name);
        s_da_count++;
    }
    if (old_cwd[0]) os_chdir(old_cwd);
}

/* Standard MS-DOS MZ Header */
#pragma pack(push, 1)
typedef struct {
    uint16_t e_magic;
    uint16_t e_cblp;
    uint16_t e_cp;
    uint16_t e_crlc;
    uint16_t e_cparhdr;
    uint16_t e_minalloc;
    uint16_t e_maxalloc;
    uint16_t e_ss;
    uint16_t e_sp;
    uint16_t e_csum;
    uint16_t e_ip;
    uint16_t e_cs;
    uint16_t e_lfarlc;
    uint16_t e_ovno;
} mz_hdr_t;
#pragma pack(pop)

static uint8_t count_active_tasks(void) {
    uint8_t i, n = 0;
    for (i = 0; i < GEOS_MAX_TASKS; i++) {
        if (s_tasks[i].active) n++;
    }
    return n;
}

static void extract_task_name(const char *path, char *out) {
    const char *base = path;
    const char *p = path;
    uint16_t n = 0;
    while (*p) {
        if (*p == '/' || *p == ':') base = p + 1;
        p++;
    }
    while (*base && *base != '.' && n < 12) {
        out[n++] = *base++;
    }
    out[n] = '\0';
}

static void draw_tasks_badge(void) {
    char label[16], num[8];
    uint8_t cnt = count_active_tasks();
    if (cnt == 0) cnt = 1;
    g_u16_to_str(cnt, num);
    geos_rect_fill(TASK_BADGE_X - 2, 0, GEOS_W - (TASK_BADGE_X - 2), GEOS_MENU_BAR_H, PAT_GRAY50);
    geos_rect_fill(TASK_BADGE_X, 1, 66, GEOS_MENU_BAR_H - 2, PAT_WHITE);
    geos_rect_frame(TASK_BADGE_X, 1, 66, GEOS_MENU_BAR_H - 2, 0);
    if (g_input.emu_mouse) {
        /* Show crisp inverted [M] badge inside top-right box when Ctrl+M mouse emu is active */
        geos_rect_fill(TASK_BADGE_X + 2, 2, 13, GEOS_MENU_BAR_H - 4, PAT_BLACK);
        geos_draw_text(TASK_BADGE_X + 4, 3, "M", 1);
        g_strcpy(label, "Tsk:");
        g_strcat(label, num);
        geos_draw_text(TASK_BADGE_X + 18, 3, label, 0);
    } else {
        g_strcpy(label, "Tasks:");
        g_strcat(label, num);
        geos_draw_text(TASK_BADGE_X + 6, 3, label, 0);
    }
}

/* =========================================================================
 * Task Swap-Out / Swap-In (EMS -> XMS -> Disk)
 * ========================================================================= */
static void task_swap_free(geos_task_t *t, uint8_t idx) {
    if (t->swap_mode == 1) {
        uint8_t i;
        for (i = 0; i < t->ems_count; i++) {
            if (t->ems_pages[i] >= 0) {
                os_ems_free((uint16_t)t->ems_pages[i]);
                t->ems_pages[i] = -1;
            }
        }
        t->ems_count = 0;
    } else if (t->swap_mode == 2 && t->xms_handle != 0) {
        os_xms_free(t->xms_handle);
        t->xms_handle = 0;
    } else if (t->swap_mode == 3) {
        char sp[56], n[4];
        geos_scrap_get_dir(sp, sizeof(sp));
        g_strcat(sp, "/SWAPT");
        g_u16_to_str(idx, n);
        g_strcat(sp, n);
        g_strcat(sp, ".TMP");
        os_file_delete(sp);
    }
    t->swap_mode = 0;
}

static int task_swap_out(uint8_t idx) {
    geos_task_t *t = &s_tasks[idx];
    uint16_t mem_pages = (uint16_t)((t->used_paras + 1023) >> 10); /* 16 KB = 1024 paras */
    uint16_t need_pages = mem_pages + 1; /* +1 for 16 KB framebuffer */

    task_swap_free(t, idx);
    if (mem_pages == 0) mem_pages = 1;
    if (need_pages > 5) return -1;

    /* Tier 1: Lo-tech EMS (instant!) */
    if (os_ems_avail() >= need_pages) {
        uint8_t i;
        uint8_t ok = 1;
        for (i = 0; i < need_pages; i++) {
            int pg = os_ems_alloc();
            if (pg < 0) { ok = 0; break; }
            t->ems_pages[i] = (int16_t)pg;
            t->ems_count = (uint8_t)(i + 1);
        }
        if (ok) {
            uint16_t rem_paras = t->used_paras;
            uint16_t cur_seg = s_slot_seg;
            for (i = 0; i < mem_pages; i++) {
                uint16_t fseg = os_ems_map(0, (uint16_t)t->ems_pages[i]);
                uint16_t chunk_p = (rem_paras > 1024) ? 1024 : rem_paras;
                g_fmemcpy(MK_FP(fseg, 0), MK_FP(cur_seg, 0), (uint16_t)(chunk_p << 4));
                cur_seg += chunk_p;
                rem_paras -= chunk_p;
            }
            {
                uint16_t fseg = os_ems_map(0, (uint16_t)t->ems_pages[mem_pages]);
                g_fmemcpy(MK_FP(fseg, 0), geos_fb_ptr(), GEOS_FB_BYTES);
            }
            t->swap_mode = 1;
            return 0;
        }
        t->swap_mode = 1;
        task_swap_free(t, idx);
    }

    /* Tier 2: XMS 2.0 Extended Memory (286+) */
    {
        uint16_t mem_kb = (uint16_t)((t->used_paras + 63) >> 6);
        uint16_t tot_kb = mem_kb + 16;
        if (os_xms_avail() >= tot_kb) {
            uint16_t xh = os_xms_alloc(tot_kb);
            if (xh != 0) {
                uint16_t rem_paras = t->used_paras;
                uint16_t cur_seg = s_slot_seg;
                uint32_t xoff = 0;
                uint8_t ok = 1;
                while (rem_paras > 0) {
                    os_xms_move_t req;
                    uint16_t cp = (rem_paras > 1024) ? 1024 : rem_paras;
                    req.length      = (uint32_t)cp << 4;
                    req.src_handle  = 0;
                    req.src_offset  = (uint32_t)MK_FP(cur_seg, 0);
                    req.dest_handle = xh;
                    req.dest_offset = xoff;
                    if (os_xms_move((const os_xms_move_t __far *)&req) != 0) { ok = 0; break; }
                    cur_seg += cp;
                    rem_paras -= cp;
                    xoff += req.length;
                }
                if (ok) {
                    os_xms_move_t req;
                    req.length      = GEOS_FB_BYTES;
                    req.src_handle  = 0;
                    req.src_offset  = (uint32_t)geos_fb_ptr();
                    req.dest_handle = xh;
                    req.dest_offset = (uint32_t)mem_kb << 10;
                    if (os_xms_move((const os_xms_move_t __far *)&req) == 0) {
                        t->xms_handle = xh;
                        t->swap_mode = 2;
                        return 0;
                    }
                }
                os_xms_free(xh);
            }
        }
    }

    /* Tier 3: Disk Swap File in Scrap dir (RAM:/SCRAP or SYS:/GEOS/SCRAP) */
    {
        char sp[56], n[4];
        uint16_t rem_paras = t->used_paras;
        uint16_t cur_seg = s_slot_seg;
        uint8_t first = 1;

        geos_scrap_get_dir(sp, sizeof(sp));
        g_strcat(sp, "/SWAPT");
        g_u16_to_str(idx, n);
        g_strcat(sp, n);
        g_strcat(sp, ".TMP");

        while (rem_paras > 0) {
            uint16_t cp = (rem_paras > 512) ? 512 : rem_paras; /* 8 KB chunks */
            uint16_t bytes = (uint16_t)(cp << 4);
            uint16_t wr = first ? os_file_write(sp, MK_FP(cur_seg, 0), bytes)
                                : os_file_append(sp, MK_FP(cur_seg, 0), bytes);
            if (wr != bytes) { os_file_delete(sp); return -1; }
            first = 0;
            cur_seg += cp;
            rem_paras -= cp;
        }
        if (os_file_append(sp, geos_fb_ptr(), GEOS_FB_BYTES) != GEOS_FB_BYTES) {
            os_file_delete(sp);
            return -1;
        }
        t->swap_mode = 3;
        return 0;
    }
}

static int task_swap_in(uint8_t idx) {
    geos_task_t *t = &s_tasks[idx];

    if (t->swap_mode == 1) {
        uint16_t mem_pages = (uint16_t)((t->used_paras + 1023) >> 10);
        uint16_t rem_paras = t->used_paras;
        uint16_t cur_seg = s_slot_seg;
        uint8_t i;
        for (i = 0; i < mem_pages; i++) {
            uint16_t fseg = os_ems_map(0, (uint16_t)t->ems_pages[i]);
            uint16_t cp = (rem_paras > 1024) ? 1024 : rem_paras;
            g_fmemcpy(MK_FP(cur_seg, 0), MK_FP(fseg, 0), (uint16_t)(cp << 4));
            cur_seg += cp;
            rem_paras -= cp;
        }
        {
            uint16_t fseg = os_ems_map(0, (uint16_t)t->ems_pages[mem_pages]);
            g_fmemcpy(geos_fb_ptr(), MK_FP(fseg, 0), GEOS_FB_BYTES);
        }
        task_swap_free(t, idx);
    } else if (t->swap_mode == 2 && t->xms_handle != 0) {
        uint16_t mem_kb = (uint16_t)((t->used_paras + 63) >> 6);
        uint16_t rem_paras = t->used_paras;
        uint16_t cur_seg = s_slot_seg;
        uint32_t xoff = 0;
        os_xms_move_t req;
        while (rem_paras > 0) {
            uint16_t cp = (rem_paras > 1024) ? 1024 : rem_paras;
            req.length      = (uint32_t)cp << 4;
            req.src_handle  = t->xms_handle;
            req.src_offset  = xoff;
            req.dest_handle = 0;
            req.dest_offset = (uint32_t)MK_FP(cur_seg, 0);
            os_xms_move((const os_xms_move_t __far *)&req);
            cur_seg += cp;
            rem_paras -= cp;
            xoff += req.length;
        }
        req.length      = GEOS_FB_BYTES;
        req.src_handle  = t->xms_handle;
        req.src_offset  = (uint32_t)mem_kb << 10;
        req.dest_handle = 0;
        req.dest_offset = (uint32_t)geos_fb_ptr();
        os_xms_move((const os_xms_move_t __far *)&req);
        task_swap_free(t, idx);
    } else if (t->swap_mode == 3) {
        char sp[56], n[4];
        uint16_t rem_paras = t->used_paras;
        uint16_t cur_seg = s_slot_seg;
        uint32_t foff = 0;
        geos_scrap_get_dir(sp, sizeof(sp));
        g_strcat(sp, "/SWAPT");
        g_u16_to_str(idx, n);
        g_strcat(sp, n);
        g_strcat(sp, ".TMP");
        while (rem_paras > 0) {
            uint16_t cp = (rem_paras > 512) ? 512 : rem_paras;
            uint16_t bytes = (uint16_t)(cp << 4);
            os_file_read_offset(sp, MK_FP(cur_seg, 0), bytes, foff);
            cur_seg += cp;
            rem_paras -= cp;
            foff += bytes;
        }
        os_file_read_offset(sp, geos_fb_ptr(), GEOS_FB_BYTES, foff);
        task_swap_free(t, idx);
    }

    draw_tasks_badge();
    geos_bg_capture_all();
    geos_dirty_all();
    geos_flush();
    geos_cursor_show();
    return 0;
}

/* =========================================================================
 * Built-In .GEO MZ Loader (loads directly into fixed s_slot_seg!)
 * ========================================================================= */
static int slot_load_mz_ctx(const char *path, const char *args,
                            geos_task_ctx_t *out_ctx, uint16_t *out_paras) {
    mz_hdr_t hdr;
    uint32_t fbytes, hbytes, ibytes, foff;
    uint16_t psp_seg, load_seg, used_paras, i;
    uint8_t __far *psp;
    uint16_t alen;

    if (os_file_read_offset(path, (void __far *)&hdr, sizeof(hdr), 0) != sizeof(hdr)) {
        return -1;
    }
    if (hdr.e_magic != 0x5A4D && hdr.e_magic != 0x4D5A) {
        return -2;
    }

    hbytes = (uint32_t)hdr.e_cparhdr << 4;
    if (hdr.e_cblp == 0) fbytes = (uint32_t)hdr.e_cp << 9;
    else                 fbytes = ((uint32_t)(hdr.e_cp - 1) << 9) + hdr.e_cblp;
    if (fbytes <= hbytes) return -3;
    ibytes = fbytes - hbytes;

    used_paras = (uint16_t)(16 + hdr.e_ss + ((hdr.e_sp + 15) >> 4));
    if (used_paras > GEOS_SLOT_PARAS) return -4;

    /* Zero slot memory (clean BSS + PSP) */
    {
        uint16_t rem = used_paras;
        uint16_t seg = s_slot_seg;
        while (rem > 0) {
            uint16_t cp = (rem > 1024) ? 1024 : rem;
            g_fmemset(MK_FP(seg, 0), 0, (uint16_t)(cp << 4));
            seg += cp;
            rem -= cp;
        }
    }

    psp_seg = s_slot_seg;
    load_seg = psp_seg + 16;

    /* Build PSP command tail at psp_seg:0x0080 */
    psp = (uint8_t __far *)MK_FP(psp_seg, 0);
    alen = args ? g_strlen(args) : 0;
    if (alen > 126) alen = 126;
    psp[0x80] = (uint8_t)alen;
    for (i = 0; i < alen; i++) psp[0x81 + i] = (uint8_t)args[i];
    psp[0x81 + alen] = 0x0D;

    /* Stream MZ load image into load_seg:0000 in 4 KB chunks */
    foff = hbytes;
    {
        uint32_t rem = ibytes;
        uint16_t cseg = load_seg;
        while (rem > 0) {
            uint16_t chunk = (rem > 4096UL) ? 4096 : (uint16_t)rem;
            if (os_file_read_offset(path, MK_FP(cseg, 0), chunk, foff) != chunk) {
                return -5;
            }
            foff += chunk;
            rem -= chunk;
            cseg += (uint16_t)(chunk >> 4);
        }
    }

    /* Apply MZ relocations */
    for (i = 0; i < hdr.e_crlc; i++) {
        uint16_t rel[2];
        uint16_t __far *patch;
        if (os_file_read_offset(path, (void __far *)rel, 4,
                                (uint32_t)hdr.e_lfarlc + ((uint32_t)i << 2)) != 4) {
            return -6;
        }
        patch = (uint16_t __far *)MK_FP(load_seg + rel[1], rel[0]);
        *patch += load_seg;
    }

    out_ctx->cs         = load_seg + hdr.e_cs;
    out_ctx->ip         = hdr.e_ip;
    out_ctx->ss         = load_seg + hdr.e_ss;
    out_ctx->sp         = hdr.e_sp;
    out_ctx->es         = psp_seg;
    out_ctx->is_resumed = 0;
    if (out_paras) *out_paras = used_paras;
    return 0;
}

static int task_load_mz(uint8_t idx, const char *path, const char *args) {
    geos_task_ctx_t ctx;
    uint16_t used_paras = 0;
    int rc = slot_load_mz_ctx(path, args, &ctx, &used_paras);
    if (rc != 0) return rc;
    g_memset(&s_tasks[idx], 0, sizeof(s_tasks[idx]));
    s_tasks[idx].active     = 1;
    s_tasks[idx].used_paras = used_paras;
    g_strncpy(s_tasks[idx].path, path, sizeof(s_tasks[idx].path));
    extract_task_name(path, s_tasks[idx].name);
    s_tasks[idx].ctx        = ctx;
    return 0;
}

/* =========================================================================
 * Interactive Task Switcher Popup Dialog (F9 or [Tasks: N] click)
 * Returns: >=0 target task index to switch to, -1 = cancel, -2 = closed cur
 * ========================================================================= */
static int pt_in(int16_t px, int16_t py, int16_t x, int16_t y, int16_t w, int16_t h) {
    return (px >= x && px < x + w && py >= y && py < y + h);
}

static int run_task_switcher_dialog(void) {
    int16_t w = 290, h = 112;
    int16_t x = (GEOS_W - w) / 2, y = (GEOS_H - h) / 2;
    uint8_t list[GEOS_MAX_TASKS];
    uint8_t count = 0, i;
    int8_t sel = 0;
    uint8_t redraw = 1;
    int result = -1;

    for (i = 0; i < GEOS_MAX_TASKS; i++) {
        if (s_tasks[i].active) {
            if ((int8_t)i == s_cur_task) sel = (int8_t)count;
            list[count++] = i;
        }
    }
    if (count == 0) return -1;

    geos_bg_save_rect(x, y, w + 4, h + 4);

    while (1) {
        uint16_t key = 0;
        uint8_t click = 0;

        if (redraw) {
            geos_rect_shadow(x, y, w, h, PAT_WHITE);
            geos_rect_frame(x + 2, y + 2, w - 4, h - 4, 0);
            geos_rect_fill(x + 3, y + 3, w - 6, 12, PAT_BLACK);
            geos_draw_text(x + 8, y + 5, "GEOS Task Switcher (F9)", 1);

            for (i = 0; i < count; i++) {
                uint8_t ti = list[i];
                int16_t ry = y + 20 + (int16_t)i * 15;
                char row[48], num[4], kb[8];
                uint8_t is_sel = ((int8_t)i == sel) ? 1 : 0;

                if (is_sel) geos_rect_fill(x + 8, ry, w - 16, 13, PAT_BLACK);
                g_u16_to_str((uint16_t)(i + 1), num);
                g_strcpy(row, num);
                g_strcat(row, ". ");
                g_strcat(row, s_tasks[ti].name);
                g_strcat(row, " (");
                g_u16_to_str((uint16_t)(s_tasks[ti].used_paras >> 6), kb);
                g_strcat(row, kb);
                g_strcat(row, "K) ");
                if ((int8_t)ti == s_cur_task)        g_strcat(row, "[Active]");
                else if (s_tasks[ti].swap_mode == 1) g_strcat(row, "[EMS]");
                else if (s_tasks[ti].swap_mode == 2) g_strcat(row, "[XMS]");
                else                                 g_strcat(row, "[Disk]");
                geos_draw_text_clip(x + 12, ry + 3, w - 24, row, is_sel);
            }

            geos_draw_button(x + 12,  y + h - 22, 74, 15, "Switch", 1);
            geos_draw_button(x + 96,  y + h - 22, 86, 15, "Close Task", 0);
            geos_draw_button(x + 192, y + h - 22, 84, 15, "Cancel", 0);
            geos_flush();
            redraw = 0;
        }

        geos_input_poll(&key, &click, 0);
        if (key == KEY_ESC || key == KEY_F9) { result = -1; break; }
        if (key == KEY_UP) {
            sel = (sel > 0) ? (int8_t)(sel - 1) : (int8_t)(count - 1);
            redraw = 1;
        } else if (key == KEY_DOWN || key == KEY_TAB) {
            sel = (sel + 1 < (int8_t)count) ? (int8_t)(sel + 1) : 0;
            redraw = 1;
        } else if (key == KEY_ENTER) {
            result = (int)list[sel];
            break;
        } else if (key >= '1' && key <= '4') {
            uint8_t pick = (uint8_t)(key - '1');
            if (pick < count) { result = (int)list[pick]; break; }
        }

        if (click) {
            int16_t mx = g_input.x, my = g_input.y;
            for (i = 0; i < count; i++) {
                int16_t ry = y + 20 + (int16_t)i * 15;
                if (pt_in(mx, my, x + 8, ry, w - 16, 13)) {
                    sel = (int8_t)i;
                    redraw = 1;
                }
            }
            if (pt_in(mx, my, x + 12, y + h - 22, 74, 15)) {
                result = (int)list[sel];
                break;
            }
            if (pt_in(mx, my, x + 96, y + h - 22, 86, 15)) {
                uint8_t victim = list[sel];
                if (victim == 0 && count > 1) {
                    /* Keep DESKTOP.GEO (slot 0) alive while other tasks run */
                    geos_dlg_alert("Task Switcher", "Cannot close deskTop while apps are open.", 0);
                    redraw = 1;
                } else if ((int8_t)victim == s_cur_task) {
                    result = -2;
                    break;
                } else {
                    task_swap_free(&s_tasks[victim], victim);
                    s_tasks[victim].active = 0;
                    result = -1;
                    break;
                }
            }
            if (pt_in(mx, my, x + 192, y + h - 22, 84, 15)) {
                result = -1;
                break;
            }
        }
    }

    geos_recover_rect(x, y, w + 4, h + 4);
    draw_tasks_badge();
    geos_flush();
    return result;
}

/* =========================================================================
 * String / Menu Marshaling Helpers
 * ========================================================================= */
static void far_to_near_str(char *dst, const char __far *src, uint16_t max_len) {
    uint16_t i = 0;
    if (!src || max_len == 0) {
        if (max_len > 0) dst[0] = '\0';
        return;
    }
    while (i + 1 < max_len && src[i]) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

static void near_to_far_str(char __far *dst, const char *src, uint16_t max_len) {
    uint16_t i = 0;
    if (!dst || max_len == 0) return;
    while (i + 1 < max_len && src[i]) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

static uint8_t marshal_menus(const geos_fmenu_t __far *fmenus, uint8_t count) {
    uint8_t i, j;
    if (count > GEOS_MAX_MENUS) count = GEOS_MAX_MENUS;
    for (i = 0; i < count; i++) {
        uint8_t ic = fmenus[i].count;
        uint8_t out_j = 0;
        uint8_t inject_da = 0;
        far_to_near_str(s_m_titles[i], fmenus[i].title, sizeof(s_m_titles[i]));
        if (i == 0 && g_stricmp(s_m_titles[i], "geos") == 0 && s_da_count > 0) {
            inject_da = 1;
        }
        s_m_hdrs[i].title = s_m_titles[i];
        s_m_hdrs[i].x     = fmenus[i].x;
        s_m_hdrs[i].w     = fmenus[i].w;
        s_m_hdrs[i].items = s_m_items[i];
        for (j = 0; j < ic && out_j < GEOS_MAX_MENU_ITEMS; j++) {
            if (fmenus[i].items[j].label) {
                far_to_near_str(s_m_labels[i][out_j], fmenus[i].items[j].label, sizeof(s_m_labels[i][out_j]));
                s_m_items[i][out_j].label = s_m_labels[i][out_j];
            } else {
                s_m_items[i][out_j].label = 0;
            }
            s_m_items[i][out_j].cmd_id  = fmenus[i].items[j].cmd_id;
            s_m_items[i][out_j].enabled = fmenus[i].items[j].enabled;
            out_j++;

            /* Auto-inject discovered /GEOS/DA/*.DA plugins right after first separator in 'geos' menu */
            if (inject_da && !fmenus[i].items[j].label) {
                uint8_t k;
                for (k = 0; k < s_da_count && out_j + 2 < GEOS_MAX_MENU_ITEMS; k++) {
                    g_strncpy(s_m_labels[i][out_j], s_da_names[k], sizeof(s_m_labels[i][out_j]));
                    s_m_items[i][out_j].label   = s_m_labels[i][out_j];
                    s_m_items[i][out_j].cmd_id  = (uint16_t)(CMD_DA_BASE + k);
                    s_m_items[i][out_j].enabled = 1;
                    out_j++;
                }
                if (out_j < GEOS_MAX_MENU_ITEMS) {
                    s_m_items[i][out_j].label   = 0;
                    s_m_items[i][out_j].cmd_id  = 0;
                    s_m_items[i][out_j].enabled = 0;
                    out_j++;
                }
                inject_da = 0;
            }
        }
        s_m_hdrs[i].count = out_j;
    }
    return count;
}

/* =========================================================================
 * Resident API Implementations (invoked via _geos_thunk_common with SS==DS)
 * ========================================================================= */
uint8_t __far * __far __cdecl api_fb_ptr(void) { return geos_fb_ptr(); }
void __far __cdecl api_dirty_add(int16_t x, int16_t y, int16_t w, int16_t h) { geos_dirty_add(x, y, w, h); }
void __far __cdecl api_dirty_all(void) { geos_dirty_all(); }
void __far __cdecl api_flush(void) { geos_flush(); }
void __far __cdecl api_bg_capture_all(void) { geos_bg_capture_all(); }
void __far __cdecl api_bg_save_rect(int16_t x, int16_t y, int16_t w, int16_t h) { geos_bg_save_rect(x, y, w, h); }
void __far __cdecl api_recover_rect(int16_t x, int16_t y, int16_t w, int16_t h) { geos_recover_rect(x, y, w, h); }

void __far __cdecl api_putpixel(int16_t x, int16_t y, uint8_t val) { geos_putpixel(x, y, val); }
uint8_t __far __cdecl api_getpixel(int16_t x, int16_t y) { return geos_getpixel(x, y); }
void __far __cdecl api_hline(int16_t x, int16_t y, int16_t w, uint8_t val) { geos_hline(x, y, w, val); }
void __far __cdecl api_vline(int16_t x, int16_t y, int16_t h, uint8_t val) { geos_vline(x, y, h, val); }
void __far __cdecl api_line(int16_t x0, int16_t y0, int16_t x1, int16_t y1, uint8_t val) { geos_line(x0, y0, x1, y1, val); }
void __far __cdecl api_rect_fill(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t pat) { geos_rect_fill(x, y, w, h, pat); }
void __far __cdecl api_rect_frame(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t val) { geos_rect_frame(x, y, w, h, val); }
void __far __cdecl api_rect_invert(int16_t x, int16_t y, int16_t w, int16_t h) { geos_rect_invert(x, y, w, h); }
void __far __cdecl api_rect_shadow(int16_t x, int16_t y, int16_t w, int16_t h, uint8_t fill_pat) { geos_rect_shadow(x, y, w, h, fill_pat); }

void __far __cdecl api_blit_bitmap(int16_t x, int16_t y, int16_t w, int16_t h,
                                   const uint8_t __far *bits, uint8_t mode) {
    uint16_t stride = (uint16_t)((w + 7) >> 3);
    uint16_t bytes = stride * (uint16_t)h;
    if (!bits || bytes == 0) return;
    if (bytes <= sizeof(s_bmp_copy)) {
        g_fmemcpy((void __far *)s_bmp_copy, bits, bytes);
        geos_blit_bitmap(x, y, w, h, s_bmp_copy, mode);
    } else {
        int16_t r;
        if (stride > sizeof(s_bmp_copy)) return;
        for (r = 0; r < h; r++) {
            g_fmemcpy((void __far *)s_bmp_copy, bits + (uint16_t)r * stride, stride);
            geos_blit_bitmap(x, y + r, w, 1, s_bmp_copy, mode);
        }
    }
}

int16_t __far __cdecl api_char_width(char c) { return geos_char_width(c); }
int16_t __far __cdecl api_text_width(const char __far *s) {
    far_to_near_str(s_str1, s, sizeof(s_str1));
    return geos_text_width(s_str1);
}
void __far __cdecl api_draw_text(int16_t x, int16_t y, const char __far *s, uint8_t invert) {
    far_to_near_str(s_str1, s, sizeof(s_str1));
    geos_draw_text(x, y, s_str1, invert);
}
void __far __cdecl api_draw_text_clip(int16_t x, int16_t y, int16_t max_w,
                                      const char __far *s, uint8_t invert) {
    far_to_near_str(s_str1, s, sizeof(s_str1));
    geos_draw_text_clip(x, y, max_w, s_str1, invert);
}

void __far __cdecl api_cursor_show(void) { geos_cursor_show(); }
void __far __cdecl api_cursor_hide(void) { geos_cursor_hide(); }
void __far __cdecl api_cursor_move(int16_t nx, int16_t ny) { geos_cursor_move(nx, ny); }
void __far __cdecl api_cursor_set_icon(const uint8_t __far *icon24x21) {
    if (!icon24x21) geos_cursor_set_icon(0);
    else {
        g_fmemcpy((void __far *)s_drag_icon_copy, icon24x21, GEOS_ICON_BYTES);
        geos_cursor_set_icon(s_drag_icon_copy);
    }
}

static geos_api_t s_api;

void __far __cdecl api_input_poll(uint16_t __far *out_key, uint8_t __far *out_click,
                                  uint8_t __far *out_rclick, int16_t __far *out_x,
                                  int16_t __far *out_y, uint8_t __far *out_btns) {
    uint16_t k;
    uint8_t c, rc;
    uint8_t prev_emu = g_input.emu_mouse;
    geos_input_poll(&k, &c, &rc);

    if (g_input.emu_mouse != prev_emu) {
        s_api.has_hw_mouse = (uint8_t)(g_input.has_hw_mouse || g_input.emu_mouse);
        draw_tasks_badge();
        geos_flush();
    }

    /* Global Task Switcher trigger: F9 or clicking [Tasks: N] badge in menu bar */
    if (s_in_task && s_cur_task >= 0 &&
        (k == KEY_F9 || (c && g_input.y < GEOS_MENU_BAR_H && g_input.x >= TASK_BADGE_X))) {
        if (out_key)    *out_key = 0;
        if (out_click)  *out_click = 0;
        if (out_rclick) *out_rclick = 0;
        if (out_x)      *out_x = g_input.x;
        if (out_y)      *out_y = g_input.y;
        if (out_btns)   *out_btns = 0;
        geos_task_yield(TASK_YIELD_SWITCH, &s_tasks[s_cur_task].ctx);
        return;
    }

    if (out_key)    *out_key = k;
    if (out_click)  *out_click = c;
    if (out_rclick) *out_rclick = rc;
    if (out_x)      *out_x = g_input.x;
    if (out_y)      *out_y = g_input.y;
    if (out_btns)   *out_btns = g_input.buttons;
}

uint32_t __far __cdecl api_get_ticks(void) { return geos_get_ticks(); }
const uint8_t __far * __far __cdecl api_get_icon(uint8_t icon_id) { return (const uint8_t __far *)geos_get_icon(icon_id); }
uint8_t __far __cdecl api_icon_for_file(const char __far *name, uint8_t attr) {
    far_to_near_str(s_str1, name, sizeof(s_str1));
    return geos_icon_for_file(s_str1, attr);
}
void __far __cdecl api_draw_icon(int16_t x, int16_t y, const uint8_t __far *bits,
                                 const char __far *label, uint8_t selected) {
    g_fmemcpy((void __far *)s_icon_copy, bits, GEOS_ICON_BYTES);
    far_to_near_str(s_str1, label, sizeof(s_str1));
    geos_draw_icon(x, y, s_icon_copy, s_str1, selected);
}
void __far __cdecl api_draw_button(int16_t x, int16_t y, int16_t w, int16_t h,
                                   const char __far *label, uint8_t focused) {
    far_to_near_str(s_str1, label, sizeof(s_str1));
    geos_draw_button(x, y, w, h, s_str1, focused);
}
void __far __cdecl api_menu_layout(geos_fmenu_t __far *menus, uint8_t count) {
    uint8_t i, n = marshal_menus(menus, count);
    geos_menu_layout(s_m_hdrs, n);
    for (i = 0; i < n; i++) { menus[i].x = s_m_hdrs[i].x; menus[i].w = s_m_hdrs[i].w; }
}
void __far __cdecl api_menu_draw_bar(const geos_fmenu_t __far *menus,
                                     uint8_t count, int8_t active_idx) {
    uint8_t n = marshal_menus(menus, count);
    geos_menu_draw_bar(s_m_hdrs, n, active_idx);
    draw_tasks_badge();
}
uint16_t __far __cdecl api_menu_track(const geos_fmenu_t __far *menus,
                                      uint8_t count, int8_t start_idx) {
    uint8_t n;
    uint16_t cmd;
    scan_da_dir();
    n = marshal_menus(menus, count);
    cmd = geos_menu_track(s_m_hdrs, n, start_idx);
    draw_tasks_badge();
    geos_flush();
    if (cmd >= CMD_DA_BASE && cmd < (uint16_t)(CMD_DA_BASE + s_da_count)) {
        uint8_t da_idx = (uint8_t)(cmd - CMD_DA_BASE);
        g_strncpy(s_next_path, s_da_paths[da_idx], sizeof(s_next_path));
        s_next_args[0] = '\0';
        if (s_in_task && s_cur_task >= 0) {
            geos_task_yield(TASK_YIELD_EXEC_DA, &s_tasks[s_cur_task].ctx);
        }
        return 0;
    }
    return cmd;
}
void __far __cdecl api_dlg_alert(const char __far *title, const char __far *l1, const char __far *l2) {
    far_to_near_str(s_str1, title, sizeof(s_str1));
    far_to_near_str(s_str2, l1, sizeof(s_str2));
    far_to_near_str(s_str3, l2, sizeof(s_str3));
    geos_dlg_alert(title ? s_str1 : 0, l1 ? s_str2 : 0, l2 ? s_str3 : 0);
}
int __far __cdecl api_dlg_confirm(const char __far *title, const char __far *l1, const char __far *l2) {
    far_to_near_str(s_str1, title, sizeof(s_str1));
    far_to_near_str(s_str2, l1, sizeof(s_str2));
    far_to_near_str(s_str3, l2, sizeof(s_str3));
    return geos_dlg_confirm(title ? s_str1 : 0, l1 ? s_str2 : 0, l2 ? s_str3 : 0);
}
int __far __cdecl api_dlg_input(const char __far *title, const char __far *prompt,
                                char __far *buf, uint16_t max_len) {
    int rc;
    uint16_t cap = (max_len > sizeof(s_str3)) ? (uint16_t)sizeof(s_str3) : max_len;
    far_to_near_str(s_str1, title, sizeof(s_str1));
    far_to_near_str(s_str2, prompt, sizeof(s_str2));
    far_to_near_str(s_str3, buf, cap);
    rc = geos_dlg_input(title ? s_str1 : 0, prompt ? s_str2 : 0, s_str3, cap);
    if (rc && buf) near_to_far_str(buf, s_str3, max_len);
    return rc;
}

int __far __cdecl api_vlir_create(const char __far *path, uint8_t file_type,
                                  const char __far *author, const char __far *info,
                                  const uint8_t __far *icon) {
    far_to_near_str(s_str1, path, sizeof(s_str1));
    far_to_near_str(s_str2, author, sizeof(s_str2));
    far_to_near_str(s_str3, info, sizeof(s_str3));
    if (icon) {
        g_fmemcpy((void __far *)s_icon_copy, icon, GEOS_ICON_BYTES);
        return vlir_create(s_str1, file_type, author ? s_str2 : 0, info ? s_str3 : 0, s_icon_copy);
    }
    return vlir_create(s_str1, file_type, author ? s_str2 : 0, info ? s_str3 : 0, 0);
}
int __far __cdecl api_vlir_read_header(const char __far *path, vlir_header_t __far *hdr) {
    static vlir_header_t tmp;
    int rc;
    far_to_near_str(s_str1, path, sizeof(s_str1));
    rc = vlir_read_header(s_str1, &tmp);
    if (rc == 0 && hdr) g_fmemcpy(hdr, (const void __far *)&tmp, sizeof(tmp));
    return rc;
}
int __far __cdecl api_vlir_read_record(const char __far *path, uint8_t rec_idx,
                                       void __far *buf, uint16_t max_len) {
    far_to_near_str(s_str1, path, sizeof(s_str1));
    return vlir_read_record(s_str1, rec_idx, buf, max_len);
}
int __far __cdecl api_vlir_write_record(const char __far *path, uint8_t rec_idx,
                                        const void __far *data, uint16_t len) {
    far_to_near_str(s_str1, path, sizeof(s_str1));
    return vlir_write_record(s_str1, rec_idx, data, len);
}
void __far __cdecl api_scrap_get_dir(char __far *out_dir, uint16_t max_len) {
    geos_scrap_get_dir(s_str1, sizeof(s_str1));
    near_to_far_str(out_dir, s_str1, max_len);
}
int __far __cdecl api_scrap_write_text(const char __far *text, uint16_t len) {
    return geos_scrap_write_text(text, len);
}
int __far __cdecl api_scrap_read_text(char __far *buf, uint16_t max_len) {
    return geos_scrap_read_text(buf, max_len);
}
int __far __cdecl api_scrap_write_photo(uint16_t w, uint16_t h,
                                        const uint8_t __far *bits, uint16_t byte_len) {
    return geos_scrap_write_photo(w, h, bits, byte_len);
}
int __far __cdecl api_scrap_read_photo(uint16_t __far *out_w, uint16_t __far *out_h,
                                       uint8_t __far *bits, uint16_t max_len) {
    uint16_t pw, ph;
    int rd = geos_scrap_read_photo(&pw, &ph, bits, max_len);
    if (out_w) *out_w = pw;
    if (out_h) *out_h = ph;
    return rd;
}
int __far __cdecl api_swap_save(geos_swap_t __far *sw) {
    geos_swap_t tmp;
    int rc = geos_swap_save(&tmp);
    if (sw) g_fmemcpy(sw, (const void __far *)&tmp, sizeof(tmp));
    return rc;
}
void __far __cdecl api_swap_restore(geos_swap_t __far *sw) {
    geos_swap_t tmp;
    if (!sw) return;
    g_fmemcpy((void __far *)&tmp, sw, sizeof(tmp));
    geos_swap_restore(&tmp);
    g_fmemcpy(sw, (const void __far *)&tmp, sizeof(tmp));
}
void __far __cdecl api_da_notepad(const char __far *opt_path) {
    build_geos_path("DA/NOTEPAD.DA", s_next_path, sizeof(s_next_path));
    if (opt_path && opt_path[0]) far_to_near_str(s_next_args, opt_path, sizeof(s_next_args));
    else s_next_args[0] = '\0';
    if (s_in_task && s_cur_task >= 0) {
        geos_task_yield(TASK_YIELD_EXEC_DA, &s_tasks[s_cur_task].ctx);
    }
}
void __far __cdecl api_da_calculator(void) {
    build_geos_path("DA/CALC.DA", s_next_path, sizeof(s_next_path));
    s_next_args[0] = '\0';
    if (s_in_task && s_cur_task >= 0) {
        geos_task_yield(TASK_YIELD_EXEC_DA, &s_tasks[s_cur_task].ctx);
    }
}
void __far __cdecl api_da_sysinfo(void) {
    build_geos_path("DA/SYSINFO.DA", s_next_path, sizeof(s_next_path));
    s_next_args[0] = '\0';
    if (s_in_task && s_cur_task >= 0) {
        geos_task_yield(TASK_YIELD_EXEC_DA, &s_tasks[s_cur_task].ctx);
    }
}
void __far __cdecl api_da_view_text(const char __far *path) {
    far_to_near_str(s_str1, path, sizeof(s_str1));
    geos_da_view_text(s_str1);
}

geos_session_t __far * __far __cdecl api_get_session(void) { return (geos_session_t __far *)&s_session; }

void __far __cdecl api_exec_geo(const char __far *geo_path, const char __far *args) {
    far_to_near_str(s_next_path, geo_path, sizeof(s_next_path));
    far_to_near_str(s_next_args, args, sizeof(s_next_args));
    if (s_in_task && s_cur_task >= 0) {
        geos_task_yield(ends_with_da(s_next_path) ? TASK_YIELD_EXEC_DA : TASK_YIELD_EXEC_GEO,
                        &s_tasks[s_cur_task].ctx);
    }
}

void __far __cdecl api_exec_cli(const char __far *prog_path, const char __far *args) {
    far_to_near_str(s_next_path, prog_path, sizeof(s_next_path));
    far_to_near_str(s_next_args, args, sizeof(s_next_args));
    if (s_in_task && s_cur_task >= 0) {
        geos_task_yield(TASK_YIELD_EXEC_CLI, &s_tasks[s_cur_task].ctx);
    }
}

void __far __cdecl api_request_quit(void) {
    s_quit_requested = 1;
    if (s_in_task) {
        geos_task_yield(TASK_YIELD_QUIT, 0);
    }
}

void __far __cdecl api_app_exit(uint8_t code) {
    (void)code;
    if (s_in_task || s_in_da) {
        geos_task_yield(TASK_YIELD_EXIT, 0);
    }
}

void __far __cdecl api_open_task_switcher(void) {
    if (s_in_task && s_cur_task >= 0) {
        geos_task_yield(TASK_YIELD_SWITCH, &s_tasks[s_cur_task].ctx);
    }
}

uint8_t __far __cdecl api_task_count(void) {
    return count_active_tasks();
}

/* Stack-switching assembly thunks declared in user/geos_int60.asm */
extern uint8_t __far * __far __cdecl thunk_fb_ptr(void);
extern void __far __cdecl thunk_dirty_add(int16_t, int16_t, int16_t, int16_t);
extern void __far __cdecl thunk_dirty_all(void);
extern void __far __cdecl thunk_flush(void);
extern void __far __cdecl thunk_bg_capture_all(void);
extern void __far __cdecl thunk_bg_save_rect(int16_t, int16_t, int16_t, int16_t);
extern void __far __cdecl thunk_recover_rect(int16_t, int16_t, int16_t, int16_t);
extern void __far __cdecl thunk_putpixel(int16_t, int16_t, uint8_t);
extern uint8_t __far __cdecl thunk_getpixel(int16_t, int16_t);
extern void __far __cdecl thunk_hline(int16_t, int16_t, int16_t, uint8_t);
extern void __far __cdecl thunk_vline(int16_t, int16_t, int16_t, uint8_t);
extern void __far __cdecl thunk_line(int16_t, int16_t, int16_t, int16_t, uint8_t);
extern void __far __cdecl thunk_rect_fill(int16_t, int16_t, int16_t, int16_t, uint8_t);
extern void __far __cdecl thunk_rect_frame(int16_t, int16_t, int16_t, int16_t, uint8_t);
extern void __far __cdecl thunk_rect_invert(int16_t, int16_t, int16_t, int16_t);
extern void __far __cdecl thunk_rect_shadow(int16_t, int16_t, int16_t, int16_t, uint8_t);
extern void __far __cdecl thunk_blit_bitmap(int16_t, int16_t, int16_t, int16_t, const uint8_t __far *, uint8_t);
extern int16_t __far __cdecl thunk_char_width(char);
extern int16_t __far __cdecl thunk_text_width(const char __far *);
extern void __far __cdecl thunk_draw_text(int16_t, int16_t, const char __far *, uint8_t);
extern void __far __cdecl thunk_draw_text_clip(int16_t, int16_t, int16_t, const char __far *, uint8_t);
extern void __far __cdecl thunk_cursor_show(void);
extern void __far __cdecl thunk_cursor_hide(void);
extern void __far __cdecl thunk_cursor_move(int16_t, int16_t);
extern void __far __cdecl thunk_cursor_set_icon(const uint8_t __far *);
extern void __far __cdecl thunk_input_poll(uint16_t __far *, uint8_t __far *, uint8_t __far *, int16_t __far *, int16_t __far *, uint8_t __far *);
extern uint32_t __far __cdecl thunk_get_ticks(void);
extern const uint8_t __far * __far __cdecl thunk_get_icon(uint8_t);
extern uint8_t __far __cdecl thunk_icon_for_file(const char __far *, uint8_t);
extern void __far __cdecl thunk_draw_icon(int16_t, int16_t, const uint8_t __far *, const char __far *, uint8_t);
extern void __far __cdecl thunk_draw_button(int16_t, int16_t, int16_t, int16_t, const char __far *, uint8_t);
extern void __far __cdecl thunk_menu_layout(geos_fmenu_t __far *, uint8_t);
extern void __far __cdecl thunk_menu_draw_bar(const geos_fmenu_t __far *, uint8_t, int8_t);
extern uint16_t __far __cdecl thunk_menu_track(const geos_fmenu_t __far *, uint8_t, int8_t);
extern void __far __cdecl thunk_dlg_alert(const char __far *, const char __far *, const char __far *);
extern int __far __cdecl thunk_dlg_confirm(const char __far *, const char __far *, const char __far *);
extern int __far __cdecl thunk_dlg_input(const char __far *, const char __far *, char __far *, uint16_t);
extern int __far __cdecl thunk_vlir_create(const char __far *, uint8_t, const char __far *, const char __far *, const uint8_t __far *);
extern int __far __cdecl thunk_vlir_read_header(const char __far *, vlir_header_t __far *);
extern int __far __cdecl thunk_vlir_read_record(const char __far *, uint8_t, void __far *, uint16_t);
extern int __far __cdecl thunk_vlir_write_record(const char __far *, uint8_t, const void __far *, uint16_t);
extern void __far __cdecl thunk_scrap_get_dir(char __far *, uint16_t);
extern int __far __cdecl thunk_scrap_write_text(const char __far *, uint16_t);
extern int __far __cdecl thunk_scrap_read_text(char __far *, uint16_t);
extern int __far __cdecl thunk_scrap_write_photo(uint16_t, uint16_t, const uint8_t __far *, uint16_t);
extern int __far __cdecl thunk_scrap_read_photo(uint16_t __far *, uint16_t __far *, uint8_t __far *, uint16_t);
extern int __far __cdecl thunk_swap_save(geos_swap_t __far *);
extern void __far __cdecl thunk_swap_restore(geos_swap_t __far *);
extern void __far __cdecl thunk_da_notepad(const char __far *);
extern void __far __cdecl thunk_da_calculator(void);
extern void __far __cdecl thunk_da_sysinfo(void);
extern void __far __cdecl thunk_da_view_text(const char __far *);
extern geos_session_t __far * __far __cdecl thunk_get_session(void);
extern void __far __cdecl thunk_exec_geo(const char __far *, const char __far *);
extern void __far __cdecl thunk_exec_cli(const char __far *, const char __far *);
extern void __far __cdecl thunk_request_quit(void);
extern void __far __cdecl thunk_app_exit(uint8_t);
extern void __far __cdecl thunk_open_task_switcher(void);
extern uint8_t __far __cdecl thunk_task_count(void);

static geos_api_t s_api = {
    GEOS_API_VERSION,
    sizeof(geos_api_t),
    0,
    0,
    thunk_fb_ptr, thunk_dirty_add, thunk_dirty_all, thunk_flush,
    thunk_bg_capture_all, thunk_bg_save_rect, thunk_recover_rect,
    thunk_putpixel, thunk_getpixel, thunk_hline, thunk_vline, thunk_line,
    thunk_rect_fill, thunk_rect_frame, thunk_rect_invert, thunk_rect_shadow,
    thunk_blit_bitmap, thunk_char_width, thunk_text_width, thunk_draw_text,
    thunk_draw_text_clip, thunk_cursor_show, thunk_cursor_hide, thunk_cursor_move,
    thunk_cursor_set_icon, thunk_input_poll, thunk_get_ticks, thunk_get_icon,
    thunk_icon_for_file, thunk_draw_icon, thunk_draw_button, thunk_menu_layout,
    thunk_menu_draw_bar, thunk_menu_track, thunk_dlg_alert, thunk_dlg_confirm,
    thunk_dlg_input, thunk_vlir_create, thunk_vlir_read_header, thunk_vlir_read_record,
    thunk_vlir_write_record, thunk_scrap_get_dir, thunk_scrap_write_text,
    thunk_scrap_read_text, thunk_scrap_write_photo, thunk_scrap_read_photo,
    thunk_swap_save, thunk_swap_restore, thunk_da_notepad, thunk_da_calculator,
    thunk_da_sysinfo, thunk_da_view_text, thunk_get_session, thunk_exec_geo,
    thunk_exec_cli, thunk_request_quit, thunk_app_exit, thunk_open_task_switcher,
    thunk_task_count
};

/* =========================================================================
 * Cooperative Task Scheduler Helpers
 * ========================================================================= */
static int8_t find_free_task_slot(void) {
    uint8_t i;
    for (i = 0; i < GEOS_MAX_TASKS; i++) {
        if (!s_tasks[i].active) return (int8_t)i;
    }
    return -1;
}

static int8_t find_any_active_task(void) {
    uint8_t i;
    for (i = 0; i < GEOS_MAX_TASKS; i++) {
        if (s_tasks[i].active) return (int8_t)i;
    }
    return -1;
}

static void cleanup_all_tasks(void) {
    uint8_t i;
    for (i = 0; i < GEOS_MAX_TASKS; i++) {
        if (s_tasks[i].active) {
            task_swap_free(&s_tasks[i], i);
            s_tasks[i].active = 0;
        }
    }
    s_cur_task = -1;
    s_in_task = 0;
}

#ifdef GEOS_SELF_TEST
/* =========================================================================
 * Headless Self-Test (/t): tests MZ slot load + EMS/XMS/Disk suspend/resume!
 * ========================================================================= */
static int run_self_test(uint8_t force_cga) {
    uint16_t reason;

    os_puts("GEOS Kernal: Running Phase 2B Task Switcher self-test...\n");
    if (geos_gfx_init(force_cga) != 0) {
        os_puts("GEOS TEST FAIL: graphics init\n");
        return 1;
    }
    s_slot_seg = os_mem_alloc(GEOS_SLOT_PARAS);
    if (!s_slot_seg) {
        geos_gfx_shutdown();
        os_puts("GEOS TEST FAIL: slot alloc\n");
        return 1;
    }

    s_api.video_mode = g_video_mode;
    s_api.has_hw_mouse = g_input.has_hw_mouse;
    geos_int60_install(get_ds(), (uint16_t)&s_api, (uint16_t)(s_api_stack + sizeof(s_api_stack)));

    /* 1. Load DESKTOP.GEO into Task 0 and run /t */
    {
        char p[80];
        build_geos_path("DESKTOP.GEO", p, sizeof(p));
        if (task_load_mz(0, p, "/t") != 0) {
            os_puts("GEOS TEST FAIL: load DESKTOP.GEO\n");
            goto fail;
        }
    }
    s_cur_task = 0;
    s_in_task = 1;
    reason = geos_task_resume(&s_tasks[0].ctx);
    s_in_task = 0;
    if (reason != TASK_YIELD_EXIT) {
        os_puts("GEOS TEST FAIL: DESKTOP.GEO yield\n");
        goto fail;
    }

    /* 2. Suspend Task 0 to EMS/XMS/Disk, load GEOPAINT.GEO /t into Task 1, run & exit */
    if (task_swap_out(0) != 0) {
        os_puts("GEOS TEST FAIL: task_swap_out(0)\n");
        goto fail;
    }
    {
        char p[80];
        build_geos_path("APPS/GEOPAINT.GEO", p, sizeof(p));
        if (task_load_mz(1, p, "/t") != 0) {
            os_puts("GEOS TEST FAIL: load GEOPAINT.GEO\n");
            goto fail;
        }
    }
    s_cur_task = 1;
    s_in_task = 1;
    reason = geos_task_resume(&s_tasks[1].ctx);
    s_in_task = 0;
    if (reason != TASK_YIELD_EXIT) {
        os_puts("GEOS TEST FAIL: GEOPAINT.GEO yield\n");
        goto fail;
    }
    s_tasks[1].active = 0;

    {
        char p[80];
        build_geos_path("APPS/GEOWRITE.GEO", p, sizeof(p));
        if (task_load_mz(2, p, "/t") != 0) {
            os_puts("GEOS TEST FAIL: load GEOWRITE.GEO\n");
            goto fail;
        }
    }
    s_cur_task = 2;
    s_in_task = 1;
    reason = geos_task_resume(&s_tasks[2].ctx);
    s_in_task = 0;
    if (reason != TASK_YIELD_EXIT) {
        os_puts("GEOS TEST FAIL: GEOWRITE.GEO yield\n");
        goto fail;
    }
    s_tasks[2].active = 0;

    {
        char p[80];
        build_geos_path("APPS/GEOCALC.GEO", p, sizeof(p));
        if (task_load_mz(3, p, "/t") != 0) {
            os_puts("GEOS TEST FAIL: load GEOCALC.GEO\n");
            goto fail;
        }
    }
    s_cur_task = 3;
    s_in_task = 1;
    reason = geos_task_resume(&s_tasks[3].ctx);
    s_in_task = 0;
    if (reason != TASK_YIELD_EXIT) {
        os_puts("GEOS TEST FAIL: GEOCALC.GEO yield\n");
        goto fail;
    }
    s_tasks[3].active = 0;

    {
        char p[80];
        build_geos_path("APPS/GEOCHART.GEO", p, sizeof(p));
        if (task_load_mz(3, p, "/t") != 0) {
            os_puts("GEOS TEST FAIL: load GEOCHART.GEO\n");
            goto fail;
        }
    }
    s_cur_task = 3;
    s_in_task = 1;
    reason = geos_task_resume(&s_tasks[3].ctx);
    s_in_task = 0;
    if (reason != TASK_YIELD_EXIT) {
        os_puts("GEOS TEST FAIL: GEOCHART.GEO yield\n");
        goto fail;
    }
    s_tasks[3].active = 0;

    {
        char p[80];
        build_geos_path("APPS/GEOICON.GEO", p, sizeof(p));
        if (task_load_mz(3, p, "/t") != 0) {
            os_puts("GEOS TEST FAIL: load GEOICON.GEO\n");
            goto fail;
        }
    }
    s_cur_task = 3;
    s_in_task = 1;
    reason = geos_task_resume(&s_tasks[3].ctx);
    s_in_task = 0;
    if (reason != TASK_YIELD_EXIT) {
        os_puts("GEOS TEST FAIL: GEOICON.GEO yield\n");
        goto fail;
    }
    s_tasks[3].active = 0;

    /* 3. Verify dynamic /GEOS/DA/*.DA auto-discovery & overlay execution */
    scan_da_dir();
    if (s_da_count < 3) {
        os_puts("GEOS TEST FAIL: scan_da_dir < 3 DAs\n");
        goto fail;
    }
    {
        uint8_t k;
        for (k = 0; k < s_da_count; k++) {
            geos_task_ctx_t da_ctx;
            if (slot_load_mz_ctx(s_da_paths[k], "/t", &da_ctx, 0) != 0) {
                os_puts("GEOS TEST FAIL: load DA\n");
                goto fail;
            }
            s_in_da = 1;
            reason = geos_task_resume(&da_ctx);
            s_in_da = 0;
            if (reason != TASK_YIELD_EXIT) {
                os_puts("GEOS TEST FAIL: DA yield\n");
                goto fail;
            }
        }
    }

    /* 4. Swap Task 0 back in from EMS/XMS/Disk */
    if (task_swap_in(0) != 0) {
        os_puts("GEOS TEST FAIL: task_swap_in(0)\n");
        goto fail;
    }

    cleanup_all_tasks();
    os_mem_free(s_slot_seg);
    geos_int60_uninstall();
    geos_gfx_shutdown();
    os_puts("GEOS: ALL PHASE 2B TESTS PASSED! (SlotMZ/SwapEMS-XMS-Disk/DESKTOP/GEOPAINT)\n");
    return 0;

fail:
    cleanup_all_tasks();
    os_mem_free(s_slot_seg);
    geos_int60_uninstall();
    geos_gfx_shutdown();
    return 1;
}
#endif /* GEOS_SELF_TEST */

/* =========================================================================
 * Main Resident GEOS Kernal & Cooperative Task Switcher Loop
 * ========================================================================= */
void app_main(void) {
    const char *args = os_get_args();
    uint8_t force_cga = 0;
#ifdef GEOS_SELF_TEST
    uint8_t self_test = 0;
#endif
    char initial_app[96];
    char initial_args[128];
    char opt_root[40];
    char desk_path[80];
    int rc;

    initial_app[0] = '\0';
    initial_args[0] = '\0';
    opt_root[0] = '\0';
    g_memset(&s_session, 0, sizeof(s_session));
    g_memset(s_tasks, 0, sizeof(s_tasks));

    if (args) {
        const char *p = args;
        while (*p == ' ') p++;
        while (*p) {
            if (*p == '/' || *p == '-') {
#ifdef GEOS_SELF_TEST
                if ((p[1] == 't' || p[1] == 'T') && (p[2] == '\0' || p[2] == ' ')) {
                    self_test = 1; p += 2;
                } else
#endif
                if ((p[1] == 'c' || p[1] == 'C') && (p[2] == 'g' || p[2] == 'G')) {
                    force_cga = 1; while (*p && *p != ' ') p++;
                } else if ((p[1] == 'd' || p[1] == 'D') && (p[2] == ' ' || p[2] == ':' || p[2] == '=')) {
                    uint16_t n = 0;
                    p += 2;
                    while (*p == ' ' || *p == ':' || *p == '=') p++;
                    while (*p && *p != ' ' && n + 1 < sizeof(opt_root)) opt_root[n++] = *p++;
                    opt_root[n] = '\0';
                } else {
                    uint16_t n = 0;
                    while (*p && *p != ' ' && n + 1 < sizeof(initial_app)) initial_app[n++] = *p++;
                    initial_app[n] = '\0';
                }
            } else if (!initial_app[0]) {
                uint16_t n = 0;
                while (*p && *p != ' ' && n + 1 < sizeof(initial_app)) initial_app[n++] = *p++;
                initial_app[n] = '\0';
            } else {
                g_strncpy(initial_args, p, sizeof(initial_args));
                break;
            }
            while (*p == ' ') p++;
        }
    }

    detect_geos_root(opt_root);
    g_strncpy(s_session.geos_root, s_geos_root, sizeof(s_session.geos_root));
    build_geos_path("DESKTOP.GEO", desk_path, sizeof(desk_path));

#ifdef GEOS_SELF_TEST
    if (self_test) {
        os_exit((uint8_t)run_self_test(force_cga));
    }
#endif

    rc = geos_gfx_init(force_cga);
    if (rc == -2) {
        os_puts("GEOS requires CGA, EGA, or VGA graphics.\n");
        os_exit(1);
    } else if (rc != 0) {
        os_puts("GEOS: Out of conventional memory for framebuffer.\n");
        os_exit(1);
    }

    s_slot_seg = os_mem_alloc(GEOS_SLOT_PARAS);
    if (!s_slot_seg) {
        geos_gfx_shutdown();
        os_puts("GEOS: Out of conventional memory for 64 KB App Slot.\n");
        os_exit(1);
    }

    s_api.video_mode = g_video_mode;
    s_api.has_hw_mouse = g_input.has_hw_mouse;
    geos_int60_install(get_ds(), (uint16_t)&s_api, (uint16_t)(s_api_stack + sizeof(s_api_stack)));

    if (task_load_mz(0, initial_app[0] ? initial_app : desk_path, initial_args) != 0) {
        os_mem_free(s_slot_seg);
        geos_int60_uninstall();
        geos_gfx_shutdown();
        os_puts("GEOS: Failed to load DESKTOP.GEO from ");
        os_puts(s_geos_root);
        os_puts("\n");
        os_exit(1);
    }
    s_cur_task = 0;

    /* Cooperative Task Switcher Loop */
    while (!s_quit_requested && s_cur_task >= 0) {
        uint16_t reason;
        geos_cursor_set_icon(0);
        s_in_task = 1;
        reason = geos_task_resume(&s_tasks[s_cur_task].ctx);
        s_in_task = 0;

        if (reason == TASK_YIELD_QUIT || s_quit_requested) {
            break;
        }

        if (reason == TASK_YIELD_SWITCH) {
            int target = run_task_switcher_dialog();
            if (target == -2) {
                /* User closed current task from Task Switcher */
                reason = TASK_YIELD_EXIT;
            } else if (target >= 0 && target != s_cur_task && s_tasks[target].active) {
                if (task_swap_out((uint8_t)s_cur_task) == 0) {
                    s_cur_task = (int8_t)target;
                    task_swap_in((uint8_t)s_cur_task);
                } else {
                    geos_dlg_alert("Task Switcher", "Swap failed (no EMS/XMS/disk space).", 0);
                }
            }
        }

        if (reason == TASK_YIELD_EXEC_GEO) {
            int8_t slot = find_free_task_slot();
            if (slot < 0) {
                geos_dlg_alert("Task Limit", "Max 4 concurrent .GEO tasks.", "Close a task in F9 Switcher.");
            } else if (task_swap_out((uint8_t)s_cur_task) == 0) {
                if (task_load_mz((uint8_t)slot, s_next_path, s_next_args) == 0) {
                    s_cur_task = slot;
                } else {
                    task_swap_in((uint8_t)s_cur_task);
                    geos_dlg_alert("Launch Failed", "Could not load .GEO app:", s_next_path);
                }
            } else {
                geos_dlg_alert("Swap Failed", "Not enough EMS/XMS/disk to suspend task.", 0);
            }
        } else if (reason == TASK_YIELD_EXEC_DA) {
            /* Modal Desk Accessory overlay: keep current screen visible underneath! */
            if (task_swap_out((uint8_t)s_cur_task) == 0) {
                geos_task_ctx_t da_ctx;
                if (slot_load_mz_ctx(s_next_path, s_next_args, &da_ctx, 0) == 0) {
                    s_in_da = 1;
                    geos_task_resume(&da_ctx);
                    s_in_da = 0;
                } else {
                    geos_dlg_alert("Desk Accessory", "Could not load .DA:", s_next_path);
                }
                task_swap_in((uint8_t)s_cur_task);
            } else {
                geos_dlg_alert("Desk Accessory", "Not enough EMS/XMS/disk to swap app.", 0);
            }
        } else if (reason == TASK_YIELD_EXEC_CLI) {
            /* Suspend current .GEO task cleanly, run CLI program in 80x25 text mode, restore! */
            geos_cursor_hide();
            os_set_break_mode(BREAK_MODE_NORMAL);
            os_gfx_set_mode(OS_MODE_TEXT_80x25);
            os_cls(ATTR_DEFAULT);

            os_exec(s_next_path, s_next_args);

            os_puts("\n[Press any key to return to GEOS...]");
            os_getc();

            geos_gfx_reenter();
            geos_dirty_all();
            geos_flush();
            geos_cursor_show();
        } else if (reason == TASK_YIELD_EXIT) {
            uint8_t ended = (uint8_t)s_cur_task;
            int8_t next;
            task_swap_free(&s_tasks[ended], ended);
            s_tasks[ended].active = 0;

            next = find_any_active_task();
            if (next >= 0) {
                s_cur_task = next;
                task_swap_in((uint8_t)s_cur_task);
            } else if (g_stricmp(s_tasks[ended].path, desk_path) != 0) {
                if (task_load_mz(0, desk_path, "") == 0) s_cur_task = 0;
                else break;
            } else {
                break;
            }
        }
    }

    geos_cursor_hide();
    cleanup_all_tasks();
    os_mem_free(s_slot_seg);
    geos_int60_uninstall();
    geos_gfx_shutdown();
    os_exit(0);
}
