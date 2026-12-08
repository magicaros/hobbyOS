/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * hobbyOS Native Static Library Archiver (AR.EXE)
 * Creates, lists, and extracts HLIB v1 (.LIB) archives of HOBO v1 (.O) objects.
 *
 * Usage:
 *   AR rcs <archive.lib> <obj1.o> [obj2.o ...]   Create archive with symbol index
 *   AR t[v] <archive.lib>                        List archive members
 *   AR s <archive.lib>                           List exported symbol index
 *   AR x[v] <archive.lib> [member]               Extract all or one member
 */

#include "asm.h"

#define AR_MAX_MEMBERS  128
#define AR_MAX_SYMS     512
#define AR_STRTAB_MAX   8192u
#define AR_IO_BUF_SZ    4096u

static uint16_t s_seg_members;
static uint16_t s_seg_syms;
static uint16_t s_seg_strtab;
static uint16_t s_seg_iobuf;

static hlib_member_t __far *s_members;
static hlib_sym_t    __far *s_syms;
static char          __far *s_strtab;
static uint8_t       __far *s_iobuf;

/* =========================================================================
 * Freestanding String & Output Helpers
 * ========================================================================= */
static int ar_strlen(const char *s) {
    int n = 0;
    while (s[n]) n++;
    return n;
}

static int ar_stricmp_far(const char __far *a, const char *b) {
    uint8_t ca, cb;
    for (;;) {
        ca = (uint8_t)*a++;
        cb = (uint8_t)*b++;
        if (ca >= 'a' && ca <= 'z') ca = (uint8_t)(ca - 32);
        if (cb >= 'a' && cb <= 'z') cb = (uint8_t)(cb - 32);
        if (ca != cb || ca == 0) return (int)ca - (int)cb;
    }
}

static void ar_puts_far(const char __far *s) {
    while (*s) os_putc(*s++);
}

static void ar_print_uint(uint16_t v) {
    char buf[8];
    int i = 0;
    if (v == 0) { os_putc('0'); return; }
    while (v > 0) { buf[i++] = (char)('0' + (v % 10u)); v /= 10u; }
    while (i > 0) os_putc(buf[--i]);
}

static void ar_basename_upper(const char *path, char __far *dst, int max_len) {
    const char *base = path;
    const char *p = path;
    int i = 0;
    while (*p) {
        if (*p == '/' || *p == '\\' || *p == ':') base = p + 1;
        p++;
    }
    while (i < max_len - 1 && base[i]) {
        char c = base[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        dst[i] = c;
        i++;
    }
    while (i < max_len) dst[i++] = '\0';
}

/* =========================================================================
 * Chunked Far File I/O
 * ========================================================================= */
static int read_chunked(const char *path, uint8_t __far *dst, uint16_t len, uint32_t off) {
    uint16_t done = 0;
    while (done < len) {
        uint16_t chunk = (uint16_t)(len - done);
        int got;
        if (chunk > 4096u) chunk = 4096u;
        got = os_file_read_offset(path, dst + done, chunk, off + (uint32_t)done);
        if (got <= 0) return 0;
        done = (uint16_t)(done + (uint16_t)got);
    }
    return 1;
}

static int write_chunked(const char *path, const uint8_t __far *src, uint16_t len, uint32_t off, int *started) {
    uint16_t done = 0;
    while (done < len) {
        uint16_t chunk = (uint16_t)(len - done);
        uint16_t wr;
        if (chunk > 4096u) chunk = 4096u;
        if (!(*started)) {
            wr = os_file_write(path, src + done, chunk);
            *started = 1;
        } else {
            wr = os_file_write_offset(path, src + done, chunk, off + (uint32_t)done);
        }
        if (wr == 0xFFFFu || wr != chunk) return 0;
        done = (uint16_t)(done + chunk);
    }
    return 1;
}

/* =========================================================================
 * Memory Pool Init / Cleanup
 * ========================================================================= */
static int ar_alloc_pools(void) {
    uint16_t p_mem = (uint16_t)(((uint16_t)(AR_MAX_MEMBERS * sizeof(hlib_member_t)) + 15u) >> 4);
    uint16_t p_sym = (uint16_t)(((uint16_t)(AR_MAX_SYMS * sizeof(hlib_sym_t)) + 15u) >> 4);
    uint16_t p_str = (uint16_t)((AR_STRTAB_MAX + 15u) >> 4);
    uint16_t p_io  = (uint16_t)((AR_IO_BUF_SZ + 15u) >> 4);

    s_seg_members = os_mem_alloc(p_mem);
    s_seg_syms    = os_mem_alloc(p_sym);
    s_seg_strtab  = os_mem_alloc(p_str);
    s_seg_iobuf   = os_mem_alloc(p_io);

    if (!s_seg_members || !s_seg_syms || !s_seg_strtab || !s_seg_iobuf) {
        os_puts("AR: Out of memory\n");
        return 0;
    }

    s_members = (hlib_member_t __far *)MK_FP(s_seg_members, 0);
    s_syms    = (hlib_sym_t    __far *)MK_FP(s_seg_syms, 0);
    s_strtab  = (char          __far *)MK_FP(s_seg_strtab, 0);
    s_iobuf   = (uint8_t       __far *)MK_FP(s_seg_iobuf, 0);
    return 1;
}

static void ar_free_pools(void) {
    if (s_seg_iobuf)   os_mem_free(s_seg_iobuf);
    if (s_seg_strtab)  os_mem_free(s_seg_strtab);
    if (s_seg_syms)    os_mem_free(s_seg_syms);
    if (s_seg_members) os_mem_free(s_seg_members);
}

/* =========================================================================
 * Load HLIB Archive Header + Directory + Symbol Index
 * ========================================================================= */
static int ar_load_index(const char *lib_path, hlib_header_t *hdr) {
    uint16_t dir_bytes, sym_bytes;

    if (!read_chunked(lib_path, (uint8_t __far *)hdr, (uint16_t)sizeof(hlib_header_t), 0)) {
        os_puts("AR: Cannot read archive: ");
        os_puts(lib_path);
        os_putc('\n');
        return 0;
    }
    if (hdr->magic[0] != HLIB_MAGIC_0 || hdr->magic[1] != HLIB_MAGIC_1 ||
        hdr->magic[2] != HLIB_MAGIC_2 || hdr->magic[3] != HLIB_MAGIC_3 ||
        hdr->version != HLIB_VERSION) {
        os_puts("AR: Not a valid HLIB v1 archive: ");
        os_puts(lib_path);
        os_putc('\n');
        return 0;
    }
    if (hdr->member_count > AR_MAX_MEMBERS || hdr->sym_count > AR_MAX_SYMS ||
        hdr->strtab_size > AR_STRTAB_MAX) {
        os_puts("AR: Archive exceeds limits\n");
        return 0;
    }

    dir_bytes = (uint16_t)(hdr->member_count * (uint16_t)sizeof(hlib_member_t));
    if (dir_bytes > 0) {
        if (!read_chunked(lib_path, (uint8_t __far *)s_members, dir_bytes, hdr->dir_off)) {
            os_puts("AR: Failed reading member table\n");
            return 0;
        }
    }

    sym_bytes = (uint16_t)(hdr->sym_count * (uint16_t)sizeof(hlib_sym_t));
    if (sym_bytes > 0) {
        if (!read_chunked(lib_path, (uint8_t __far *)s_syms, sym_bytes, hdr->sym_off)) {
            os_puts("AR: Failed reading symbol table\n");
            return 0;
        }
    }

    if (hdr->strtab_size > 0) {
        if (!read_chunked(lib_path, (uint8_t __far *)s_strtab, hdr->strtab_size,
                          hdr->sym_off + (uint32_t)sym_bytes)) {
            os_puts("AR: Failed reading symbol string table\n");
            return 0;
        }
    }

    return 1;
}

/* =========================================================================
 * Command: Create Archive (AR rcs <out.lib> <obj1.o> ...)
 * ========================================================================= */
static int ar_cmd_create(const char *lib_path, int obj_argc, char **obj_argv, int verbose) {
    hlib_header_t hdr;
    uint16_t m_count = 0;
    uint16_t sym_count = 0;
    uint16_t strtab_pos = 0;
    uint32_t cur_off;
    int started = 0;
    int i;

    if (obj_argc <= 0) {
        os_puts("AR: No input object files specified\n");
        return 1;
    }
    if (obj_argc > AR_MAX_MEMBERS) {
        os_puts("AR: Too many members (max 128)\n");
        return 1;
    }

    /* Prepare placeholder header at offset 0 */
    os_file_delete(lib_path);
    {
        uint8_t __far *p = (uint8_t __far *)&hdr;
        uint16_t k;
        for (k = 0; k < sizeof(hlib_header_t); k++) p[k] = 0;
    }
    if (!write_chunked(lib_path, (const uint8_t __far *)&hdr, (uint16_t)sizeof(hlib_header_t), 0, &started)) {
        os_puts("AR: Failed creating archive: ");
        os_puts(lib_path);
        os_putc('\n');
        return 1;
    }
    cur_off = (uint32_t)sizeof(hlib_header_t);

    /* Append each HOBO v1 .O member and index its exported GLOBAL symbols */
    for (i = 0; i < obj_argc; i++) {
        const char *opath = obj_argv[i];
        hobo_header_t ohdr;
        uint32_t fsize;
        uint32_t rem, src_off;
        uint32_t sym_file_off, str_file_off;
        uint16_t symtab_bytes;
        uint16_t seg_osym = 0, seg_ostr = 0;
        hobo_sym_t __far *osyms = (hobo_sym_t __far *)0;
        char       __far *ostr  = (char       __far *)0;
        uint16_t s;

        fsize = os_file_size(opath);
        if (fsize < (uint32_t)sizeof(hobo_header_t) || fsize > 65535ul) {
            os_puts("AR: Cannot read object: ");
            os_puts(opath);
            os_putc('\n');
            return 1;
        }
        if (!read_chunked(opath, (uint8_t __far *)&ohdr, (uint16_t)sizeof(hobo_header_t), 0)) {
            os_puts("AR: Failed reading header: ");
            os_puts(opath);
            os_putc('\n');
            return 1;
        }
        if (ohdr.magic[0] != HOBO_MAGIC_0 || ohdr.magic[1] != HOBO_MAGIC_1 ||
            ohdr.magic[2] != HOBO_MAGIC_2 || ohdr.magic[3] != HOBO_MAGIC_3 ||
            ohdr.version != HOBO_VERSION) {
            os_puts("AR: Not a valid HOBO v1 object: ");
            os_puts(opath);
            os_putc('\n');
            return 1;
        }

        /* Record member entry */
        ar_basename_upper(opath, s_members[m_count].name, HLIB_NAME_LEN);
        s_members[m_count].offset = cur_off;
        s_members[m_count].size   = fsize;

        /* Stream raw .O bytes into archive */
        rem = fsize;
        src_off = 0;
        while (rem > 0) {
            uint16_t chunk = (rem > (uint32_t)AR_IO_BUF_SZ) ? AR_IO_BUF_SZ : (uint16_t)rem;
            if (!read_chunked(opath, s_iobuf, chunk, src_off)) {
                os_puts("AR: Read error on ");
                os_puts(opath);
                os_putc('\n');
                return 1;
            }
            if (!write_chunked(lib_path, s_iobuf, chunk, cur_off, &started)) {
                os_puts("AR: Write error on ");
                os_puts(lib_path);
                os_putc('\n');
                return 1;
            }
            src_off += (uint32_t)chunk;
            cur_off += (uint32_t)chunk;
            rem     -= (uint32_t)chunk;
        }

        /* Read member's symtab + strtab to extract defined GLOBAL symbols */
        sym_file_off = (uint32_t)sizeof(hobo_header_t) + (uint32_t)ohdr.text_size + (uint32_t)ohdr.data_size;
        symtab_bytes = (uint16_t)(ohdr.sym_count * (uint16_t)sizeof(hobo_sym_t));
        str_file_off = sym_file_off + (uint32_t)symtab_bytes +
                       (uint32_t)(ohdr.rel_count * (uint16_t)sizeof(hobo_rel_t));

        if (ohdr.sym_count > 0 && ohdr.strtab_size > 0) {
            seg_osym = os_mem_alloc((uint16_t)((symtab_bytes + 15u) >> 4));
            seg_ostr = os_mem_alloc((uint16_t)((ohdr.strtab_size + 15u) >> 4));
            if (!seg_osym || !seg_ostr) {
                if (seg_osym) os_mem_free(seg_osym);
                if (seg_ostr) os_mem_free(seg_ostr);
                os_puts("AR: Out of memory indexing symbols\n");
                return 1;
            }
            osyms = (hobo_sym_t __far *)MK_FP(seg_osym, 0);
            ostr  = (char       __far *)MK_FP(seg_ostr, 0);

            if (!read_chunked(opath, (uint8_t __far *)osyms, symtab_bytes, sym_file_off) ||
                !read_chunked(opath, (uint8_t __far *)ostr, ohdr.strtab_size, str_file_off)) {
                os_mem_free(seg_osym);
                os_mem_free(seg_ostr);
                os_puts("AR: Failed reading symbol table from ");
                os_puts(opath);
                os_putc('\n');
                return 1;
            }

            for (s = 0; s < ohdr.sym_count; s++) {
                if ((osyms[s].flags & HOBO_SYM_GLOBAL) && !(osyms[s].flags & HOBO_SYM_EXTERN)) {
                    uint16_t noff = osyms[s].name_off;
                    uint16_t nlen = 0;
                    if (noff >= ohdr.strtab_size) continue;
                    while ((uint16_t)(noff + nlen) < ohdr.strtab_size && ostr[noff + nlen] != '\0') nlen++;
                    if (sym_count >= AR_MAX_SYMS || (uint16_t)(strtab_pos + nlen + 1u) > AR_STRTAB_MAX) {
                        os_mem_free(seg_osym);
                        os_mem_free(seg_ostr);
                        os_puts("AR: Symbol index full\n");
                        return 1;
                    }
                    s_syms[sym_count].name_off   = strtab_pos;
                    s_syms[sym_count].member_idx = m_count;
                    sym_count++;
                    {
                        uint16_t k;
                        for (k = 0; k < nlen; k++) s_strtab[strtab_pos++] = ostr[noff + k];
                        s_strtab[strtab_pos++] = '\0';
                    }
                }
            }

            os_mem_free(seg_osym);
            os_mem_free(seg_ostr);
        }

        if (verbose) {
            os_puts("a - ");
            ar_puts_far(s_members[m_count].name);
            os_puts(" (");
            ar_print_uint((uint16_t)fsize);
            os_puts(" bytes)\n");
        }
        m_count++;
    }

    /* Write member table, symbol table, and symbol string table */
    hdr.magic[0]     = HLIB_MAGIC_0;
    hdr.magic[1]     = HLIB_MAGIC_1;
    hdr.magic[2]     = HLIB_MAGIC_2;
    hdr.magic[3]     = HLIB_MAGIC_3;
    hdr.version      = HLIB_VERSION;
    hdr.flags        = 0;
    hdr.member_count = m_count;
    hdr.sym_count    = sym_count;
    hdr.dir_off      = cur_off;
    hdr.strtab_size  = strtab_pos;
    hdr.reserved     = 0;

    {
        uint16_t dir_bytes = (uint16_t)(m_count * (uint16_t)sizeof(hlib_member_t));
        uint16_t sym_bytes = (uint16_t)(sym_count * (uint16_t)sizeof(hlib_sym_t));

        if (dir_bytes > 0) {
            if (!write_chunked(lib_path, (const uint8_t __far *)s_members, dir_bytes, cur_off, &started)) {
                os_puts("AR: Failed writing member directory\n");
                return 1;
            }
            cur_off += (uint32_t)dir_bytes;
        }

        hdr.sym_off = cur_off;

        if (sym_bytes > 0) {
            if (!write_chunked(lib_path, (const uint8_t __far *)s_syms, sym_bytes, cur_off, &started)) {
                os_puts("AR: Failed writing symbol table\n");
                return 1;
            }
            cur_off += (uint32_t)sym_bytes;
        }

        if (strtab_pos > 0) {
            if (!write_chunked(lib_path, (const uint8_t __far *)s_strtab, strtab_pos, cur_off, &started)) {
                os_puts("AR: Failed writing symbol string table\n");
                return 1;
            }
        }
    }

    /* Rewrite final header at offset 0 */
    if (!write_chunked(lib_path, (const uint8_t __far *)&hdr, (uint16_t)sizeof(hlib_header_t), 0, &started)) {
        os_puts("AR: Failed writing final header\n");
        return 1;
    }

    if (verbose) {
        os_puts("AR: Created ");
        os_puts(lib_path);
        os_puts(" (");
        ar_print_uint(m_count);
        os_puts(" members, ");
        ar_print_uint(sym_count);
        os_puts(" symbols)\n");
    }
    return 0;
}

/* =========================================================================
 * Command: List Members (AR t[v] <archive.lib>)
 * ========================================================================= */
static int ar_cmd_list(const char *lib_path, int verbose) {
    hlib_header_t hdr;
    uint16_t i, s;

    if (!ar_load_index(lib_path, &hdr)) return 1;

    for (i = 0; i < hdr.member_count; i++) {
        ar_puts_far(s_members[i].name);
        if (verbose) {
            os_puts("  ");
            ar_print_uint((uint16_t)s_members[i].size);
            os_puts(" bytes");
            for (s = 0; s < hdr.sym_count; s++) {
                if (s_syms[s].member_idx == i) {
                    os_putc(' ');
                    ar_puts_far(s_strtab + s_syms[s].name_off);
                }
            }
        }
        os_putc('\n');
    }
    return 0;
}

/* =========================================================================
 * Command: List Symbol Index (AR s <archive.lib>)
 * ========================================================================= */
static int ar_cmd_syms(const char *lib_path) {
    hlib_header_t hdr;
    uint16_t s;

    if (!ar_load_index(lib_path, &hdr)) return 1;

    for (s = 0; s < hdr.sym_count; s++) {
        ar_puts_far(s_strtab + s_syms[s].name_off);
        os_puts(" -> ");
        if (s_syms[s].member_idx < hdr.member_count) {
            ar_puts_far(s_members[s_syms[s].member_idx].name);
        } else {
            os_puts("?");
        }
        os_putc('\n');
    }
    return 0;
}

/* =========================================================================
 * Command: Extract Members (AR x[v] <archive.lib> [member])
 * ========================================================================= */
static int ar_cmd_extract(const char *lib_path, const char *target_member, int verbose) {
    hlib_header_t hdr;
    uint16_t i;
    int extracted = 0;

    if (!ar_load_index(lib_path, &hdr)) return 1;

    for (i = 0; i < hdr.member_count; i++) {
        char out_name[HLIB_NAME_LEN];
        uint32_t rem, src_off, dst_off;
        int started = 0;
        uint16_t k;

        if (target_member && ar_stricmp_far(s_members[i].name, target_member) != 0) {
            continue;
        }

        for (k = 0; k < HLIB_NAME_LEN; k++) out_name[k] = s_members[i].name[k];
        out_name[HLIB_NAME_LEN - 1] = '\0';

        os_file_delete(out_name);
        rem = s_members[i].size;
        src_off = s_members[i].offset;
        dst_off = 0;
        while (rem > 0) {
            uint16_t chunk = (rem > (uint32_t)AR_IO_BUF_SZ) ? AR_IO_BUF_SZ : (uint16_t)rem;
            if (!read_chunked(lib_path, s_iobuf, chunk, src_off) ||
                !write_chunked(out_name, s_iobuf, chunk, dst_off, &started)) {
                os_puts("AR: Extraction failed: ");
                os_puts(out_name);
                os_putc('\n');
                return 1;
            }
            src_off += (uint32_t)chunk;
            dst_off += (uint32_t)chunk;
            rem     -= (uint32_t)chunk;
        }
        if (verbose) {
            os_puts("x - ");
            os_puts(out_name);
            os_putc('\n');
        }
        extracted++;
    }

    if (target_member && extracted == 0) {
        os_puts("AR: Member not found: ");
        os_puts(target_member);
        os_putc('\n');
        return 1;
    }
    return 0;
}

/* =========================================================================
 * CLI Entry Point
 * ========================================================================= */
static void print_usage(void) {
    os_puts("hobbyOS Archiver (AR) v1.0 - HLIB v1\n");
    os_puts("Usage:\n");
    os_puts("  AR rcs[v] <lib> <obj1.o> [...]  Create archive with symbol index\n");
    os_puts("  AR t[v]   <lib>                 List members (v = sizes & symbols)\n");
    os_puts("  AR s      <lib>                 List exported symbol index\n");
    os_puts("  AR x[v]   <lib> [member]        Extract all or one member\n");
}

int app_main(void) {
    char args[256];
    char *argv[40];
    int argc = 0;
    const char *flags;
    int mode = 0; /* 'c', 't', 's', 'x' */
    int verbose = 0;
    int rc = 1;
    int i;

    {
        const char *src = os_get_args();
        char *p;
        int n = 0;
        while (n < 255 && src[n]) { args[n] = src[n]; n++; }
        args[n] = '\0';
        p = args;
        while (*p && argc < 40) {
            while (*p == ' ' || *p == '\t') p++;
            if (!*p) break;
            argv[argc++] = p;
            while (*p && *p != ' ' && *p != '\t') p++;
            if (*p) *p++ = '\0';
        }
    }

    if (argc < 2) {
        print_usage();
        return 1;
    }

    flags = argv[0];
    if (flags[0] == '-') flags++;

    for (i = 0; flags[i]; i++) {
        char c = flags[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        if (c == 'c' || c == 'r') {
            mode = 'c';
        } else if (c == 't') {
            mode = 't';
        } else if (c == 'x') {
            mode = 'x';
        } else if (c == 's') {
            if (mode == 0) mode = 's';
        } else if (c == 'v') {
            verbose = 1;
        } else {
            os_puts("AR: Unknown flag: ");
            os_putc(c);
            os_putc('\n');
            return 1;
        }
    }

    if (mode == 0) {
        print_usage();
        return 1;
    }

    if (!ar_alloc_pools()) return 1;

    if (mode == 'c') {
        rc = ar_cmd_create(argv[1], argc - 2, argv + 2, verbose);
    } else if (mode == 't') {
        rc = ar_cmd_list(argv[1], verbose);
    } else if (mode == 's') {
        rc = ar_cmd_syms(argv[1]);
    } else if (mode == 'x') {
        rc = ar_cmd_extract(argv[1], (argc >= 3) ? argv[2] : (const char *)0, verbose);
    }

    ar_free_pools();
    return rc;
}
