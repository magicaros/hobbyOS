/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * hobbyOS Native 8086 Debugger (DEBUG.BIN)
 * Classic MS-DOS DEBUG interface with .BIN/.EXE loader and LD.EXE .MAP symbols.
 */

#include "debug.h"

dbg_regs_t g_dbg_regs;

/* Target memory & state */
static uint16_t s_target_mcb  = 0;
static uint16_t s_load_seg    = 0;
static int      s_has_target  = 0;
static int      s_terminated  = 0;
static char     s_target_path[64];
static char     s_target_args[128];

/* Default dump/unassemble cursors */
static uint16_t s_dump_seg = 0, s_dump_off = 0;
static uint16_t s_unasm_seg = 0, s_unasm_off = 0;

/* Optional LD.EXE .MAP symbol table (far MCB segment) */
#define DBG_MAX_SYMS     512
#define DBG_SYM_NAME_LEN 36

typedef struct {
    uint16_t seg;
    uint16_t off;
    char     name[DBG_SYM_NAME_LEN];
} dbg_sym_t;

static uint16_t         s_sym_mcb   = 0;
static dbg_sym_t __far *s_syms      = 0;
static uint16_t         s_sym_count = 0;

/* MZ executable header (28 bytes) */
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

typedef struct {
    uint16_t offset;
    uint16_t segment;
} mz_rel_t;
#pragma pack(pop)

/* Temporary breakpoints for g / p */
#define DBG_MAX_BP 8
typedef struct {
    uint16_t seg;
    uint16_t off;
    uint8_t  orig;
    uint8_t  active;
} dbg_bp_t;

/* =========================================================================
 * Basic String, Hex & Far Memory Helpers
 * ========================================================================= */
static uint8_t mem_r8(uint16_t seg, uint16_t off) {
    return *((const volatile uint8_t __far *)MK_FP(seg, off));
}

static void mem_w8(uint16_t seg, uint16_t off, uint8_t v) {
    *((volatile uint8_t __far *)MK_FP(seg, off)) = v;
}

static uint16_t mem_r16(uint16_t seg, uint16_t off) {
    return (uint16_t)((uint16_t)mem_r8(seg, off) | ((uint16_t)mem_r8(seg, (uint16_t)(off + 1u)) << 8));
}

static void mem_w16(uint16_t seg, uint16_t off, uint16_t v) {
    mem_w8(seg, off, (uint8_t)(v & 0xFFu));
    mem_w8(seg, (uint16_t)(off + 1u), (uint8_t)(v >> 8));
}

static char to_upper(char c) {
    return (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c;
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void put_hex_nib(uint8_t n) {
    n &= 0x0Fu;
    os_putc((char)(n < 10 ? ('0' + n) : ('A' + n - 10)));
}

static void put_hex8(uint8_t v) {
    put_hex_nib((uint8_t)(v >> 4));
    put_hex_nib(v);
}

static void put_hex16(uint16_t v) {
    put_hex8((uint8_t)(v >> 8));
    put_hex8((uint8_t)(v & 0xFFu));
}

static void put_uint16(uint16_t v) {
    char buf[8];
    int i = 0;
    if (v == 0) { os_putc('0'); return; }
    while (v > 0) { buf[i++] = (char)('0' + (v % 10u)); v /= 10u; }
    while (i > 0) os_putc(buf[--i]);
}

static void str_copy(char *dst, const char *src, uint16_t max_len) {
    uint16_t i = 0;
    while (src[i] && i + 1u < max_len) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

static int str_ieq(const char *a, const char *b) {
    while (*a && *b) {
        if (to_upper(*a) != to_upper(*b)) return 0;
        a++; b++;
    }
    return (*a == '\0' && *b == '\0');
}

static int far_str_ieq(const char __far *a, const char *b) {
    while (*a && *b) {
        if (to_upper(*a) != to_upper(*b)) return 0;
        a++; b++;
    }
    return (*a == '\0' && *b == '\0');
}

static void put_far_str(const char __far *s) {
    while (*s) os_putc(*s++);
}

static const char *skip_ws(const char *p) {
    while (*p == ' ' || *p == '\t') p++;
    return p;
}

static int parse_hex16(const char **pp, uint16_t *out) {
    const char *p = skip_ws(*pp);
    uint16_t v = 0;
    int digits = 0;
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) p += 2;
    while (hex_val(*p) >= 0) {
        v = (uint16_t)((v << 4) | (uint16_t)hex_val(*p++));
        digits++;
    }
    if (digits == 0) return 0;
    *pp = p;
    *out = v;
    return 1;
}

static int is_sym_char(char c) {
    return ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_' || c == '.');
}

/* =========================================================================
 * .MAP Symbol Table (LD.EXE -m format)
 * ========================================================================= */
static void sym_clear(void) {
    s_sym_count = 0;
}

static int sym_ensure_alloc(void) {
    if (s_sym_mcb) return 1;
    s_sym_mcb = os_mem_alloc((uint16_t)((DBG_MAX_SYMS * (uint16_t)sizeof(dbg_sym_t) + 15u) >> 4));
    if (!s_sym_mcb) return 0;
    s_syms = (dbg_sym_t __far *)MK_FP(s_sym_mcb, 0);
    return 1;
}

static int sym_find_by_name(const char *name, uint16_t *out_seg, uint16_t *out_off) {
    uint16_t i;
    if (!s_syms) return 0;
    for (i = 0; i < s_sym_count; i++) {
        if (far_str_ieq(s_syms[i].name, name)) {
            *out_seg = s_syms[i].seg;
            *out_off = s_syms[i].off;
            return 1;
        }
    }
    return 0;
}

static int sym_find_exact(uint16_t seg, uint16_t off) {
    uint16_t i;
    if (!s_syms) return -1;
    for (i = 0; i < s_sym_count; i++) {
        if (s_syms[i].seg == seg && s_syms[i].off == off) return (int)i;
    }
    return -1;
}

static int sym_find_nearest(uint16_t seg, uint16_t off, uint16_t *out_delta) {
    uint16_t i;
    int best = -1;
    uint16_t best_d = 0xFFFFu;
    if (!s_syms) return -1;
    for (i = 0; i < s_sym_count; i++) {
        if (s_syms[i].seg == seg && s_syms[i].off <= off) {
            uint16_t d = (uint16_t)(off - s_syms[i].off);
            if (d < best_d) {
                best_d = d;
                best = (int)i;
            }
        }
    }
    if (best >= 0 && best_d < 0x1000u) {
        if (out_delta) *out_delta = best_d;
        return best;
    }
    return -1;
}

static int load_map_file(const char *path, int quiet) {
    long fsz = os_file_size(path);
    uint32_t foff = 0;
    uint8_t buf[512];
    char line[96];
    uint16_t lpos = 0;
    int in_syms = 0;

    if (fsz <= 0) {
        if (!quiet) { os_puts("Cannot open map: "); os_puts(path); os_putc('\n'); }
        return 0;
    }
    if (!sym_ensure_alloc()) {
        if (!quiet) os_puts("Out of memory for symbols\n");
        return 0;
    }
    sym_clear();

    while (foff < (uint32_t)fsz) {
        uint16_t want = ((uint32_t)fsz - foff > 512UL) ? 512u : (uint16_t)((uint32_t)fsz - foff);
        uint16_t got = os_file_read_offset(path, (void __far *)buf, want, foff);
        uint16_t k;
        if (got == 0 || got == 0xFFFFu) break;
        foff += (uint32_t)got;

        for (k = 0; k < got; k++) {
            char c = (char)buf[k];
            if (c == '\r') continue;
            if (c != '\n') {
                if (lpos + 1u < sizeof(line)) line[lpos++] = c;
                continue;
            }
            line[lpos] = '\0';
            lpos = 0;

            if (!in_syms) {
                const char *p = skip_ws(line);
                if (str_ieq(p, "Global Symbols:")) in_syms = 1;
                continue;
            }
            if (s_sym_count < DBG_MAX_SYMS) {
                const char *p = skip_ws(line);
                uint16_t rseg, roff;
                if (parse_hex16(&p, &rseg) && *p == ':') {
                    p++;
                    if (parse_hex16(&p, &roff)) {
                        uint16_t ni = 0;
                        p = skip_ws(p);
                        if (*p) {
                            s_syms[s_sym_count].seg = (uint16_t)(s_load_seg + rseg);
                            s_syms[s_sym_count].off = roff;
                            while (*p && *p != ' ' && *p != '\t' && ni + 1u < DBG_SYM_NAME_LEN) {
                                s_syms[s_sym_count].name[ni++] = *p++;
                            }
                            s_syms[s_sym_count].name[ni] = '\0';
                            s_sym_count++;
                        }
                    }
                }
            }
        }
    }

    if (!quiet || s_sym_count > 0) {
        os_puts("Loaded ");
        put_uint16(s_sym_count);
        os_puts(" symbols from ");
        os_puts(path);
        os_putc('\n');
    }
    return 1;
}

static void try_autoload_map(const char *prog_path) {
    char mpath[64];
    int i, dot = -1;
    str_copy(mpath, prog_path, sizeof(mpath));
    for (i = 0; mpath[i]; i++) {
        if (mpath[i] == '.') dot = i;
        else if (mpath[i] == '/' || mpath[i] == '\\' || mpath[i] == ':') dot = -1;
    }
    if (dot >= 0) mpath[dot] = '\0';
    i = 0; while (mpath[i]) i++;
    if (i + 4 < (int)sizeof(mpath)) {
        mpath[i++] = '.'; mpath[i++] = 'M'; mpath[i++] = 'A'; mpath[i++] = 'P'; mpath[i] = '\0';
        load_map_file(mpath, 1);
    }
}

/* Parse address: [seg:]off OR symbol[+hex_off] */
static int parse_addr(const char **pp, uint16_t def_seg, uint16_t *out_seg, uint16_t *out_off) {
    const char *p = skip_ws(*pp);
    const char *save = p;
    uint16_t a, b;

    /* Try symbol name first if starts with '_' or alpha and isn't pure hex or exists in map */
    if ((*p == '_' || (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z')) && s_sym_count > 0) {
        char sym[DBG_SYM_NAME_LEN];
        uint16_t k = 0;
        const char *q = p;
        while (is_sym_char(*q) && k + 1u < DBG_SYM_NAME_LEN) sym[k++] = *q++;
        sym[k] = '\0';
        if (*q != ':' && sym_find_by_name(sym, &a, &b)) {
            if (*q == '+') {
                uint16_t d = 0;
                q++;
                if (parse_hex16(&q, &d)) b = (uint16_t)(b + d);
            }
            *out_seg = a;
            *out_off = b;
            *pp = q;
            return 1;
        }
    }

    p = save;
    if (!parse_hex16(&p, &a)) return 0;
    if (*p == ':') {
        p++;
        if (!parse_hex16(&p, &b)) return 0;
        *out_seg = a;
        *out_off = b;
    } else {
        *out_seg = def_seg;
        *out_off = a;
    }
    *pp = p;
    return 1;
}

/* =========================================================================
 * Target .BIN / .EXE Loader
 * ========================================================================= */
static void unload_target(void) {
    if (s_target_mcb) {
        os_mem_free(s_target_mcb);
        s_target_mcb = 0;
    }
    s_load_seg   = 0;
    s_has_target = 0;
    s_terminated = 0;
    sym_clear();
}

static int load_target_file(const char *path, const char *args) {
    long fsz;
    mz_hdr_t hdr;
    int is_mz = 0;
    uint16_t rd;

    unload_target();
    fsz = os_file_size(path);
    if (fsz <= 0) {
        os_puts("DEBUG: Cannot open file: ");
        os_puts(path);
        os_putc('\n');
        return 0;
    }

    if (fsz >= (long)sizeof(mz_hdr_t)) {
        rd = os_file_read_offset(path, (void __far *)&hdr, (uint16_t)sizeof(mz_hdr_t), 0);
        if (rd == (uint16_t)sizeof(mz_hdr_t) &&
            (hdr.e_magic == 0x5A4Du || hdr.e_magic == 0x4D5Au)) {
            is_mz = 1;
        }
    }

    if (is_mz) {
        uint32_t hdr_bytes = (uint32_t)hdr.e_cparhdr << 4;
        uint32_t tot_bytes = (hdr.e_cblp == 0)
                             ? ((uint32_t)hdr.e_cp << 9)
                             : (((uint32_t)(hdr.e_cp - 1u) << 9) + (uint32_t)hdr.e_cblp);
        uint32_t img_bytes;
        uint16_t img_paras, code_paras, alloc_paras;
        uint16_t psp_seg, load_seg, dgroup_seg;
        uint32_t fpos, rem;
        uint16_t cur_seg, cur_off;

        if (tot_bytes <= hdr_bytes) { os_puts("DEBUG: Invalid MZ header\n"); return 0; }
        img_bytes  = tot_bytes - hdr_bytes;
        img_paras  = (uint16_t)((img_bytes + 15UL) >> 4);
        code_paras = (hdr.e_ss > img_paras) ? hdr.e_ss : img_paras;
        alloc_paras = (uint16_t)(16u + code_paras + 4096u);

        s_target_mcb = os_mem_alloc(alloc_paras);
        if (!s_target_mcb) { os_puts("DEBUG: Out of memory for MZ EXE\n"); return 0; }

        psp_seg    = s_target_mcb;
        load_seg   = (uint16_t)(psp_seg + 16u);
        dgroup_seg = (uint16_t)(load_seg + hdr.e_ss);
        s_load_seg = load_seg;

        /* Zero PSP and populate args */
        {
            uint16_t k;
            uint8_t alen = 0;
            for (k = 0; k < 256u; k++) mem_w8(psp_seg, k, 0);
            mem_w8(psp_seg, 0, 0xCD);
            mem_w8(psp_seg, 1, 0x20);
            mem_w16(psp_seg, 2, (uint16_t)(psp_seg + alloc_paras));
            if (args && *args) {
                while (args[alen] && alen < 126u) {
                    mem_w8(psp_seg, (uint16_t)(0x81u + alen), (uint8_t)args[alen]);
                    mem_w8(dgroup_seg, (uint16_t)(0xFF00u + alen), (uint8_t)args[alen]);
                    alen++;
                }
            }
            mem_w8(psp_seg, 0x80u, alen);
            mem_w8(psp_seg, (uint16_t)(0x81u + alen), 0x0D);
            mem_w8(dgroup_seg, (uint16_t)(0xFF00u + alen), 0);
        }

        /* Read MZ image */
        fpos = hdr_bytes;
        rem  = img_bytes;
        cur_seg = load_seg;
        cur_off = 0;
        while (rem > 0) {
            uint16_t chunk = (rem > 16384UL) ? 16384u : (uint16_t)rem;
            uint16_t got = os_file_read_offset(path, MK_FP(cur_seg, cur_off), chunk, fpos);
            if (got == 0 || got == 0xFFFFu) { unload_target(); os_puts("DEBUG: Read error\n"); return 0; }
            fpos += (uint32_t)got;
            rem  -= (uint32_t)got;
            cur_off = (uint16_t)(cur_off + got);
            if (cur_off >= 0x4000u) {
                cur_seg = (uint16_t)(cur_seg + (cur_off >> 4));
                cur_off &= 0x000Fu;
            }
        }

        /* Apply MZ relocations */
        if (hdr.e_crlc > 0) {
            uint16_t left = hdr.e_crlc;
            uint32_t roff = (uint32_t)hdr.e_lfarlc;
            while (left > 0) {
                mz_rel_t rbuf[32];
                uint16_t cnt = (left > 32u) ? 32u : left;
                uint16_t rbytes = (uint16_t)(cnt * 4u);
                uint16_t r;
                if (os_file_read_offset(path, (void __far *)rbuf, rbytes, roff) != rbytes) {
                    unload_target(); os_puts("DEBUG: Reloc read error\n"); return 0;
                }
                for (r = 0; r < cnt; r++) {
                    uint16_t ps = (uint16_t)(load_seg + rbuf[r].segment);
                    uint16_t po = rbuf[r].offset;
                    mem_w16(ps, po, (uint16_t)(mem_r16(ps, po) + load_seg));
                }
                roff += (uint32_t)rbytes;
                left = (uint16_t)(left - cnt);
            }
        }

        g_dbg_regs.ax = 0; g_dbg_regs.bx = 0; g_dbg_regs.cx = 0; g_dbg_regs.dx = 0;
        g_dbg_regs.si = 0; g_dbg_regs.di = 0; g_dbg_regs.bp = 0;
        g_dbg_regs.cs = (uint16_t)(load_seg + hdr.e_cs);
        g_dbg_regs.ip = hdr.e_ip;
        g_dbg_regs.ss = (uint16_t)(load_seg + hdr.e_ss);
        g_dbg_regs.sp = hdr.e_sp;
        g_dbg_regs.ds = psp_seg;
        g_dbg_regs.es = psp_seg;
        g_dbg_regs.flags = 0x0202u;

        os_puts("Loaded MZ EXE "); os_puts(path);
        os_puts(" at "); put_hex16(load_seg); os_puts(":0000 (CS:IP=");
        put_hex16(g_dbg_regs.cs); os_putc(':'); put_hex16(g_dbg_regs.ip);
        os_puts(" rels="); put_uint16(hdr.e_crlc); os_puts(")\n");
    } else {
        /* Flat .BIN (64 KB MCB segment) */
        uint32_t fpos = 0, rem = (uint32_t)fsz;
        uint16_t cur_off = 0;
        uint16_t k = 0;
        if (fsz > 65024L) { os_puts("DEBUG: .BIN too large (>63.5 KB)\n"); return 0; }
        s_target_mcb = os_mem_alloc(4096u);
        if (!s_target_mcb) { os_puts("DEBUG: Out of memory for .BIN\n"); return 0; }
        s_load_seg = s_target_mcb;

        while (rem > 0) {
            uint16_t chunk = (rem > 16384UL) ? 16384u : (uint16_t)rem;
            uint16_t got = os_file_read_offset(path, MK_FP(s_load_seg, cur_off), chunk, fpos);
            if (got == 0 || got == 0xFFFFu) { unload_target(); os_puts("DEBUG: Read error\n"); return 0; }
            fpos += (uint32_t)got;
            rem  -= (uint32_t)got;
            cur_off = (uint16_t)(cur_off + got);
        }

        /* Copy CLI args to seg:FF00 */
        if (args && *args) {
            while (args[k] && k < 254u) {
                mem_w8(s_load_seg, (uint16_t)(0xFF00u + k), (uint8_t)args[k]);
                k++;
            }
        }
        mem_w8(s_load_seg, (uint16_t)(0xFF00u + k), 0);

        g_dbg_regs.ax = 0; g_dbg_regs.bx = 0; g_dbg_regs.cx = (uint16_t)fsz; g_dbg_regs.dx = 0;
        g_dbg_regs.si = 0; g_dbg_regs.di = 0; g_dbg_regs.bp = 0;
        g_dbg_regs.cs = s_load_seg;
        g_dbg_regs.ip = 0x0000u;
        g_dbg_regs.ss = s_load_seg;
        g_dbg_regs.sp = 0xFFFEu;
        g_dbg_regs.ds = s_load_seg;
        g_dbg_regs.es = s_load_seg;
        g_dbg_regs.flags = 0x0202u;

        os_puts("Loaded BIN "); os_puts(path);
        os_puts(" at "); put_hex16(s_load_seg); os_puts(":0000 (");
        put_uint16((uint16_t)fsz); os_puts(" bytes)\n");
    }

    s_has_target = 1;
    s_terminated = 0;
    s_dump_seg   = g_dbg_regs.ds;
    s_dump_off   = 0;
    s_unasm_seg  = g_dbg_regs.cs;
    s_unasm_off  = g_dbg_regs.ip;
    str_copy(s_target_path, path, sizeof(s_target_path));
    str_copy(s_target_args, args ? args : "", sizeof(s_target_args));
    try_autoload_map(path);
    return 1;
}

/* =========================================================================
 * Register Display, Disassembly & Memory Commands
 * ========================================================================= */
static void print_disasm_line(uint16_t seg, uint16_t off, uint16_t *out_len) {
    char ins[64];
    uint16_t len = dbg_disasm(seg, off, ins, sizeof(ins));
    uint16_t k;
    uint16_t delta = 0;
    int sidx = sym_find_nearest(seg, off, &delta);

    put_hex16(seg); os_putc(':'); put_hex16(off); os_putc(' ');
    for (k = 0; k < len && k < 6u; k++) put_hex8(mem_r8(seg, (uint16_t)(off + k)));
    while (k < 6u) { os_puts("  "); k++; }
    os_puts("  ");
    os_puts(ins);

    if (sidx >= 0) {
        os_puts("  ; ");
        put_far_str(s_syms[sidx].name);
        if (delta > 0) { os_putc('+'); put_hex16(delta); }
    }
    os_putc('\n');
    if (out_len) *out_len = len;
}

static void show_regs(void) {
    uint16_t f = g_dbg_regs.flags;
    os_puts("AX="); put_hex16(g_dbg_regs.ax);
    os_puts("  BX="); put_hex16(g_dbg_regs.bx);
    os_puts("  CX="); put_hex16(g_dbg_regs.cx);
    os_puts("  DX="); put_hex16(g_dbg_regs.dx);
    os_puts("  SP="); put_hex16(g_dbg_regs.sp);
    os_puts("  BP="); put_hex16(g_dbg_regs.bp);
    os_puts("  SI="); put_hex16(g_dbg_regs.si);
    os_puts("  DI="); put_hex16(g_dbg_regs.di);
    os_putc('\n');

    os_puts("DS="); put_hex16(g_dbg_regs.ds);
    os_puts("  ES="); put_hex16(g_dbg_regs.es);
    os_puts("  SS="); put_hex16(g_dbg_regs.ss);
    os_puts("  CS="); put_hex16(g_dbg_regs.cs);
    os_puts("  IP="); put_hex16(g_dbg_regs.ip);
    os_puts("   ");
    os_puts((f & 0x0800u) ? "OV " : "NV ");
    os_puts((f & 0x0400u) ? "DN " : "UP ");
    os_puts((f & 0x0200u) ? "EI " : "DI ");
    os_puts((f & 0x0080u) ? "NG " : "PL ");
    os_puts((f & 0x0040u) ? "ZR " : "NZ ");
    os_puts((f & 0x0010u) ? "AC " : "NA ");
    os_puts((f & 0x0004u) ? "PE " : "PO ");
    os_puts((f & 0x0001u) ? "CY\n" : "NC\n");

    print_disasm_line(g_dbg_regs.cs, g_dbg_regs.ip, 0);
}

static uint16_t *lookup_reg(const char *name) {
    if (str_ieq(name, "AX")) return &g_dbg_regs.ax;
    if (str_ieq(name, "BX")) return &g_dbg_regs.bx;
    if (str_ieq(name, "CX")) return &g_dbg_regs.cx;
    if (str_ieq(name, "DX")) return &g_dbg_regs.dx;
    if (str_ieq(name, "SP")) return &g_dbg_regs.sp;
    if (str_ieq(name, "BP")) return &g_dbg_regs.bp;
    if (str_ieq(name, "SI")) return &g_dbg_regs.si;
    if (str_ieq(name, "DI")) return &g_dbg_regs.di;
    if (str_ieq(name, "DS")) return &g_dbg_regs.ds;
    if (str_ieq(name, "ES")) return &g_dbg_regs.es;
    if (str_ieq(name, "SS")) return &g_dbg_regs.ss;
    if (str_ieq(name, "CS")) return &g_dbg_regs.cs;
    if (str_ieq(name, "IP")) return &g_dbg_regs.ip;
    if (str_ieq(name, "F") || str_ieq(name, "FL") || str_ieq(name, "FLAGS")) return &g_dbg_regs.flags;
    return 0;
}

/* Optional script file (-x <file>) */
static char     s_script_path[64];
static uint32_t s_script_off  = 0;
static long     s_script_size = 0;
static int      s_use_script  = 0;

static int read_script_line(char *buf, uint16_t max_len) {
    uint16_t pos = 0;
    if (s_script_off >= (uint32_t)s_script_size) return 0;
    while (s_script_off < (uint32_t)s_script_size) {
        uint8_t ch;
        if (os_file_read_offset(s_script_path, (void __far *)&ch, 1u, s_script_off) != 1u) break;
        s_script_off++;
        if (ch == '\r') continue;
        if (ch == '\n') break;
        if (pos + 1u < max_len) buf[pos++] = (char)ch;
    }
    buf[pos] = '\0';
    os_puts(buf);
    os_putc('\n');
    return 1;
}

static void read_line(char *buf, uint16_t max_len) {
    uint16_t pos = 0;
    for (;;) {
        uint16_t key = os_getc();
        uint8_t ch = (uint8_t)(key & 0xFFu);
        if (ch == '\r' || ch == '\n') {
            os_putc('\n');
            buf[pos] = '\0';
            return;
        }
        if (ch == 0x03u) {
            os_puts("^C\n");
            buf[0] = '\0';
            return;
        }
        if (ch == 0x08u) {
            if (pos > 0) { pos--; os_puts("\b \b"); }
            continue;
        }
        if (ch >= 0x20u && ch < 0x7Fu && pos + 1u < max_len) {
            buf[pos++] = (char)ch;
            os_putc((char)ch);
        }
    }
}

static void cmd_r(const char *p) {
    char rname[8];
    uint16_t k = 0;
    uint16_t *rp;
    uint16_t val;

    p = skip_ws(p);
    if (!*p) { show_regs(); return; }

    while (*p && *p != ' ' && *p != '\t' && k + 1u < sizeof(rname)) rname[k++] = *p++;
    rname[k] = '\0';
    rp = lookup_reg(rname);
    if (!rp) { os_puts("Unknown register: "); os_puts(rname); os_putc('\n'); return; }

    p = skip_ws(p);
    if (*p) {
        if (parse_hex16(&p, &val)) { *rp = val; return; }
        os_puts("Invalid hex value\n");
        return;
    }

    os_puts(rname); os_putc(' '); put_hex16(*rp); os_puts("\n:");
    {
        char in[32];
        const char *q;
        read_line(in, sizeof(in));
        q = skip_ws(in);
        if (*q && parse_hex16(&q, &val)) *rp = val;
    }
}

static void cmd_d(const char *p) {
    uint16_t seg = s_dump_seg, off = s_dump_off;
    uint16_t len = 128u;
    uint16_t end_off;
    uint16_t cur;

    p = skip_ws(p);
    if (*p) {
        if (!parse_addr(&p, s_dump_seg, &seg, &off)) { os_puts("Bad address\n"); return; }
        p = skip_ws(p);
        if (*p == 'l' || *p == 'L') {
            p++;
            if (!parse_hex16(&p, &len) || len == 0) len = 128u;
        } else if (*p) {
            if (parse_hex16(&p, &end_off) && end_off >= off) {
                len = (uint16_t)(end_off - off + 1u);
            }
        }
    }

    cur = off;
    while (len > 0) {
        uint16_t row = (len > 16u) ? 16u : len;
        uint16_t k;
        put_hex16(seg); os_putc(':'); put_hex16(cur); os_puts("  ");
        for (k = 0; k < 16u; k++) {
            if (k < row) put_hex8(mem_r8(seg, (uint16_t)(cur + k)));
            else os_puts("  ");
            os_putc(k == 7u ? '-' : ' ');
        }
        os_putc(' ');
        for (k = 0; k < row; k++) {
            uint8_t b = mem_r8(seg, (uint16_t)(cur + k));
            os_putc((b >= 0x20u && b < 0x7Fu) ? (char)b : '.');
        }
        os_putc('\n');
        cur = (uint16_t)(cur + row);
        len = (uint16_t)(len - row);
    }
    s_dump_seg = seg;
    s_dump_off = cur;
}

static void cmd_u(const char *p) {
    uint16_t seg = s_unasm_seg, off = s_unasm_off;
    uint16_t len = 32u;
    uint16_t end_off;
    uint16_t done = 0;

    p = skip_ws(p);
    if (*p) {
        if (!parse_addr(&p, g_dbg_regs.cs, &seg, &off)) { os_puts("Bad address\n"); return; }
        p = skip_ws(p);
        if (*p == 'l' || *p == 'L') {
            p++;
            if (!parse_hex16(&p, &len) || len == 0) len = 32u;
        } else if (*p) {
            if (parse_hex16(&p, &end_off) && end_off >= off) {
                len = (uint16_t)(end_off - off + 1u);
            }
        }
    }

    while (done < len) {
        uint16_t ilen = 1;
        int ex = sym_find_exact(seg, off);
        if (ex >= 0) {
            put_far_str(s_syms[ex].name);
            os_puts(":\n");
        }
        print_disasm_line(seg, off, &ilen);
        off  = (uint16_t)(off + ilen);
        done = (uint16_t)(done + ilen);
    }
    s_unasm_seg = seg;
    s_unasm_off = off;
}

static void cmd_e(const char *p) {
    uint16_t seg, off, val;
    if (!parse_addr(&p, g_dbg_regs.ds, &seg, &off)) { os_puts("Usage: e addr [b1 b2 ...]\n"); return; }
    p = skip_ws(p);
    if (*p) {
        while (*p) {
            if (!parse_hex16(&p, &val)) break;
            mem_w8(seg, off++, (uint8_t)val);
            p = skip_ws(p);
        }
        return;
    }
    /* Interactive byte edit */
    for (;;) {
        char in[16];
        const char *q;
        put_hex16(seg); os_putc(':'); put_hex16(off); os_puts("  ");
        put_hex8(mem_r8(seg, off)); os_putc('.');
        read_line(in, sizeof(in));
        q = skip_ws(in);
        if (!*q) break;
        if (parse_hex16(&q, &val)) mem_w8(seg, off, (uint8_t)val);
        off++;
    }
}

static void cmd_f(const char *p) {
    uint16_t seg, start, end, val;
    uint16_t cur;
    if (!parse_addr(&p, g_dbg_regs.ds, &seg, &start) ||
        !parse_hex16(&p, &end) || !parse_hex16(&p, &val) || end < start) {
        os_puts("Usage: f [seg:]start end byte\n");
        return;
    }
    cur = start;
    for (;;) {
        mem_w8(seg, cur, (uint8_t)val);
        if (cur == end) break;
        cur++;
    }
}

static void cmd_m(const char *p) {
    uint16_t sseg, start, end, dseg, dst;
    uint16_t cnt, k;
    if (!parse_addr(&p, g_dbg_regs.ds, &sseg, &start) ||
        !parse_hex16(&p, &end) || !parse_addr(&p, sseg, &dseg, &dst) || end < start) {
        os_puts("Usage: m [seg:]start end [seg:]dst\n");
        return;
    }
    cnt = (uint16_t)(end - start + 1u);
    if (sseg == dseg && dst > start && dst <= end) {
        for (k = cnt; k > 0; k--) {
            mem_w8(dseg, (uint16_t)(dst + k - 1u), mem_r8(sseg, (uint16_t)(start + k - 1u)));
        }
    } else {
        for (k = 0; k < cnt; k++) {
            mem_w8(dseg, (uint16_t)(dst + k), mem_r8(sseg, (uint16_t)(start + k)));
        }
    }
}

static void cmd_s(const char *p) {
    uint16_t seg, start, end, val;
    uint8_t pat[16];
    uint16_t plen = 0, cur, k;
    if (!parse_addr(&p, g_dbg_regs.ds, &seg, &start) || !parse_hex16(&p, &end) || end < start) {
        os_puts("Usage: s [seg:]start end b1 [b2 ...]\n");
        return;
    }
    while (*p && plen < 16u) {
        if (!parse_hex16(&p, &val)) break;
        pat[plen++] = (uint8_t)val;
        p = skip_ws(p);
    }
    if (plen == 0) return;
    cur = start;
    for (;;) {
        int match = 1;
        for (k = 0; k < plen; k++) {
            if (mem_r8(seg, (uint16_t)(cur + k)) != pat[k]) { match = 0; break; }
        }
        if (match) {
            put_hex16(seg); os_putc(':'); put_hex16(cur); os_putc('\n');
        }
        if (cur == end) break;
        cur++;
    }
}

/* =========================================================================
 * Execution Commands: t (Trace), p (Proceed), g (Go)
 * ========================================================================= */
static void handle_stop(const dbg_bp_t *bps, uint16_t bp_cnt) {
    uint16_t k;
    for (k = 0; k < bp_cnt; k++) {
        if (bps[k].active) mem_w8(bps[k].seg, bps[k].off, bps[k].orig);
    }
    if (g_dbg_regs.stop_reason == DBG_STOP_EXIT) {
        s_terminated = 1;
        os_puts("Program terminated normally (exit ");
        put_uint16(g_dbg_regs.exit_code);
        os_puts(")\n");
        return;
    }
    if (g_dbg_regs.stop_reason == DBG_STOP_BP && bp_cnt > 0) {
        uint16_t prev_ip = (uint16_t)(g_dbg_regs.ip - 1u);
        for (k = 0; k < bp_cnt; k++) {
            if (bps[k].active && bps[k].seg == g_dbg_regs.cs && bps[k].off == prev_ip) {
                g_dbg_regs.ip = prev_ip;
                break;
            }
        }
    }
    s_unasm_seg = g_dbg_regs.cs;
    s_unasm_off = g_dbg_regs.ip;
    show_regs();
}

static void step_one(int step_over) {
    dbg_bp_t bp;
    uint16_t next_ip = 0;
    bp.active = 0;

    if (step_over && dbg_is_step_over(g_dbg_regs.cs, g_dbg_regs.ip, &next_ip)) {
        bp.seg    = g_dbg_regs.cs;
        bp.off    = next_ip;
        bp.orig   = mem_r8(bp.seg, bp.off);
        bp.active = 1;
        mem_w8(bp.seg, bp.off, 0xCCu);
        g_dbg_regs.flags &= 0xFEFFu; /* TF=0 */
        dbg_run_target();
        handle_stop(&bp, 1u);
    } else {
        g_dbg_regs.flags |= 0x0100u; /* TF=1 */
        dbg_run_target();
        handle_stop(0, 0);
    }
}

static void cmd_step(const char *p, int step_over) {
    uint16_t cnt = 1;
    if (!s_has_target) { os_puts("No program loaded\n"); return; }
    if (s_terminated)  { os_puts("Program terminated (use 'l' to reload)\n"); return; }
    p = skip_ws(p);
    if (*p) {
        if (!parse_hex16(&p, &cnt) || cnt == 0) cnt = 1;
    }
    while (cnt > 0 && !s_terminated) {
        step_one(step_over);
        cnt--;
    }
}

static void cmd_g(const char *p) {
    dbg_bp_t bps[DBG_MAX_BP];
    uint16_t bp_cnt = 0;
    uint16_t seg, off;

    if (!s_has_target) { os_puts("No program loaded\n"); return; }
    if (s_terminated)  { os_puts("Program terminated (use 'l' to reload)\n"); return; }

    p = skip_ws(p);
    if (*p == '=') {
        p++;
        if (!parse_addr(&p, g_dbg_regs.cs, &seg, &off)) { os_puts("Bad start address\n"); return; }
        g_dbg_regs.cs = seg;
        g_dbg_regs.ip = off;
        p = skip_ws(p);
    }

    while (*p && bp_cnt < DBG_MAX_BP) {
        if (!parse_addr(&p, g_dbg_regs.cs, &seg, &off)) { os_puts("Bad breakpoint address\n"); return; }
        bps[bp_cnt].seg    = seg;
        bps[bp_cnt].off    = off;
        bps[bp_cnt].orig   = mem_r8(seg, off);
        bps[bp_cnt].active = 1;
        mem_w8(seg, off, 0xCCu);
        bp_cnt++;
        p = skip_ws(p);
    }

    g_dbg_regs.flags &= 0xFEFFu; /* TF=0 */
    dbg_run_target();
    handle_stop(bps, bp_cnt);
}

static void cmd_map(const char *p) {
    p = skip_ws(p);
    if (*p) {
        char mpath[64];
        uint16_t k = 0;
        while (*p && *p != ' ' && *p != '\t' && k + 1u < sizeof(mpath)) mpath[k++] = *p++;
        mpath[k] = '\0';
        load_map_file(mpath, 0);
        return;
    }
    if (s_sym_count == 0) {
        os_puts("No symbols loaded (use 'map <file.map>')\n");
        return;
    }
    {
        uint16_t i;
        for (i = 0; i < s_sym_count; i++) {
            put_hex16(s_syms[i].seg); os_putc(':'); put_hex16(s_syms[i].off);
            os_puts("  "); put_far_str(s_syms[i].name); os_putc('\n');
        }
    }
}

static void show_help(void) {
    os_puts("hobbyOS 8086 Debugger (DEBUG.BIN)\n");
    os_puts("  r [reg [val]]        Show/modify registers & flags\n");
    os_puts("  u [addr] [len]       Unassemble (disassemble 8086)\n");
    os_puts("  d [addr] [len]       Hex + ASCII memory dump\n");
    os_puts("  e addr [b1 b2 ...]   Edit memory bytes\n");
    os_puts("  f start end byte     Fill memory range\n");
    os_puts("  m start end dst      Move memory range\n");
    os_puts("  s start end b1 ...   Search memory for bytes\n");
    os_puts("  t [count]            Trace (single-step via INT 01)\n");
    os_puts("  p [count]            Proceed (step over CALL/INT/LOOP/REP)\n");
    os_puts("  g [=start] [bp ...]  Go until breakpoint or exit\n");
    os_puts("  i port / o port val  Read/write 8-bit hardware I/O port\n");
    os_puts("  n <file> [args] / l  Load (or reload) .BIN/.EXE target\n");
    os_puts("  map [file.map]       Load or list LD.EXE .MAP symbols\n");
    os_puts("  q                    Quit  (CLI: debug [-x script] [file [args]])\n");
}

/* =========================================================================
 * Entry Point
 * ========================================================================= */
int app_main(void) {
    const char *args;
    char line[128];

    g_dbg_regs.cs = 0; g_dbg_regs.ip = 0;
    g_dbg_regs.ds = 0; g_dbg_regs.es = 0;
    g_dbg_regs.ss = 0; g_dbg_regs.sp = 0;
    g_dbg_regs.flags = 0x0202u;

    args = os_get_args();
    {
        const char *p = args ? skip_ws(args) : "";
        if (p[0] == '-' && (p[1] == 'x' || p[1] == 'X') && (p[2] == ' ' || p[2] == '\t')) {
            uint16_t k = 0;
            p = skip_ws(p + 2);
            while (*p && *p != ' ' && *p != '\t' && k + 1u < sizeof(s_script_path)) s_script_path[k++] = *p++;
            s_script_path[k] = '\0';
            s_script_size = os_file_size(s_script_path);
            if (s_script_size > 0) { s_use_script = 1; s_script_off = 0; }
            p = skip_ws(p);
        }
        if (*p) {
            char fname[64];
            uint16_t k = 0;
            while (*p && *p != ' ' && *p != '\t' && k + 1u < sizeof(fname)) fname[k++] = *p++;
            fname[k] = '\0';
            p = skip_ws(p);
            load_target_file(fname, p);
        } else {
            os_puts("hobbyOS 8086 Debugger (DEBUG.BIN). Type '?' for help.\n");
        }
    }

    for (;;) {
        const char *p;
        char cmd;
        os_putc('-');
        if (s_use_script) {
            if (!read_script_line(line, sizeof(line))) break;
        } else {
            read_line(line, sizeof(line));
        }
        p = skip_ws(line);
        if (!*p) continue;

        /* Multi-letter command 'map' */
        if (to_upper(p[0]) == 'M' && to_upper(p[1]) == 'A' && to_upper(p[2]) == 'P' &&
            (p[3] == '\0' || p[3] == ' ' || p[3] == '\t')) {
            cmd_map(p + 3);
            continue;
        }

        cmd = to_upper(*p++);
        if (cmd == 'Q') break;
        else if (cmd == '?' || cmd == 'H') show_help();
        else if (cmd == 'R') cmd_r(p);
        else if (cmd == 'D') cmd_d(p);
        else if (cmd == 'U') cmd_u(p);
        else if (cmd == 'E') cmd_e(p);
        else if (cmd == 'F') cmd_f(p);
        else if (cmd == 'M') cmd_m(p);
        else if (cmd == 'S') cmd_s(p);
        else if (cmd == 'T') cmd_step(p, 0);
        else if (cmd == 'P') cmd_step(p, 1);
        else if (cmd == 'G') cmd_g(p);
        else if (cmd == 'I') {
            uint16_t port;
            if (parse_hex16(&p, &port)) { put_hex8(dbg_inb(port)); os_putc('\n'); }
            else os_puts("Usage: i port\n");
        } else if (cmd == 'O') {
            uint16_t port, val;
            if (parse_hex16(&p, &port) && parse_hex16(&p, &val)) dbg_outb(port, (uint8_t)val);
            else os_puts("Usage: o port val\n");
        } else if (cmd == 'N') {
            char fname[64];
            uint16_t k = 0;
            p = skip_ws(p);
            while (*p && *p != ' ' && *p != '\t' && k + 1u < sizeof(fname)) fname[k++] = *p++;
            fname[k] = '\0';
            p = skip_ws(p);
            if (fname[0]) load_target_file(fname, p);
            else os_puts("Usage: n <file> [args]\n");
        } else if (cmd == 'L') {
            if (s_target_path[0]) load_target_file(s_target_path, s_target_args);
            else os_puts("No file specified (use 'n <file>')\n");
        } else {
            os_puts("Unknown command (type '?' for help)\n");
        }
    }

    unload_target();
    if (s_sym_mcb) { os_mem_free(s_sym_mcb); s_sym_mcb = 0; }
    return 0;
}
