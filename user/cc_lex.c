/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * hobbyOS Native C Compiler (CC.EXE) - Streaming Lexer & Preprocessor.
 */

#include "cc.h"

#define LEX_BUF_SZ 512

typedef struct {
    char     path[CC_PATH_MAX];
    uint32_t file_size;
    uint32_t file_off;
    uint16_t buf_len;
    uint16_t buf_pos;
    uint16_t line_no;
    uint8_t  buf[LEX_BUF_SZ];
} lex_file_t;

typedef struct {
    uint8_t parent_active;
    uint8_t this_active;
    uint8_t ever_active;
    uint8_t saw_else;
} pp_cond_t;

static lex_file_t s_files[CC_MAX_INCLUDES];
static int        s_fdepth = 0;

static pp_cond_t  s_cond[CC_MAX_COND_DEPTH];
static int        s_cdepth = 0;

/* Macro expansion pushback stack (4 levels) */
#define MAC_STACK_MAX 4
#define MAC_EXP_BUF   192
typedef struct {
    char    buf[MAC_EXP_BUF];
    uint8_t pos;
    uint8_t len;
    int     saved_ungot;
} mac_src_t;

static mac_src_t s_mac[MAC_STACK_MAX];
static int       s_mdepth = 0;
static int       s_ungot = -1;
static int       s_at_bol = 1;

static int far_strcmp_near(const char __far *a, const char *b) {
    while (*a && *b && *a == *b) { a++; b++; }
    return (int)(uint8_t)*a - (int)(uint8_t)*b;
}

static void far_strcpy_from_near(char __far *dst, const char *src, int max_len) {
    int i = 0;
    while (i < max_len - 1 && src[i]) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

static void near_strcpy_from_far(char *dst, const char __far *src, int max_len) {
    int i = 0;
    while (i < max_len - 1 && src[i]) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

static int is_alpha(int c) {
    return ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_');
}

static int is_digit(int c) {
    return (c >= '0' && c <= '9');
}

static int is_alnum(int c) {
    return (is_alpha(c) || is_digit(c));
}

static int hex_val(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* =========================================================================
 * Macro Table
 * ========================================================================= */
int cc_find_macro(const char *name) {
    uint16_t i;
    char c0 = name[0];
    for (i = 0; i < g_cc.macro_count; i++) {
        if (g_cc.macros[i].name[0] == c0 &&
            far_strcmp_near(g_cc.macros[i].name, name) == 0) {
            return (int)i;
        }
    }
    return -1;
}

int cc_define_fn_macro(const char *name, int8_t nparams, const char *val) {
    int idx = cc_find_macro(name);
    if (idx < 0) {
        if (g_cc.macro_count >= CC_MAX_MACROS) {
            cc_error("Preprocessor macro table full");
            return -1;
        }
        idx = (int)g_cc.macro_count++;
        far_strcpy_from_near(g_cc.macros[idx].name, name, CC_NAME_LEN);
    }
    g_cc.macros[idx].nparams = nparams;
    far_strcpy_from_near(g_cc.macros[idx].val, val, CC_MACRO_VAL_LEN);
    return idx;
}

int cc_define_macro(const char *name, const char *val) {
    return cc_define_fn_macro(name, -1, val);
}

void cc_undef_macro(const char *name) {
    int idx = cc_find_macro(name);
    uint16_t i;
    if (idx < 0) return;
    for (i = (uint16_t)idx; i + 1u < g_cc.macro_count; i++) {
        g_cc.macros[i] = g_cc.macros[i + 1u];
    }
    g_cc.macro_count--;
}

/* =========================================================================
 * File Stack & Character Input
 * ========================================================================= */
static int push_file(const char *path) {
    long sz;
    lex_file_t *lf;
    if (s_fdepth >= CC_MAX_INCLUDES) {
        cc_error("Maximum #include depth exceeded");
        return 0;
    }
    sz = os_file_size(path);
    if (sz < 0) return 0;
    lf = &s_files[s_fdepth++];
    cc_strcpy(lf->path, path, CC_PATH_MAX);
    lf->file_size = (uint32_t)sz;
    lf->file_off  = 0;
    lf->buf_len   = 0;
    lf->buf_pos   = 0;
    lf->line_no   = 1;
    cc_strcpy(g_cc.cur_file, path, CC_PATH_MAX);
    g_cc.cur_line = 1;
    return 1;
}

int cc_lex_open(const char *path) {
    s_fdepth = 0;
    s_cdepth = 0;
    s_mdepth = 0;
    s_ungot  = -1;
    s_at_bol = 1;
    if (!push_file(path)) {
        cc_error_s("Cannot open source file", path);
        return 0;
    }
    return 1;
}

static int raw_getc(void) {
    if (s_ungot >= 0) {
        int c = s_ungot;
        s_ungot = -1;
        return c;
    }
    while (s_mdepth > 0) {
        mac_src_t *ms = &s_mac[s_mdepth - 1];
        if (ms->pos < ms->len) return (int)(uint8_t)ms->buf[ms->pos++];
        s_mdepth--;
        if (ms->saved_ungot >= 0) {
            int c = ms->saved_ungot;
            ms->saved_ungot = -1;
            return c;
        }
    }
    while (s_fdepth > 0) {
        lex_file_t *lf = &s_files[s_fdepth - 1];
        if (lf->buf_pos >= lf->buf_len) {
            uint16_t got;
            if (lf->file_off >= lf->file_size) {
                s_fdepth--;
                if (s_fdepth > 0) {
                    cc_strcpy(g_cc.cur_file, s_files[s_fdepth - 1].path, CC_PATH_MAX);
                    g_cc.cur_line = s_files[s_fdepth - 1].line_no;
                }
                return '\n';
            }
            got = os_file_read_offset(lf->path, (void __far *)lf->buf, LEX_BUF_SZ, lf->file_off);
            if (got == 0 || got == 0xFFFFu) {
                s_fdepth--;
                continue;
            }
            lf->file_off += (uint32_t)got;
            lf->buf_len   = got;
            lf->buf_pos   = 0;
        }
        {
            int c = (int)lf->buf[lf->buf_pos++];
            if (c == '\r') continue;
            if (c == '\n') {
                lf->line_no++;
                g_cc.cur_line = lf->line_no;
            }
            return c;
        }
    }
    return -1;
}

static void raw_ungetc(int c) {
    if (c >= 0) s_ungot = c;
}

static int pp_active(void) {
    if (s_cdepth <= 0) return 1;
    return (int)s_cond[s_cdepth - 1].this_active;
}

static void resolve_inc_rel(const char *dir_file, const char *name, char *out, int max_len) {
    int i, last = -1, k = 0;
    for (i = 0; dir_file[i]; i++) {
        if (dir_file[i] == '/' || dir_file[i] == '\\' || dir_file[i] == ':') last = i;
    }
    if (last >= 0) {
        for (i = 0; i <= last && k < max_len - 1; i++) out[k++] = dir_file[i];
    }
    for (i = 0; name[i] && k < max_len - 1; i++) out[k++] = name[i];
    out[k] = '\0';
}

static void join_inc_dir(const char *dir, const char *name, char *out, int max_len) {
    int k = 0, i = 0;
    while (dir[i] && k < max_len - 1) out[k++] = dir[i++];
    if (k > 0 && out[k - 1] != '/' && out[k - 1] != ':' && k < max_len - 1) {
        out[k++] = '/';
    }
    i = 0;
    while (name[i] && k < max_len - 1) out[k++] = name[i++];
    out[k] = '\0';
}

/* Read rest of preprocessor line into buf */
static void read_pp_line(char *buf, int max_len) {
    int k = 0;
    int c = raw_getc();
    while (c >= 0 && c != '\n') {
        /* Strip // comments in preprocessor directives */
        if (c == '/') {
            int c2 = raw_getc();
            if (c2 == '/') {
                while (c2 >= 0 && c2 != '\n') c2 = raw_getc();
                break;
            }
            if (c2 == '*') {
                int prev = 0;
                c2 = raw_getc();
                while (c2 >= 0 && !(prev == '*' && c2 == '/')) {
                    prev = c2;
                    c2 = raw_getc();
                }
                c = raw_getc();
                continue;
            }
            if (k < max_len - 1) buf[k++] = (char)c;
            c = c2;
            continue;
        }
        if (k < max_len - 1) buf[k++] = (char)c;
        c = raw_getc();
    }
    while (k > 0 && (buf[k - 1] == ' ' || buf[k - 1] == '\t')) k--;
    buf[k] = '\0';
    s_at_bol = 1;
}

/* =========================================================================
 * Preprocessor #if / #elif Constant Expression Evaluator
 * ========================================================================= */
static int16_t pp_eval_lor(const char **pp);

static void pp_skip_ws(const char **pp) {
    while (**pp == ' ' || **pp == '\t') (*pp)++;
}

static int16_t pp_eval_primary(const char **pp) {
    const char *p;
    pp_skip_ws(pp);
    p = *pp;

    if (*p == '(') {
        int16_t v;
        *pp = p + 1;
        v = pp_eval_lor(pp);
        pp_skip_ws(pp);
        if (**pp == ')') (*pp)++;
        return v;
    }
    if (*p == '!') { *pp = p + 1; return (int16_t)(!pp_eval_primary(pp)); }
    if (*p == '-') { *pp = p + 1; return (int16_t)(-pp_eval_primary(pp)); }
    if (*p == '+') { *pp = p + 1; return pp_eval_primary(pp); }
    if (*p == '~') { *pp = p + 1; return (int16_t)(~pp_eval_primary(pp)); }

    if (is_digit(*p)) {
        uint16_t v = 0;
        if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
            p += 2;
            while (hex_val(*p) >= 0) { v = (uint16_t)((v << 4) | (uint16_t)hex_val(*p)); p++; }
        } else {
            while (is_digit(*p)) { v = (uint16_t)(v * 10u + (uint16_t)(*p - '0')); p++; }
        }
        while (*p == 'u' || *p == 'U' || *p == 'l' || *p == 'L') p++;
        *pp = p;
        return (int16_t)v;
    }

    if (is_alpha(*p)) {
        char id[CC_NAME_LEN];
        int k = 0;
        while (is_alnum(*p)) {
            if (k < CC_NAME_LEN - 1) id[k++] = *p;
            p++;
        }
        id[k] = '\0';
        *pp = p;
        if (cc_strcmp(id, "defined") == 0) {
            int paren = 0;
            char mname[CC_NAME_LEN];
            int mk = 0;
            pp_skip_ws(pp);
            if (**pp == '(') { paren = 1; (*pp)++; pp_skip_ws(pp); }
            while (is_alnum(**pp)) {
                if (mk < CC_NAME_LEN - 1) mname[mk++] = **pp;
                (*pp)++;
            }
            mname[mk] = '\0';
            if (paren) { pp_skip_ws(pp); if (**pp == ')') (*pp)++; }
            return (int16_t)(cc_find_macro(mname) >= 0 ? 1 : 0);
        }
        {
            int midx = cc_find_macro(id);
            if (midx >= 0 && g_cc.macros[midx].nparams < 0) {
                char mv[CC_MACRO_VAL_LEN];
                const char *mp = mv;
                near_strcpy_from_far(mv, g_cc.macros[midx].val, CC_MACRO_VAL_LEN);
                return pp_eval_lor(&mp);
            }
        }
        return 0;
    }
    return 0;
}

static int16_t pp_eval_add(const char **pp) {
    int16_t v = pp_eval_primary(pp);
    for (;;) {
        pp_skip_ws(pp);
        if (**pp == '+')      { (*pp)++; v = (int16_t)(v + pp_eval_primary(pp)); }
        else if (**pp == '-') { (*pp)++; v = (int16_t)(v - pp_eval_primary(pp)); }
        else break;
    }
    return v;
}

static int16_t pp_eval_rel(const char **pp) {
    int16_t v = pp_eval_add(pp);
    for (;;) {
        pp_skip_ws(pp);
        if ((*pp)[0] == '=' && (*pp)[1] == '=')      { (*pp) += 2; v = (int16_t)(v == pp_eval_add(pp)); }
        else if ((*pp)[0] == '!' && (*pp)[1] == '=') { (*pp) += 2; v = (int16_t)(v != pp_eval_add(pp)); }
        else if ((*pp)[0] == '<' && (*pp)[1] == '=') { (*pp) += 2; v = (int16_t)(v <= pp_eval_add(pp)); }
        else if ((*pp)[0] == '>' && (*pp)[1] == '=') { (*pp) += 2; v = (int16_t)(v >= pp_eval_add(pp)); }
        else if ((*pp)[0] == '<')                    { (*pp) += 1; v = (int16_t)(v <  pp_eval_add(pp)); }
        else if ((*pp)[0] == '>')                    { (*pp) += 1; v = (int16_t)(v >  pp_eval_add(pp)); }
        else break;
    }
    return v;
}

static int16_t pp_eval_land(const char **pp) {
    int16_t v = pp_eval_rel(pp);
    for (;;) {
        pp_skip_ws(pp);
        if ((*pp)[0] == '&' && (*pp)[1] == '&') {
            int16_t r;
            (*pp) += 2;
            r = pp_eval_rel(pp);
            v = (int16_t)(v && r);
        } else break;
    }
    return v;
}

static int16_t pp_eval_lor(const char **pp) {
    int16_t v = pp_eval_land(pp);
    for (;;) {
        pp_skip_ws(pp);
        if ((*pp)[0] == '|' && (*pp)[1] == '|') {
            int16_t r;
            (*pp) += 2;
            r = pp_eval_land(pp);
            v = (int16_t)(v || r);
        } else break;
    }
    return v;
}

static void handle_preprocessor(void) {
    char line[192];
    const char *p;
    char dir[16];
    int k = 0;

    read_pp_line(line, 192);
    p = line;
    while (*p == ' ' || *p == '\t') p++;
    while (is_alnum(*p)) {
        if (k < 15) dir[k++] = *p;
        p++;
    }
    dir[k] = '\0';
    while (*p == ' ' || *p == '\t') p++;

    if (cc_strcmp(dir, "ifdef") == 0 || cc_strcmp(dir, "ifndef") == 0) {
        int is_n = (dir[2] == 'n');
        char mname[CC_NAME_LEN];
        int mk = 0;
        uint8_t parent = (uint8_t)pp_active();
        uint8_t def, act;
        while (is_alnum(*p)) {
            if (mk < CC_NAME_LEN - 1) mname[mk++] = *p;
            p++;
        }
        mname[mk] = '\0';
        if (s_cdepth >= CC_MAX_COND_DEPTH) {
            cc_error("Maximum #ifdef nesting exceeded");
            return;
        }
        def = (uint8_t)(cc_find_macro(mname) >= 0 ? 1 : 0);
        act = (uint8_t)(parent && (is_n ? !def : def));
        s_cond[s_cdepth].parent_active = parent;
        s_cond[s_cdepth].this_active   = act;
        s_cond[s_cdepth].ever_active   = act;
        s_cond[s_cdepth].saw_else      = 0;
        s_cdepth++;
        return;
    }

    if (cc_strcmp(dir, "if") == 0) {
        uint8_t parent = (uint8_t)pp_active();
        uint8_t act = 0;
        if (s_cdepth >= CC_MAX_COND_DEPTH) {
            cc_error("Maximum #if nesting exceeded");
            return;
        }
        if (parent) {
            const char *ep = p;
            act = (uint8_t)(pp_eval_lor(&ep) != 0 ? 1 : 0);
        }
        s_cond[s_cdepth].parent_active = parent;
        s_cond[s_cdepth].this_active   = act;
        s_cond[s_cdepth].ever_active   = act;
        s_cond[s_cdepth].saw_else      = 0;
        s_cdepth++;
        return;
    }

    if (cc_strcmp(dir, "elif") == 0) {
        if (s_cdepth <= 0) {
            cc_error("#elif without matching #if");
        } else if (s_cond[s_cdepth - 1].saw_else) {
            cc_error("#elif after #else");
        } else {
            pp_cond_t *cf = &s_cond[s_cdepth - 1];
            if (cf->parent_active && !cf->ever_active) {
                const char *ep = p;
                uint8_t act = (uint8_t)(pp_eval_lor(&ep) != 0 ? 1 : 0);
                cf->this_active = act;
                if (act) cf->ever_active = 1;
            } else {
                cf->this_active = 0;
            }
        }
        return;
    }

    if (cc_strcmp(dir, "else") == 0) {
        if (s_cdepth <= 0) {
            cc_error("#else without matching #ifdef/#ifndef");
        } else if (s_cond[s_cdepth - 1].saw_else) {
            cc_error("Duplicate #else");
        } else {
            pp_cond_t *cf = &s_cond[s_cdepth - 1];
            cf->saw_else = 1;
            cf->this_active = (uint8_t)(cf->parent_active && !cf->ever_active);
            if (cf->this_active) cf->ever_active = 1;
        }
        return;
    }

    if (cc_strcmp(dir, "endif") == 0) {
        if (s_cdepth <= 0) cc_error("#endif without matching #ifdef/#ifndef");
        else s_cdepth--;
        return;
    }

    if (!pp_active()) return;

    if (cc_strcmp(dir, "define") == 0) {
        char mname[CC_NAME_LEN];
        char mval[CC_MACRO_VAL_LEN];
        int mk = 0, vk = 0;
        while (is_alnum(*p)) {
            if (mk < CC_NAME_LEN - 1) mname[mk++] = *p;
            p++;
        }
        mname[mk] = '\0';
        if (mk == 0) return;

        /* Function-like macro: #define F(a, b) body (no space before '(') */
        if (*p == '(') {
            char pnames[CC_MAX_MACRO_ARGS][16];
            int8_t nparams = 0;
            p++;
            while (*p && *p != ')') {
                int pk = 0;
                while (*p == ' ' || *p == '\t') p++;
                if (*p == ')') break;
                while (is_alnum(*p)) {
                    if (nparams < CC_MAX_MACRO_ARGS && pk < 15) pnames[nparams][pk++] = *p;
                    p++;
                }
                if (nparams < CC_MAX_MACRO_ARGS) {
                    pnames[nparams][pk] = '\0';
                    nparams++;
                }
                while (*p == ' ' || *p == '\t') p++;
                if (*p == ',') p++;
            }
            if (*p == ')') p++;
            while (*p == ' ' || *p == '\t') p++;

            /* Encode body replacing parameter identifiers with markers 0x01..0x06 */
            while (*p && vk < CC_MACRO_VAL_LEN - 1) {
                if (*p == '"' || *p == '\'') {
                    char q = *p;
                    mval[vk++] = *p++;
                    while (*p && vk < CC_MACRO_VAL_LEN - 1) {
                        mval[vk++] = *p;
                        if (*p == '\\' && p[1] && vk < CC_MACRO_VAL_LEN - 1) { p++; mval[vk++] = *p; }
                        else if (*p == q) { p++; break; }
                        p++;
                    }
                    continue;
                }
                if (is_alpha(*p)) {
                    char id[CC_NAME_LEN];
                    int ik = 0, pi, matched = -1;
                    const char *start = p;
                    while (is_alnum(*p)) {
                        if (ik < CC_NAME_LEN - 1) id[ik++] = *p;
                        p++;
                    }
                    id[ik] = '\0';
                    for (pi = 0; pi < nparams; pi++) {
                        if (cc_strcmp(id, pnames[pi]) == 0) { matched = pi; break; }
                    }
                    if (matched >= 0) {
                        mval[vk++] = (char)(1 + matched);
                    } else {
                        while (start < p && vk < CC_MACRO_VAL_LEN - 1) mval[vk++] = *start++;
                    }
                    continue;
                }
                mval[vk++] = *p++;
            }
            mval[vk] = '\0';
            cc_define_fn_macro(mname, nparams, mval);
            return;
        }

        while (*p == ' ' || *p == '\t') p++;
        while (*p && vk < CC_MACRO_VAL_LEN - 1) mval[vk++] = *p++;
        mval[vk] = '\0';
        cc_define_macro(mname, mval);
        return;
    }

    if (cc_strcmp(dir, "undef") == 0) {
        char mname[CC_NAME_LEN];
        int mk = 0;
        while (is_alnum(*p)) {
            if (mk < CC_NAME_LEN - 1) mname[mk++] = *p;
            p++;
        }
        mname[mk] = '\0';
        if (mk > 0) cc_undef_macro(mname);
        return;
    }

    if (cc_strcmp(dir, "include") == 0) {
        char inc_name[CC_PATH_MAX];
        char try_path[CC_PATH_MAX];
        int ik = 0;
        char close_ch = '"';
        if (*p == '<') { close_ch = '>'; p++; }
        else if (*p == '"') { close_ch = '"'; p++; }
        while (*p && *p != close_ch) {
            if (ik < CC_PATH_MAX - 1) inc_name[ik++] = *p;
            p++;
        }
        inc_name[ik] = '\0';
        if (ik == 0) {
            cc_error("Empty #include filename");
            return;
        }
        if (close_ch == '"') {
            resolve_inc_rel(g_cc.cur_file, inc_name, try_path, CC_PATH_MAX);
            if (push_file(try_path)) return;
        }
        /* Try basename in inc_dir first when path has directory prefix (e.g. "../include/hobbyos.h") */
        {
            const char *base = inc_name;
            const char *q = inc_name;
            while (*q) {
                if (*q == '/' || *q == '\\' || *q == ':') base = q + 1;
                q++;
            }
            if (base != inc_name && *base) {
                join_inc_dir(g_cc.inc_dir, base, try_path, CC_PATH_MAX);
                if (push_file(try_path)) return;
            }
        }
        join_inc_dir(g_cc.inc_dir, inc_name, try_path, CC_PATH_MAX);
        if (push_file(try_path)) return;
        if (push_file(inc_name)) return;
        cc_error_s("Cannot open #include file", inc_name);
        return;
    }

    if (cc_strcmp(dir, "pragma") == 0 || dir[0] == '\0') return;
    cc_error_s("Unknown preprocessor directive", dir);
}

static int parse_escape(void) {
    int c = raw_getc();
    if (c == 'n') return '\n';
    if (c == 'r') return '\r';
    if (c == 't') return '\t';
    if (c == '0') return '\0';
    if (c == '\\') return '\\';
    if (c == '\'') return '\'';
    if (c == '"') return '"';
    if (c == 'x' || c == 'X') {
        int h1 = hex_val(raw_getc());
        int h2 = hex_val(raw_getc());
        if (h1 >= 0 && h2 >= 0) return (h1 << 4) | h2;
        if (h1 >= 0) return h1;
        return 0;
    }
    return c;
}

static uint8_t lookup_keyword(const char *s) {
    if (cc_strcmp(s, "void") == 0)     return TK_VOID;
    if (cc_strcmp(s, "char") == 0)     return TK_CHAR;
    if (cc_strcmp(s, "short") == 0)    return TK_SHORT;
    if (cc_strcmp(s, "int") == 0)      return TK_INT;
    if (cc_strcmp(s, "long") == 0)     return TK_LONG;
    if (cc_strcmp(s, "unsigned") == 0) return TK_UNSIGNED;
    if (cc_strcmp(s, "signed") == 0)   return TK_SIGNED;
    if (cc_strcmp(s, "struct") == 0)   return TK_STRUCT;
    if (cc_strcmp(s, "union") == 0)    return TK_UNION;
    if (cc_strcmp(s, "typedef") == 0)  return TK_TYPEDEF;
    if (cc_strcmp(s, "enum") == 0)     return TK_ENUM;
    if (cc_strcmp(s, "static") == 0)   return TK_STATIC;
    if (cc_strcmp(s, "extern") == 0)   return TK_EXTERN;
    if (cc_strcmp(s, "const") == 0)    return TK_CONST;
    if (cc_strcmp(s, "__far") == 0 || cc_strcmp(s, "far") == 0) return TK_FAR;
    if (cc_strcmp(s, "if") == 0)       return TK_IF;
    if (cc_strcmp(s, "else") == 0)     return TK_ELSE;
    if (cc_strcmp(s, "while") == 0)    return TK_WHILE;
    if (cc_strcmp(s, "do") == 0)       return TK_DO;
    if (cc_strcmp(s, "for") == 0)      return TK_FOR;
    if (cc_strcmp(s, "switch") == 0)   return TK_SWITCH;
    if (cc_strcmp(s, "case") == 0)     return TK_CASE;
    if (cc_strcmp(s, "default") == 0)  return TK_DEFAULT;
    if (cc_strcmp(s, "break") == 0)    return TK_BREAK;
    if (cc_strcmp(s, "continue") == 0) return TK_CONTINUE;
    if (cc_strcmp(s, "return") == 0)   return TK_RETURN;
    if (cc_strcmp(s, "sizeof") == 0)   return TK_SIZEOF;
    return TK_IDENT;
}

void cc_lex_next(void) {
    int c;
    for (;;) {
        c = raw_getc();
        if (c < 0) {
            g_cc.tok = TK_EOF;
            return;
        }
        if (c == ' ' || c == '\t') continue;
        if (c == '\n') {
            s_at_bol = 1;
            continue;
        }
        if (c == '#' && s_at_bol && s_mdepth == 0) {
            handle_preprocessor();
            continue;
        }
        if (!pp_active()) {
            /* Skip inactive conditional line */
            while (c >= 0 && c != '\n') c = raw_getc();
            s_at_bol = 1;
            continue;
        }
        s_at_bol = 0;

        /* Comments */
        if (c == '/') {
            int c2 = raw_getc();
            if (c2 == '/') {
                while (c2 >= 0 && c2 != '\n') c2 = raw_getc();
                s_at_bol = 1;
                continue;
            }
            if (c2 == '*') {
                int prev = 0;
                c2 = raw_getc();
                while (c2 >= 0 && !(prev == '*' && c2 == '/')) {
                    prev = c2;
                    c2 = raw_getc();
                }
                continue;
            }
            if (c2 == '=') { g_cc.tok = TK_SLASHEQ; return; }
            raw_ungetc(c2);
            g_cc.tok = TK_SLASH;
            return;
        }

        /* Identifier or Keyword or Macro */
        if (is_alpha(c)) {
            int k = 0;
            int midx;
            while (is_alnum(c)) {
                if (k < CC_NAME_LEN - 1) g_cc.tok_str[k++] = (char)c;
                c = raw_getc();
            }
            g_cc.tok_str[k] = '\0';
            raw_ungetc(c);

            /* Expand #define macro if present */
            midx = cc_find_macro(g_cc.tok_str);
            if (midx >= 0 && s_mdepth < MAC_STACK_MAX) {
                int8_t np = g_cc.macros[midx].nparams;
                if (np < 0) {
                    mac_src_t *ms = &s_mac[s_mdepth++];
                    near_strcpy_from_far(ms->buf, g_cc.macros[midx].val, MAC_EXP_BUF);
                    ms->pos = 0;
                    ms->len = (uint8_t)cc_strlen(ms->buf);
                    ms->saved_ungot = s_ungot;
                    s_ungot = -1;
                    continue;
                } else {
                    /* Function-like macro: must be followed by '(' */
                    int nc = raw_getc();
                    while (nc == ' ' || nc == '\t') nc = raw_getc();
                    if (nc == '(') {
                        static char fargs[CC_MAX_MACRO_ARGS][48];
                        int argc = 0, ak = 0, pdepth = 0;
                        char quote = 0;
                        int ch = raw_getc();
                        while (ch >= 0) {
                            if (quote) {
                                if (argc < CC_MAX_MACRO_ARGS && ak < 47) fargs[argc][ak++] = (char)ch;
                                if (ch == quote) quote = 0;
                            } else if (ch == '"' || ch == '\'') {
                                quote = (char)ch;
                                if (argc < CC_MAX_MACRO_ARGS && ak < 47) fargs[argc][ak++] = (char)ch;
                            } else if (ch == '(') {
                                pdepth++;
                                if (argc < CC_MAX_MACRO_ARGS && ak < 47) fargs[argc][ak++] = (char)ch;
                            } else if (ch == ')') {
                                if (pdepth == 0) {
                                    if (argc < CC_MAX_MACRO_ARGS && (ak > 0 || argc > 0)) {
                                        fargs[argc][ak] = '\0';
                                        argc++;
                                    }
                                    break;
                                }
                                pdepth--;
                                if (argc < CC_MAX_MACRO_ARGS && ak < 47) fargs[argc][ak++] = (char)ch;
                            } else if (ch == ',' && pdepth == 0) {
                                if (argc < CC_MAX_MACRO_ARGS) {
                                    fargs[argc][ak] = '\0';
                                    argc++;
                                }
                                ak = 0;
                            } else {
                                if (argc < CC_MAX_MACRO_ARGS && ak < 47) fargs[argc][ak++] = (char)ch;
                            }
                            ch = raw_getc();
                        }
                        /* Substitute 0x01..0x06 markers into macro pushback buffer */
                        {
                            mac_src_t *ms = &s_mac[s_mdepth++];
                            char raw_body[CC_MACRO_VAL_LEN];
                            int bi = 0, oi = 0;
                            near_strcpy_from_far(raw_body, g_cc.macros[midx].val, CC_MACRO_VAL_LEN);
                            while (raw_body[bi] && oi < MAC_EXP_BUF - 1) {
                                uint8_t b = (uint8_t)raw_body[bi++];
                                if (b >= 1 && b <= CC_MAX_MACRO_ARGS) {
                                    int ai = (int)(b - 1);
                                    if (ai < argc) {
                                        const char *ap = fargs[ai];
                                        while (*ap == ' ' || *ap == '\t') ap++;
                                        while (*ap && oi < MAC_EXP_BUF - 1) ms->buf[oi++] = *ap++;
                                    }
                                } else {
                                    ms->buf[oi++] = (char)b;
                                }
                            }
                            ms->buf[oi] = '\0';
                            ms->pos = 0;
                            ms->len = (uint8_t)oi;
                            ms->saved_ungot = -1;
                        }
                        continue;
                    } else {
                        raw_ungetc(nc);
                    }
                }
            }

            g_cc.tok = lookup_keyword(g_cc.tok_str);
            return;
        }

        /* Numeric literal (pure 16-bit arithmetic for 32-bit literals) */
        if (is_digit(c)) {
            uint16_t lo = 0, hi = 0;
            g_cc.tok_unsigned = 0;
            g_cc.tok_long = 0;
            if (c == '0') {
                int c2 = raw_getc();
                if (c2 == 'x' || c2 == 'X') {
                    c = raw_getc();
                    while (hex_val(c) >= 0) {
                        uint16_t hv = (uint16_t)hex_val(c);
                        hi = (uint16_t)((hi << 4) | (lo >> 12));
                        lo = (uint16_t)((lo << 4) | hv);
                        c = raw_getc();
                    }
                } else if (c2 >= '0' && c2 <= '7') {
                    c = c2;
                    while (c >= '0' && c <= '7') {
                        uint16_t ov = (uint16_t)(c - '0');
                        hi = (uint16_t)((hi << 3) | (lo >> 13));
                        lo = (uint16_t)((lo << 3) | ov);
                        c = raw_getc();
                    }
                } else {
                    c = c2;
                }
            } else {
                while (is_digit(c)) {
                    uint16_t d = (uint16_t)(c - '0');
                    uint16_t hi2 = (uint16_t)((hi << 1) | (lo >> 15));
                    uint16_t lo2 = (uint16_t)(lo << 1);
                    uint16_t hi8 = (uint16_t)((hi << 3) | (lo >> 13));
                    uint16_t lo8 = (uint16_t)(lo << 3);
                    uint16_t tlo = (uint16_t)(lo8 + lo2);
                    hi = (uint16_t)(hi8 + hi2 + (tlo < lo8 ? 1u : 0u));
                    lo = (uint16_t)(tlo + d);
                    if (lo < tlo) hi++;
                    c = raw_getc();
                }
            }
            while (c == 'u' || c == 'U' || c == 'l' || c == 'L') {
                if (c == 'u' || c == 'U') g_cc.tok_unsigned = 1;
                if (c == 'l' || c == 'L') g_cc.tok_long = 1;
                c = raw_getc();
            }
            if (hi != 0) g_cc.tok_long = 1;
            raw_ungetc(c);
            g_cc.tok        = TK_NUM;
            g_cc.tok_num    = (int16_t)lo;
            g_cc.tok_num_hi = (int16_t)hi;
            return;
        }

        /* Character literal */
        if (c == '\'') {
            int ch = raw_getc();
            if (ch == '\\') ch = parse_escape();
            if (raw_getc() != '\'') cc_error("Unterminated character literal");
            g_cc.tok          = TK_NUM;
            g_cc.tok_num      = (int16_t)(uint8_t)ch;
            g_cc.tok_num_hi   = 0;
            g_cc.tok_unsigned = 0;
            g_cc.tok_long     = 0;
            return;
        }

        /* String literal (supports adjacent "a" "b" concatenation) */
        if (c == '"') {
            uint16_t k = 0;
            for (;;) {
                c = raw_getc();
                while (c >= 0 && c != '"') {
                    if (c == '\\') c = parse_escape();
                    if (k < 126u) g_cc.tok_str[k++] = (char)c;
                    c = raw_getc();
                }
                if (c != '"') {
                    cc_error("Unterminated string literal");
                    break;
                }
                /* Peek ahead for adjacent string literal */
                c = raw_getc();
                while (c == ' ' || c == '\t' || c == '\n') c = raw_getc();
                if (c != '"') {
                    raw_ungetc(c);
                    break;
                }
            }
            g_cc.tok_str[k] = '\0';
            g_cc.tok_str_len = k;
            g_cc.tok = TK_STR;
            return;
        }

        /* Operators & Punctuation */
        switch (c) {
            case '(': g_cc.tok = TK_LPAREN; return;
            case ')': g_cc.tok = TK_RPAREN; return;
            case '{': g_cc.tok = TK_LBRACE; return;
            case '}': g_cc.tok = TK_RBRACE; return;
            case '[': g_cc.tok = TK_LBRACK; return;
            case ']': g_cc.tok = TK_RBRACK; return;
            case ';': g_cc.tok = TK_SEMI;   return;
            case ',': g_cc.tok = TK_COMMA;  return;
            case '.': {
                int c2 = raw_getc();
                if (c2 == '.') {
                    int c3 = raw_getc();
                    if (c3 == '.') { g_cc.tok = TK_ELLIPSIS; return; }
                    if (c3 >= 0) raw_ungetc(c3);
                }
                if (c2 >= 0) raw_ungetc(c2);
                g_cc.tok = TK_DOT;
                return;
            }
            case ':': g_cc.tok = TK_COLON;  return;
            case '?': g_cc.tok = TK_QUEST;  return;
            case '~': g_cc.tok = TK_TILDE;  return;
            case '+': {
                int c2 = raw_getc();
                if (c2 == '+') { g_cc.tok = TK_INC; return; }
                if (c2 == '=') { g_cc.tok = TK_PLUSEQ; return; }
                raw_ungetc(c2); g_cc.tok = TK_PLUS; return;
            }
            case '-': {
                int c2 = raw_getc();
                if (c2 == '-') { g_cc.tok = TK_DEC; return; }
                if (c2 == '=') { g_cc.tok = TK_MINUSEQ; return; }
                if (c2 == '>') { g_cc.tok = TK_ARROW; return; }
                raw_ungetc(c2); g_cc.tok = TK_MINUS; return;
            }
            case '*': {
                int c2 = raw_getc();
                if (c2 == '=') { g_cc.tok = TK_STAREQ; return; }
                raw_ungetc(c2); g_cc.tok = TK_STAR; return;
            }
            case '%': {
                int c2 = raw_getc();
                if (c2 == '=') { g_cc.tok = TK_MODEQ; return; }
                raw_ungetc(c2); g_cc.tok = TK_PERCENT; return;
            }
            case '&': {
                int c2 = raw_getc();
                if (c2 == '&') { g_cc.tok = TK_LAND; return; }
                if (c2 == '=') { g_cc.tok = TK_ANDEQ; return; }
                raw_ungetc(c2); g_cc.tok = TK_AMP; return;
            }
            case '|': {
                int c2 = raw_getc();
                if (c2 == '|') { g_cc.tok = TK_LOR; return; }
                if (c2 == '=') { g_cc.tok = TK_OREQ; return; }
                raw_ungetc(c2); g_cc.tok = TK_PIPE; return;
            }
            case '^': {
                int c2 = raw_getc();
                if (c2 == '=') { g_cc.tok = TK_XOREQ; return; }
                raw_ungetc(c2); g_cc.tok = TK_CARET; return;
            }
            case '!': {
                int c2 = raw_getc();
                if (c2 == '=') { g_cc.tok = TK_NE; return; }
                raw_ungetc(c2); g_cc.tok = TK_BANG; return;
            }
            case '=': {
                int c2 = raw_getc();
                if (c2 == '=') { g_cc.tok = TK_EQ; return; }
                raw_ungetc(c2); g_cc.tok = TK_ASSIGN; return;
            }
            case '<': {
                int c2 = raw_getc();
                if (c2 == '=') { g_cc.tok = TK_LE; return; }
                if (c2 == '<') {
                    int c3 = raw_getc();
                    if (c3 == '=') { g_cc.tok = TK_SHLEQ; return; }
                    raw_ungetc(c3); g_cc.tok = TK_SHL; return;
                }
                raw_ungetc(c2); g_cc.tok = TK_LT; return;
            }
            case '>': {
                int c2 = raw_getc();
                if (c2 == '=') { g_cc.tok = TK_GE; return; }
                if (c2 == '>') {
                    int c3 = raw_getc();
                    if (c3 == '=') { g_cc.tok = TK_SHREQ; return; }
                    raw_ungetc(c3); g_cc.tok = TK_SHR; return;
                }
                raw_ungetc(c2); g_cc.tok = TK_GT; return;
            }
            default:
                cc_error("Unexpected character in source");
                continue;
        }
    }
}
