/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * hobbyOS Native 8086 Assembler (ASM.EXE) - Symbols, macros & expressions.
 */

#include "asm.h"

static int far_strcmp_near(const char __far *a, const char *b) {
    while (*a && *b && *a == *b) {
        a++;
        b++;
    }
    return (int)(uint8_t)*a - (int)(uint8_t)*b;
}

static void far_strcpy_from_near(char __far *dst, const char *src, int max_len) {
    int i = 0;
    while (i < max_len - 1 && src[i]) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

const char *asm_skip_ws(const char *p) {
    while (*p == ' ' || *p == '\t') p++;
    return p;
}

void asm_expand_local(const char *name, char *out, int max_len) {
    int i = 0, j = 0;
    if (name[0] == '.' && name[1] != '\0' && g_asm.last_global_label[0] != '\0') {
        while (g_asm.last_global_label[i] && j < max_len - 1) {
            out[j++] = g_asm.last_global_label[i++];
        }
    }
    i = 0;
    while (name[i] && j < max_len - 1) {
        out[j++] = name[i++];
    }
    out[j] = '\0';
}

static int16_t s_sym_head[256];

static uint8_t sym_hash(const char *s) {
    uint8_t h = 53;
    while (*s) {
        h = (uint8_t)(((h << 5) + h) ^ (uint8_t)*s++);
    }
    return h;
}

void asm_symtab_init(void) {
    int i;
    for (i = 0; i < 256; i++) s_sym_head[i] = -1;
}

int asm_find_sym(const char *name) {
    char full[ASM_SYM_NAME_LEN];
    uint8_t h;
    int16_t idx;
    asm_expand_local(name, full, ASM_SYM_NAME_LEN);
    h = sym_hash(full);
    idx = s_sym_head[h];
    while (idx >= 0) {
        const char __far *sn = g_asm.sym_names + g_asm.syms[idx].name_off;
        if (sn[0] == full[0] &&
            far_strcmp_near(sn, full) == 0) {
            return (int)idx;
        }
        idx = g_asm.syms[idx].next_hash;
    }
    return -1;
}

int asm_add_sym(const char *name) {
    char full[ASM_SYM_NAME_LEN];
    uint8_t h;
    int idx;
    asm_expand_local(name, full, ASM_SYM_NAME_LEN);
    idx = asm_find_sym(full);
    if (idx >= 0) return idx;
    if (g_asm.sym_count >= ASM_MAX_SYMS) {
        asm_error("Symbol table full");
        return -1;
    }
    idx = (int)g_asm.sym_count++;
    h = sym_hash(full);
    {
        uint16_t nlen = (uint16_t)asm_strlen(full);
        if (nlen >= ASM_SYM_NAME_LEN) nlen = ASM_SYM_NAME_LEN - 1;
        if ((uint16_t)(g_asm.sym_pool_used + nlen + 1u) > ASM_SYM_POOL ||
            (uint16_t)(g_asm.sym_pool_used + nlen + 1u) < g_asm.sym_pool_used) {
            asm_error("Symbol name pool full");
            return -1;
        }
        g_asm.syms[idx].name_off = g_asm.sym_pool_used;
        far_strcpy_from_near(g_asm.sym_names + g_asm.sym_pool_used, full, (int)(nlen + 1u));
        g_asm.sym_pool_used = (uint16_t)(g_asm.sym_pool_used + nlen + 1u);
    }
    g_asm.syms[idx].value     = 0;
    g_asm.syms[idx].section   = HOBO_SEC_TEXT;
    g_asm.syms[idx].flags     = HOBO_SYM_LOCAL;
    g_asm.syms[idx].defined   = 0;
    g_asm.syms[idx].is_equ    = 0;
    g_asm.syms[idx].obj_idx   = 0;
    g_asm.syms[idx].next_hash = s_sym_head[h];
    s_sym_head[h] = (int16_t)idx;
    return idx;
}

/* =========================================================================
 * %define Macro Table & Expansion
 * ========================================================================= */
int asm_find_macro(const char *name) {
    uint16_t i;
    char c0 = name[0];
    for (i = 0; i < g_asm.macro_count; i++) {
        if (g_asm.macros[i].name[0] == c0 &&
            far_strcmp_near(g_asm.macros[i].name, name) == 0) {
            return (int)i;
        }
    }
    return -1;
}

int asm_define_macro(const char *name, const char *val) {
    int idx = asm_find_macro(name);
    if (idx < 0) {
        if (g_asm.macro_count >= ASM_MAX_MACROS) {
            asm_error("Macro table full");
            return -1;
        }
        idx = (int)g_asm.macro_count++;
        far_strcpy_from_near(g_asm.macros[idx].name, name, ASM_MACRO_NAME);
    }
    far_strcpy_from_near(g_asm.macros[idx].value, val, ASM_MACRO_VAL);
    return idx;
}

void asm_undef_macro(const char *name) {
    int idx = asm_find_macro(name);
    uint16_t i;
    if (idx < 0) return;
    for (i = (uint16_t)idx; i + 1u < g_asm.macro_count; i++) {
        g_asm.macros[i] = g_asm.macros[i + 1u];
    }
    g_asm.macro_count--;
}

/* =========================================================================
 * Multi-Line %macro Table & Body Pool
 * ========================================================================= */
int asm_find_mlmacro(const char *name) {
    uint16_t i;
    char c0 = name[0];
    for (i = 0; i < g_asm.mlmacro_count; i++) {
        if (g_asm.mlmacros[i].name[0] == c0 &&
            far_strcmp_near(g_asm.mlmacros[i].name, name) == 0) {
            return (int)i;
        }
    }
    return -1;
}

int asm_begin_mlmacro(const char *name, uint8_t nparams) {
    int idx = asm_find_mlmacro(name);
    if (idx < 0) {
        if (g_asm.mlmacro_count >= ASM_MAX_MLMACROS) {
            asm_error("Multi-line macro table full");
            return -1;
        }
        idx = (int)g_asm.mlmacro_count++;
        far_strcpy_from_near(g_asm.mlmacros[idx].name, name, ASM_MACRO_NAME);
    }
    g_asm.mlmacros[idx].nparams  = nparams;
    g_asm.mlmacros[idx].flags    = 0;
    g_asm.mlmacros[idx].body_off = g_asm.mlmacro_pool_used;
    g_asm.mlmacros[idx].body_len = 0;
    return idx;
}

int asm_append_mlmacro_line(int idx, const char *line) {
    uint16_t len = (uint16_t)asm_strlen(line);
    uint16_t i;
    if (idx < 0) return 0;
    if ((uint16_t)(g_asm.mlmacro_pool_used + len + 1u) > ASM_MLMACRO_POOL ||
        (uint16_t)(g_asm.mlmacro_pool_used + len + 1u) < g_asm.mlmacro_pool_used) {
        asm_error("Multi-line macro body pool full");
        return 0;
    }
    for (i = 0; i < len; i++) {
        g_asm.mlmacro_pool[g_asm.mlmacro_pool_used++] = line[i];
    }
    g_asm.mlmacro_pool[g_asm.mlmacro_pool_used++] = '\n';
    g_asm.mlmacros[idx].body_len = (uint16_t)(g_asm.mlmacros[idx].body_len + len + 1u);
    return 1;
}

/* Expand simple %define tokens in a source line (skipping strings and comments) */
void asm_expand_macros(const char *src, char *dst, int max_len) {
    const char *p = src;
    int out = 0;
    int depth = 0;
    char tmp[ASM_LINE_MAX];

    if (g_asm.macro_count == 0) {
        asm_strcpy(dst, src, max_len);
        return;
    }

    /* Up to 4 expansion passes for nested macros */
    asm_strcpy(tmp, src, ASM_LINE_MAX);
    while (depth < 4) {
        int changed = 0;
        p = tmp;
        out = 0;
        while (*p && out < max_len - 1) {
            /* Comment: copy verbatim to end of line */
            if (*p == ';') {
                while (*p && out < max_len - 1) dst[out++] = *p++;
                break;
            }
            /* Quoted string/char literal: copy verbatim */
            if (*p == '\'' || *p == '"') {
                char q = *p;
                dst[out++] = *p++;
                while (*p && out < max_len - 1) {
                    dst[out++] = *p;
                    if (*p == q) { p++; break; }
                    p++;
                }
                continue;
            }
            /* Identifier token */
            if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || *p == '_' || *p == '?') {
                char id[ASM_MACRO_NAME];
                int k = 0;
                const char *start = p;
                while ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
                       (*p >= '0' && *p <= '9') || *p == '_' || *p == '?' || *p == '@') {
                    if (k < ASM_MACRO_NAME - 1) id[k++] = *p;
                    p++;
                }
                id[k] = '\0';
                /* Don't expand if preceded by % (e.g. %define) */
                if (start > tmp && start[-1] == '%') {
                    const char *q2 = start;
                    while (q2 < p && out < max_len - 1) dst[out++] = *q2++;
                } else {
                    int midx = asm_find_macro(id);
                    if (midx >= 0) {
                        const char __far *mv = g_asm.macros[midx].value;
                        while (*mv && out < max_len - 1) dst[out++] = *mv++;
                        changed = 1;
                    } else {
                        const char *q2 = start;
                        while (q2 < p && out < max_len - 1) dst[out++] = *q2++;
                    }
                }
                continue;
            }
            dst[out++] = *p++;
        }
        dst[out] = '\0';
        if (!changed) break;
        asm_strcpy(tmp, dst, ASM_LINE_MAX);
        depth++;
    }
}

/* =========================================================================
 * Recursive-Descent 16-bit Expression Evaluator
 * ========================================================================= */
static int parse_or(const char **pp, asm_expr_t *out);

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int parse_number(const char **pp, uint16_t *out_val) {
    const char *p = *pp;
    uint16_t v = 0;

    /* 0x... hex or 0b... bin */
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
        p += 2;
        if (hex_val(*p) < 0) return 0;
        while (hex_val(*p) >= 0) {
            v = (uint16_t)((v << 4) | (uint16_t)hex_val(*p));
            p++;
        }
        *pp = p;
        *out_val = v;
        return 1;
    }
    if (p[0] == '0' && (p[1] == 'b' || p[1] == 'B')) {
        p += 2;
        if (*p != '0' && *p != '1') return 0;
        while (*p == '0' || *p == '1' || *p == '_') {
            if (*p != '_') v = (uint16_t)((v << 1) | (uint16_t)(*p - '0'));
            p++;
        }
        *pp = p;
        *out_val = v;
        return 1;
    }
    if (p[0] == '$' && hex_val(p[1]) >= 0) {
        /* NASM-style $0x-free hex like $0FFh or $1234 if followed by hex digit */
        /* Note: only treat $ followed by hex as hex if it's NOT just $ followed by operator */
        const char *q = p + 1;
        while (hex_val(*q) >= 0) {
            v = (uint16_t)((v << 4) | (uint16_t)hex_val(*q));
            q++;
        }
        if (!asm_is_ident_char(*q)) {
            *pp = q;
            *out_val = v;
            return 1;
        }
    }

    /* Scan alphanumeric token to check suffix ('h', 'b', 'o', 'q') */
    if (asm_is_digit(*p)) {
        const char *start = p;
        const char *end = p;
        char suf;
        while (asm_is_alnum(*end) || *end == '_') end++;
        suf = asm_toupper(end[-1]);

        if (suf == 'H' && end > start + 1) {
            const char *q = start;
            while (q < end - 1) {
                int hv = hex_val(*q);
                if (hv < 0) return 0;
                v = (uint16_t)((v << 4) | (uint16_t)hv);
                q++;
            }
            *pp = end;
            *out_val = v;
            return 1;
        }
        if (suf == 'B' && end > start + 1) {
            const char *q = start;
            int valid = 1;
            while (q < end - 1) {
                if (*q == '0' || *q == '1') {
                    v = (uint16_t)((v << 1) | (uint16_t)(*q - '0'));
                } else if (*q != '_') {
                    valid = 0;
                    break;
                }
                q++;
            }
            if (valid) {
                *pp = end;
                *out_val = v;
                return 1;
            }
        }
        if ((suf == 'O' || suf == 'Q') && end > start + 1) {
            const char *q = start;
            while (q < end - 1) {
                if (*q < '0' || *q > '7') return 0;
                v = (uint16_t)((v << 3) | (uint16_t)(*q - '0'));
                q++;
            }
            *pp = end;
            *out_val = v;
            return 1;
        }
        /* Plain decimal */
        while (asm_is_digit(*p)) {
            v = (uint16_t)(v * 10u + (uint16_t)(*p - '0'));
            p++;
        }
        *pp = p;
        *out_val = v;
        return 1;
    }
    return 0;
}

static int parse_primary(const char **pp, asm_expr_t *out) {
    const char *p = asm_skip_ws(*pp);

    out->val      = 0;
    out->known    = 1;
    out->is_const = 1;
    out->sym_idx  = -1;
    out->section  = HOBO_SEC_ABS;

    /* Parenthesized sub-expression */
    if (*p == '(') {
        p++;
        if (!parse_or(&p, out)) return 0;
        p = asm_skip_ws(p);
        if (*p != ')') {
            asm_error("Expected ')'");
            return 0;
        }
        *pp = p + 1;
        return 1;
    }

    /* Character literal 'A' or 'AB' */
    if (*p == '\'' || *p == '"') {
        char q = *p++;
        uint16_t v = 0;
        int shift = 0;
        while (*p && *p != q) {
            uint8_t ch = (uint8_t)*p++;
            if (shift < 16) {
                v |= (uint16_t)((uint16_t)ch << shift);
                shift += 8;
            }
        }
        if (*p != q) {
            asm_error("Unterminated character literal");
            return 0;
        }
        p++;
        out->val = (int16_t)v;
        *pp = p;
        return 1;
    }

    /* $$ (section start) and $ (current line PC) */
    if (*p == '$') {
        if (p[1] == '$') {
            out->val = (int16_t)(g_asm.fmt == ASM_FMT_BIN ? g_asm.org : 0);
            out->is_const = 0;
            out->section = g_asm.cur_sec;
            *pp = p + 2;
            return 1;
        }
        /* Check if $ is followed by hex digits (e.g. $0FF) vs standalone $ */
        if (hex_val(p[1]) < 0) {
            out->val = (int16_t)g_asm.line_pc;
            out->is_const = 0;
            out->section = g_asm.cur_sec;
            *pp = p + 1;
            return 1;
        }
    }

    /* Numeric literal */
    if (asm_is_digit(*p) || (*p == '$' && hex_val(p[1]) >= 0)) {
        uint16_t num = 0;
        if (parse_number(&p, &num)) {
            out->val = (int16_t)num;
            *pp = p;
            return 1;
        }
    }

    /* Symbol / identifier */
    if (asm_is_ident_start(*p) || *p == '.') {
        char name[ASM_SYM_NAME_LEN];
        int k = 0;
        int sidx;
        while (asm_is_ident_char(*p) || *p == '.') {
            if (k < ASM_SYM_NAME_LEN - 1) name[k++] = *p;
            p++;
        }
        name[k] = '\0';
        *pp = p;

        sidx = asm_find_sym(name);
        if (sidx >= 0 && g_asm.syms[sidx].defined) {
            if (g_asm.syms[sidx].is_equ) {
                out->val      = (int16_t)g_asm.syms[sidx].value;
                out->known    = 1;
                out->is_const = 1;
                out->sym_idx  = -1;
                out->section  = HOBO_SEC_ABS;
            } else {
                out->val      = (int16_t)g_asm.syms[sidx].value;
                out->known    = 1;
                out->is_const = 0;
                out->sym_idx  = (int16_t)sidx;
                out->section  = g_asm.syms[sidx].section;
            }
            return 1;
        }
        if (sidx >= 0 && (g_asm.syms[sidx].flags & HOBO_SYM_EXTERN)) {
            out->val      = 0;
            out->known    = 1;
            out->is_const = 0;
            out->sym_idx  = (int16_t)sidx;
            out->section  = HOBO_SEC_ABS;
            return 1;
        }
        /* Undefined symbol: allowed on Pass 1 (forward reference), error on Pass 2 */
        if (g_asm.pass == 2) {
            asm_error_s("Undefined symbol", name);
        }
        out->val      = 0;
        out->known    = 0;
        out->is_const = 0;
        out->sym_idx  = (sidx >= 0) ? (int16_t)sidx : -1;
        out->section  = HOBO_SEC_TEXT;
        return 1;
    }

    return 0;
}

static int parse_unary(const char **pp, asm_expr_t *out) {
    const char *p = asm_skip_ws(*pp);
    if (*p == '+') {
        p++;
        *pp = p;
        return parse_unary(pp, out);
    }
    if (*p == '-') {
        p++;
        if (!parse_unary(&p, out)) return 0;
        out->val = (int16_t)(-out->val);
        out->sym_idx = -1;
        *pp = p;
        return 1;
    }
    if (*p == '~') {
        p++;
        if (!parse_unary(&p, out)) return 0;
        out->val = (int16_t)(~out->val);
        out->sym_idx = -1;
        *pp = p;
        return 1;
    }
    *pp = p;
    return parse_primary(pp, out);
}

static int parse_mul(const char **pp, asm_expr_t *out) {
    asm_expr_t rhs;
    if (!parse_unary(pp, out)) return 0;
    for (;;) {
        const char *p = asm_skip_ws(*pp);
        char op = *p;
        if (op != '*' && op != '/' && op != '%') break;
        p++;
        if (!parse_unary(&p, &rhs)) return 0;
        *pp = p;
        out->known    = (uint8_t)(out->known && rhs.known);
        out->is_const = (uint8_t)(out->is_const && rhs.is_const);
        out->sym_idx  = -1;
        if (op == '*') {
            out->val = (int16_t)(out->val * rhs.val);
        } else if (op == '/') {
            if (rhs.val == 0) {
                if (g_asm.pass == 2) asm_error("Division by zero");
                out->val = 0;
            } else {
                out->val = (int16_t)(out->val / rhs.val);
            }
        } else {
            if (rhs.val == 0) {
                if (g_asm.pass == 2) asm_error("Modulo by zero");
                out->val = 0;
            } else {
                out->val = (int16_t)(out->val % rhs.val);
            }
        }
    }
    return 1;
}

static int parse_add(const char **pp, asm_expr_t *out) {
    asm_expr_t rhs;
    if (!parse_mul(pp, out)) return 0;
    for (;;) {
        const char *p = asm_skip_ws(*pp);
        char op = *p;
        if (op != '+' && op != '-') break;
        p++;
        if (!parse_mul(&p, &rhs)) return 0;
        *pp = p;
        out->known = (uint8_t)(out->known && rhs.known);

        if (op == '+') {
            if (out->sym_idx >= 0 && rhs.is_const) {
                /* sym + const: preserve sym_idx and adjust val */
                out->val = (int16_t)(out->val + rhs.val);
            } else if (out->is_const && rhs.sym_idx >= 0) {
                out->sym_idx  = rhs.sym_idx;
                out->section  = rhs.section;
                out->is_const = 0;
                out->val      = (int16_t)(out->val + rhs.val);
            } else {
                out->val      = (int16_t)(out->val + rhs.val);
                out->is_const = (uint8_t)(out->is_const && rhs.is_const);
                out->sym_idx  = -1;
            }
        } else {
            if (out->sym_idx >= 0 && rhs.is_const) {
                /* sym - const: preserve sym_idx */
                out->val = (int16_t)(out->val - rhs.val);
            } else if (!out->is_const && !rhs.is_const && out->section == rhs.section) {
                /* label2 - label1 in same section = pure constant! (e.g. $ - msg) */
                out->val      = (int16_t)(out->val - rhs.val);
                out->is_const = 1;
                out->sym_idx  = -1;
                out->section  = HOBO_SEC_ABS;
            } else {
                out->val      = (int16_t)(out->val - rhs.val);
                out->is_const = (uint8_t)(out->is_const && rhs.is_const);
                out->sym_idx  = -1;
            }
        }
    }
    return 1;
}

static int parse_shift(const char **pp, asm_expr_t *out) {
    asm_expr_t rhs;
    if (!parse_add(pp, out)) return 0;
    for (;;) {
        const char *p = asm_skip_ws(*pp);
        int op = 0;
        if (p[0] == '<' && p[1] == '<') op = 1;
        else if (p[0] == '>' && p[1] == '>') op = 2;
        else break;
        p += 2;
        if (!parse_add(&p, &rhs)) return 0;
        *pp = p;
        out->known    = (uint8_t)(out->known && rhs.known);
        out->is_const = (uint8_t)(out->is_const && rhs.is_const);
        out->sym_idx  = -1;
        if (op == 1) out->val = (int16_t)((uint16_t)out->val << (uint8_t)(rhs.val & 15));
        else         out->val = (int16_t)((uint16_t)out->val >> (uint8_t)(rhs.val & 15));
    }
    return 1;
}

static int parse_and(const char **pp, asm_expr_t *out) {
    asm_expr_t rhs;
    if (!parse_shift(pp, out)) return 0;
    for (;;) {
        const char *p = asm_skip_ws(*pp);
        if (*p != '&') break;
        p++;
        if (!parse_shift(&p, &rhs)) return 0;
        *pp = p;
        out->known    = (uint8_t)(out->known && rhs.known);
        out->is_const = (uint8_t)(out->is_const && rhs.is_const);
        out->sym_idx  = -1;
        out->val      = (int16_t)(out->val & rhs.val);
    }
    return 1;
}

static int parse_xor(const char **pp, asm_expr_t *out) {
    asm_expr_t rhs;
    if (!parse_and(pp, out)) return 0;
    for (;;) {
        const char *p = asm_skip_ws(*pp);
        if (*p != '^') break;
        p++;
        if (!parse_and(&p, &rhs)) return 0;
        *pp = p;
        out->known    = (uint8_t)(out->known && rhs.known);
        out->is_const = (uint8_t)(out->is_const && rhs.is_const);
        out->sym_idx  = -1;
        out->val      = (int16_t)(out->val ^ rhs.val);
    }
    return 1;
}

static int parse_or(const char **pp, asm_expr_t *out) {
    asm_expr_t rhs;
    if (!parse_xor(pp, out)) return 0;
    for (;;) {
        const char *p = asm_skip_ws(*pp);
        if (*p != '|') break;
        p++;
        if (!parse_xor(&p, &rhs)) return 0;
        *pp = p;
        out->known    = (uint8_t)(out->known && rhs.known);
        out->is_const = (uint8_t)(out->is_const && rhs.is_const);
        out->sym_idx  = -1;
        out->val      = (int16_t)(out->val | rhs.val);
    }
    return 1;
}

int asm_parse_expr(const char **pp, asm_expr_t *out) {
    return parse_or(pp, out);
}
