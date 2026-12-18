/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * hobbyOS GEOS-Inspired VLIR Container, Scrap Exchange & Swap-on-Demand:
 * - VLIR: 127-record indexed container with embedded 24x21 icon & metadata
 * - Scrap: TEXT.SCRAP and PHOTO.SCRAP (prefers RAM:/SCRAP, else SYS:/GEOS/SCRAP)
 * - Swap-on-Demand: 16 KB screen save/restore via EMS -> MCB -> Disk
 */

#include "geos.h"

/* =========================================================================
 * VLIR (Variable Length Index Record) Container
 * ========================================================================= */
int vlir_create(const char *path, uint8_t file_type, const char *author,
                const char *info, const uint8_t *icon) {
    static vlir_header_t hdr;
    uint16_t wr;

    g_memset(&hdr, 0, sizeof(hdr));
    hdr.magic[0] = VLIR_MAGIC_0;
    hdr.magic[1] = VLIR_MAGIC_1;
    hdr.magic[2] = VLIR_MAGIC_2;
    hdr.magic[3] = VLIR_MAGIC_3;
    hdr.version  = VLIR_VERSION;
    hdr.file_type = file_type;
    hdr.rec_count = 0;

    if (author) g_strncpy(hdr.author, author, sizeof(hdr.author));
    if (info)   g_strncpy(hdr.info, info, sizeof(hdr.info));
    if (icon)   g_memcpy(hdr.icon, icon, GEOS_ICON_BYTES);
    else        g_memcpy(hdr.icon, geos_get_icon(ICON_VLIR), GEOS_ICON_BYTES);

    wr = os_file_write(path, (const void __far *)&hdr, VLIR_HDR_SIZE);
    return (wr == VLIR_HDR_SIZE) ? 0 : -1;
}

int vlir_read_header(const char *path, vlir_header_t *hdr) {
    uint16_t rd;
    if (!path || !hdr) return -1;
    rd = os_file_read_offset(path, (void __far *)hdr, VLIR_HDR_SIZE, 0);
    if (rd != VLIR_HDR_SIZE) return -1;
    if (hdr->magic[0] != VLIR_MAGIC_0 ||
        hdr->magic[1] != VLIR_MAGIC_1 ||
        hdr->magic[2] != VLIR_MAGIC_2 ||
        hdr->magic[3] != VLIR_MAGIC_3 ||
        hdr->version  != VLIR_VERSION) {
        return -2;
    }
    return 0;
}

int vlir_read_record(const char *path, uint8_t rec_idx, void __far *buf, uint16_t max_len) {
    static vlir_header_t hdr;
    uint16_t want;
    uint16_t rd;

    if (rec_idx >= VLIR_MAX_RECS || !buf) return -1;
    if (vlir_read_header(path, &hdr) != 0) return -1;

    if (hdr.recs[rec_idx].offset == 0 || hdr.recs[rec_idx].length == 0) {
        return 0; /* Empty record */
    }
    want = hdr.recs[rec_idx].length;
    if (want > max_len) want = max_len;

    rd = os_file_read_offset(path, buf, want, hdr.recs[rec_idx].offset);
    return (int)rd;
}

int vlir_write_record(const char *path, uint8_t rec_idx, const void __far *data, uint16_t len) {
    static vlir_header_t hdr;
    uint32_t target_off;
    uint16_t wr;

    if (rec_idx >= VLIR_MAX_RECS) return -1;
    if (vlir_read_header(path, &hdr) != 0) return -1;

    if (len == 0) {
        hdr.recs[rec_idx].offset = 0;
        hdr.recs[rec_idx].length = 0;
    } else if (hdr.recs[rec_idx].offset >= VLIR_HDR_SIZE &&
               len <= hdr.recs[rec_idx].length) {
        /* Overwrite in-place */
        target_off = hdr.recs[rec_idx].offset;
        wr = os_file_write_offset(path, data, len, target_off);
        if (wr != len) return -1;
        hdr.recs[rec_idx].length = len;
    } else {
        /* Append new record payload at EOF */
        long fsz = os_file_size(path);
        if (fsz < VLIR_HDR_SIZE) return -1;
        target_off = (uint32_t)fsz;
        wr = os_file_append(path, data, len);
        if (wr != len) return -1;
        hdr.recs[rec_idx].offset = target_off;
        hdr.recs[rec_idx].length = len;
    }

    if ((uint16_t)rec_idx + 1 > hdr.rec_count && len > 0) {
        hdr.rec_count = (uint16_t)rec_idx + 1;
    }

    wr = os_file_write_offset(path, (const void __far *)&hdr, VLIR_HDR_SIZE, 0);
    return (wr == VLIR_HDR_SIZE) ? 0 : -1;
}

/* =========================================================================
 * Standardized Scrap Files (TEXT.SCRAP & PHOTO.SCRAP)
 * ========================================================================= */
static char s_scrap_geos_root[40] = "SYS:/GEOS";

void geos_scrap_set_root(const char *geos_root) {
    if (geos_root && geos_root[0]) {
        g_strncpy(s_scrap_geos_root, geos_root, sizeof(s_scrap_geos_root));
    }
}

void geos_scrap_get_dir(char *out_dir, uint16_t max_len) {
    os_ramdisk_status_t rstat;
    g_memset(&rstat, 0, sizeof(rstat));
    if (os_ramdisk_status((os_ramdisk_status_t __far *)&rstat) > 0 && rstat.active) {
        os_mkdir("RAM:/SCRAP");
        g_strncpy(out_dir, "RAM:/SCRAP", max_len);
    } else {
        char sdir[56];
        g_strncpy(sdir, s_scrap_geos_root, sizeof(sdir));
        os_mkdir(sdir);
        g_strcat(sdir, "/SCRAP");
        os_mkdir(sdir);
        g_strncpy(out_dir, sdir, max_len);
    }
}

static void build_scrap_path(const char *leaf, char *out, uint16_t max_len) {
    geos_scrap_get_dir(out, max_len);
    g_strcat(out, "/");
    g_strcat(out, leaf);
}

int geos_scrap_write_text(const char __far *text, uint16_t len) {
    char path[48];
    uint16_t wr;
    build_scrap_path("TEXT.SCR", path, sizeof(path));
    wr = os_file_write(path, (const void __far *)text, len);
    return (wr == len) ? 0 : -1;
}

int geos_scrap_read_text(char __far *buf, uint16_t max_len) {
    char path[48];
    uint16_t rd;
    if (!buf || max_len == 0) return -1;
    build_scrap_path("TEXT.SCR", path, sizeof(path));
    if (os_file_size(path) <= 0) {
        buf[0] = '\0';
        return 0;
    }
    rd = os_file_read(path, (void __far *)buf, (uint16_t)(max_len - 1));
    buf[rd] = '\0';
    return (int)rd;
}

#pragma pack(push, 1)
typedef struct {
    char     magic[4];   /* "PSCR" */
    uint16_t w;
    uint16_t h;
} photo_scrap_hdr_t;
#pragma pack(pop)

int geos_scrap_write_photo(uint16_t w, uint16_t h, const uint8_t __far *bits, uint16_t byte_len) {
    char path[48];
    photo_scrap_hdr_t hdr;
    uint16_t wr;

    build_scrap_path("PHOTO.SCR", path, sizeof(path));
    hdr.magic[0] = 'P'; hdr.magic[1] = 'S'; hdr.magic[2] = 'C'; hdr.magic[3] = 'R';
    hdr.w = w;
    hdr.h = h;
    wr = os_file_write(path, (const void __far *)&hdr, sizeof(hdr));
    if (wr != sizeof(hdr)) return -1;
    if (byte_len > 0) {
        wr = os_file_append(path, (const void __far *)bits, byte_len);
        if (wr != byte_len) return -1;
    }
    return 0;
}

int geos_scrap_read_photo(uint16_t *out_w, uint16_t *out_h, uint8_t __far *bits, uint16_t max_len) {
    char path[48];
    photo_scrap_hdr_t hdr;
    uint16_t rd;

    build_scrap_path("PHOTO.SCR", path, sizeof(path));
    rd = os_file_read_offset(path, (void __far *)&hdr, sizeof(hdr), 0);
    if (rd != sizeof(hdr)) return -1;
    if (hdr.magic[0] != 'P' || hdr.magic[1] != 'S' ||
        hdr.magic[2] != 'C' || hdr.magic[3] != 'R') {
        return -2;
    }
    if (out_w) *out_w = hdr.w;
    if (out_h) *out_h = hdr.h;
    if (bits && max_len > 0) {
        rd = os_file_read_offset(path, (void __far *)bits, max_len, sizeof(hdr));
        return (int)rd;
    }
    return 0;
}

/* =========================================================================
 * Swap-on-Demand Screen Preservation for Desk Accessories
 * Priority: 1. Lo-tech EMS page (16 KB, instant!)
 *           2. XMS 2.0 Extended Memory (16 KB on 286+)
 *           3. Conventional RAM MCB segment (16 KB)
 *           4. Swap file in Scrap directory (RAM: or SYS:)
 * ========================================================================= */
int geos_swap_save(geos_swap_t *sw) {
    int page;
    uint16_t xh;
    uint16_t seg;

    g_memset(sw, 0, sizeof(*sw));
    sw->ems_page = -1;

    /* Priority 1: Lo-tech EMS (zero conventional RAM cost, instant) */
    if (os_ems_avail() > 0) {
        page = os_ems_alloc();
        if (page >= 0) {
            uint16_t frame_seg = os_ems_map(0, (uint16_t)page);
            if (frame_seg != 0) {
                g_fmemcpy(MK_FP(frame_seg, 0), geos_fb_ptr(), GEOS_FB_BYTES);
                sw->mode = 1;
                sw->ems_page = (int16_t)page;
                return 0;
            }
            os_ems_free((uint16_t)page);
        }
    }

    /* Priority 2: XMS 2.0 Extended Memory (286+ systems without EMS) */
    if (os_xms_avail() >= 16) {
        xh = os_xms_alloc(16);
        if (xh != 0) {
            os_xms_move_t req;
            req.length      = GEOS_FB_BYTES;
            req.src_handle  = 0;
            req.src_offset  = (uint32_t)geos_fb_ptr();
            req.dest_handle = xh;
            req.dest_offset = 0;
            if (os_xms_move((const os_xms_move_t __far *)&req) == 0) {
                sw->mode = 2;
                sw->xms_handle = xh;
                return 0;
            }
            os_xms_free(xh);
        }
    }

    /* Priority 3: Conventional MCB segment */
    seg = os_mem_alloc(GEOS_FB_PARAS);
    if (seg != 0) {
        g_fmemcpy(MK_FP(seg, 0), geos_fb_ptr(), GEOS_FB_BYTES);
        sw->mode = 3;
        sw->mcb_seg = seg;
        return 0;
    }

    /* Priority 4: Disk swap file */
    {
        char path[48];
        build_scrap_path("SWAP.TMP", path, sizeof(path));
        if (os_file_write(path, geos_fb_ptr(), GEOS_FB_BYTES) == GEOS_FB_BYTES) {
            sw->mode = 4;
            return 0;
        }
    }
    return -1;
}

void geos_swap_restore(geos_swap_t *sw) {
    if (!sw) return;

    if (sw->mode == 1 && sw->ems_page >= 0) {
        uint16_t frame_seg = os_ems_map(0, (uint16_t)sw->ems_page);
        if (frame_seg != 0) {
            g_fmemcpy(geos_fb_ptr(), MK_FP(frame_seg, 0), GEOS_FB_BYTES);
        }
        os_ems_free((uint16_t)sw->ems_page);
        sw->ems_page = -1;
    } else if (sw->mode == 2 && sw->xms_handle != 0) {
        os_xms_move_t req;
        req.length      = GEOS_FB_BYTES;
        req.src_handle  = sw->xms_handle;
        req.src_offset  = 0;
        req.dest_handle = 0;
        req.dest_offset = (uint32_t)geos_fb_ptr();
        os_xms_move((const os_xms_move_t __far *)&req);
        os_xms_free(sw->xms_handle);
        sw->xms_handle = 0;
    } else if (sw->mode == 3 && sw->mcb_seg != 0) {
        g_fmemcpy(geos_fb_ptr(), MK_FP(sw->mcb_seg, 0), GEOS_FB_BYTES);
        os_mem_free(sw->mcb_seg);
        sw->mcb_seg = 0;
    } else if (sw->mode == 4) {
        char path[48];
        build_scrap_path("SWAP.TMP", path, sizeof(path));
        os_file_read(path, geos_fb_ptr(), GEOS_FB_BYTES);
        os_file_delete(path);
    }

    sw->mode = 0;
    geos_bg_capture_all();
    geos_dirty_all();
    geos_flush();
}
