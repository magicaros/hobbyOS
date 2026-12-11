/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * hobbyOS Native 8086 Linker (LD.EXE)
 * Links one or more HOBO v1 (.O) relocatable objects into:
 *   -f bin : flat single-segment hobbyOS .BIN executable
 *   -f exe : small-model MS-DOS MZ .EXE executable (.text + DGROUP + SEG16 fixups)
 */

#include "asm.h"

/* =========================================================================
 * Linker Limits & Output Formats
 * ========================================================================= */
#define LD_FMT_BIN       0
#define LD_FMT_EXE       1

#define LD_MAX_OBJS        96
#define LD_MAX_INPUTS      32
#define LD_MAX_LIB_MEMBERS 128
#define LD_MAX_SYMS        4096
#define LD_SYM_POOL        16384u
#define LD_SYM_NO_NAME     0xFFFFu
#define LD_SYM_REF         0x80 /* internal flag: symbol referenced by a relocation */
#define LD_MAX_RELS        6144
#define LD_MAX_MZRELS      4096
#define LD_MAX_CSEGS       4
#define LD_SYM_NAME_LEN    32
#define LD_PATH_MAX        64

#define LD_TEXT_MAX        61440u            /* 60 KB per code segment */
#define LD_DATA_MAX        32768u            /* 32 KB combined .data */
#define LD_DEFAULT_STACK 4096u

/* MS-DOS MZ Executable Header (28 bytes) */
#pragma pack(push, 1)
typedef struct {
    uint16_t e_magic;     /* 0x5A4D ("MZ") */
    uint16_t e_cblp;      /* Bytes on last 512-byte page */
    uint16_t e_cp;        /* Total 512-byte pages */
    uint16_t e_crlc;      /* Number of relocation entries */
    uint16_t e_cparhdr;   /* Header size in paragraphs */
    uint16_t e_minalloc;  /* Minimum extra paragraphs */
    uint16_t e_maxalloc;  /* Maximum extra paragraphs */
    uint16_t e_ss;        /* Initial SS relative to load_seg */
    uint16_t e_sp;        /* Initial SP */
    uint16_t e_csum;      /* Checksum (0) */
    uint16_t e_ip;        /* Initial IP */
    uint16_t e_cs;        /* Initial CS relative to load_seg */
    uint16_t e_lfarlc;    /* File offset of relocation table (28) */
    uint16_t e_ovno;      /* Overlay number (0) */
} mz_header_t;

typedef struct {
    uint16_t offset;
    uint16_t segment;
} mz_reloc_t;
#pragma pack(pop)

/* Per-object metadata */
typedef struct {
    char     path[LD_PATH_MAX];
    uint16_t text_base;
    uint16_t text_size;
    uint16_t data_base;
    uint16_t data_size;
    uint16_t bss_base;
    uint16_t bss_size;
    uint16_t sym_base;
    uint16_t sym_count;
    uint8_t  text_cseg;   /* Code segment index (0..LD_MAX_CSEGS-1) */
} ld_obj_t;

/* Internal merged symbol entry (stored in far MCB segment) */
typedef struct {
    uint16_t name_off;    /* Offset in g_ld.sym_names, or LD_SYM_NO_NAME for locals */
    uint16_t value;       /* Section-relative value from .O */
    uint16_t final_off;   /* Resolved final offset */
    uint16_t final_seg;   /* Resolved relative segment (0 for .text, dgroup_para for DGROUP) */
    uint8_t  section;     /* HOBO_SEC_* */
    uint8_t  flags;       /* HOBO_SYM_* */
    uint8_t  obj_idx;     /* Owning object index */
    uint8_t  resolved;    /* 1 if resolved */
    int16_t  next_hash;   /* Global hash chain (-1 = end) */
} ld_sym_t;

/* Internal merged relocation entry (stored in far MCB segment) */
typedef struct {
    uint16_t offset;      /* Combined offset in .text or .data */
    uint16_t sym_idx;     /* Index into g_ld.syms[] */
    uint8_t  section;     /* HOBO_SEC_TEXT or HOBO_SEC_DATA */
    uint8_t  type;        /* HOBO_REL_* */
    int16_t  addend;      /* Signed addend */
    uint8_t  obj_idx;     /* Source object index for diagnostics */
    uint8_t  pad;
} ld_rel_t;

typedef struct {
    uint8_t  fmt;         /* LD_FMT_BIN or LD_FMT_EXE */
    uint8_t  verbose;
    uint8_t  do_map;
    uint8_t  has_entry;
    uint16_t base_addr;   /* -T base for -f bin (default 0x0000) */
    uint16_t stack_size;  /* -s stack size for -f exe (default 4096) */
    char     entry_sym[LD_SYM_NAME_LEN];
    char     out_path[LD_PATH_MAX];
    char     map_path[LD_PATH_MAX];

    uint16_t errors;
    uint16_t obj_count;
    ld_obj_t objs[LD_MAX_OBJS];

    uint16_t text_size;
    uint16_t data_size;
    uint16_t bss_size;

    /* Computed layout */
    uint16_t text_vma;
    uint16_t data_vma;
    uint16_t bss_vma;
    uint16_t text_paras;
    uint16_t dgroup_para;
    uint16_t entry_cs;
    uint16_t entry_ip;
    uint16_t init_sp;

    /* Multi-segment .text (1 segment for .BIN, up to LD_MAX_CSEGS for MZ .EXE) */
    uint8_t  cseg_count;
    uint16_t cseg_seg[LD_MAX_CSEGS];
    uint16_t cseg_size[LD_MAX_CSEGS];
    uint16_t cseg_para[LD_MAX_CSEGS];
    uint8_t __far *cseg_buf[LD_MAX_CSEGS];

    /* Far MCB buffers */
    uint16_t seg_text;
    uint16_t seg_data;
    uint16_t seg_syms;
    uint16_t seg_sympool;
    uint16_t seg_rels;
    uint16_t seg_mzrels;

    uint8_t __far    *buf_text;
    uint8_t __far    *buf_data;
    ld_sym_t __far   *syms;
    char __far       *sym_names;
    ld_rel_t __far   *rels;
    mz_reloc_t __far *mzrels;

    uint16_t sym_count;
    uint16_t sym_pool_used;
    uint16_t rel_count;
    uint16_t mzrel_count;
} ld_state_t;

static ld_state_t g_ld;
static int16_t    s_glob_head[256];

/* =========================================================================
 * Freestanding String & Formatting Helpers
 * ========================================================================= */
static int ld_strlen(const char *s) {
    int n = 0;
    while (s[n]) n++;
    return n;
}

static int ld_strcmp(const char *a, const char *b) {
    while (*a && *b && *a == *b) { a++; b++; }
    return (int)(uint8_t)*a - (int)(uint8_t)*b;
}

static int ld_stricmp(const char *a, const char *b) {
    uint8_t ca, cb;
    for (;;) {
        ca = (uint8_t)*a++;
        cb = (uint8_t)*b++;
        if (ca >= 'a' && ca <= 'z') ca = (uint8_t)(ca - 32);
        if (cb >= 'a' && cb <= 'z') cb = (uint8_t)(cb - 32);
        if (ca != cb || ca == 0) return (int)ca - (int)cb;
    }
}

static void ld_strcpy(char *dst, const char *src, int max_len) {
    int i = 0;
    while (i < max_len - 1 && src[i]) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static int far_strcmp_far(const char __far *a, const char __far *b) {
    while (*a && *b && *a == *b) { a++; b++; }
    return (int)(uint8_t)*a - (int)(uint8_t)*b;
}

static int far_strcmp_near(const char __far *a, const char *b) {
    while (*a && *b && *a == *b) { a++; b++; }
    return (int)(uint8_t)*a - (int)(uint8_t)*b;
}

static void far_strcpy_from_far(char __far *dst, const char __far *src, int max_len) {
    int i = 0;
    while (i < max_len - 1 && src[i]) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static void ld_print_uint(uint16_t v) {
    char buf[8];
    int i = 0;
    if (v == 0) { os_putc('0'); return; }
    while (v > 0) {
        buf[i++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    while (i > 0) os_putc(buf[--i]);
}

static void ld_print_hex8(uint8_t v) {
    static const char hex[] = "0123456789ABCDEF";
    os_putc(hex[(v >> 4) & 0xF]);
    os_putc(hex[v & 0xF]);
}

static void ld_print_hex16(uint16_t v) {
    ld_print_hex8((uint8_t)(v >> 8));
    ld_print_hex8((uint8_t)(v & 0xFF));
}

static void ld_print_far(const char __far *s) {
    while (*s) os_putc(*s++);
}

static void ld_error(const char *msg) {
    g_ld.errors++;
    os_puts("LD: error: ");
    os_puts(msg);
    os_putc('\n');
}

static void ld_error_s(const char *msg, const char *arg) {
    g_ld.errors++;
    os_puts("LD: error: ");
    os_puts(msg);
    os_puts(": ");
    os_puts(arg);
    os_putc('\n');
}

static void ld_error_sf(const char *msg, const char __far *arg) {
    g_ld.errors++;
    os_puts("LD: error: ");
    os_puts(msg);
    os_puts(": ");
    ld_print_far(arg);
    os_putc('\n');
}

static int parse_u16_arg(const char *s, uint16_t *out) {
    uint16_t v = 0;
    if (!s || !*s) return 0;
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s += 2;
        if (!*s) return 0;
        while (*s) {
            uint16_t d;
            if (*s >= '0' && *s <= '9') d = (uint16_t)(*s - '0');
            else if (*s >= 'a' && *s <= 'f') d = (uint16_t)(*s - 'a' + 10);
            else if (*s >= 'A' && *s <= 'F') d = (uint16_t)(*s - 'A' + 10);
            else return 0;
            v = (uint16_t)((v << 4) | d);
            s++;
        }
        *out = v;
        return 1;
    }
    while (*s) {
        if (*s < '0' || *s > '9') return 0;
        v = (uint16_t)(v * 10u + (uint16_t)(*s - '0'));
        s++;
    }
    *out = v;
    return 1;
}

/* =========================================================================
 * Global Symbol Hash Table
 * ========================================================================= */
static uint8_t hash_far(const char __far *s) {
    uint8_t h = 53;
    while (*s) {
        h = (uint8_t)(((h << 5) + h) ^ (uint8_t)*s++);
    }
    return h;
}

static uint8_t hash_near(const char *s) {
    uint8_t h = 53;
    while (*s) {
        h = (uint8_t)(((h << 5) + h) ^ (uint8_t)*s++);
    }
    return h;
}

static uint16_t ld_intern_sym_name(const char __far *src) {
    uint16_t start = g_ld.sym_pool_used;
    uint16_t i = 0;
    while (i < LD_SYM_NAME_LEN - 1 && src[i]) {
        if ((uint16_t)(start + i + 1u) >= LD_SYM_POOL) {
            ld_error("Symbol name pool full");
            return LD_SYM_NO_NAME;
        }
        g_ld.sym_names[start + i] = src[i];
        i++;
    }
    if ((uint16_t)(start + i) >= LD_SYM_POOL) {
        ld_error("Symbol name pool full");
        return LD_SYM_NO_NAME;
    }
    g_ld.sym_names[start + i] = '\0';
    g_ld.sym_pool_used = (uint16_t)(start + i + 1u);
    return start;
}

static int ld_find_global_far(const char __far *name) {
    uint8_t h = hash_far(name);
    int16_t idx = s_glob_head[h];
    char c0 = name[0];
    while (idx >= 0) {
        const char __far *sn = g_ld.sym_names + g_ld.syms[idx].name_off;
        if (sn[0] == c0 && far_strcmp_far(sn, name) == 0) {
            return (int)idx;
        }
        idx = g_ld.syms[idx].next_hash;
    }
    return -1;
}

static int ld_find_global_near(const char *name) {
    uint8_t h = hash_near(name);
    int16_t idx = s_glob_head[h];
    char c0 = name[0];
    while (idx >= 0) {
        const char __far *sn = g_ld.sym_names + g_ld.syms[idx].name_off;
        if (sn[0] == c0 && far_strcmp_near(sn, name) == 0) {
            return (int)idx;
        }
        idx = g_ld.syms[idx].next_hash;
    }
    return -1;
}

/* =========================================================================
 * Chunked Far File I/O Helpers
 * ========================================================================= */
static int read_chunked(const char *path, uint8_t __far *dst, uint16_t len, uint32_t off) {
    uint16_t done = 0;
    while (done < len) {
        uint16_t chunk = (uint16_t)(len - done);
        uint16_t rd;
        if (chunk > 4096u) chunk = 4096u;
        rd = os_file_read_offset(path, (void __far *)(dst + done), chunk, off + (uint32_t)done);
        if (rd == 0xFFFFu || rd != chunk) return 0;
        done = (uint16_t)(done + chunk);
    }
    return 1;
}

static int write_chunked(const char *path, const uint8_t __far *src, uint16_t len, uint32_t *off, int *started) {
    uint16_t done = 0;
    while (done < len) {
        uint16_t chunk = (uint16_t)(len - done);
        uint16_t wr;
        if (chunk > 4096u) chunk = 4096u;
        if (!(*started)) {
            os_file_delete(path);
            wr = os_file_write(path, (const void __far *)(src + done), chunk);
            *started = 1;
        } else {
            wr = os_file_write_offset(path, (const void __far *)(src + done), chunk, *off);
        }
        if (wr == 0xFFFFu || wr != chunk) return 0;
        *off += (uint32_t)chunk;
        done = (uint16_t)(done + chunk);
    }
    return 1;
}

static int write_zeros(const char *path, uint16_t count, uint32_t *off, int *started) {
    static uint8_t zbuf[64];
    uint16_t i;
    for (i = 0; i < 64; i++) zbuf[i] = 0;
    while (count > 0) {
        uint16_t n = (count > 64u) ? 64u : count;
        if (!write_chunked(path, (const uint8_t __far *)zbuf, n, off, started)) return 0;
        count = (uint16_t)(count - n);
    }
    return 1;
}

/* =========================================================================
 * Stage 1: Load & Merge HOBO v1 Object File (.O)
 * ========================================================================= */
static int ld_load_object_at(uint8_t obj_idx, const char *path, const char *display_name, uint32_t base_off) {
    hobo_header_t hdr;
    ld_obj_t *obj = &g_ld.objs[obj_idx];
    uint32_t off = base_off;
    uint16_t symtab_bytes, reltab_bytes;
    uint16_t seg_str = 0, seg_osym = 0, seg_orel = 0;
    char __far       *strtab = 0;
    hobo_sym_t __far *osyms  = 0;
    hobo_rel_t __far *orels  = 0;
    uint16_t i;

    ld_strcpy(obj->path, display_name, LD_PATH_MAX);

    if (base_off == 0 && os_file_size(path) < (long)sizeof(hobo_header_t)) {
        ld_error_s("Cannot open or invalid object file", display_name);
        return 0;
    }

    if (!read_chunked(path, (uint8_t __far *)&hdr, (uint16_t)sizeof(hdr), base_off)) {
        ld_error_s("Failed reading HOBO header", display_name);
        return 0;
    }

    if (hdr.magic[0] != HOBO_MAGIC_0 || hdr.magic[1] != HOBO_MAGIC_1 ||
        hdr.magic[2] != HOBO_MAGIC_2 || hdr.magic[3] != HOBO_MAGIC_3 ||
        hdr.version != HOBO_VERSION) {
        ld_error_s("Not a valid HOBO v1 object file", display_name);
        return 0;
    }

    /* Select (or allocate) a code segment with enough room for hdr.text_size */
    {
        uint8_t chosen = 0xFF;
        uint8_t c;
        for (c = 0; c < g_ld.cseg_count; c++) {
            if ((uint16_t)(g_ld.cseg_size[c] + hdr.text_size) >= g_ld.cseg_size[c] &&
                (uint16_t)(g_ld.cseg_size[c] + hdr.text_size) <= LD_TEXT_MAX) {
                chosen = c;
                break;
            }
        }
        if (chosen == 0xFF) {
            if (g_ld.fmt == LD_FMT_EXE && g_ld.cseg_count < LD_MAX_CSEGS && hdr.text_size <= LD_TEXT_MAX) {
                uint16_t seg = os_mem_alloc((uint16_t)(LD_TEXT_MAX >> 4));
                if (!seg) {
                    ld_error("Out of memory allocating extra code segment");
                    return 0;
                }
                chosen = g_ld.cseg_count++;
                g_ld.cseg_seg[chosen]  = seg;
                g_ld.cseg_buf[chosen]  = (uint8_t __far *)MK_FP(seg, 0);
                g_ld.cseg_size[chosen] = 0;
                g_ld.cseg_para[chosen] = 0;
            } else {
                ld_error("Combined .text exceeds segment capacity");
                return 0;
            }
        }
        obj->text_cseg = chosen;
        obj->text_base = g_ld.cseg_size[chosen];
    }
    if ((uint16_t)(g_ld.data_size + hdr.data_size) < g_ld.data_size ||
        (uint16_t)(g_ld.data_size + hdr.data_size) > LD_DATA_MAX) {
        ld_error("Combined .data exceeds 32 KB limit");
        return 0;
    }
    if ((uint16_t)(g_ld.sym_count + hdr.sym_count) > LD_MAX_SYMS) {
        ld_error("Combined symbol table full (max 4096)");
        return 0;
    }
    if ((uint16_t)(g_ld.rel_count + hdr.rel_count) > LD_MAX_RELS) {
        ld_error("Combined relocation table full (max 6144)");
        return 0;
    }

    obj->text_size = hdr.text_size;
    obj->data_base = g_ld.data_size;
    obj->data_size = hdr.data_size;
    obj->bss_base  = g_ld.bss_size;
    obj->bss_size  = hdr.bss_size;
    obj->sym_base  = g_ld.sym_count;
    obj->sym_count = hdr.sym_count;

    off = base_off + (uint32_t)sizeof(hobo_header_t);

    /* Read .text */
    if (hdr.text_size > 0) {
        if (!read_chunked(path, g_ld.cseg_buf[obj->text_cseg] + obj->text_base, hdr.text_size, off)) {
            ld_error_s("Failed reading .text section", display_name);
            return 0;
        }
        off += (uint32_t)hdr.text_size;
        g_ld.cseg_size[obj->text_cseg] = (uint16_t)(g_ld.cseg_size[obj->text_cseg] + hdr.text_size);
        g_ld.text_size = g_ld.cseg_size[0];
    }

    /* Read .data */
    if (hdr.data_size > 0) {
        if (!read_chunked(path, g_ld.buf_data + obj->data_base, hdr.data_size, off)) {
            ld_error_s("Failed reading .data section", path);
            return 0;
        }
        off += (uint32_t)hdr.data_size;
        g_ld.data_size = (uint16_t)(g_ld.data_size + hdr.data_size);
    }

    g_ld.bss_size = (uint16_t)(g_ld.bss_size + hdr.bss_size);

    /* Stream symtab & reltab in 512-byte chunks (zero temporary MCBs for sym/rel tables!) */
    symtab_bytes = (uint16_t)(hdr.sym_count * (uint16_t)sizeof(hobo_sym_t));
    reltab_bytes = (uint16_t)(hdr.rel_count * (uint16_t)sizeof(hobo_rel_t));

    if (hdr.strtab_size > 0 && hdr.sym_count > 0) {
        uint32_t str_off = off + (uint32_t)symtab_bytes + (uint32_t)reltab_bytes;
        seg_str = os_mem_alloc((uint16_t)((hdr.strtab_size + 15u) >> 4));
        if (!seg_str) {
            ld_error("Out of memory reading string table");
            return 0;
        }
        strtab = (char __far *)MK_FP(seg_str, 0);
        if (!read_chunked(path, (uint8_t __far *)strtab, hdr.strtab_size, str_off)) {
            os_mem_free(seg_str);
            ld_error_s("Failed reading string table", path);
            return 0;
        }
    }

    /* Import symbols into merged table (64 entries = 512 bytes per chunk) */
    {
        static hobo_sym_t s_osym_chunk[64];
        uint16_t sym_done = 0;
        while (sym_done < hdr.sym_count) {
            uint16_t n = (uint16_t)(hdr.sym_count - sym_done);
            uint16_t bytes;
            if (n > 64u) n = 64u;
            bytes = (uint16_t)(n * (uint16_t)sizeof(hobo_sym_t));
            if (!read_chunked(path, (uint8_t __far *)s_osym_chunk, bytes, off)) {
                if (seg_str) os_mem_free(seg_str);
                ld_error_s("Failed reading symbol table", path);
                return 0;
            }
            off += (uint32_t)bytes;
            for (i = 0; i < n; i++) {
                uint16_t dst_idx = g_ld.sym_count++;
                ld_sym_t __far *ds = &g_ld.syms[dst_idx];
                uint16_t noff = s_osym_chunk[i].name_off;

                ds->name_off = LD_SYM_NO_NAME;
                if ((s_osym_chunk[i].flags & (HOBO_SYM_GLOBAL | HOBO_SYM_EXTERN)) &&
                    strtab && noff < hdr.strtab_size) {
                    ds->name_off = ld_intern_sym_name(strtab + noff);
                }
                ds->value     = s_osym_chunk[i].value;
                ds->final_off = 0;
                ds->final_seg = 0;
                ds->section   = s_osym_chunk[i].section;
                ds->flags     = s_osym_chunk[i].flags;
                ds->obj_idx   = obj_idx;
                ds->resolved  = 0;
                ds->next_hash = -1;

                /* Register defined GLOBAL symbols in global hash table */
                if ((ds->flags & HOBO_SYM_GLOBAL) && !(ds->flags & HOBO_SYM_EXTERN) &&
                    ds->name_off != LD_SYM_NO_NAME) {
                    const char __far *sn = g_ld.sym_names + ds->name_off;
                    int existing = ld_find_global_far(sn);
                    if (existing >= 0) {
                        ld_error_sf("Duplicate global symbol", sn);
                    } else {
                        uint8_t h = hash_far(sn);
                        ds->next_hash = s_glob_head[h];
                        s_glob_head[h] = (int16_t)dst_idx;
                    }
                }
            }
            sym_done = (uint16_t)(sym_done + n);
        }
    }

    if (seg_str) {
        os_mem_free(seg_str);
        seg_str = 0;
        strtab  = 0;
    }

    /* Import relocations into merged table (64 entries = 512 bytes per chunk) */
    {
        static hobo_rel_t s_orel_chunk[64];
        uint16_t rel_done = 0;
        while (rel_done < hdr.rel_count) {
            uint16_t n = (uint16_t)(hdr.rel_count - rel_done);
            uint16_t bytes;
            if (n > 64u) n = 64u;
            bytes = (uint16_t)(n * (uint16_t)sizeof(hobo_rel_t));
            if (!read_chunked(path, (uint8_t __far *)s_orel_chunk, bytes, off)) {
                ld_error_s("Failed reading relocation table", path);
                return 0;
            }
            off += (uint32_t)bytes;
            for (i = 0; i < n; i++) {
                uint16_t ridx = g_ld.rel_count++;
                ld_rel_t __far *dr = &g_ld.rels[ridx];
                uint16_t sec_base = (s_orel_chunk[i].section == HOBO_SEC_DATA) ? obj->data_base : obj->text_base;

                dr->offset  = (uint16_t)(sec_base + s_orel_chunk[i].offset);
                dr->sym_idx = (uint16_t)(obj->sym_base + s_orel_chunk[i].sym_idx);
                dr->section = s_orel_chunk[i].section;
                dr->type    = s_orel_chunk[i].type;
                dr->addend  = s_orel_chunk[i].addend;
                dr->obj_idx = obj_idx;
                dr->pad     = 0;
                if (dr->sym_idx < g_ld.sym_count) {
                    g_ld.syms[dr->sym_idx].flags |= LD_SYM_REF;
                }
            }
            rel_done = (uint16_t)(rel_done + n);
        }
    }

    (void)seg_osym;
    (void)seg_orel;
    (void)osyms;
    (void)orels;
    return (g_ld.errors == 0);
}

/* =========================================================================
 * Stage 1b: Selective HLIB v1 Archive Loading
 * ========================================================================= */
static int ld_is_needed_extern(const char __far *sym_name) {
    uint16_t i;
    if (ld_find_global_far(sym_name) >= 0) return 0;
    if (g_ld.has_entry && far_strcmp_near(sym_name, g_ld.entry_sym) == 0) return 1;
    for (i = 0; i < g_ld.sym_count; i++) {
        if ((g_ld.syms[i].flags & (HOBO_SYM_EXTERN | LD_SYM_REF)) == (HOBO_SYM_EXTERN | LD_SYM_REF) &&
            g_ld.syms[i].name_off != LD_SYM_NO_NAME &&
            far_strcmp_far(g_ld.sym_names + g_ld.syms[i].name_off, sym_name) == 0) {
            return 1;
        }
    }
    return 0;
}

static int ld_load_archive(const char *lib_path) {
    hlib_header_t hdr;
    uint16_t dir_bytes, sym_bytes;
    uint16_t seg_dir = 0, seg_sym = 0, seg_str = 0;
    hlib_member_t __far *lmembers = 0;
    hlib_sym_t    __far *lsyms    = 0;
    char          __far *lstr     = 0;
    static uint8_t s_loaded[LD_MAX_LIB_MEMBERS];
    uint16_t i, s;
    int pulled, ok = 1;

    if (!read_chunked(lib_path, (uint8_t __far *)&hdr, (uint16_t)sizeof(hdr), 0)) {
        ld_error_s("Failed reading HLIB header", lib_path);
        return 0;
    }
    if (hdr.magic[0] != HLIB_MAGIC_0 || hdr.magic[1] != HLIB_MAGIC_1 ||
        hdr.magic[2] != HLIB_MAGIC_2 || hdr.magic[3] != HLIB_MAGIC_3 ||
        hdr.version != HLIB_VERSION) {
        ld_error_s("Not a valid HLIB v1 archive", lib_path);
        return 0;
    }
    if (hdr.member_count == 0 || hdr.sym_count == 0) return 1;
    if (hdr.member_count > LD_MAX_LIB_MEMBERS) {
        ld_error_s("Archive has too many members (max 128)", lib_path);
        return 0;
    }

    dir_bytes = (uint16_t)(hdr.member_count * (uint16_t)sizeof(hlib_member_t));
    sym_bytes = (uint16_t)(hdr.sym_count * (uint16_t)sizeof(hlib_sym_t));

    seg_dir = os_mem_alloc((uint16_t)((dir_bytes + 15u) >> 4));
    seg_sym = os_mem_alloc((uint16_t)((sym_bytes + 15u) >> 4));
    if (hdr.strtab_size > 0) {
        seg_str = os_mem_alloc((uint16_t)((hdr.strtab_size + 15u) >> 4));
    }
    if (!seg_dir || !seg_sym || (hdr.strtab_size > 0 && !seg_str)) {
        if (seg_str) os_mem_free(seg_str);
        if (seg_sym) os_mem_free(seg_sym);
        if (seg_dir) os_mem_free(seg_dir);
        ld_error("Out of memory reading archive index");
        return 0;
    }

    lmembers = (hlib_member_t __far *)MK_FP(seg_dir, 0);
    lsyms    = (hlib_sym_t    __far *)MK_FP(seg_sym, 0);
    lstr     = (char          __far *)MK_FP(seg_str, 0);

    if (!read_chunked(lib_path, (uint8_t __far *)lmembers, dir_bytes, hdr.dir_off) ||
        !read_chunked(lib_path, (uint8_t __far *)lsyms, sym_bytes, hdr.sym_off) ||
        (hdr.strtab_size > 0 &&
         !read_chunked(lib_path, (uint8_t __far *)lstr, hdr.strtab_size,
                       hdr.sym_off + (uint32_t)sym_bytes))) {
        os_mem_free(seg_dir);
        os_mem_free(seg_sym);
        if (seg_str) os_mem_free(seg_str);
        ld_error_s("Failed reading archive index", lib_path);
        return 0;
    }

    for (i = 0; i < hdr.member_count; i++) s_loaded[i] = 0;

    /* Fixed-point selective member resolution */
    do {
        pulled = 0;
        for (s = 0; s < hdr.sym_count; s++) {
            uint16_t midx = lsyms[s].member_idx;
            const char __far *sname;
            if (midx >= hdr.member_count || s_loaded[midx]) continue;
            if (lsyms[s].name_off >= hdr.strtab_size) continue;
            sname = lstr + lsyms[s].name_off;
            if (ld_is_needed_extern(sname)) {
                char dname[HLIB_NAME_LEN];
                uint16_t k;
                for (k = 0; k < HLIB_NAME_LEN - 1 && lmembers[midx].name[k]; k++) {
                    dname[k] = lmembers[midx].name[k];
                }
                dname[k] = '\0';

                if (g_ld.obj_count >= LD_MAX_OBJS) {
                    ld_error("Too many linked object members (max 96)");
                    ok = 0;
                    break;
                }
                if (!ld_load_object_at((uint8_t)g_ld.obj_count, lib_path, dname, lmembers[midx].offset)) {
                    ok = 0;
                    break;
                }
                g_ld.obj_count++;
                s_loaded[midx] = 1;
                pulled = 1;
            }
        }
    } while (ok && pulled);

    if (seg_str) os_mem_free(seg_str);
    os_mem_free(seg_sym);
    os_mem_free(seg_dir);
    return ok && (g_ld.errors == 0);
}

/* =========================================================================
 * Stage 2: Layout Computation & Symbol Resolution
 * ========================================================================= */
static int resolve_builtin_sym(const char __far *name, uint16_t __far *out_off, uint16_t __far *out_seg) {
    if (far_strcmp_near(name, "__text_start") == 0) {
        *out_off = g_ld.text_vma;
        *out_seg = 0;
        return 1;
    }
    if (far_strcmp_near(name, "__text_end") == 0) {
        *out_off = (uint16_t)(g_ld.text_vma + g_ld.text_size);
        *out_seg = 0;
        return 1;
    }
    if (far_strcmp_near(name, "__data_start") == 0) {
        *out_off = g_ld.data_vma;
        *out_seg = g_ld.dgroup_para;
        return 1;
    }
    if (far_strcmp_near(name, "__bss_start") == 0) {
        *out_off = g_ld.bss_vma;
        *out_seg = g_ld.dgroup_para;
        return 1;
    }
    if (far_strcmp_near(name, "__bss_end") == 0) {
        *out_off = (uint16_t)(g_ld.bss_vma + g_ld.bss_size);
        *out_seg = g_ld.dgroup_para;
        return 1;
    }
    return 0;
}

static int ld_layout_and_resolve(void) {
    uint16_t i;

    if (g_ld.fmt == LD_FMT_BIN) {
        g_ld.text_vma     = g_ld.base_addr;
        g_ld.data_vma     = (uint16_t)(g_ld.text_vma + g_ld.cseg_size[0]);
        g_ld.bss_vma      = (uint16_t)(g_ld.data_vma + g_ld.data_size);
        g_ld.text_paras   = 0;
        g_ld.dgroup_para  = 0;
        g_ld.cseg_para[0] = 0;
        g_ld.entry_cs     = 0;
        g_ld.entry_ip     = g_ld.text_vma;
        g_ld.init_sp      = 0xFEFEu;
    } else {
        /* MZ .EXE: 1..LD_MAX_CSEGS paragraph-aligned code segments + DGROUP (.data+.bss+stack) */
        uint16_t bss_end, cur_para = 0;
        uint8_t c;
        g_ld.text_vma = 0x0000u;
        for (c = 0; c < g_ld.cseg_count; c++) {
            uint16_t paras = (uint16_t)((g_ld.cseg_size[c] + 15u) >> 4);
            if (paras == 0) paras = 1;
            g_ld.cseg_para[c] = cur_para;
            cur_para = (uint16_t)(cur_para + paras);
        }
        g_ld.text_paras  = cur_para;
        g_ld.dgroup_para = cur_para;
        g_ld.data_vma    = 0x0000u;
        g_ld.bss_vma     = g_ld.data_size;
        bss_end = (uint16_t)((g_ld.bss_vma + g_ld.bss_size + 1u) & 0xFFFEu);
        if ((uint16_t)(bss_end + g_ld.stack_size) < bss_end ||
            (uint16_t)(bss_end + g_ld.stack_size) > 0xFE00u) {
            ld_error("DGROUP (.data + .bss + stack) exceeds 64 KB MZ segment");
            return 0;
        }
        g_ld.init_sp  = (uint16_t)((bss_end + g_ld.stack_size) & 0xFFFEu);
        g_ld.entry_cs = 0;
        g_ld.entry_ip = 0x0000u;
    }

    /* Pass A: Compute final addresses for all defined (non-extern) symbols */
    for (i = 0; i < g_ld.sym_count; i++) {
        ld_sym_t __far *s = &g_ld.syms[i];
        ld_obj_t *obj = &g_ld.objs[s->obj_idx];
        if (s->flags & HOBO_SYM_EXTERN) continue;

        if (s->section == HOBO_SEC_TEXT) {
            s->final_off = (uint16_t)(g_ld.text_vma + obj->text_base + s->value);
            s->final_seg = g_ld.cseg_para[obj->text_cseg];
        } else if (s->section == HOBO_SEC_DATA) {
            s->final_off = (uint16_t)(g_ld.data_vma + obj->data_base + s->value);
            s->final_seg = g_ld.dgroup_para;
        } else if (s->section == HOBO_SEC_BSS) {
            s->final_off = (uint16_t)(g_ld.bss_vma + obj->bss_base + s->value);
            s->final_seg = g_ld.dgroup_para;
        } else {
            s->final_off = s->value;
            s->final_seg = 0;
        }
        s->resolved = 1;
    }

    /* Pass B: Resolve all referenced EXTERN symbols against global table or linker builtins */
    for (i = 0; i < g_ld.sym_count; i++) {
        ld_sym_t __far *s = &g_ld.syms[i];
        int gidx;
        if (!(s->flags & HOBO_SYM_EXTERN)) continue;
        if (!(s->flags & LD_SYM_REF)) continue;

        if (s->name_off == LD_SYM_NO_NAME) continue;
        gidx = ld_find_global_far(g_ld.sym_names + s->name_off);
        if (gidx >= 0) {
            s->final_off = g_ld.syms[gidx].final_off;
            s->final_seg = g_ld.syms[gidx].final_seg;
            s->section   = g_ld.syms[gidx].section;
            s->resolved  = 1;
        } else if (resolve_builtin_sym(g_ld.sym_names + s->name_off, &s->final_off, &s->final_seg)) {
            s->resolved = 1;
        } else {
            ld_error_sf("Undefined external symbol", g_ld.sym_names + s->name_off);
        }
    }

    /* Resolve entry point for -f exe (or validate -e if given) */
    if (g_ld.has_entry) {
        int eidx = ld_find_global_near(g_ld.entry_sym);
        if (eidx < 0) {
            ld_error_s("Entry symbol not found (must be GLOBAL)", g_ld.entry_sym);
        } else if (g_ld.syms[eidx].section != HOBO_SEC_TEXT) {
            ld_error_s("Entry symbol is not in .text section", g_ld.entry_sym);
        } else {
            g_ld.entry_cs = g_ld.syms[eidx].final_seg;
            g_ld.entry_ip = g_ld.syms[eidx].final_off;
        }
    } else if (g_ld.fmt == LD_FMT_EXE) {
        int eidx = ld_find_global_near("_start");
        if (eidx < 0) eidx = ld_find_global_near("_ustart");
        if (eidx >= 0 && g_ld.syms[eidx].section == HOBO_SEC_TEXT) {
            g_ld.entry_cs = g_ld.syms[eidx].final_seg;
            g_ld.entry_ip = g_ld.syms[eidx].final_off;
        }
    }

    return (g_ld.errors == 0);
}

/* =========================================================================
 * Stage 3: Apply Relocations
 * ========================================================================= */
static int ld_apply_relocs(void) {
    uint16_t i;
    g_ld.mzrel_count = 0;

    /* Allocate MZ relocation table on demand (reusing sympool's 16 KB if no .map) */
    if (g_ld.fmt == LD_FMT_EXE && !g_ld.seg_mzrels) {
        uint16_t p_mzrels = (uint16_t)((LD_MAX_MZRELS * (uint16_t)sizeof(mz_reloc_t) + 15u) >> 4);
        if (!g_ld.do_map && g_ld.seg_sympool) {
            os_mem_free(g_ld.seg_sympool);
            g_ld.seg_sympool = 0;
            g_ld.sym_names   = 0;
        }
        g_ld.seg_mzrels = os_mem_alloc(p_mzrels);
        if (!g_ld.seg_mzrels) {
            ld_error("Out of memory allocating MZ relocation table");
            return 0;
        }
        g_ld.mzrels = (mz_reloc_t __far *)MK_FP(g_ld.seg_mzrels, 0);
    }

    for (i = 0; i < g_ld.rel_count; i++) {
        ld_rel_t __far *r = &g_ld.rels[i];
        ld_sym_t __far *s = &g_ld.syms[r->sym_idx];
        uint8_t __far  *buf;
        uint16_t sec_limit, site_vma, target_val;

        if (!s->resolved) continue;

        if (r->section == HOBO_SEC_TEXT) {
            uint8_t c = g_ld.objs[r->obj_idx].text_cseg;
            buf       = g_ld.cseg_buf[c];
            sec_limit = g_ld.cseg_size[c];
            site_vma  = (uint16_t)(g_ld.text_vma + r->offset);
        } else if (r->section == HOBO_SEC_DATA) {
            buf       = g_ld.buf_data;
            sec_limit = g_ld.data_size;
            site_vma  = (uint16_t)(g_ld.data_vma + r->offset);
        } else {
            ld_error("Relocation in invalid section");
            continue;
        }

        target_val = (uint16_t)(s->final_off + (uint16_t)r->addend);

        if (r->type == HOBO_REL_ABS16) {
            if ((uint16_t)(r->offset + 2u) > sec_limit) {
                ld_error("ABS16 relocation offset out of bounds");
                continue;
            }
            buf[r->offset]     = (uint8_t)(target_val & 0xFF);
            buf[r->offset + 1] = (uint8_t)((target_val >> 8) & 0xFF);
        } else if (r->type == HOBO_REL_REL16) {
            int16_t disp;
            if ((uint16_t)(r->offset + 2u) > sec_limit) {
                ld_error("REL16 relocation offset out of bounds");
                continue;
            }
            disp = (int16_t)(target_val - (uint16_t)(site_vma + 2u));
            buf[r->offset]     = (uint8_t)((uint16_t)disp & 0xFF);
            buf[r->offset + 1] = (uint8_t)(((uint16_t)disp >> 8) & 0xFF);
        } else if (r->type == HOBO_REL_REL8) {
            int16_t disp;
            if ((uint16_t)(r->offset + 1u) > sec_limit) {
                ld_error("REL8 relocation offset out of bounds");
                continue;
            }
            disp = (int16_t)(target_val - (uint16_t)(site_vma + 1u));
            if (disp < -128 || disp > 127) {
                if (g_ld.sym_names && s->name_off != LD_SYM_NO_NAME)
                    ld_error_sf("REL8 relocation out of range for symbol", g_ld.sym_names + s->name_off);
                else
                    ld_error("REL8 relocation out of range for local symbol");
                continue;
            }
            buf[r->offset] = (uint8_t)(disp & 0xFF);
        } else if (r->type == HOBO_REL_SEG16) {
            if (g_ld.fmt != LD_FMT_EXE) {
                if (g_ld.sym_names && s->name_off != LD_SYM_NO_NAME)
                    ld_error_sf("SEG16 relocation requires -f exe output", g_ld.sym_names + s->name_off);
                else
                    ld_error("SEG16 relocation requires -f exe output");
                continue;
            }
            if ((uint16_t)(r->offset + 2u) > sec_limit) {
                ld_error("SEG16 relocation offset out of bounds");
                continue;
            }
            if (g_ld.mzrel_count >= LD_MAX_MZRELS) {
                ld_error("MZ relocation table full (max 4096)");
                continue;
            }
            buf[r->offset]     = (uint8_t)(s->final_seg & 0xFF);
            buf[r->offset + 1] = (uint8_t)((s->final_seg >> 8) & 0xFF);
            g_ld.mzrels[g_ld.mzrel_count].offset  = r->offset;
            g_ld.mzrels[g_ld.mzrel_count].segment = (r->section == HOBO_SEC_DATA)
                ? g_ld.dgroup_para : g_ld.cseg_para[g_ld.objs[r->obj_idx].text_cseg];
            g_ld.mzrel_count++;
        } else {
            ld_error("Unknown HOBO relocation type");
        }
    }

    return (g_ld.errors == 0);
}

/* =========================================================================
 * Stage 4: Output Writers (.BIN, MZ .EXE, and .MAP)
 * ========================================================================= */
static int ld_write_bin(const char *path) {
    uint32_t off = 0;
    int started = 0;
    if (g_ld.text_size == 0 && g_ld.data_size == 0) {
        os_file_delete(path);
        os_file_write(path, (const void __far *)g_ld.buf_text, 0);
        return 1;
    }
    if (g_ld.text_size > 0) {
        if (!write_chunked(path, g_ld.buf_text, g_ld.text_size, &off, &started)) return 0;
    }
    if (g_ld.data_size > 0) {
        if (!write_chunked(path, g_ld.buf_data, g_ld.data_size, &off, &started)) return 0;
    }
    return 1;
}

static int ld_write_exe(const char *path) {
    mz_header_t hdr;
    uint32_t off = 0;
    int started = 0;
    uint16_t rel_bytes = (uint16_t)(g_ld.mzrel_count * (uint16_t)sizeof(mz_reloc_t));
    uint16_t hdr_bytes = (uint16_t)(((uint16_t)sizeof(mz_header_t) + rel_bytes + 15u) & 0xFFF0u);
    uint16_t hdr_pad;
    uint16_t pages, rem;
    uint16_t minalloc_bytes;
    uint8_t c;

    if (hdr_bytes < 32u) hdr_bytes = 32u;
    hdr_pad = (uint16_t)(hdr_bytes - (uint16_t)sizeof(mz_header_t) - rel_bytes);

    /* Compute 512-byte MZ page count (e_cp) and last-page remainder (e_cblp) across all code segs + DGROUP */
    pages = (uint16_t)(hdr_bytes >> 9);
    rem   = (uint16_t)(hdr_bytes & 511u);
    for (c = 0; c < g_ld.cseg_count; c++) {
        uint16_t paras = (uint16_t)((g_ld.cseg_size[c] + 15u) >> 4);
        uint16_t padded;
        if (paras == 0) paras = 1;
        padded = (uint16_t)(paras << 4);
        pages = (uint16_t)(pages + (padded >> 9));
        rem   = (uint16_t)(rem + (padded & 511u));
        if (rem >= 512u) { pages++; rem = (uint16_t)(rem - 512u); }
    }
    pages = (uint16_t)(pages + (g_ld.data_size >> 9));
    rem   = (uint16_t)(rem + (g_ld.data_size & 511u));
    if (rem >= 512u) { pages++; rem = (uint16_t)(rem - 512u); }

    minalloc_bytes = (uint16_t)(g_ld.bss_size + g_ld.stack_size);

    hdr.e_magic    = 0x5A4Du;
    hdr.e_cblp     = rem;
    hdr.e_cp       = (uint16_t)(pages + (rem > 0 ? 1u : 0u));
    hdr.e_crlc     = g_ld.mzrel_count;
    hdr.e_cparhdr  = (uint16_t)(hdr_bytes >> 4);
    hdr.e_minalloc = (uint16_t)((minalloc_bytes + 15u) >> 4);
    hdr.e_maxalloc = 0xFFFFu;
    hdr.e_ss       = g_ld.dgroup_para;
    hdr.e_sp       = g_ld.init_sp;
    hdr.e_csum     = 0;
    hdr.e_ip       = g_ld.entry_ip;
    hdr.e_cs       = g_ld.entry_cs;
    hdr.e_lfarlc   = (uint16_t)sizeof(mz_header_t);
    hdr.e_ovno     = 0;

    if (!write_chunked(path, (const uint8_t __far *)&hdr, (uint16_t)sizeof(hdr), &off, &started)) return 0;
    if (rel_bytes > 0) {
        if (!write_chunked(path, (const uint8_t __far *)g_ld.mzrels, rel_bytes, &off, &started)) return 0;
    }
    if (hdr_pad > 0) {
        if (!write_zeros(path, hdr_pad, &off, &started)) return 0;
    }
    for (c = 0; c < g_ld.cseg_count; c++) {
        uint16_t paras = (uint16_t)((g_ld.cseg_size[c] + 15u) >> 4);
        uint16_t padded, pad;
        if (paras == 0) paras = 1;
        padded = (uint16_t)(paras << 4);
        pad    = (uint16_t)(padded - g_ld.cseg_size[c]);
        if (g_ld.cseg_size[c] > 0) {
            if (!write_chunked(path, g_ld.cseg_buf[c], g_ld.cseg_size[c], &off, &started)) return 0;
        }
        if (pad > 0) {
            if (!write_zeros(path, pad, &off, &started)) return 0;
        }
    }
    if (g_ld.data_size > 0) {
        if (!write_chunked(path, g_ld.buf_data, g_ld.data_size, &off, &started)) return 0;
    }
    return 1;
}

/* Buffered Map File Writer (-m) */
#define MAP_BUF_SZ 512
static uint8_t  s_map_buf[MAP_BUF_SZ];
static uint16_t s_map_pos;
static uint32_t s_map_off;
static int      s_map_started;

static void map_flush(void) {
    if (s_map_pos == 0) return;
    write_chunked(g_ld.map_path, (const uint8_t __far *)s_map_buf, s_map_pos, &s_map_off, &s_map_started);
    s_map_pos = 0;
}

static void map_putc(char c) {
    if (s_map_pos >= MAP_BUF_SZ) map_flush();
    s_map_buf[s_map_pos++] = (uint8_t)c;
}

static void map_puts(const char *s) {
    while (*s) map_putc(*s++);
}

static void map_putsf(const char __far *s) {
    while (*s) map_putc(*s++);
}

static void map_hex16(uint16_t v) {
    static const char hex[] = "0123456789ABCDEF";
    map_putc(hex[(v >> 12) & 0xF]);
    map_putc(hex[(v >> 8) & 0xF]);
    map_putc(hex[(v >> 4) & 0xF]);
    map_putc(hex[v & 0xF]);
}

static void map_uint(uint16_t v) {
    char buf[8];
    int i = 0;
    if (v == 0) { map_putc('0'); return; }
    while (v > 0) { buf[i++] = (char)('0' + (v % 10u)); v /= 10u; }
    while (i > 0) map_putc(buf[--i]);
}

static void ld_write_map(void) {
    uint16_t i;
    s_map_pos = 0;
    s_map_off = 0;
    s_map_started = 0;

    map_puts("hobbyOS Linker Map - ");
    map_puts(g_ld.out_path);
    map_puts(g_ld.fmt == LD_FMT_EXE ? " (MZ EXE)\r\n" : " (FLAT BIN)\r\n");
    map_puts("========================================\r\n");
    map_puts("Sections:\r\n");
    map_puts("  .text  seg="); map_hex16(0); map_puts(" off="); map_hex16(g_ld.text_vma);
    map_puts(" size="); map_uint(g_ld.text_size); map_puts("\r\n");
    map_puts("  .data  seg="); map_hex16(g_ld.dgroup_para); map_puts(" off="); map_hex16(g_ld.data_vma);
    map_puts(" size="); map_uint(g_ld.data_size); map_puts("\r\n");
    map_puts("  .bss   seg="); map_hex16(g_ld.dgroup_para); map_puts(" off="); map_hex16(g_ld.bss_vma);
    map_puts(" size="); map_uint(g_ld.bss_size); map_puts("\r\n");
    if (g_ld.fmt == LD_FMT_EXE) {
        map_puts("  entry  CS:IP=0000:"); map_hex16(g_ld.entry_ip);
        map_puts("  SS:SP="); map_hex16(g_ld.dgroup_para); map_putc(':'); map_hex16(g_ld.init_sp);
        map_puts("  mzrels="); map_uint(g_ld.mzrel_count); map_puts("\r\n");
    }
    map_puts("\r\nGlobal Symbols:\r\n");
    for (i = 0; i < g_ld.sym_count; i++) {
        ld_sym_t __far *s = &g_ld.syms[i];
        if ((s->flags & HOBO_SYM_GLOBAL) && !(s->flags & HOBO_SYM_EXTERN) &&
            s->name_off != LD_SYM_NO_NAME) {
            map_puts("  ");
            map_hex16(s->final_seg);
            map_putc(':');
            map_hex16(s->final_off);
            map_puts("  ");
            map_putsf(g_ld.sym_names + s->name_off);
            map_puts("\r\n");
        }
    }
    map_flush();
}

/* =========================================================================
 * CLI & Entry Point
 * ========================================================================= */
static void print_usage(void) {
    os_puts("hobbyOS 8086 Linker (LD.EXE) v1.0\n");
    os_puts("Usage: ld [options] <obj1.o> [obj2.o ...]\n");
    os_puts("Options:\n");
    os_puts("  -f bin|exe   Output format: bin (default) or exe (MZ)\n");
    os_puts("  -o <file>    Output file path\n");
    os_puts("  -e <sym>     Entry point symbol (default: _start/_ustart/0)\n");
    os_puts("  -T <addr>    Base address for -f bin (hex 0x... or dec)\n");
    os_puts("  -s <bytes>   Stack size for -f exe (default: 4096)\n");
    os_puts("  -m <file>    Write link map file\n");
    os_puts("  -v           Verbose summary\n");
    os_puts("  -h, /?       Show this help\n");
}

static void make_default_out(const char *in_path, uint8_t fmt, char *out, int max_len) {
    int i, dot = -1;
    ld_strcpy(out, in_path, max_len);
    for (i = 0; out[i]; i++) {
        if (out[i] == '.') dot = i;
        else if (out[i] == '/' || out[i] == '\\' || out[i] == ':') dot = -1;
    }
    if (dot >= 0) out[dot] = '\0';
    i = ld_strlen(out);
    if (fmt == LD_FMT_EXE) {
        if (i + 4 < max_len) { out[i++] = '.'; out[i++] = 'E'; out[i++] = 'X'; out[i++] = 'E'; out[i] = '\0'; }
    } else {
        if (i + 4 < max_len) { out[i++] = '.'; out[i++] = 'B'; out[i++] = 'I'; out[i++] = 'N'; out[i] = '\0'; }
    }
}

static int alloc_buffers(void) {
    uint16_t p_text   = (uint16_t)(LD_TEXT_MAX >> 4);
    uint16_t p_data   = (uint16_t)(LD_DATA_MAX >> 4);
    uint16_t p_syms   = (uint16_t)((LD_MAX_SYMS * (uint16_t)sizeof(ld_sym_t) + 15u) >> 4);
    uint16_t p_spool  = (uint16_t)(LD_SYM_POOL >> 4);
    uint16_t p_rels   = (uint16_t)((LD_MAX_RELS * (uint16_t)sizeof(ld_rel_t) + 15u) >> 4);

    g_ld.seg_text    = os_mem_alloc(p_text);
    g_ld.seg_data    = os_mem_alloc(p_data);
    g_ld.seg_syms    = os_mem_alloc(p_syms);
    g_ld.seg_sympool = os_mem_alloc(p_spool);
    g_ld.seg_rels    = os_mem_alloc(p_rels);
    g_ld.seg_mzrels  = 0;

    if (!g_ld.seg_text || !g_ld.seg_data || !g_ld.seg_syms ||
        !g_ld.seg_sympool || !g_ld.seg_rels) {
        os_puts("LD: Out of conventional memory\n");
        return 0;
    }

    g_ld.buf_text  = (uint8_t __far *)MK_FP(g_ld.seg_text, 0);
    g_ld.buf_data  = (uint8_t __far *)MK_FP(g_ld.seg_data, 0);
    g_ld.syms      = (ld_sym_t __far *)MK_FP(g_ld.seg_syms, 0);
    g_ld.sym_names = (char __far *)MK_FP(g_ld.seg_sympool, 0);
    g_ld.rels      = (ld_rel_t __far *)MK_FP(g_ld.seg_rels, 0);
    g_ld.mzrels    = 0;

    g_ld.cseg_count   = 1;
    g_ld.cseg_seg[0]  = g_ld.seg_text;
    g_ld.cseg_buf[0]  = g_ld.buf_text;
    g_ld.cseg_size[0] = 0;
    g_ld.cseg_para[0] = 0;
    return 1;
}

static void free_buffers(void) {
    uint8_t c;
    for (c = 1; c < g_ld.cseg_count; c++) {
        if (g_ld.cseg_seg[c]) os_mem_free(g_ld.cseg_seg[c]);
    }
    if (g_ld.seg_text)    os_mem_free(g_ld.seg_text);
    if (g_ld.seg_data)    os_mem_free(g_ld.seg_data);
    if (g_ld.seg_syms)    os_mem_free(g_ld.seg_syms);
    if (g_ld.seg_sympool) os_mem_free(g_ld.seg_sympool);
    if (g_ld.seg_rels)    os_mem_free(g_ld.seg_rels);
    if (g_ld.seg_mzrels)  os_mem_free(g_ld.seg_mzrels);
}

int app_main(void) {
    char args[256];
    char *argv[40];
    char *in_files[LD_MAX_INPUTS];
    int argc = 0, in_count = 0, i;
    int ok = 0;

    g_ld.fmt        = LD_FMT_BIN;
    g_ld.verbose    = 0;
    g_ld.do_map     = 0;
    g_ld.has_entry  = 0;
    g_ld.base_addr  = 0;
    g_ld.stack_size = LD_DEFAULT_STACK;
    g_ld.entry_sym[0] = '\0';
    g_ld.out_path[0]  = '\0';
    g_ld.map_path[0]  = '\0';
    g_ld.errors     = 0;
    g_ld.obj_count  = 0;
    g_ld.text_size  = 0;
    g_ld.data_size  = 0;
    g_ld.bss_size   = 0;
    g_ld.sym_count     = 0;
    g_ld.sym_pool_used = 0;
    g_ld.rel_count     = 0;
    g_ld.mzrel_count = 0;

    for (i = 0; i < 256; i++) s_glob_head[i] = -1;

    ld_strcpy(args, os_get_args(), 256);

    /* Tokenize command line */
    {
        char *p = args;
        while (*p && argc < 40) {
            while (*p == ' ' || *p == '\t') p++;
            if (!*p) break;
            argv[argc++] = p;
            while (*p && *p != ' ' && *p != '\t') p++;
            if (*p) *p++ = '\0';
        }
    }

    if (argc == 0) {
        print_usage();
        return 0;
    }

    for (i = 0; i < argc; i++) {
        if (ld_stricmp(argv[i], "-h") == 0 || ld_stricmp(argv[i], "/?") == 0 ||
            ld_stricmp(argv[i], "--help") == 0) {
            print_usage();
            return 0;
        } else if (ld_stricmp(argv[i], "-v") == 0) {
            g_ld.verbose = 1;
        } else if (ld_stricmp(argv[i], "-f") == 0 && i + 1 < argc) {
            i++;
            if (ld_stricmp(argv[i], "bin") == 0) g_ld.fmt = LD_FMT_BIN;
            else if (ld_stricmp(argv[i], "exe") == 0) g_ld.fmt = LD_FMT_EXE;
            else {
                os_puts("LD: Unknown format (use bin or exe)\n");
                return 1;
            }
        } else if (ld_strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
            ld_strcpy(g_ld.out_path, argv[++i], LD_PATH_MAX);
        } else if (ld_strcmp(argv[i], "-e") == 0 && i + 1 < argc) {
            ld_strcpy(g_ld.entry_sym, argv[++i], LD_SYM_NAME_LEN);
            g_ld.has_entry = 1;
        } else if (ld_strcmp(argv[i], "-T") == 0 && i + 1 < argc) {
            if (!parse_u16_arg(argv[++i], &g_ld.base_addr)) {
                os_puts("LD: Invalid -T base address\n");
                return 1;
            }
        } else if (ld_strcmp(argv[i], "-s") == 0 && i + 1 < argc) {
            if (!parse_u16_arg(argv[++i], &g_ld.stack_size) || g_ld.stack_size < 256u) {
                os_puts("LD: Invalid -s stack size (min 256)\n");
                return 1;
            }
        } else if (ld_strcmp(argv[i], "-m") == 0 && i + 1 < argc) {
            ld_strcpy(g_ld.map_path, argv[++i], LD_PATH_MAX);
            g_ld.do_map = 1;
        } else if (argv[i][0] == '-') {
            os_puts("LD: Unknown option: ");
            os_puts(argv[i]);
            os_putc('\n');
            return 1;
        } else {
            if (in_count >= LD_MAX_INPUTS) {
                os_puts("LD: Too many input files (max 32)\n");
                return 1;
            }
            in_files[in_count++] = argv[i];
        }
    }

    if (in_count == 0) {
        os_puts("LD: No input object files specified\n");
        return 1;
    }

    if (g_ld.out_path[0] == '\0') {
        make_default_out(in_files[0], g_ld.fmt, g_ld.out_path, LD_PATH_MAX);
    }

    if (!alloc_buffers()) return 1;

    /* Stage 1: Load input .O files and selectively resolve .LIB archives */
    for (i = 0; i < in_count; i++) {
        char magic[4];
        if (!read_chunked(in_files[i], (uint8_t __far *)magic, 4, 0)) {
            ld_error_s("Cannot open input file", in_files[i]);
            break;
        }
        if (magic[0] == HLIB_MAGIC_0 && magic[1] == HLIB_MAGIC_1 &&
            magic[2] == HLIB_MAGIC_2 && magic[3] == HLIB_MAGIC_3) {
            if (!ld_load_archive(in_files[i])) break;
        } else {
            if (g_ld.obj_count >= LD_MAX_OBJS) {
                ld_error("Too many linked object members (max 96)");
                break;
            }
            if (!ld_load_object_at((uint8_t)g_ld.obj_count, in_files[i], in_files[i], 0)) break;
            g_ld.obj_count++;
        }
    }

    /* Stage 2 & 3: Layout, resolve symbols, apply relocations */
    if (g_ld.errors == 0 && ld_layout_and_resolve()) {
        if (ld_apply_relocs()) {
            /* Stage 4: Write output binary and optional map */
            if (g_ld.fmt == LD_FMT_BIN) ok = ld_write_bin(g_ld.out_path);
            else                        ok = ld_write_exe(g_ld.out_path);
            if (!ok) {
                os_puts("LD: Failed to write output file: ");
                os_puts(g_ld.out_path);
                os_putc('\n');
            } else if (g_ld.do_map) {
                ld_write_map();
            }
        }
    }

    if (ok && g_ld.errors == 0) {
        if (g_ld.verbose) {
            os_puts("Linked ");
            ld_print_uint(g_ld.obj_count);
            os_puts(" obj(s) -> ");
            os_puts(g_ld.out_path);
            if (g_ld.fmt == LD_FMT_BIN) {
                os_puts(" (BIN, ");
                ld_print_uint((uint16_t)(g_ld.text_size + g_ld.data_size));
                os_puts(" bytes, .text=");
                ld_print_uint(g_ld.text_size);
                os_puts(" .data=");
                ld_print_uint(g_ld.data_size);
                os_puts(" .bss=");
                ld_print_uint(g_ld.bss_size);
                os_puts(")\n");
            } else {
                os_puts(" (MZ EXE, .text=");
                ld_print_uint(g_ld.text_size);
                os_puts(" .data=");
                ld_print_uint(g_ld.data_size);
                os_puts(" .bss=");
                ld_print_uint(g_ld.bss_size);
                os_puts(" entry=0000:");
                ld_print_hex16(g_ld.entry_ip);
                os_puts(" mzrels=");
                ld_print_uint(g_ld.mzrel_count);
                os_puts(")\n");
            }
        }
        free_buffers();
        return 0;
    }

    os_puts("Link failed with ");
    ld_print_uint(g_ld.errors);
    os_puts(" error(s).\n");
    free_buffers();
    return 1;
}
