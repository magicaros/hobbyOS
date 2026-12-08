/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * hobbyOS Native 8086 Assembler (ASM.EXE) - CLI, passes, directives & emitters.
 */

#include "asm.h"

asm_state_t g_asm;

/* =========================================================================
 * Freestanding String & Formatting Helpers
 * ========================================================================= */
int asm_strlen(const char *s) {
    int n = 0;
    while (s[n]) n++;
    return n;
}

char asm_toupper(char c) {
    if (c >= 'a' && c <= 'z') return (char)(c - 'a' + 'A');
    return c;
}

int asm_strcmp(const char *a, const char *b) {
    while (*a && *b && *a == *b) { a++; b++; }
    return (int)(uint8_t)*a - (int)(uint8_t)*b;
}

int asm_stricmp(const char *a, const char *b) {
    uint8_t ca, cb;
    for (;;) {
        ca = (uint8_t)*a++;
        cb = (uint8_t)*b++;
        if (ca >= 'a' && ca <= 'z') ca = (uint8_t)(ca - 32);
        if (cb >= 'a' && cb <= 'z') cb = (uint8_t)(cb - 32);
        if (ca != cb || ca == 0) return (int)ca - (int)cb;
    }
}

int asm_strnicmp(const char *a, const char *b, int n) {
    int i;
    for (i = 0; i < n; i++) {
        uint8_t ca = (uint8_t)a[i];
        uint8_t cb = (uint8_t)b[i];
        if (ca >= 'a' && ca <= 'z') ca = (uint8_t)(ca - 32);
        if (cb >= 'a' && cb <= 'z') cb = (uint8_t)(cb - 32);
        if (ca != cb || ca == 0) return (int)ca - (int)cb;
    }
    return 0;
}

void asm_strcpy(char *dst, const char *src, int max_len) {
    int i = 0;
    while (i < max_len - 1 && src[i]) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

int asm_is_space(char c) { return (c == ' ' || c == '\t' || c == '\r' || c == '\n'); }
int asm_is_alpha(char c) { return ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')); }
int asm_is_digit(char c) { return (c >= '0' && c <= '9'); }
int asm_is_alnum(char c) { return (asm_is_alpha(c) || asm_is_digit(c)); }
int asm_is_ident_start(char c) { return (asm_is_alpha(c) || c == '_' || c == '?'); }
int asm_is_ident_char(char c)  { return (asm_is_alnum(c) || c == '_' || c == '?' || c == '@'); }

void asm_print_uint(uint16_t v) {
    char buf[8];
    int i = 0;
    if (v == 0) { os_putc('0'); return; }
    while (v > 0) {
        buf[i++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    while (i > 0) os_putc(buf[--i]);
}

void asm_print_hex8(uint8_t v) {
    static const char hex[] = "0123456789ABCDEF";
    os_putc(hex[(v >> 4) & 0xF]);
    os_putc(hex[v & 0xF]);
}

void asm_print_hex16(uint16_t v) {
    asm_print_hex8((uint8_t)(v >> 8));
    asm_print_hex8((uint8_t)(v & 0xFF));
}

/* =========================================================================
 * Diagnostics & Byte Emission
 * ========================================================================= */
void asm_error(const char *msg) {
    g_asm.errors++;
    os_puts(g_asm.cur_file);
    os_putc(':');
    asm_print_uint(g_asm.cur_line);
    os_puts(": error: ");
    os_puts(msg);
    os_putc('\n');
}

void asm_error_s(const char *msg, const char *arg) {
    g_asm.errors++;
    os_puts(g_asm.cur_file);
    os_putc(':');
    asm_print_uint(g_asm.cur_line);
    os_puts(": error: ");
    os_puts(msg);
    os_puts(": ");
    os_puts(arg);
    os_putc('\n');
}

uint16_t asm_cur_pc(void) {
    if (g_asm.fmt == ASM_FMT_BIN) {
        return (uint16_t)(g_asm.org + g_asm.sec_pos[HOBO_SEC_TEXT]);
    }
    return g_asm.sec_pos[g_asm.cur_sec];
}

void asm_emit8(uint8_t b) {
    uint8_t sec = (g_asm.fmt == ASM_FMT_BIN) ? HOBO_SEC_TEXT : g_asm.cur_sec;
    uint16_t pos = g_asm.sec_pos[sec];

    if (g_asm.pass == 2) {
        if (sec == HOBO_SEC_TEXT) {
            if (pos < ASM_TEXT_MAX) {
                g_asm.buf_text[pos] = b;
            } else {
                asm_error("Output .text/.bin exceeds 32 KB limit");
            }
        } else if (sec == HOBO_SEC_DATA) {
            if (pos < ASM_DATA_MAX) {
                g_asm.buf_data[pos] = b;
            } else {
                asm_error("Output .data exceeds 16 KB limit");
            }
        } else {
            asm_error("Cannot emit initialized data in .bss section");
        }
        if (g_asm.do_list && g_asm.list_nbytes < 16) {
            g_asm.list_bytes[g_asm.list_nbytes++] = b;
        }
    }
    g_asm.sec_pos[sec] = (uint16_t)(pos + 1u);
}

void asm_emit16(uint16_t w) {
    asm_emit8((uint8_t)(w & 0xFF));
    asm_emit8((uint8_t)((w >> 8) & 0xFF));
}

void asm_emit_reloc(uint8_t type, int16_t sym_idx, int16_t addend) {
    uint8_t sec;
    if (g_asm.fmt != ASM_FMT_OBJ || g_asm.pass != 2) return;
    if (sym_idx < 0) return;
    sec = g_asm.cur_sec;
    if (sec != HOBO_SEC_TEXT && sec != HOBO_SEC_DATA) return;
    if (g_asm.rel_count >= ASM_MAX_RELS) {
        asm_error("Relocation table full");
        return;
    }
    g_asm.rels[g_asm.rel_count].offset  = g_asm.sec_pos[sec];
    g_asm.rels[g_asm.rel_count].sym_idx = (uint16_t)sym_idx;
    g_asm.rels[g_asm.rel_count].section = sec;
    g_asm.rels[g_asm.rel_count].type    = type;
    g_asm.rels[g_asm.rel_count].addend  = addend;
    g_asm.rel_count++;
}

/* =========================================================================
 * Buffered Listing File Writer (-l)
 * ========================================================================= */
#define LST_BUF_SZ 1024
static char     s_lst_path[ASM_PATH_MAX];
static uint8_t  s_lst_buf[LST_BUF_SZ];
static uint16_t s_lst_pos;
static uint32_t s_lst_file_off;
static uint8_t  s_lst_started;

static void lst_flush(void) {
    if (s_lst_pos == 0) return;
    if (!s_lst_started) {
        os_file_delete(s_lst_path);
        os_file_write(s_lst_path, (const void __far *)s_lst_buf, s_lst_pos);
        s_lst_started = 1;
    } else {
        os_file_write_offset(s_lst_path, (const void __far *)s_lst_buf, s_lst_pos, s_lst_file_off);
    }
    s_lst_file_off += (uint32_t)s_lst_pos;
    s_lst_pos = 0;
}

static void lst_putc(char c) {
    if (s_lst_pos >= LST_BUF_SZ) lst_flush();
    s_lst_buf[s_lst_pos++] = (uint8_t)c;
}

static void lst_puts(const char *s) {
    while (*s) lst_putc(*s++);
}

static void lst_hex8(uint8_t v) {
    static const char hex[] = "0123456789ABCDEF";
    lst_putc(hex[(v >> 4) & 0xF]);
    lst_putc(hex[v & 0xF]);
}

static void lst_hex16(uint16_t v) {
    lst_hex8((uint8_t)(v >> 8));
    lst_hex8((uint8_t)(v & 0xFF));
}

static void lst_write_line(uint16_t line_no, const char *raw_line) {
    uint8_t i;
    char num[6];
    int k = 0;
    uint16_t v = line_no;

    /* 4-digit right-aligned line number */
    if (v == 0) num[k++] = '0';
    else { while (v > 0 && k < 5) { num[k++] = (char)('0' + (v % 10u)); v /= 10u; } }
    for (i = (uint8_t)k; i < 4; i++) lst_putc(' ');
    while (k > 0) lst_putc(num[--k]);
    lst_putc(' ');

    /* Address & bytes */
    if (g_asm.list_nbytes > 0) {
        lst_hex16(g_asm.list_addr);
        lst_putc(' ');
        for (i = 0; i < 8; i++) {
            if (i < g_asm.list_nbytes) lst_hex8(g_asm.list_bytes[i]);
            else { lst_putc(' '); lst_putc(' '); }
        }
        lst_putc(g_asm.list_nbytes > 8 ? '+' : ' ');
    } else {
        for (i = 0; i < 22; i++) lst_putc(' ');
    }
    lst_putc(' ');
    lst_puts(raw_line);
    lst_putc('\r');
    lst_putc('\n');
}

/* =========================================================================
 * Streaming Source Reader with %include Stack
 * ========================================================================= */
#define SRC_BUF_SZ 2048

typedef struct {
    char     path[ASM_PATH_MAX];
    uint32_t file_size;
    uint32_t file_off;
    uint16_t buf_len;
    uint16_t buf_pos;
    uint16_t line_no;
    uint8_t  buf[SRC_BUF_SZ];
} src_file_t;

static src_file_t s_inc_stack[ASM_MAX_INCLUDES];
static int s_inc_depth = 0;

static int src_push_file(const char *path) {
    long sz;
    src_file_t *sf;
    if (s_inc_depth >= ASM_MAX_INCLUDES) {
        asm_error("Maximum %include nesting depth exceeded");
        return 0;
    }
    sz = os_file_size(path);
    if (sz < 0) {
        asm_error_s("Cannot open source file", path);
        return 0;
    }
    sf = &s_inc_stack[s_inc_depth++];
    asm_strcpy(sf->path, path, ASM_PATH_MAX);
    sf->file_size = (uint32_t)sz;
    sf->file_off  = 0;
    sf->buf_len   = 0;
    sf->buf_pos   = 0;
    sf->line_no   = 0;
    return 1;
}

static int src_getc(src_file_t *sf) {
    if (sf->buf_pos >= sf->buf_len) {
        uint16_t got;
        if (sf->file_off >= sf->file_size) return -1;
        got = os_file_read_offset(sf->path, (void __far *)sf->buf, SRC_BUF_SZ, sf->file_off);
        if (got == 0 || got == 0xFFFFu) return -1;
        sf->file_off += (uint32_t)got;
        sf->buf_len   = got;
        sf->buf_pos   = 0;
    }
    return (int)sf->buf[sf->buf_pos++];
}

static int src_readline(char *out, int max_len) {
    while (s_inc_depth > 0) {
        src_file_t *sf = &s_inc_stack[s_inc_depth - 1];
        int k = 0;
        int c = src_getc(sf);
        if (c < 0) {
            s_inc_depth--;
            continue;
        }
        sf->line_no++;
        asm_strcpy(g_asm.cur_file, sf->path, ASM_PATH_MAX);
        g_asm.cur_line = sf->line_no;
        while (c >= 0 && c != '\n') {
            if (c != '\r' && k < max_len - 1) {
                out[k++] = (char)c;
            }
            c = src_getc(sf);
        }
        out[k] = '\0';
        return 1;
    }
    return 0;
}

/* Resolve an %include path relative to current source file's directory */
static void resolve_include_path(const char *inc_name, char *out, int max_len) {
    int i, last_slash = -1;
    /* Absolute path or device path (e.g. /INC/FOO.INC or SYS:FOO.INC) */
    if (inc_name[0] == '/' || inc_name[0] == '\\') {
        asm_strcpy(out, inc_name, max_len);
        return;
    }
    for (i = 0; inc_name[i]; i++) {
        if (inc_name[i] == ':') {
            asm_strcpy(out, inc_name, max_len);
            return;
        }
    }
    /* Find directory prefix of current file */
    for (i = 0; g_asm.cur_file[i]; i++) {
        if (g_asm.cur_file[i] == '/' || g_asm.cur_file[i] == '\\' || g_asm.cur_file[i] == ':') {
            last_slash = i;
        }
    }
    if (last_slash >= 0) {
        int k = 0;
        for (i = 0; i <= last_slash && k < max_len - 1; i++) {
            out[k++] = g_asm.cur_file[i];
        }
        for (i = 0; inc_name[i] && k < max_len - 1; i++) {
            out[k++] = inc_name[i];
        }
        out[k] = '\0';
    } else {
        asm_strcpy(out, inc_name, max_len);
    }
}

/* =========================================================================
 * Statement & Directive Processor
 * ========================================================================= */
static void define_label(const char *name, uint16_t val, uint8_t sec, uint8_t is_equ) {
    int idx;
    if (!is_equ && name[0] != '.') {
        asm_strcpy(g_asm.last_global_label, name, ASM_SYM_NAME_LEN);
    }
    idx = asm_add_sym(name);
    if (idx < 0) return;
    if (g_asm.pass == 1) {
        if (g_asm.sizing_pass == 1) {
            if (g_asm.syms[idx].defined && !is_equ) {
                asm_error_s("Duplicate label definition", name);
                return;
            }
            g_asm.syms[idx].value   = val;
            g_asm.syms[idx].section = sec;
            g_asm.syms[idx].defined = 1;
            g_asm.syms[idx].is_equ  = is_equ;
        } else {
            if (g_asm.syms[idx].value != val) {
                g_asm.syms[idx].value = val;
                g_asm.label_shifted = 1;
            }
            g_asm.syms[idx].section = sec;
            g_asm.syms[idx].defined = 1;
            g_asm.syms[idx].is_equ  = is_equ;
        }
    } else {
        /* Update EQU or verify phase stability */
        if (is_equ) {
            g_asm.syms[idx].value = val;
        } else if (g_asm.syms[idx].value != val && g_asm.errors == 0) {
            asm_error_s("Phase error (label address shifted on pass 2)", name);
        }
    }
}

static int hex_digit_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* Pure 16-bit parser for 32-bit numeric literals in DD (avoids Watcom 32-bit helpers) */
static int parse_u32_literal(const char **pp, uint16_t *out_lo, uint16_t *out_hi) {
    const char *p = asm_skip_ws(*pp);
    const char *end;
    uint16_t lo = 0, hi = 0;

    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
        p += 2;
        if (hex_digit_val(*p) < 0) return 0;
        while (hex_digit_val(*p) >= 0) {
            uint16_t hv = (uint16_t)hex_digit_val(*p++);
            hi = (uint16_t)((hi << 4) | (lo >> 12));
            lo = (uint16_t)((lo << 4) | hv);
        }
        end = asm_skip_ws(p);
        if (*end != '\0' && *end != ',' && *end != ';') return 0;
        *pp = p;
        *out_lo = lo;
        *out_hi = hi;
        return 1;
    }

    if (asm_is_digit(*p)) {
        const char *start = p;
        const char *q = p;
        char suf;
        while (asm_is_alnum(*q) || *q == '_') q++;
        end = asm_skip_ws(q);
        if (*end != '\0' && *end != ',' && *end != ';') return 0;
        suf = asm_toupper(q[-1]);
        if (suf == 'H' && q > start + 1) {
            const char *s = start;
            while (s < q - 1) {
                int hv = hex_digit_val(*s++);
                if (hv < 0) return 0;
                hi = (uint16_t)((hi << 4) | (lo >> 12));
                lo = (uint16_t)((lo << 4) | (uint16_t)hv);
            }
            *pp = q;
            *out_lo = lo;
            *out_hi = hi;
            return 1;
        }
        /* Plain decimal: val = val*10 + d using pure 16-bit shifts & adds */
        while (p < q) {
            uint16_t d, lo2, hi2, lo8, hi8, tlo;
            if (!asm_is_digit(*p)) return 0;
            d = (uint16_t)(*p++ - '0');
            /* val * 2 */
            hi2 = (uint16_t)((hi << 1) | (lo >> 15));
            lo2 = (uint16_t)(lo << 1);
            /* val * 8 */
            hi8 = (uint16_t)((hi << 3) | (lo >> 13));
            lo8 = (uint16_t)(lo << 3);
            /* val * 10 = val*8 + val*2 */
            tlo = (uint16_t)(lo8 + lo2);
            hi  = (uint16_t)(hi8 + hi2 + (tlo < lo8 ? 1u : 0u));
            lo  = (uint16_t)(tlo + d);
            if (lo < tlo) hi++;
        }
        *pp = q;
        *out_lo = lo;
        *out_hi = hi;
        return 1;
    }
    return 0;
}

static void handle_db_dw_dd(int width, const char *args) {
    const char *p = asm_skip_ws(args);
    while (*p && *p != ';') {
        p = asm_skip_ws(p);
        if (width == 1 && (*p == '"' || *p == '\'')) {
            /* String literal in DB */
            char q = *p++;
            while (*p && *p != q) {
                asm_emit8((uint8_t)*p++);
            }
            if (*p != q) {
                asm_error("Unterminated string in DB");
                return;
            }
            p++;
        } else if (width == 4) {
            uint16_t lo = 0, hi = 0;
            const char *save = p;
            if (parse_u32_literal(&p, &lo, &hi)) {
                asm_emit16(lo);
                asm_emit16(hi);
            } else {
                asm_expr_t e;
                p = save;
                if (!asm_parse_expr(&p, &e)) {
                    asm_error("Invalid expression in DD");
                    return;
                }
                if (g_asm.fmt == ASM_FMT_OBJ && e.sym_idx >= 0) {
                    int16_t addend = (int16_t)(e.val - (int16_t)g_asm.syms[e.sym_idx].value);
                    asm_emit_reloc(HOBO_REL_ABS16, e.sym_idx, addend);
                    asm_emit16(0);
                } else {
                    asm_emit16((uint16_t)e.val);
                }
                asm_emit16(0);
            }
        } else {
            asm_expr_t e;
            if (!asm_parse_expr(&p, &e)) {
                asm_error("Invalid expression in data directive");
                return;
            }
            if (width == 1) {
                asm_emit8((uint8_t)(e.val & 0xFF));
            } else {
                if (g_asm.fmt == ASM_FMT_OBJ && e.sym_idx >= 0) {
                    int16_t addend = (int16_t)(e.val - (int16_t)g_asm.syms[e.sym_idx].value);
                    asm_emit_reloc(HOBO_REL_ABS16, e.sym_idx, addend);
                    asm_emit16(0);
                } else {
                    asm_emit16((uint16_t)e.val);
                }
            }
        }
        p = asm_skip_ws(p);
        if (*p == ',') p++;
        else if (*p != '\0' && *p != ';') {
            asm_error("Expected ',' in data directive");
            return;
        }
    }
}

static void handle_res(int width, const char *args) {
    const char *p = asm_skip_ws(args);
    asm_expr_t e;
    uint16_t total, i;
    if (!asm_parse_expr(&p, &e) || !e.known) {
        asm_error("RESB/RESW/RESD requires a constant count");
        return;
    }
    total = (uint16_t)((uint16_t)e.val * (uint16_t)width);
    if (g_asm.fmt == ASM_FMT_OBJ && g_asm.cur_sec == HOBO_SEC_BSS) {
        g_asm.sec_pos[HOBO_SEC_BSS] = (uint16_t)(g_asm.sec_pos[HOBO_SEC_BSS] + total);
    } else {
        for (i = 0; i < total; i++) asm_emit8(0);
    }
}

static void handle_global_extern(int is_extern, const char *args) {
    const char *p = asm_skip_ws(args);
    while (*p && *p != ';') {
        char name[ASM_SYM_NAME_LEN];
        int k = 0, idx;
        p = asm_skip_ws(p);
        while (asm_is_ident_char(*p)) {
            if (k < ASM_SYM_NAME_LEN - 1) name[k++] = *p;
            p++;
        }
        name[k] = '\0';
        if (k == 0) break;
        idx = asm_add_sym(name);
        if (idx >= 0) {
            if (is_extern) g_asm.syms[idx].flags |= HOBO_SYM_EXTERN;
            else           g_asm.syms[idx].flags |= HOBO_SYM_GLOBAL;
        }
        p = asm_skip_ws(p);
        if (*p == ',') p++;
        else break;
    }
}

static void process_statement(const char *stmt);
static void process_source_line(const char *line);

/* =========================================================================
 * Conditional Assembly (%ifdef / %ifndef / %else / %endif)
 * ========================================================================= */
typedef struct {
    uint8_t parent_active;
    uint8_t this_active;
    uint8_t saw_else;
} cond_frame_t;

static cond_frame_t s_cond_stack[ASM_MAX_COND_DEPTH];
static int s_cond_depth = 0;

static int cond_is_active(void) {
    if (s_cond_depth <= 0) return 1;
    return (int)s_cond_stack[s_cond_depth - 1].this_active;
}

static int handle_cond_directive(const char *line) {
    const char *p = asm_skip_ws(line);
    char tok[16];
    int k = 0;

    if (*p != '%') return 0;
    p++;
    while (asm_is_ident_char(*p)) {
        if (k < 15) tok[k++] = *p;
        p++;
    }
    tok[k] = '\0';

    if (asm_stricmp(tok, "ifdef") == 0 || asm_stricmp(tok, "ifndef") == 0) {
        int is_ifndef = (asm_stricmp(tok, "ifndef") == 0);
        char name[ASM_MACRO_NAME];
        int nk = 0;
        uint8_t parent = (uint8_t)cond_is_active();
        uint8_t defined, active;

        p = asm_skip_ws(p);
        while (asm_is_ident_char(*p)) {
            if (nk < ASM_MACRO_NAME - 1) name[nk++] = *p;
            p++;
        }
        name[nk] = '\0';
        if (s_cond_depth >= ASM_MAX_COND_DEPTH) {
            asm_error("Maximum %ifdef nesting depth exceeded");
            return 1;
        }
        if (nk == 0) {
            asm_error("%ifdef/%ifndef requires a macro name");
            defined = 0;
        } else {
            defined = (uint8_t)((asm_find_macro(name) >= 0 || asm_find_mlmacro(name) >= 0) ? 1 : 0);
        }
        active = (uint8_t)(parent && (is_ifndef ? !defined : defined));
        s_cond_stack[s_cond_depth].parent_active = parent;
        s_cond_stack[s_cond_depth].this_active   = active;
        s_cond_stack[s_cond_depth].saw_else      = 0;
        s_cond_depth++;
        return 1;
    }

    if (asm_stricmp(tok, "else") == 0) {
        if (s_cond_depth <= 0) {
            asm_error("%else without matching %ifdef/%ifndef");
        } else if (s_cond_stack[s_cond_depth - 1].saw_else) {
            asm_error("Duplicate %else in conditional block");
        } else {
            s_cond_stack[s_cond_depth - 1].saw_else = 1;
            s_cond_stack[s_cond_depth - 1].this_active = (uint8_t)(
                s_cond_stack[s_cond_depth - 1].parent_active &&
                !s_cond_stack[s_cond_depth - 1].this_active
            );
        }
        return 1;
    }

    if (asm_stricmp(tok, "endif") == 0) {
        if (s_cond_depth <= 0) {
            asm_error("%endif without matching %ifdef/%ifndef");
        } else {
            s_cond_depth--;
        }
        return 1;
    }

    return 0;
}

/* =========================================================================
 * Multi-Line %macro Argument Splitting & Recursive Expansion
 * ========================================================================= */
typedef struct {
    char    args[ASM_MAX_MLMACRO_ARGS][ASM_MLMACRO_ARG_LEN];
    uint8_t argc;
} ml_frame_t;

static ml_frame_t s_ml_frames[ASM_MAX_MLMACRO_DEPTH];
static int        s_ml_depth = 0;
static char       s_ml_line_buf[ASM_LINE_MAX];
static char       s_ml_sub_buf[ASM_LINE_MAX];
static char       s_exp_line_buf[ASM_LINE_MAX];

static int split_ml_args(const char *p, ml_frame_t *fr) {
    fr->argc = 0;
    p = asm_skip_ws(p);
    if (*p == '\0' || *p == ';') return 1;

    while (*p && *p != ';') {
        char *dst;
        int k = 0;
        char quote = 0;
        int brace_depth = 0;

        if (fr->argc >= ASM_MAX_MLMACRO_ARGS) {
            asm_error("Too many macro arguments (max 9)");
            return 0;
        }
        p = asm_skip_ws(p);
        dst = fr->args[fr->argc];

        /* Optional NASM {...} grouping for arguments containing commas */
        if (*p == '{') {
            brace_depth = 1;
            p++;
            while (*p && brace_depth > 0) {
                if (*p == '{') brace_depth++;
                else if (*p == '}') {
                    brace_depth--;
                    if (brace_depth == 0) { p++; break; }
                }
                if (k < ASM_MLMACRO_ARG_LEN - 1) dst[k++] = *p;
                p++;
            }
            p = asm_skip_ws(p);
        } else {
            while (*p) {
                if (quote) {
                    if (k < ASM_MLMACRO_ARG_LEN - 1) dst[k++] = *p;
                    if (*p == quote) quote = 0;
                    p++;
                } else {
                    if (*p == '"' || *p == '\'') {
                        quote = *p;
                        if (k < ASM_MLMACRO_ARG_LEN - 1) dst[k++] = *p;
                        p++;
                    } else if (*p == ',' || *p == ';') {
                        break;
                    } else {
                        if (k < ASM_MLMACRO_ARG_LEN - 1) dst[k++] = *p;
                        p++;
                    }
                }
            }
        }

        while (k > 0 && asm_is_space(dst[k - 1])) k--;
        dst[k] = '\0';
        fr->argc++;

        p = asm_skip_ws(p);
        if (*p == ',') {
            p++;
            p = asm_skip_ws(p);
        } else {
            break;
        }
    }
    return 1;
}

static void subst_ml_params(const char *src, const ml_frame_t *fr, char *dst, int max_len) {
    const char *p = src;
    int out = 0;
    char quote = 0;

    while (*p && out < max_len - 1) {
        if (!quote && *p == ';') {
            while (*p && out < max_len - 1) dst[out++] = *p++;
            break;
        }
        if (quote) {
            if (*p == quote) quote = 0;
            dst[out++] = *p++;
            continue;
        }
        if (*p == '"' || *p == '\'') {
            quote = *p;
            dst[out++] = *p++;
            continue;
        }
        if (*p == '%' && p[1] >= '1' && p[1] <= '9') {
            uint8_t idx = (uint8_t)(p[1] - '1');
            if (idx < fr->argc) {
                const char *a = fr->args[idx];
                while (*a && out < max_len - 1) dst[out++] = *a++;
            }
            p += 2;
            continue;
        }
        dst[out++] = *p++;
    }
    dst[out] = '\0';
}

static void expand_mlmacro(int midx, const char *arg_str) {
    ml_frame_t *fr;
    uint16_t pos, end;
    uint8_t expected;
    int depth;

    if (s_ml_depth >= ASM_MAX_MLMACRO_DEPTH) {
        asm_error("Maximum %macro nesting depth exceeded");
        return;
    }

    depth = s_ml_depth;
    fr = &s_ml_frames[depth];
    if (!split_ml_args(arg_str, fr)) return;

    expected = g_asm.mlmacros[midx].nparams;
    if (fr->argc != expected) {
        asm_error("Macro argument count mismatch");
        return;
    }

    pos = g_asm.mlmacros[midx].body_off;
    end = (uint16_t)(pos + g_asm.mlmacros[midx].body_len);
    s_ml_depth++;

    while (pos < end) {
        int k = 0;
        while (pos < end) {
            char c = g_asm.mlmacro_pool[pos++];
            if (c == '\n') break;
            if (k < ASM_LINE_MAX - 1) s_ml_line_buf[k++] = c;
        }
        s_ml_line_buf[k] = '\0';
        subst_ml_params(s_ml_line_buf, &s_ml_frames[depth], s_ml_sub_buf, ASM_LINE_MAX);
        process_source_line(s_ml_sub_buf);
    }

    s_ml_depth--;
}

static void handle_times(const char *args) {
    const char *p = asm_skip_ws(args);
    asm_expr_t cnt;
    uint16_t n, i;
    char body[ASM_LINE_MAX];
    if (!asm_parse_expr(&p, &cnt) || !cnt.known) {
        asm_error("TIMES count must be a known constant");
        return;
    }
    if (cnt.val < 0) {
        asm_error("TIMES count is negative");
        return;
    }
    p = asm_skip_ws(p);
    asm_strcpy(body, p, ASM_LINE_MAX);
    n = (uint16_t)cnt.val;
    for (i = 0; i < n; i++) {
        process_statement(body);
    }
}

static void process_statement(const char *stmt) {
    const char *p = asm_skip_ws(stmt);
    char tok[ASM_SYM_NAME_LEN];
    int k = 0;

    if (*p == '\0' || *p == ';') return;

    /* Preprocessor directives starting with '%' */
    if (*p == '%') {
        p++;
        while (asm_is_ident_char(*p)) {
            if (k < ASM_SYM_NAME_LEN - 1) tok[k++] = *p;
            p++;
        }
        tok[k] = '\0';
        p = asm_skip_ws(p);

        if (asm_stricmp(tok, "define") == 0) {
            char mname[ASM_MACRO_NAME];
            char mval[ASM_MACRO_VAL];
            int mk = 0, vk = 0;
            while (asm_is_ident_char(*p)) {
                if (mk < ASM_MACRO_NAME - 1) mname[mk++] = *p;
                p++;
            }
            mname[mk] = '\0';
            p = asm_skip_ws(p);
            while (*p && *p != ';') {
                if (vk < ASM_MACRO_VAL - 1) mval[vk++] = *p;
                p++;
            }
            while (vk > 0 && asm_is_space(mval[vk - 1])) vk--;
            mval[vk] = '\0';
            if (mk > 0) asm_define_macro(mname, mval);
            return;
        }
        if (asm_stricmp(tok, "undef") == 0) {
            char mname[ASM_MACRO_NAME];
            int mk = 0;
            while (asm_is_ident_char(*p)) {
                if (mk < ASM_MACRO_NAME - 1) mname[mk++] = *p;
                p++;
            }
            mname[mk] = '\0';
            if (mk > 0) asm_undef_macro(mname);
            return;
        }
        if (asm_stricmp(tok, "include") == 0) {
            char inc_raw[ASM_PATH_MAX];
            char inc_full[ASM_PATH_MAX];
            int ik = 0;
            char q = 0;
            if (*p == '"' || *p == '\'') q = *p++;
            while (*p && (q ? (*p != q) : !asm_is_space(*p))) {
                if (ik < ASM_PATH_MAX - 1) inc_raw[ik++] = *p;
                p++;
            }
            inc_raw[ik] = '\0';
            resolve_include_path(inc_raw, inc_full, ASM_PATH_MAX);
            src_push_file(inc_full);
            return;
        }
        asm_error_s("Unknown preprocessor directive", tok);
        return;
    }

    /* Bracketed directives like [BITS 16], [ORG 0x7C00], [CPU 8086] */
    if (*p == '[') {
        char inner[ASM_LINE_MAX];
        int ik = 0;
        p++;
        while (*p && *p != ']') {
            if (ik < ASM_LINE_MAX - 1) inner[ik++] = *p;
            p++;
        }
        inner[ik] = '\0';
        process_statement(inner);
        return;
    }

    /* Read first token (label, mnemonic, or directive) */
    while (*p && !asm_is_space(*p) && *p != ':' && *p != ';') {
        if (k < ASM_SYM_NAME_LEN - 1) tok[k++] = *p;
        p++;
    }
    tok[k] = '\0';

    /* Check for segment prefix (es:, cs:, ss:, ds:) vs label: */
    if (*p == ':') {
        p++;
        if (asm_stricmp(tok, "es") == 0) { asm_emit8(SEG_ES); process_statement(p); return; }
        if (asm_stricmp(tok, "cs") == 0) { asm_emit8(SEG_CS); process_statement(p); return; }
        if (asm_stricmp(tok, "ss") == 0) { asm_emit8(SEG_SS); process_statement(p); return; }
        if (asm_stricmp(tok, "ds") == 0) { asm_emit8(SEG_DS); process_statement(p); return; }

        define_label(tok, asm_cur_pc(), g_asm.cur_sec, 0);
        p = asm_skip_ws(p);
        if (*p && *p != ';') process_statement(p);
        return;
    }

    p = asm_skip_ws(p);

    /* Check for "<name> EQU <expr>" or "<name> DB/DW/DD/RESB/RESW/RESD ..." without colon */
    {
        const char *q = p;
        char next_tok[16];
        int nk = 0;
        while (*q && !asm_is_space(*q) && *q != ';') {
            if (nk < 15) next_tok[nk++] = *q;
            q++;
        }
        next_tok[nk] = '\0';
        if (asm_stricmp(next_tok, "equ") == 0) {
            asm_expr_t e;
            q = asm_skip_ws(q);
            if (!asm_parse_expr(&q, &e)) {
                asm_error("Invalid EQU expression");
                return;
            }
            define_label(tok, (uint16_t)e.val, HOBO_SEC_ABS, 1);
            return;
        }
        if (asm_stricmp(next_tok, "db") == 0 || asm_stricmp(next_tok, "dw") == 0 ||
            asm_stricmp(next_tok, "dd") == 0 || asm_stricmp(next_tok, "resb") == 0 ||
            asm_stricmp(next_tok, "resw") == 0 || asm_stricmp(next_tok, "resd") == 0) {
            define_label(tok, asm_cur_pc(), g_asm.cur_sec, 0);
            process_statement(p);
            return;
        }
    }

    /* Multi-line %macro invocation */
    {
        int mlidx = asm_find_mlmacro(tok);
        if (mlidx >= 0) {
            expand_mlmacro(mlidx, p);
            return;
        }
    }

    /* Assembler Directives */
    if (asm_stricmp(tok, "bits") == 0 || asm_stricmp(tok, "use16") == 0) {
        return;
    }
    if (asm_stricmp(tok, "cpu") == 0) {
        return;
    }
    if (asm_stricmp(tok, "org") == 0) {
        asm_expr_t e;
        if (!asm_parse_expr(&p, &e) || !e.known) {
            asm_error("ORG requires a constant address");
            return;
        }
        g_asm.org = (uint16_t)e.val;
        g_asm.org_set = 1;
        return;
    }
    if (asm_stricmp(tok, "section") == 0 || asm_stricmp(tok, "segment") == 0) {
        char sname[32];
        int sk = 0;
        while (*p && !asm_is_space(*p) && *p != ';') {
            if (sk < 31) sname[sk++] = *p;
            p++;
        }
        sname[sk] = '\0';
        if (asm_stricmp(sname, ".text") == 0 || asm_stricmp(sname, "_TEXT") == 0 || asm_stricmp(sname, "CODE") == 0) {
            g_asm.cur_sec = HOBO_SEC_TEXT;
        } else if (asm_stricmp(sname, ".data") == 0 || asm_stricmp(sname, "_DATA") == 0 || asm_stricmp(sname, "DATA") == 0) {
            g_asm.cur_sec = HOBO_SEC_DATA;
        } else if (asm_stricmp(sname, ".bss") == 0 || asm_stricmp(sname, "_BSS") == 0 || asm_stricmp(sname, "BSS") == 0) {
            g_asm.cur_sec = HOBO_SEC_BSS;
        } else {
            asm_error_s("Unknown section (use .text, .data, or .bss)", sname);
        }
        return;
    }
    if (asm_stricmp(tok, "global") == 0 || asm_stricmp(tok, "public") == 0) {
        handle_global_extern(0, p);
        return;
    }
    if (asm_stricmp(tok, "extern") == 0 || asm_stricmp(tok, "extrn") == 0) {
        handle_global_extern(1, p);
        return;
    }
    if (asm_stricmp(tok, "db") == 0)   { handle_db_dw_dd(1, p); return; }
    if (asm_stricmp(tok, "dw") == 0)   { handle_db_dw_dd(2, p); return; }
    if (asm_stricmp(tok, "dd") == 0)   { handle_db_dw_dd(4, p); return; }
    if (asm_stricmp(tok, "resb") == 0) { handle_res(1, p); return; }
    if (asm_stricmp(tok, "resw") == 0) { handle_res(2, p); return; }
    if (asm_stricmp(tok, "resd") == 0) { handle_res(4, p); return; }
    if (asm_stricmp(tok, "times") == 0) { handle_times(p); return; }
    if (asm_stricmp(tok, "align") == 0) {
        asm_expr_t e;
        uint16_t a, pos, rem;
        uint8_t pad;
        if (!asm_parse_expr(&p, &e) || !e.known || e.val <= 0) {
            asm_error("ALIGN requires a positive power-of-two constant");
            return;
        }
        a = (uint16_t)e.val;
        pos = asm_cur_pc();
        rem = (uint16_t)(pos % a);
        if (rem != 0) {
            uint16_t need = (uint16_t)(a - rem);
            pad = (uint8_t)((g_asm.cur_sec == HOBO_SEC_TEXT) ? 0x90 : 0x00);
            if (g_asm.fmt == ASM_FMT_OBJ && g_asm.cur_sec == HOBO_SEC_BSS) {
                g_asm.sec_pos[HOBO_SEC_BSS] = (uint16_t)(g_asm.sec_pos[HOBO_SEC_BSS] + need);
            } else {
                while (need--) asm_emit8(pad);
            }
        }
        return;
    }

    /* Otherwise, 8086 machine instruction */
    asm_parse_instruction(tok, p);
}

static void process_source_line(const char *line) {
    const char *p;

    if (handle_cond_directive(line)) return;
    if (!cond_is_active()) return;

    g_asm.line_pc = asm_cur_pc();

    /* Don't macro-expand %define or %undef lines themselves */
    p = asm_skip_ws(line);
    if (p[0] == '%' &&
        (asm_strnicmp(p + 1, "define", 6) == 0 ||
         asm_strnicmp(p + 1, "undef", 5) == 0)) {
        asm_strcpy(s_exp_line_buf, line, ASM_LINE_MAX);
    } else {
        asm_expand_macros(line, s_exp_line_buf, ASM_LINE_MAX);
    }

    process_statement(s_exp_line_buf);
}

/* =========================================================================
 * Pass Runner
 * ========================================================================= */
static int run_pass(const char *input_file, uint8_t pass) {
    char raw_line[ASM_LINE_MAX];
    int capturing_mlmacro = 0;
    int cur_mlmacro_idx = -1;

    g_asm.pass = pass;
    g_asm.cur_sec = HOBO_SEC_TEXT;
    g_asm.sec_pos[0] = 0;
    g_asm.sec_pos[1] = 0;
    g_asm.sec_pos[2] = 0;
    g_asm.org = 0;
    g_asm.org_set = 0;
    g_asm.rel_count = 0;
    g_asm.macro_count = 0;
    g_asm.mlmacro_count = 0;
    g_asm.mlmacro_pool_used = 0;
    g_asm.last_global_label[0] = '\0';
    s_inc_depth = 0;
    s_cond_depth = 0;
    s_ml_depth = 0;

    if (!src_push_file(input_file)) return 0;

    while (src_readline(raw_line, ASM_LINE_MAX)) {
        const char *p = asm_skip_ws(raw_line);
        g_asm.line_pc = asm_cur_pc();
        g_asm.list_addr = g_asm.line_pc;
        g_asm.list_sec  = g_asm.cur_sec;
        g_asm.list_nbytes = 0;

        if (capturing_mlmacro) {
            if (p[0] == '%' && asm_strnicmp(p + 1, "endmacro", 8) == 0 &&
                !asm_is_ident_char(p[9])) {
                capturing_mlmacro = 0;
                cur_mlmacro_idx = -1;
            } else if (cur_mlmacro_idx >= 0) {
                asm_append_mlmacro_line(cur_mlmacro_idx, raw_line);
            }
        } else if (cond_is_active() &&
                   p[0] == '%' && asm_strnicmp(p + 1, "macro", 5) == 0 &&
                   !asm_is_ident_char(p[6])) {
            char mname[ASM_MACRO_NAME];
            int mk = 0;
            uint8_t nparams = 0;
            p = asm_skip_ws(p + 6);
            while (asm_is_ident_char(*p)) {
                if (mk < ASM_MACRO_NAME - 1) mname[mk++] = *p;
                p++;
            }
            mname[mk] = '\0';
            p = asm_skip_ws(p);
            if (asm_is_digit(*p)) {
                uint16_t np = 0;
                while (asm_is_digit(*p)) {
                    np = (uint16_t)(np * 10u + (uint16_t)(*p - '0'));
                    p++;
                }
                if (np > ASM_MAX_MLMACRO_ARGS) {
                    asm_error("%macro parameter count exceeds 9");
                    np = ASM_MAX_MLMACRO_ARGS;
                }
                nparams = (uint8_t)np;
            }
            if (mk == 0) {
                asm_error("%macro requires a name");
                cur_mlmacro_idx = -1;
            } else {
                cur_mlmacro_idx = asm_begin_mlmacro(mname, nparams);
            }
            capturing_mlmacro = 1;
        } else {
            process_source_line(raw_line);
        }

        if (pass == 2 && g_asm.do_list) {
            lst_write_line(g_asm.cur_line, raw_line);
        }
    }

    if (capturing_mlmacro) {
        asm_error("Unterminated %macro (missing %endmacro)");
    }
    if (s_cond_depth > 0) {
        asm_error("Unterminated %ifdef/%ifndef (missing %endif)");
    }

    if (pass == 1) {
        g_asm.sec_size[0] = g_asm.sec_pos[0];
        g_asm.sec_size[1] = g_asm.sec_pos[1];
        g_asm.sec_size[2] = g_asm.sec_pos[2];
    }
    return (g_asm.errors == 0);
}

/* =========================================================================
 * Output File Writers (.BIN and HOBO v1 .O)
 * ========================================================================= */
static int write_chunked(const char *path, const uint8_t __far *buf, uint16_t len, uint32_t *off, int *started) {
    uint16_t done = 0;
    while (done < len) {
        uint16_t chunk = (uint16_t)(len - done);
        uint16_t wr;
        if (chunk > 4096u) chunk = 4096u;
        if (!(*started)) {
            os_file_delete(path);
            wr = os_file_write(path, (const void __far *)(buf + done), chunk);
            *started = 1;
        } else {
            wr = os_file_write_offset(path, (const void __far *)(buf + done), chunk, *off);
        }
        if (wr == 0xFFFFu || wr != chunk) return 0;
        *off += (uint32_t)chunk;
        done = (uint16_t)(done + chunk);
    }
    return 1;
}

static int write_bin_output(const char *out_path) {
    uint32_t off = 0;
    int started = 0;
    uint16_t sz = g_asm.sec_pos[HOBO_SEC_TEXT];
    if (sz == 0) {
        os_file_delete(out_path);
        os_file_write(out_path, (const void __far *)g_asm.buf_text, 0);
        return 1;
    }
    return write_chunked(out_path, g_asm.buf_text, sz, &off, &started);
}

static uint8_t  s_obj_buf[1024];
static uint16_t s_obj_pos;

static int obj_buf_flush(const char *out_path, uint32_t *off, int *started) {
    if (s_obj_pos == 0) return 1;
    if (!write_chunked(out_path, (const uint8_t __far *)s_obj_buf, s_obj_pos, off, started)) return 0;
    s_obj_pos = 0;
    return 1;
}

static int obj_buf_write(const char *out_path, const uint8_t *src, uint16_t len, uint32_t *off, int *started) {
    uint16_t i;
    for (i = 0; i < len; i++) {
        if (s_obj_pos >= 1024u) {
            if (!obj_buf_flush(out_path, off, started)) return 0;
        }
        s_obj_buf[s_obj_pos++] = src[i];
    }
    return 1;
}

static int write_obj_output(const char *out_path) {
    hobo_header_t hdr;
    uint16_t i, exp_syms = 0, str_size = 0;
    uint32_t off = 0;
    int started = 0;

    s_obj_pos = 0;

    /* Mark symbols needed in .O: all GLOBAL symbols + any symbol referenced by a relocation */
    for (i = 0; i < g_asm.sym_count; i++) {
        g_asm.syms[i].obj_idx = 0xFFFFu;
    }
    for (i = 0; i < g_asm.rel_count; i++) {
        uint16_t sidx = g_asm.rels[i].sym_idx;
        if (sidx < g_asm.sym_count) g_asm.syms[sidx].obj_idx = 1;
    }

    /* Count exported symbols (non-EQU, and either GLOBAL or reloc-referenced) */
    for (i = 0; i < g_asm.sym_count; i++) {
        if (g_asm.syms[i].is_equ) {
            g_asm.syms[i].obj_idx = 0xFFFFu;
            continue;
        }
        if ((g_asm.syms[i].flags & HOBO_SYM_GLOBAL) || g_asm.syms[i].obj_idx != 0xFFFFu) {
            g_asm.syms[i].obj_idx = exp_syms++;
            {
                const char __far *sn = g_asm.sym_names + g_asm.syms[i].name_off;
                uint16_t sl = 0;
                while (sn[sl]) sl++;
                str_size = (uint16_t)(str_size + sl + 1u);
            }
        }
    }

    hdr.magic[0]    = HOBO_MAGIC_0;
    hdr.magic[1]    = HOBO_MAGIC_1;
    hdr.magic[2]    = HOBO_MAGIC_2;
    hdr.magic[3]    = HOBO_MAGIC_3;
    hdr.version     = HOBO_VERSION;
    hdr.flags       = 0;
    hdr.text_size   = g_asm.sec_pos[HOBO_SEC_TEXT];
    hdr.data_size   = g_asm.sec_pos[HOBO_SEC_DATA];
    hdr.bss_size    = g_asm.sec_pos[HOBO_SEC_BSS];
    hdr.sym_count   = exp_syms;
    hdr.rel_count   = g_asm.rel_count;
    hdr.strtab_size = str_size;
    hdr.reserved[0] = 0;
    hdr.reserved[1] = 0;
    hdr.reserved[2] = 0;

    /* 1. Header */
    if (!write_chunked(out_path, (const uint8_t __far *)&hdr, (uint16_t)sizeof(hdr), &off, &started)) return 0;

    /* 2. .text */
    if (hdr.text_size > 0) {
        if (!write_chunked(out_path, g_asm.buf_text, hdr.text_size, &off, &started)) return 0;
    }

    /* 3. .data */
    if (hdr.data_size > 0) {
        if (!write_chunked(out_path, g_asm.buf_data, hdr.data_size, &off, &started)) return 0;
    }

    /* 4. Symbol table (buffered) */
    {
        uint16_t cur_str = 0;
        for (i = 0; i < g_asm.sym_count; i++) {
            hobo_sym_t hs;
            uint16_t sl = 0;
            if (g_asm.syms[i].obj_idx == 0xFFFFu) continue;
            hs.name_off = cur_str;
            hs.value    = g_asm.syms[i].value;
            hs.section  = g_asm.syms[i].section;
            hs.flags    = g_asm.syms[i].flags;
            hs.reserved = 0;
            if (!obj_buf_write(out_path, (const uint8_t *)&hs, (uint16_t)sizeof(hs), &off, &started)) return 0;
            {
                const char __far *sn = g_asm.sym_names + g_asm.syms[i].name_off;
                while (sn[sl]) sl++;
            }
            cur_str = (uint16_t)(cur_str + sl + 1u);
        }
    }

    /* 5. Relocation table (buffered) */
    for (i = 0; i < g_asm.rel_count; i++) {
        hobo_rel_t hr = g_asm.rels[i];
        hr.sym_idx = g_asm.syms[hr.sym_idx].obj_idx;
        if (!obj_buf_write(out_path, (const uint8_t *)&hr, (uint16_t)sizeof(hr), &off, &started)) return 0;
    }

    /* 6. String table (buffered) */
    for (i = 0; i < g_asm.sym_count; i++) {
        char sbuf[ASM_SYM_NAME_LEN];
        uint16_t sl = 0;
        if (g_asm.syms[i].obj_idx == 0xFFFFu) continue;
        {
            const char __far *sn = g_asm.sym_names + g_asm.syms[i].name_off;
            while (sn[sl] && sl < ASM_SYM_NAME_LEN - 1) {
                sbuf[sl] = sn[sl];
                sl++;
            }
        }
        sbuf[sl++] = '\0';
        if (!obj_buf_write(out_path, (const uint8_t *)sbuf, sl, &off, &started)) return 0;
    }

    return obj_buf_flush(out_path, &off, &started);
}

/* =========================================================================
 * CLI & Main Entry Point
 * ========================================================================= */
static void print_usage(void) {
    os_puts("hobbyOS 8086 Assembler (ASM.EXE) v1.0\n");
    os_puts("Usage: asm [options] <input.asm>\n");
    os_puts("Options:\n");
    os_puts("  -f bin|obj   Output format: bin (default) or obj (HOBO v1)\n");
    os_puts("  -o <file>    Output file path\n");
    os_puts("  -l <file>    Write assembly listing file\n");
    os_puts("  -O0          Disable short-jump optimization (faster 2-pass)\n");
    os_puts("  -v           Verbose summary\n");
    os_puts("  -h, /?       Show this help\n");
}

static void make_default_out(const char *in_path, uint8_t fmt, char *out, int max_len) {
    int i, dot = -1;
    asm_strcpy(out, in_path, max_len);
    for (i = 0; out[i]; i++) {
        if (out[i] == '.') dot = i;
        else if (out[i] == '/' || out[i] == '\\' || out[i] == ':') dot = -1;
    }
    if (dot >= 0) out[dot] = '\0';
    i = asm_strlen(out);
    if (fmt == ASM_FMT_OBJ) {
        if (i + 2 < max_len) { out[i++] = '.'; out[i++] = 'O'; out[i] = '\0'; }
    } else {
        if (i + 4 < max_len) { out[i++] = '.'; out[i++] = 'B'; out[i++] = 'I'; out[i++] = 'N'; out[i] = '\0'; }
    }
}

static int alloc_buffers(void) {
    uint16_t p_syms     = (uint16_t)((ASM_MAX_SYMS * (uint16_t)sizeof(asm_sym_t) + 15u) >> 4);
    uint16_t p_sympool  = (uint16_t)(ASM_SYM_POOL >> 4);
    uint16_t p_rels     = (uint16_t)((ASM_MAX_RELS * (uint16_t)sizeof(hobo_rel_t) + 15u) >> 4);
    uint16_t p_macros   = (uint16_t)((ASM_MAX_MACROS * (uint16_t)sizeof(asm_macro_t) + 15u) >> 4);
    uint16_t p_mlmacros = (uint16_t)((ASM_MAX_MLMACROS * (uint16_t)sizeof(asm_mlmacro_t) + 15u) >> 4);
    uint16_t p_mlpool   = (uint16_t)((ASM_MLMACRO_POOL + 15u) >> 4);

    g_asm.seg_text     = os_mem_alloc((uint16_t)(ASM_TEXT_MAX >> 4));
    g_asm.seg_data     = os_mem_alloc((uint16_t)(ASM_DATA_MAX >> 4));
    g_asm.seg_syms     = os_mem_alloc(p_syms);
    g_asm.seg_sympool  = os_mem_alloc(p_sympool);
    g_asm.seg_rels     = os_mem_alloc(p_rels);
    g_asm.seg_macros   = os_mem_alloc(p_macros);
    g_asm.seg_mlmacros = os_mem_alloc(p_mlmacros);
    g_asm.seg_mlpool   = os_mem_alloc(p_mlpool);

    if (!g_asm.seg_text || !g_asm.seg_data || !g_asm.seg_syms || !g_asm.seg_sympool ||
        !g_asm.seg_rels || !g_asm.seg_macros || !g_asm.seg_mlmacros ||
        !g_asm.seg_mlpool) {
        os_puts("ASM: Out of conventional memory\n");
        return 0;
    }

    g_asm.buf_text     = (uint8_t __far *)MK_FP(g_asm.seg_text, 0);
    g_asm.buf_data     = (uint8_t __far *)MK_FP(g_asm.seg_data, 0);
    g_asm.syms         = (asm_sym_t __far *)MK_FP(g_asm.seg_syms, 0);
    g_asm.sym_names    = (char __far *)MK_FP(g_asm.seg_sympool, 0);
    g_asm.rels         = (hobo_rel_t __far *)MK_FP(g_asm.seg_rels, 0);
    g_asm.macros       = (asm_macro_t __far *)MK_FP(g_asm.seg_macros, 0);
    g_asm.mlmacros     = (asm_mlmacro_t __far *)MK_FP(g_asm.seg_mlmacros, 0);
    g_asm.mlmacro_pool = (char __far *)MK_FP(g_asm.seg_mlpool, 0);
    return 1;
}

static void free_buffers(void) {
    if (g_asm.seg_text)     os_mem_free(g_asm.seg_text);
    if (g_asm.seg_data)     os_mem_free(g_asm.seg_data);
    if (g_asm.seg_syms)     os_mem_free(g_asm.seg_syms);
    if (g_asm.seg_sympool)  os_mem_free(g_asm.seg_sympool);
    if (g_asm.seg_rels)     os_mem_free(g_asm.seg_rels);
    if (g_asm.seg_macros)   os_mem_free(g_asm.seg_macros);
    if (g_asm.seg_mlmacros) os_mem_free(g_asm.seg_mlmacros);
    if (g_asm.seg_mlpool)   os_mem_free(g_asm.seg_mlpool);
}

int app_main(void) {
    char args[256];
    char *argv[16];
    int argc = 0;
    int i;
    char in_path[ASM_PATH_MAX];
    char out_path[ASM_PATH_MAX];
    int ok = 0;

    in_path[0] = '\0';
    out_path[0] = '\0';
    s_lst_path[0] = '\0';
    g_asm.fmt = ASM_FMT_BIN;
    g_asm.opt_short_jmp = 1;
    g_asm.verbose = 0;
    g_asm.do_list = 0;
    g_asm.errors = 0;
    g_asm.warnings = 0;
    g_asm.sym_count = 0;
    g_asm.sym_pool_used = 0;
    asm_symtab_init();

    asm_strcpy(args, os_get_args(), 256);

    /* Tokenize command line */
    {
        char *p = args;
        while (*p && argc < 16) {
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
        if (asm_stricmp(argv[i], "-h") == 0 || asm_stricmp(argv[i], "/?") == 0 ||
            asm_stricmp(argv[i], "--help") == 0) {
            print_usage();
            return 0;
        } else if (asm_strcmp(argv[i], "-O0") == 0) {
            g_asm.opt_short_jmp = 0;
        } else if (asm_strcmp(argv[i], "-O") == 0 || asm_strcmp(argv[i], "-Ox") == 0) {
            g_asm.opt_short_jmp = 1;
        } else if (asm_stricmp(argv[i], "-v") == 0) {
            g_asm.verbose = 1;
        } else if (asm_stricmp(argv[i], "-f") == 0 && i + 1 < argc) {
            i++;
            if (asm_stricmp(argv[i], "bin") == 0) g_asm.fmt = ASM_FMT_BIN;
            else if (asm_stricmp(argv[i], "obj") == 0) g_asm.fmt = ASM_FMT_OBJ;
            else {
                os_puts("ASM: Unknown format (use bin or obj)\n");
                return 1;
            }
        } else if (asm_stricmp(argv[i], "-o") == 0 && i + 1 < argc) {
            asm_strcpy(out_path, argv[++i], ASM_PATH_MAX);
        } else if (asm_stricmp(argv[i], "-l") == 0 && i + 1 < argc) {
            asm_strcpy(s_lst_path, argv[++i], ASM_PATH_MAX);
            g_asm.do_list = 1;
        } else if (argv[i][0] == '-') {
            os_puts("ASM: Unknown option: ");
            os_puts(argv[i]);
            os_putc('\n');
            return 1;
        } else {
            asm_strcpy(in_path, argv[i], ASM_PATH_MAX);
        }
    }

    if (in_path[0] == '\0') {
        os_puts("ASM: No input file specified\n");
        return 1;
    }

    if (out_path[0] == '\0') {
        make_default_out(in_path, g_asm.fmt, out_path, ASM_PATH_MAX);
    }

    if (!alloc_buffers()) return 1;

    s_lst_pos = 0;
    s_lst_file_off = 0;
    s_lst_started = 0;

    /* Converging Pass 1 (branch relaxation & short-jmp sizing) */
    {
        int pass1_ok = 0;
        g_asm.saw_fwd_branch = 0;
        g_asm.sizing_pass = 1;
        pass1_ok = run_pass(in_path, 1);

        while (pass1_ok && g_asm.saw_fwd_branch && g_asm.sizing_pass < 12) {
            g_asm.sizing_pass++;
            g_asm.label_shifted = 0;
            pass1_ok = run_pass(in_path, 1);
            if (!g_asm.label_shifted) break;
        }

        if (pass1_ok) {
            /* Final Pass 2 (code emission, relocations, listing) */
            if (run_pass(in_path, 2)) {
                if (g_asm.do_list) lst_flush();
                if (g_asm.fmt == ASM_FMT_BIN) ok = write_bin_output(out_path);
                else                          ok = write_obj_output(out_path);
                if (!ok) {
                    os_puts("ASM: Failed to write output file: ");
                    os_puts(out_path);
                    os_putc('\n');
                }
            }
        }
    }

    if (ok && g_asm.errors == 0) {
        if (g_asm.verbose) {
            os_puts("Assembled ");
            os_puts(in_path);
            os_puts(" -> ");
            os_puts(out_path);
            if (g_asm.fmt == ASM_FMT_BIN) {
                os_puts(" (BIN, ");
                asm_print_uint(g_asm.sec_pos[HOBO_SEC_TEXT]);
                os_puts(" bytes, ");
                asm_print_uint(g_asm.sym_count);
                os_puts(" syms)\n");
            } else {
                os_puts(" (HOBO .O, .text=");
                asm_print_uint(g_asm.sec_pos[HOBO_SEC_TEXT]);
                os_puts(" .data=");
                asm_print_uint(g_asm.sec_pos[HOBO_SEC_DATA]);
                os_puts(" .bss=");
                asm_print_uint(g_asm.sec_pos[HOBO_SEC_BSS]);
                os_puts(" syms=");
                asm_print_uint(g_asm.sym_count);
                os_puts(" rels=");
                asm_print_uint(g_asm.rel_count);
                os_puts(")\n");
            }
        }
        free_buffers();
        return 0;
    }

    os_puts("Assembly failed with ");
    asm_print_uint(g_asm.errors);
    os_puts(" error(s).\n");
    free_buffers();
    return 1;
}
