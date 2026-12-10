/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * hobbyOS Native C Compiler (CC.EXE) - CLI Driver, Utilities & ASM Writer.
 */

#include "cc.h"

cc_state_t g_cc;

/* =========================================================================
 * Freestanding String & Diagnostics Helpers
 * ========================================================================= */
int cc_strlen(const char *s) {
    int n = 0;
    while (s[n]) n++;
    return n;
}

int cc_strcmp(const char *a, const char *b) {
    while (*a && *b && *a == *b) { a++; b++; }
    return (int)(uint8_t)*a - (int)(uint8_t)*b;
}

int cc_stricmp(const char *a, const char *b) {
    uint8_t ca, cb;
    for (;;) {
        ca = (uint8_t)*a++;
        cb = (uint8_t)*b++;
        if (ca >= 'a' && ca <= 'z') ca = (uint8_t)(ca - 32);
        if (cb >= 'a' && cb <= 'z') cb = (uint8_t)(cb - 32);
        if (ca != cb || ca == 0) return (int)ca - (int)cb;
    }
}

void cc_strcpy(char *dst, const char *src, int max_len) {
    int i = 0;
    while (i < max_len - 1 && src[i]) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

static void cc_strcat(char *dst, const char *src, int max_len) {
    int i = cc_strlen(dst);
    int j = 0;
    while (i < max_len - 1 && src[j]) dst[i++] = src[j++];
    dst[i] = '\0';
}

void cc_print_uint(uint16_t v) {
    char buf[8];
    int i = 0;
    if (v == 0) { os_putc('0'); return; }
    while (v > 0) { buf[i++] = (char)('0' + (v % 10u)); v /= 10u; }
    while (i > 0) os_putc(buf[--i]);
}

void cc_error(const char *msg) {
    g_cc.errors++;
    os_puts(g_cc.cur_file);
    os_putc(':');
    cc_print_uint(g_cc.cur_line);
    os_puts(": error: ");
    os_puts(msg);
    os_putc('\n');
}

void cc_error_s(const char *msg, const char *arg) {
    g_cc.errors++;
    os_puts(g_cc.cur_file);
    os_putc(':');
    cc_print_uint(g_cc.cur_line);
    os_puts(": error: ");
    os_puts(msg);
    os_puts(": ");
    os_puts(arg);
    os_putc('\n');
}

/* =========================================================================
 * Buffered ASM Output Writer (with 1-line peephole filter)
 * ========================================================================= */
#define OUT_BUF_SZ  4096
#define LINE_BUF_SZ 128
static uint8_t  s_out_buf[OUT_BUF_SZ];
static uint16_t s_out_pos;
static uint32_t s_out_off;
static int      s_out_started;

static char     s_q[3][LINE_BUF_SZ];
static int      s_qlen;
static char     s_cur_line[LINE_BUF_SZ];
static uint16_t s_cur_len;

static void asm_out_flush(void) {
    if (s_out_pos == 0) return;
    if (!s_out_started) {
        os_file_delete(g_cc.asm_path);
        os_file_write(g_cc.asm_path, (const void __far *)s_out_buf, s_out_pos);
        s_out_started = 1;
    } else {
        os_file_write_offset(g_cc.asm_path, (const void __far *)s_out_buf, s_out_pos, s_out_off);
    }
    s_out_off += (uint32_t)s_out_pos;
    s_out_pos = 0;
}

static void asm_raw_puts(const char *s) {
    while (*s) {
        if (s_out_pos >= OUT_BUF_SZ) asm_out_flush();
        s_out_buf[s_out_pos++] = (uint8_t)*s++;
    }
}

static int is_jmp_to_label(const char *jmp_line, const char *lbl_line) {
    int i = 0;
    if (jmp_line[0] != ' ' || jmp_line[1] != ' ' || jmp_line[2] != ' ' || jmp_line[3] != ' ' ||
        jmp_line[4] != 'j' || jmp_line[5] != 'm' || jmp_line[6] != 'p' || jmp_line[7] != ' ') return 0;
    if (jmp_line[8] != '.' && !(jmp_line[8] == '_' && jmp_line[9] == '_')) return 0;
    while (jmp_line[8 + i] && jmp_line[8 + i] != '\n') {
        if (lbl_line[i] != jmp_line[8 + i]) return 0;
        i++;
    }
    return (lbl_line[i] == ':' && lbl_line[i + 1] == '\n');
}

static int starts_with(const char *s, const char *pfx) {
    while (*pfx) {
        if (*s++ != *pfx++) return 0;
    }
    return 1;
}

static void asm_peephole_reduce(void) {
    int changed = 1;
    while (changed) {
        changed = 0;
        /* 2-line rules on top pair q[n-2], q[n-1] */
        if (s_qlen >= 2) {
            char *a = s_q[s_qlen - 2];
            char *b = s_q[s_qlen - 1];
            if (cc_strcmp(a, "    push ax\n") == 0) {
                if (cc_strcmp(b, "    pop ax\n") == 0 ||
                    cc_strcmp(b, "    add sp, 2\n") == 0) {
                    s_qlen -= 2;
                    changed = 1;
                    continue;
                }
                if (cc_strcmp(b, "    pop bx\n") == 0) {
                    cc_strcpy(a, "    mov bx, ax\n", LINE_BUF_SZ);
                    s_qlen--;
                    changed = 1;
                    continue;
                }
                if (cc_strcmp(b, "    pop cx\n") == 0) {
                    cc_strcpy(a, "    mov cx, ax\n", LINE_BUF_SZ);
                    s_qlen--;
                    changed = 1;
                    continue;
                }
            }
            if (g_cc.target_8080) {
                if ((cc_strcmp(a, "    push h\n") == 0 && cc_strcmp(b, "    pop h\n") == 0) ||
                    (cc_strcmp(a, "    push d\n") == 0 && cc_strcmp(b, "    pop d\n") == 0) ||
                    (cc_strcmp(a, "    push b\n") == 0 && cc_strcmp(b, "    pop b\n") == 0)) {
                    s_qlen -= 2;
                    changed = 1;
                    continue;
                }
            }
            if (is_jmp_to_label(a, b)) {
                cc_strcpy(a, b, LINE_BUF_SZ);
                s_qlen--;
                changed = 1;
                continue;
            }
        }
        /* 3-line rules on q[0], q[1], q[2] */
        if (s_qlen == 3) {
            if (g_cc.target_8080 &&
                cc_strcmp(s_q[0], "    push h\n") == 0 &&
                cc_strcmp(s_q[1], "    pop d\n") == 0 &&
                cc_strcmp(s_q[2], "    pop h\n") == 0) {
                cc_strcpy(s_q[0], "    xchg\n", LINE_BUF_SZ);
                cc_strcpy(s_q[1], "    pop h\n", LINE_BUF_SZ);
                s_qlen = 2;
                changed = 1;
                continue;
            }
            if (cc_strcmp(s_q[0], "    mov bx, ax\n") == 0 &&
                cc_strcmp(s_q[1], "    pop ax\n") == 0 &&
                (cc_strcmp(s_q[2], "    add ax, bx\n") == 0 ||
                 cc_strcmp(s_q[2], "    and ax, bx\n") == 0 ||
                 cc_strcmp(s_q[2], "    or ax, bx\n") == 0 ||
                 cc_strcmp(s_q[2], "    xor ax, bx\n") == 0)) {
                cc_strcpy(s_q[0], "    pop bx\n", LINE_BUF_SZ);
                cc_strcpy(s_q[1], s_q[2], LINE_BUF_SZ);
                s_qlen = 2;
                changed = 1;
                continue;
            }
            if (cc_strcmp(s_q[0], "    pop bx\n") == 0 &&
                cc_strcmp(s_q[1], "    add ax, bx\n") == 0 &&
                cc_strcmp(s_q[2], "    mov bx, ax\n") == 0) {
                cc_strcpy(s_q[1], "    add bx, ax\n", LINE_BUF_SZ);
                s_qlen = 2;
                changed = 1;
                continue;
            }
            if ((starts_with(s_q[0], "    mov ax, ") || starts_with(s_q[0], "    lea ax, ")) &&
                (cc_strcmp(s_q[1], "    mov bx, ax\n") == 0 || cc_strcmp(s_q[1], "    mov cx, ax\n") == 0) &&
                cc_strcmp(s_q[2], "    pop ax\n") == 0) {
                s_q[0][8] = s_q[1][8]; /* 'b' or 'c' */
                cc_strcpy(s_q[1], s_q[2], LINE_BUF_SZ);
                s_qlen = 2;
                changed = 1;
                continue;
            }
        }
    }
}

static void asm_emit_line(const char *line) {
    /* Drop no-op add/sub 0 */
    if (cc_strcmp(line, "    add ax, 0\n") == 0 ||
        cc_strcmp(line, "    sub ax, 0\n") == 0) {
        return;
    }

    if (s_qlen == 3) {
        asm_raw_puts(s_q[0]);
        cc_strcpy(s_q[0], s_q[1], LINE_BUF_SZ);
        cc_strcpy(s_q[1], s_q[2], LINE_BUF_SZ);
        s_qlen = 2;
    }
    cc_strcpy(s_q[s_qlen++], line, LINE_BUF_SZ);
    asm_peephole_reduce();
}

void asm_out_open(const char *path) {
    cc_strcpy(g_cc.asm_path, path, CC_PATH_MAX);
    s_out_pos = 0;
    s_out_off = 0;
    s_out_started = 0;
    s_qlen = 0;
    s_cur_len = 0;
}

void asm_out_close(void) {
    int i;
    if (s_cur_len > 0) {
        s_cur_line[s_cur_len] = '\0';
        asm_emit_line(s_cur_line);
        s_cur_len = 0;
    }
    for (i = 0; i < s_qlen; i++) {
        asm_raw_puts(s_q[i]);
    }
    s_qlen = 0;
    asm_out_flush();
}

void asm_out_putc(char c) {
    if (s_cur_len < LINE_BUF_SZ - 2u) {
        s_cur_line[s_cur_len++] = c;
    }
    if (c == '\n') {
        s_cur_line[s_cur_len] = '\0';
        asm_emit_line(s_cur_line);
        s_cur_len = 0;
    }
}

void asm_out_puts(const char *s) {
    while (*s) asm_out_putc(*s++);
}

void asm_out_putsf(const char __far *s) {
    while (*s) asm_out_putc(*s++);
}

void asm_out_uint(uint16_t v) {
    char buf[8];
    int i = 0;
    if (v == 0) { asm_out_putc('0'); return; }
    while (v > 0) { buf[i++] = (char)('0' + (v % 10u)); v /= 10u; }
    while (i > 0) asm_out_putc(buf[--i]);
}

void asm_out_int(int16_t v) {
    if (v < 0) {
        asm_out_putc('-');
        asm_out_uint((uint16_t)(0u - (uint16_t)v));
    } else {
        asm_out_uint((uint16_t)v);
    }
}

/* =========================================================================
 * Far MCB Arena Allocation
 * ========================================================================= */
static int alloc_arenas(void) {
    uint16_t p_gsyms   = (uint16_t)((CC_MAX_GSYMS * (uint16_t)sizeof(cc_gsym_t) + 15u) >> 4);
    uint16_t p_lsyms   = (uint16_t)((CC_MAX_LSYMS * (uint16_t)sizeof(cc_lsym_t) + 15u) >> 4);
    uint16_t p_ir      = (uint16_t)((CC_MAX_IR * (uint16_t)sizeof(cc_ir_t) + 15u) >> 4);
    uint16_t p_strpool = (uint16_t)((CC_STRPOOL_MAX + 15u) >> 4);
    uint16_t p_macros  = (uint16_t)((CC_MAX_MACROS * (uint16_t)sizeof(cc_macro_t) + 15u) >> 4);
    uint16_t p_fields  = (uint16_t)((CC_MAX_FIELDS * (uint16_t)sizeof(cc_field_t) + 15u) >> 4);

    g_cc.seg_gsyms   = os_mem_alloc(p_gsyms);
    g_cc.seg_lsyms   = os_mem_alloc(p_lsyms);
    g_cc.seg_ir      = os_mem_alloc(p_ir);
    g_cc.seg_strpool = os_mem_alloc(p_strpool);
    g_cc.seg_macros  = os_mem_alloc(p_macros);
    g_cc.seg_fields  = os_mem_alloc(p_fields);

    if (!g_cc.seg_gsyms || !g_cc.seg_lsyms || !g_cc.seg_ir ||
        !g_cc.seg_strpool || !g_cc.seg_macros || !g_cc.seg_fields) {
        os_puts("CC: Out of conventional memory\n");
        return 0;
    }

    g_cc.gsyms   = (cc_gsym_t __far *)MK_FP(g_cc.seg_gsyms, 0);
    g_cc.lsyms   = (cc_lsym_t __far *)MK_FP(g_cc.seg_lsyms, 0);
    g_cc.ir      = (cc_ir_t __far *)MK_FP(g_cc.seg_ir, 0);
    g_cc.strpool = (char __far *)MK_FP(g_cc.seg_strpool, 0);
    g_cc.macros  = (cc_macro_t __far *)MK_FP(g_cc.seg_macros, 0);
    g_cc.fields  = (cc_field_t __far *)MK_FP(g_cc.seg_fields, 0);
    return 1;
}

static void free_arenas(void) {
    if (g_cc.seg_gsyms)   { os_mem_free(g_cc.seg_gsyms);   g_cc.seg_gsyms = 0; }
    if (g_cc.seg_lsyms)   { os_mem_free(g_cc.seg_lsyms);   g_cc.seg_lsyms = 0; }
    if (g_cc.seg_ir)      { os_mem_free(g_cc.seg_ir);      g_cc.seg_ir = 0; }
    if (g_cc.seg_strpool) { os_mem_free(g_cc.seg_strpool); g_cc.seg_strpool = 0; }
    if (g_cc.seg_macros)  { os_mem_free(g_cc.seg_macros);  g_cc.seg_macros = 0; }
    if (g_cc.seg_fields)  { os_mem_free(g_cc.seg_fields);  g_cc.seg_fields = 0; }
}

/* =========================================================================
 * CLI & Driver Pipeline (CC -> ASM.EXE -> LD.EXE)
 * ========================================================================= */
static void print_usage(void) {
    os_puts("hobbyOS Native C Compiler (CC.EXE) v1.1\n");
    os_puts("Usage: cc [options] <file1.c|obj1.o> [file2.c ...]\n");
    os_puts("Options:\n");
    os_puts("  -S           Emit assembly (.ASM) only\n");
    os_puts("  -c           Compile & assemble to HOBO object (.O) only\n");
    os_puts("  -f bin|exe   Output format: bin (default) or exe (MZ)\n");
    os_puts("  -o <file>    Output file path\n");
    os_puts("  -I <dir>     Include directory (default: /INC)\n");
    os_puts("  -v           Verbose progress\n");
    os_puts("  -h, /?       Show this help\n");
}

static void replace_ext(const char *in_path, const char *new_ext, char *out, int max_len) {
    int i, dot = -1;
    cc_strcpy(out, in_path, max_len);
    for (i = 0; out[i]; i++) {
        if (out[i] == '.') dot = i;
        else if (out[i] == '/' || out[i] == '\\' || out[i] == ':') dot = -1;
    }
    if (dot >= 0) out[dot] = '\0';
    cc_strcat(out, new_ext, max_len);
}

static int is_obj_file(const char *path) {
    int n = cc_strlen(path);
    if (n >= 2 && path[n - 2] == '.' && (path[n - 1] == 'o' || path[n - 1] == 'O')) return 1;
    if (n >= 4 && path[n - 4] == '.' &&
        (path[n - 3] == 'l' || path[n - 3] == 'L') &&
        (path[n - 2] == 'i' || path[n - 2] == 'I') &&
        (path[n - 1] == 'b' || path[n - 1] == 'B')) return 1;
    return 0;
}

static int compile_one_c(const char *in_c, const char *out_asm, int verbose) {
    g_cc.errors        = 0;
    g_cc.gsym_count    = 0;
    g_cc.lsym_count    = 0;
    g_cc.ir_count      = 0;
    g_cc.strpool_used  = 0;
    g_cc.str_count     = 0;
    g_cc.macro_count   = 0;
    g_cc.struct_count  = 0;
    g_cc.field_count   = 0;
    g_cc.typedef_count = 0;
    g_cc.next_label    = 0;

    if (!alloc_arenas()) return 0;

    cc_define_macro("__HOBBYOS__", "1");
    cc_define_macro("__8086__", "1");

    if (!cc_lex_open(in_c)) {
        free_arenas();
        return 0;
    }

    asm_out_open(out_asm);
    cc_parse_translation_unit();
    asm_out_close();

    free_arenas();

    if (g_cc.errors > 0) {
        os_puts("Compilation failed with ");
        cc_print_uint(g_cc.errors);
        os_puts(" error(s).\n");
        return 0;
    }

    if (verbose) {
        os_puts("CC: Compiled ");
        os_puts(in_c);
        os_puts(" -> ");
        os_puts(out_asm);
        os_putc('\n');
    }
    return 1;
}

#define CC_MAX_INPUTS 16

int app_main(void) {
    char args[256];
    char *argv[24];
    char *inputs[CC_MAX_INPUTS];
    char obj_paths[CC_MAX_INPUTS][CC_PATH_MAX];
    uint8_t obj_is_temp[CC_MAX_INPUTS];
    int argc = 0, in_count = 0, i;
    char out_path[CC_PATH_MAX];
    int stop_asm = 0;
    int stop_obj = 0;
    int fmt_exe  = 0;
    int verbose  = 0;

    out_path[0] = '\0';
    g_cc.medium_model = 0;
    g_cc.target_8080  = 0;
    cc_strcpy(g_cc.inc_dir, "/INC", CC_PATH_MAX);
    cc_strcpy(args, os_get_args(), 256);

    {
        char *p = args;
        while (*p && argc < 24) {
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
        if (cc_stricmp(argv[i], "-h") == 0 || cc_stricmp(argv[i], "/?") == 0 ||
            cc_stricmp(argv[i], "--help") == 0) {
            print_usage();
            return 0;
        } else if (cc_strcmp(argv[i], "-S") == 0) {
            stop_asm = 1;
        } else if (cc_strcmp(argv[i], "-c") == 0) {
            stop_obj = 1;
        } else if (cc_stricmp(argv[i], "-mm") == 0) {
            g_cc.medium_model = 1;
            g_cc.target_8080  = 0;
            fmt_exe = 1;
        } else if (cc_stricmp(argv[i], "-m80") == 0) {
            g_cc.target_8080  = 1;
            g_cc.medium_model = 0;
            fmt_exe = 0;
        } else if (cc_stricmp(argv[i], "-v") == 0) {
            verbose = 1;
        } else if (cc_stricmp(argv[i], "-f") == 0 && i + 1 < argc) {
            i++;
            if (cc_stricmp(argv[i], "bin") == 0) fmt_exe = 0;
            else if (cc_stricmp(argv[i], "exe") == 0) fmt_exe = 1;
            else { os_puts("CC: Unknown format (use bin or exe)\n"); return 1; }
        } else if (cc_strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
            cc_strcpy(out_path, argv[++i], CC_PATH_MAX);
        } else if (cc_strcmp(argv[i], "-I") == 0 && i + 1 < argc) {
            cc_strcpy(g_cc.inc_dir, argv[++i], CC_PATH_MAX);
        } else if (argv[i][0] == '-') {
            os_puts("CC: Unknown option: ");
            os_puts(argv[i]);
            os_putc('\n');
            return 1;
        } else {
            if (in_count >= CC_MAX_INPUTS) {
                os_puts("CC: Too many input files (max 16)\n");
                return 1;
            }
            inputs[in_count++] = argv[i];
        }
    }

    if (in_count == 0) {
        os_puts("CC: No input file specified\n");
        return 1;
    }

    if (out_path[0] == '\0') {
        if (stop_asm)           replace_ext(inputs[0], ".ASM", out_path, CC_PATH_MAX);
        else if (stop_obj)      replace_ext(inputs[0], ".O", out_path, CC_PATH_MAX);
        else if (g_cc.target_8080) replace_ext(inputs[0], ".COM", out_path, CC_PATH_MAX);
        else if (fmt_exe)       replace_ext(inputs[0], ".EXE", out_path, CC_PATH_MAX);
        else                    replace_ext(inputs[0], ".BIN", out_path, CC_PATH_MAX);
    }

    /* Compile & assemble each input .C file */
    for (i = 0; i < in_count; i++) {
        if (is_obj_file(inputs[i])) {
            cc_strcpy(obj_paths[i], inputs[i], CC_PATH_MAX);
            obj_is_temp[i] = 0;
            continue;
        }

        {
            char tmp_asm[CC_PATH_MAX];
            if (stop_asm && in_count == 1) {
                cc_strcpy(tmp_asm, out_path, CC_PATH_MAX);
            } else {
                replace_ext(inputs[i], ".ASM", tmp_asm, CC_PATH_MAX);
            }

            if (!compile_one_c(inputs[i], tmp_asm, verbose)) return 1;
            if (stop_asm) continue;

            if (stop_obj && in_count == 1) {
                cc_strcpy(obj_paths[i], out_path, CC_PATH_MAX);
                obj_is_temp[i] = 0;
            } else {
                replace_ext(inputs[i], ".O", obj_paths[i], CC_PATH_MAX);
                obj_is_temp[i] = (uint8_t)(stop_obj ? 0 : 1);
            }

            {
                char cmd[192];
                int rc;
                cmd[0] = '\0';
                if (verbose) cc_strcat(cmd, "-v ", 192);
                cc_strcat(cmd, "-f obj ", 192);
                cc_strcat(cmd, tmp_asm, 192);
                cc_strcat(cmd, " -o ", 192);
                cc_strcat(cmd, obj_paths[i], 192);
                rc = os_exec(g_cc.target_8080 ? "/BIN/ASM80.EXE" : "/BIN/ASM.EXE", cmd);
                if (rc != 0) {
                    os_puts("CC: Assembly failed\n");
                    return rc;
                }
                os_file_delete(tmp_asm);
            }
        }
    }

    if (stop_asm || stop_obj) return 0;

    /* Link CRT0.O + all input .O/.LIB + LIBOS.LIB + RT86.LIB -> .BIN/.EXE */
    {
        char cmd[256];
        int rc;
        cmd[0] = '\0';
        if (verbose) cc_strcat(cmd, "-v ", 256);
        if (g_cc.target_8080) {
            cc_strcat(cmd, "-f bin -T 0x0100 /LIB/CRT0_CPM.O ", 256);
        } else {
            cc_strcat(cmd, fmt_exe ? "-f exe " : "-f bin ", 256);
            if (g_cc.medium_model) cc_strcat(cmd, "-s 8192 /LIB/CRT0_MM.O ", 256);
            else                   cc_strcat(cmd, "/LIB/CRT0.O ", 256);
        }
        for (i = 0; i < in_count; i++) {
            cc_strcat(cmd, obj_paths[i], 256);
            cc_strcat(cmd, " ", 256);
        }
        if (g_cc.target_8080) {
            if (os_file_size("/LIB/LIBC80.LIB") > 0L) cc_strcat(cmd, "/LIB/LIBC80.LIB ", 256);
            cc_strcat(cmd, "/LIB/RT80.LIB -o ", 256);
        } else if (g_cc.medium_model) {
            cc_strcat(cmd, "/LIB/LIBC_MM.LIB /LIB/LIBOS_MM.LIB /LIB/RT86_MM.LIB -o ", 256);
        } else {
            cc_strcat(cmd, "/LIB/LIBC.LIB /LIB/LIBOS.LIB /LIB/RT86.LIB -o ", 256);
        }
        cc_strcat(cmd, out_path, 256);
        rc = os_exec("/BIN/LD.EXE", cmd);
        for (i = 0; i < in_count; i++) {
            if (obj_is_temp[i]) os_file_delete(obj_paths[i]);
        }
        if (rc != 0) {
            os_puts("CC: Linking failed\n");
            return rc;
        }
    }

    return 0;
}
