/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * /BIN/LOLC.BIN - Native LOLCODE 1.2 -> C89 Transpiler & Compiler Driver
 *
 * Transpiles .LOL source files into clean C89 targeting hobbyOS CC.EXE
 * (Intel 8086 .BIN / -mm .EXE and Intel 8080 / CP/M-80 -m80 .COM).
 *
 * Usage:
 *   lolc [-m80] [-mm] [-C] [-v] <file.lol> [-o out]
 */

#include "hobbyos.h"

/* =========================================================================
 * Limits & Constants
 * ========================================================================= */
#define LOL_SRC_MAX      16384u
#define LOL_OUT_MAX      24576u
#define LOL_FN_MAX       16384u
#define LOL_MAX_TOKS     64
#define LOL_TOK_LEN      96
#define LOL_MAX_VARS     64
#define LOL_MAX_LOOPS    16
#define LOL_PATH_MAX     64

#define VTYPE_NUMBR      0   /* int */
#define VTYPE_YARN       1   /* char[80] */

#define TK_WORD          0
#define TK_STR           1
#define TK_NUM           2
#define TK_BANG          3   /* '!' */

typedef struct {
    uint8_t type;
    char    text[LOL_TOK_LEN];
} lol_tok_t;

typedef struct {
    char    name[32];
    uint8_t type;       /* VTYPE_NUMBR or VTYPE_YARN */
    uint8_t is_param;
} lol_var_t;

typedef struct {
    uint16_t seg;
    char __far *buf;
    uint16_t len;
    uint16_t cap;
    uint8_t  overflow;
} out_buf_t;

typedef struct {
    uint8_t  in_fn;
    uint16_t line_no;
    uint16_t errors;
    uint8_t  verbose;
    uint8_t  loop_depth;
    uint8_t  if_depth;
    uint8_t  had_hai;
    uint8_t  used_gimmeh;

    lol_var_t vars[LOL_MAX_VARS];
    uint16_t  var_count;
    uint16_t  fn_var_base;

    out_buf_t fn_out;
    out_buf_t main_out;
    out_buf_t *cur;
} lol_ctx_t;

static lol_ctx_t g_lol;
static lol_tok_t g_toks[LOL_MAX_TOKS];
static uint16_t  g_ntoks;
static uint16_t  g_tpos;
static char      g_expr_buf[256];

/* =========================================================================
 * String & Utility Helpers
 * ========================================================================= */
static uint16_t s_len(const char *s) {
    uint16_t n = 0;
    while (s[n]) n++;
    return n;
}

static void s_cpy(char *dst, const char *src, uint16_t max) {
    uint16_t i = 0;
    while (src[i] && i + 1 < max) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static void s_cat(char *dst, const char *src, uint16_t max) {
    uint16_t d = s_len(dst);
    uint16_t i = 0;
    while (src[i] && d + 1 < max) {
        dst[d++] = src[i++];
    }
    dst[d] = '\0';
}

static int s_cmp(const char *a, const char *b) {
    while (*a && (*a == *b)) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
}

static char to_up(char c) {
    if (c >= 'a' && c <= 'z') return (char)(c - 32);
    return c;
}

static int s_icmp(const char *a, const char *b) {
    while (*a && (to_up(*a) == to_up(*b))) { a++; b++; }
    return (unsigned char)to_up(*a) - (unsigned char)to_up(*b);
}

static void print_uint(uint16_t v) {
    char tmp[8];
    int i = 0;
    if (v == 0) { os_putc('0'); return; }
    while (v > 0) {
        tmp[i++] = (char)('0' + (v % 10));
        v /= 10;
    }
    while (i > 0) os_putc(tmp[--i]);
}

static void lol_err(const char *msg) {
    os_puts("LOLC:");
    print_uint(g_lol.line_no);
    os_puts(": error: ");
    os_puts(msg);
    os_putc('\n');
    g_lol.errors++;
}

static void lol_err2(const char *msg, const char *arg) {
    os_puts("LOLC:");
    print_uint(g_lol.line_no);
    os_puts(": error: ");
    os_puts(msg);
    os_puts(": ");
    os_puts(arg);
    os_putc('\n');
    g_lol.errors++;
}

/* =========================================================================
 * Far Output Buffer Helpers
 * ========================================================================= */
static int ob_alloc(out_buf_t *ob, uint16_t cap) {
    ob->seg = os_mem_alloc((uint16_t)((cap + 15u) >> 4));
    if (!ob->seg) return 0;
    ob->buf = (char __far *)MK_FP(ob->seg, 0);
    ob->len = 0;
    ob->cap = cap;
    ob->overflow = 0;
    return 1;
}

static void ob_free(out_buf_t *ob) {
    if (ob->seg) {
        os_mem_free(ob->seg);
        ob->seg = 0;
        ob->buf = 0;
    }
}

static void ob_putc(out_buf_t *ob, char c) {
    if (ob->len < ob->cap) {
        ob->buf[ob->len++] = c;
    } else {
        ob->overflow = 1;
    }
}

static void ob_puts(out_buf_t *ob, const char *s) {
    while (*s) ob_putc(ob, *s++);
}

static void emit(const char *s) {
    ob_puts(g_lol.cur, s);
}

static void emit_c(char c) {
    ob_putc(g_lol.cur, c);
}

static void emit_indent(void) {
    uint8_t d = (uint8_t)(1 + g_lol.loop_depth + g_lol.if_depth);
    uint8_t i;
    for (i = 0; i < d; i++) emit("    ");
}

/* =========================================================================
 * Variable Table (Scoped per main / function)
 * ========================================================================= */
static int var_find(const char *name) {
    int i;
    uint16_t start = g_lol.in_fn ? g_lol.fn_var_base : 0;
    for (i = (int)g_lol.var_count - 1; i >= (int)start; i--) {
        if (s_cmp(g_lol.vars[i].name, name) == 0) return i;
    }
    return -1;
}

static int var_add(const char *name, uint8_t type, uint8_t is_param) {
    int idx = var_find(name);
    if (idx >= 0) return idx;
    if (g_lol.var_count >= LOL_MAX_VARS) {
        lol_err("Too many variables (max 64)");
        return -1;
    }
    idx = (int)g_lol.var_count++;
    s_cpy(g_lol.vars[idx].name, name, 32);
    g_lol.vars[idx].type = type;
    g_lol.vars[idx].is_param = is_param;
    return idx;
}

/* =========================================================================
 * Line Tokenizer
 * ========================================================================= */
static int is_space(char c) {
    return (c == ' ' || c == '\t' || c == '\r' || c == '\n');
}

static int is_digit(char c) {
    return (c >= '0' && c <= '9');
}

static int is_ident_char(char c) {
    return ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '_' || c == '?');
}

static void tokenize_line(const char *line) {
    uint16_t i = 0;
    g_ntoks = 0;
    g_tpos  = 0;

    while (line[i]) {
        while (line[i] && is_space(line[i])) i++;
        if (!line[i]) break;

        if (g_ntoks >= LOL_MAX_TOKS) {
            lol_err("Too many tokens on line");
            break;
        }

        if (line[i] == '"') {
            /* YARN string literal with LOLCODE : escapes */
            lol_tok_t *t = &g_toks[g_ntoks++];
            uint16_t k = 0;
            t->type = TK_STR;
            i++; /* skip opening quote */
            while (line[i] && line[i] != '"') {
                if (line[i] == ':' && line[i + 1]) {
                    char e = line[i + 1];
                    i += 2;
                    if (k + 2 < LOL_TOK_LEN) {
                        if (e == ')') { t->text[k++] = '\\'; t->text[k++] = 'n'; }
                        else if (e == '>') { t->text[k++] = '\\'; t->text[k++] = 't'; }
                        else if (e == 'o') { t->text[k++] = '\\'; t->text[k++] = 'a'; }
                        else if (e == '"') { t->text[k++] = '\\'; t->text[k++] = '"'; }
                        else if (e == ':') { t->text[k++] = '\\'; t->text[k++] = '\\'; }
                        else { t->text[k++] = e; }
                    }
                } else if (line[i] == '\\') {
                    if (k + 2 < LOL_TOK_LEN) { t->text[k++] = '\\'; t->text[k++] = '\\'; }
                    i++;
                } else {
                    if (k + 1 < LOL_TOK_LEN) t->text[k++] = line[i];
                    i++;
                }
            }
            if (line[i] == '"') i++;
            t->text[k] = '\0';
        } else if (line[i] == '!') {
            lol_tok_t *t = &g_toks[g_ntoks++];
            t->type = TK_BANG;
            t->text[0] = '!';
            t->text[1] = '\0';
            i++;
        } else if (is_digit(line[i]) || (line[i] == '-' && is_digit(line[i + 1]))) {
            lol_tok_t *t = &g_toks[g_ntoks++];
            uint16_t k = 0;
            t->type = TK_NUM;
            if (line[i] == '-') t->text[k++] = line[i++];
            while (is_digit(line[i])) {
                if (k + 1 < LOL_TOK_LEN) t->text[k++] = line[i];
                i++;
            }
            t->text[k] = '\0';
        } else if (is_ident_char(line[i])) {
            lol_tok_t *t = &g_toks[g_ntoks++];
            uint16_t k = 0;
            t->type = TK_WORD;
            while (is_ident_char(line[i])) {
                if (k + 1 < LOL_TOK_LEN) t->text[k++] = line[i];
                i++;
            }
            t->text[k] = '\0';
            /* Single-line comment BTW stops tokenization of this line */
            if (s_cmp(t->text, "BTW") == 0) {
                g_ntoks--;
                break;
            }
        } else {
            /* Skip unknown punctuation */
            i++;
        }
    }
}

static int tok_is(uint16_t idx, const char *word) {
    if (idx >= g_ntoks) return 0;
    return (g_toks[idx].type == TK_WORD && s_cmp(g_toks[idx].text, word) == 0);
}

static int tok_match2(const char *w1, const char *w2) {
    if (tok_is(g_tpos, w1) && tok_is((uint16_t)(g_tpos + 1), w2)) {
        g_tpos = (uint16_t)(g_tpos + 2);
        return 1;
    }
    return 0;
}

static int tok_match3(const char *w1, const char *w2, const char *w3) {
    if (tok_is(g_tpos, w1) && tok_is((uint16_t)(g_tpos + 1), w2) &&
        tok_is((uint16_t)(g_tpos + 2), w3)) {
        g_tpos = (uint16_t)(g_tpos + 3);
        return 1;
    }
    return 0;
}

static void skip_an(void) {
    if (tok_is(g_tpos, "AN")) g_tpos++;
}

/* =========================================================================
 * Recursive-Descent Prefix Expression Parser -> C89 string
 * Returns expression type (VTYPE_NUMBR or VTYPE_YARN)
 * ========================================================================= */
static uint8_t parse_expr(char *out, uint16_t max) {
    out[0] = '\0';
    if (g_tpos >= g_ntoks) {
        lol_err("Expected expression");
        s_cpy(out, "0", max);
        return VTYPE_NUMBR;
    }

    /* Literal number */
    if (g_toks[g_tpos].type == TK_NUM) {
        s_cpy(out, g_toks[g_tpos++].text, max);
        return VTYPE_NUMBR;
    }

    /* Literal string (YARN) */
    if (g_toks[g_tpos].type == TK_STR) {
        s_cpy(out, "\"", max);
        s_cat(out, g_toks[g_tpos++].text, max);
        s_cat(out, "\"", max);
        return VTYPE_YARN;
    }

    /* Boolean literals */
    if (tok_is(g_tpos, "WIN"))  { g_tpos++; s_cpy(out, "1", max); return VTYPE_NUMBR; }
    if (tok_is(g_tpos, "FAIL")) { g_tpos++; s_cpy(out, "0", max); return VTYPE_NUMBR; }

    /* Unary NOT */
    if (tok_is(g_tpos, "NOT")) {
        char a[128];
        g_tpos++;
        parse_expr(a, sizeof(a));
        s_cpy(out, "(!(", max);
        s_cat(out, a, max);
        s_cat(out, "))", max);
        return VTYPE_NUMBR;
    }

    /* N-ary ALL OF ... MKAY / ANY OF ... MKAY */
    if (tok_match2("ALL", "OF") || tok_match2("ANY", "OF")) {
        const char *op = (s_cmp(g_toks[g_tpos - 2].text, "ALL") == 0) ? " && " : " || ";
        int first = 1;
        s_cpy(out, "(", max);
        while (g_tpos < g_ntoks && !tok_is(g_tpos, "MKAY")) {
            char a[128];
            if (!first) {
                skip_an();
                s_cat(out, op, max);
            }
            parse_expr(a, sizeof(a));
            s_cat(out, "(", max);
            s_cat(out, a, max);
            s_cat(out, ")", max);
            first = 0;
        }
        if (tok_is(g_tpos, "MKAY")) g_tpos++;
        if (first) s_cat(out, "1", max);
        s_cat(out, ")", max);
        return VTYPE_NUMBR;
    }

    /* Binary arithmetic / logic / comparison ops */
    {
        const char *c_op = 0;
        int is_fn = 0;
        int is_eq = 0;
        int is_neq = 0;
        int is_xor = 0;

        if      (tok_match2("SUM", "OF"))      c_op = " + ";
        else if (tok_match2("DIFF", "OF"))     c_op = " - ";
        else if (tok_match2("PRODUKT", "OF"))  c_op = " * ";
        else if (tok_match2("QUOSHUNT", "OF")) c_op = " / ";
        else if (tok_match2("MOD", "OF"))      c_op = " % ";
        else if (tok_match2("BOTH", "OF"))     c_op = " && ";
        else if (tok_match2("EITHER", "OF"))   c_op = " || ";
        else if (tok_match2("WON", "OF"))      is_xor = 1;
        else if (tok_match2("BIGGR", "OF"))    { c_op = "_lol_max"; is_fn = 1; }
        else if (tok_match2("SMALLR", "OF"))   { c_op = "_lol_min"; is_fn = 1; }
        else if (tok_match2("BOTH", "SAEM"))   is_eq = 1;
        else if (tok_is(g_tpos, "DIFFRINT"))   { g_tpos++; is_neq = 1; }

        if (c_op || is_eq || is_neq || is_xor) {
            char a[128], b[128];
            uint8_t ta, tb;
            ta = parse_expr(a, sizeof(a));
            skip_an();
            tb = parse_expr(b, sizeof(b));
            if (is_fn) {
                s_cpy(out, c_op, max);
                s_cat(out, "(", max);
                s_cat(out, a, max);
                s_cat(out, ", ", max);
                s_cat(out, b, max);
                s_cat(out, ")", max);
            } else if (is_eq || is_neq) {
                if (ta == VTYPE_YARN || tb == VTYPE_YARN) {
                    s_cpy(out, "(strcmp(", max);
                    s_cat(out, a, max);
                    s_cat(out, ", ", max);
                    s_cat(out, b, max);
                    s_cat(out, is_eq ? ") == 0)" : ") != 0)", max);
                } else {
                    s_cpy(out, "((", max);
                    s_cat(out, a, max);
                    s_cat(out, is_eq ? ") == (" : ") != (", max);
                    s_cat(out, b, max);
                    s_cat(out, "))", max);
                }
            } else if (is_xor) {
                s_cpy(out, "(((", max);
                s_cat(out, a, max);
                s_cat(out, ") != 0) != ((", max);
                s_cat(out, b, max);
                s_cat(out, ") != 0))", max);
            } else {
                s_cpy(out, "((", max);
                s_cat(out, a, max);
                s_cat(out, ")", max);
                s_cat(out, c_op, max);
                s_cat(out, "(", max);
                s_cat(out, b, max);
                s_cat(out, "))", max);
            }
            return VTYPE_NUMBR;
        }
    }

    /* Function call: I IZ <name> [YR <arg> [AN YR <arg>...]] MKAY */
    if (tok_match2("I", "IZ")) {
        int first = 1;
        if (g_tpos >= g_ntoks || g_toks[g_tpos].type != TK_WORD) {
            lol_err("Expected function name after I IZ");
            s_cpy(out, "0", max);
            return VTYPE_NUMBR;
        }
        s_cpy(out, "_fn_", max);
        s_cat(out, g_toks[g_tpos++].text, max);
        s_cat(out, "(", max);
        while (g_tpos < g_ntoks && !tok_is(g_tpos, "MKAY")) {
            char a[128];
            if (!first) {
                skip_an();
                s_cat(out, ", ", max);
            }
            if (tok_is(g_tpos, "YR")) g_tpos++;
            parse_expr(a, sizeof(a));
            s_cat(out, a, max);
            first = 0;
        }
        if (tok_is(g_tpos, "MKAY")) g_tpos++;
        s_cat(out, ")", max);
        return VTYPE_NUMBR;
    }

    /* Variable reference (including IT) */
    if (g_toks[g_tpos].type == TK_WORD) {
        const char *name = g_toks[g_tpos++].text;
        int idx = var_find(name);
        s_cpy(out, "_v_", max);
        s_cat(out, name, max);
        if (idx >= 0) return g_lol.vars[idx].type;
        return VTYPE_NUMBR;
    }

    lol_err("Unexpected token in expression");
    g_tpos++;
    s_cpy(out, "0", max);
    return VTYPE_NUMBR;
}

/* =========================================================================
 * Statement Transpiler
 * ========================================================================= */
static void transpile_stmt(void) {
    if (g_ntoks == 0) return;

    /* Program boundaries */
    if (tok_is(0, "HAI")) {
        g_lol.had_hai = 1;
        return;
    }
    if (tok_is(0, "KTHXBYE")) {
        return;
    }
    /* CAN HAS STDIO? / CAN I HAS STDIO? */
    if (tok_match2("CAN", "HAS") || tok_match3("CAN", "I", "HAS")) {
        return;
    }

    /* Function definition: HOW IZ I <name> [YR <p1> [AN YR <p2>...]] */
    if (tok_match3("HOW", "IZ", "I")) {
        int first = 1;
        if (g_lol.in_fn) {
            lol_err("Nested HOW IZ I functions are not supported");
            return;
        }
        if (g_tpos >= g_ntoks || g_toks[g_tpos].type != TK_WORD) {
            lol_err("Expected function name after HOW IZ I");
            return;
        }
        g_lol.in_fn = 1;
        g_lol.fn_var_base = g_lol.var_count;
        g_lol.cur = &g_lol.fn_out;

        emit("static int _fn_");
        emit(g_toks[g_tpos++].text);
        emit("(");
        while (g_tpos < g_ntoks) {
            if (!first) {
                skip_an();
                emit(", ");
            }
            if (tok_is(g_tpos, "YR")) g_tpos++;
            if (g_tpos >= g_ntoks || g_toks[g_tpos].type != TK_WORD) break;
            emit("int _v_");
            emit(g_toks[g_tpos].text);
            var_add(g_toks[g_tpos].text, VTYPE_NUMBR, 1);
            g_tpos++;
            first = 0;
        }
        if (first) emit("void");
        emit(") {\n    int _v_IT = 0;\n");
        return;
    }

    /* End of function: IF U SAY SO */
    if (tok_match3("IF", "U", "SAY") && tok_is(g_tpos, "SO")) {
        if (!g_lol.in_fn) {
            lol_err("IF U SAY SO outside function");
            return;
        }
        emit("    return 0;\n}\n\n");
        g_lol.var_count = g_lol.fn_var_base;
        g_lol.in_fn = 0;
        g_lol.cur = &g_lol.main_out;
        return;
    }

    /* Return from function: FOUND YR <expr> */
    if (tok_match2("FOUND", "YR")) {
        parse_expr(g_expr_buf, sizeof(g_expr_buf));
        emit_indent();
        emit("return (");
        emit(g_expr_buf);
        emit(");\n");
        return;
    }

    /* Variable declaration: I HAS A <name> [ITZ <expr>] */
    if (tok_match3("I", "HAS", "A")) {
        const char *vname;
        uint8_t vtype = VTYPE_NUMBR;
        int has_init = 0;
        if (g_tpos >= g_ntoks || g_toks[g_tpos].type != TK_WORD) {
            lol_err("Expected variable name after I HAS A");
            return;
        }
        vname = g_toks[g_tpos++].text;
        if (tok_is(g_tpos, "ITZ")) {
            g_tpos++;
            has_init = 1;
            vtype = parse_expr(g_expr_buf, sizeof(g_expr_buf));
        }
        var_add(vname, vtype, 0);
        emit_indent();
        if (vtype == VTYPE_YARN) {
            emit("char _v_");
            emit(vname);
            emit("[80];\n");
            emit_indent();
            emit("strcpy(_v_");
            emit(vname);
            emit(", ");
            emit(has_init ? g_expr_buf : "\"\"");
            emit(");\n");
        } else {
            emit("int _v_");
            emit(vname);
            emit(" = ");
            emit(has_init ? g_expr_buf : "0");
            emit(";\n");
        }
        return;
    }

    /* Output: VISIBLE <expr...> [!] */
    if (tok_is(0, "VISIBLE")) {
        int suppress_nl = 0;
        g_tpos = 1;
        if (g_ntoks > 1 && g_toks[g_ntoks - 1].type == TK_BANG) {
            suppress_nl = 1;
            g_ntoks--;
        }
        while (g_tpos < g_ntoks) {
            uint8_t et = parse_expr(g_expr_buf, sizeof(g_expr_buf));
            emit_indent();
            if (et == VTYPE_YARN) {
                emit("printf(\"%s\", ");
            } else {
                emit("printf(\"%d\", ");
            }
            emit(g_expr_buf);
            emit(");\n");
        }
        if (!suppress_nl) {
            emit_indent();
            emit("printf(\"\\n\");\n");
        }
        return;
    }

    /* Input: GIMMEH <var> */
    if (tok_is(0, "GIMMEH")) {
        const char *vname;
        int idx;
        g_lol.used_gimmeh = 1;
        if (g_ntoks < 2 || g_toks[1].type != TK_WORD) {
            lol_err("Expected variable name after GIMMEH");
            return;
        }
        vname = g_toks[1].text;
        idx = var_find(vname);
        emit_indent();
        if (idx >= 0 && g_lol.vars[idx].type == VTYPE_YARN) {
            emit("_lol_gets(_v_");
            emit(vname);
            emit(", 80);\n");
        } else {
            emit("_v_");
            emit(vname);
            emit(" = _lol_getint();\n");
        }
        return;
    }

    /* Conditionals: O RLY? / YA RLY / MEBBE <expr> / NO WAI / OIC */
    if (tok_match2("O", "RLY?") || tok_match2("O", "RLY")) {
        return; /* YA RLY opens the if (_v_IT) block */
    }
    if (tok_match2("YA", "RLY")) {
        emit_indent();
        emit("if (_v_IT) {\n");
        g_lol.if_depth++;
        return;
    }
    if (tok_is(0, "MEBBE")) {
        g_tpos = 1;
        parse_expr(g_expr_buf, sizeof(g_expr_buf));
        if (g_lol.if_depth > 0) g_lol.if_depth--;
        emit_indent();
        emit("} else if (");
        emit(g_expr_buf);
        emit(") {\n");
        g_lol.if_depth++;
        return;
    }
    if (tok_match2("NO", "WAI")) {
        if (g_lol.if_depth > 0) g_lol.if_depth--;
        emit_indent();
        emit("} else {\n");
        g_lol.if_depth++;
        return;
    }
    if (tok_is(0, "OIC")) {
        if (g_lol.if_depth == 0) {
            lol_err("OIC without matching YA RLY");
            return;
        }
        g_lol.if_depth--;
        emit_indent();
        emit("}\n");
        return;
    }

    /* Loops: IM IN YR <lbl> [UPPIN|NERFIN YR <var>] [TIL|WILE <cond>] */
    if (tok_match3("IM", "IN", "YR")) {
        char step_var[32];
        int step_dir = 0; /* +1 UPPIN, -1 NERFIN */
        char cond_buf[192];
        int has_cond = 0;
        int is_til = 0;

        step_var[0] = '\0';
        cond_buf[0] = '\0';

        if (g_tpos < g_ntoks) g_tpos++; /* skip loop label */

        if (tok_is(g_tpos, "UPPIN") || tok_is(g_tpos, "NERFIN")) {
            step_dir = tok_is(g_tpos, "UPPIN") ? 1 : -1;
            g_tpos++;
            if (tok_is(g_tpos, "YR")) g_tpos++;
            if (g_tpos < g_ntoks && g_toks[g_tpos].type == TK_WORD) {
                s_cpy(step_var, g_toks[g_tpos++].text, sizeof(step_var));
            }
        }

        if (tok_is(g_tpos, "TIL") || tok_is(g_tpos, "WILE")) {
            is_til = tok_is(g_tpos, "TIL") ? 1 : 0;
            g_tpos++;
            has_cond = 1;
            parse_expr(cond_buf, sizeof(cond_buf));
        }

        emit_indent();
        emit("for (; ");
        if (has_cond) {
            if (is_til) emit("!(");
            emit(cond_buf);
            if (is_til) emit(")");
        }
        emit("; ");
        if (step_dir != 0 && step_var[0]) {
            emit("_v_");
            emit(step_var);
            emit(step_dir > 0 ? "++" : "--");
        }
        emit(") {\n");
        g_lol.loop_depth++;
        return;
    }

    /* End of loop: IM OUTTA YR <lbl> */
    if (tok_match3("IM", "OUTTA", "YR")) {
        if (g_lol.loop_depth == 0) {
            lol_err("IM OUTTA YR without matching IM IN YR");
            return;
        }
        g_lol.loop_depth--;
        emit_indent();
        emit("}\n");
        return;
    }

    /* GTFO: break from loop, or return 0 from function */
    if (tok_is(0, "GTFO")) {
        emit_indent();
        if (g_lol.loop_depth > 0) emit("break;\n");
        else if (g_lol.in_fn)     emit("return 0;\n");
        else                      emit("return 0;\n");
        return;
    }

    /* Assignment: <var> R <expr> */
    if (g_ntoks >= 3 && g_toks[0].type == TK_WORD && tok_is(1, "R")) {
        const char *vname = g_toks[0].text;
        int idx = var_find(vname);
        uint8_t et;
        g_tpos = 2;
        et = parse_expr(g_expr_buf, sizeof(g_expr_buf));
        emit_indent();
        if ((idx >= 0 && g_lol.vars[idx].type == VTYPE_YARN) || et == VTYPE_YARN) {
            emit("strcpy(_v_");
            emit(vname);
            emit(", ");
            emit(g_expr_buf);
            emit(");\n");
        } else {
            emit("_v_");
            emit(vname);
            emit(" = ");
            emit(g_expr_buf);
            emit(";\n");
        }
        return;
    }

    /* Bare expression -> store into implicit IT variable */
    g_tpos = 0;
    {
        uint8_t et = parse_expr(g_expr_buf, sizeof(g_expr_buf));
        emit_indent();
        if (et == VTYPE_NUMBR) {
            emit("_v_IT = ");
            emit(g_expr_buf);
            emit(";\n");
        } else {
            emit("(void)");
            emit(g_expr_buf);
            emit(";\n");
        }
    }
}

/* =========================================================================
 * File Transpiler Driver
 * ========================================================================= */
static int write_chunked(const char *path, const char __far *src, uint16_t len, uint32_t *off, int *started) {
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

static const char *s_c_preamble =
    "/* Generated by hobbyOS LOLC.BIN */\n"
    "#include <stdio.h>\n"
    "#include <string.h>\n\n"
    "static int _lol_max(int a, int b) { return (a > b) ? a : b; }\n"
    "static int _lol_min(int a, int b) { return (a < b) ? a : b; }\n\n";

static const char *s_c_gimmeh =
    "#include <stdlib.h>\n"
    "static void _lol_gets(char *buf, int n) {\n"
    "    int l;\n"
    "    if (!fgets(buf, n, stdin)) { buf[0] = 0; return; }\n"
    "    l = strlen(buf);\n"
    "    while (l > 0 && (buf[l - 1] == '\\n' || buf[l - 1] == '\\r')) buf[--l] = 0;\n"
    "}\n"
    "static int _lol_getint(void) {\n"
    "    char tmp[32];\n"
    "    _lol_gets(tmp, 32);\n"
    "    return atoi(tmp);\n"
    "}\n\n";

static int transpile_file(const char *in_path, const char *out_c) {
    long fsize;
    uint16_t src_seg = 0;
    char __far *src;
    uint16_t pos = 0, len;
    int in_obtw = 0;
    static char line_buf[256];
    uint32_t woff = 0;
    int wstarted = 0;
    int ok = 0;

    fsize = os_file_size(in_path);
    if (fsize < 0) {
        os_puts("LOLC: Cannot open input file: ");
        os_puts(in_path);
        os_putc('\n');
        return 0;
    }
    if (fsize > (long)LOL_SRC_MAX) {
        os_puts("LOLC: Source file too large (max 16 KB)\n");
        return 0;
    }
    len = (uint16_t)fsize;

    src_seg = os_mem_alloc((uint16_t)((len + 16u) >> 4));
    if (!src_seg) {
        os_puts("LOLC: Out of memory reading source\n");
        return 0;
    }
    src = (char __far *)MK_FP(src_seg, 0);
    if (len > 0 && os_file_read(in_path, (void __far *)src, len) != len) {
        os_mem_free(src_seg);
        os_puts("LOLC: Failed reading source file\n");
        return 0;
    }
    src[len] = '\0';

    if (!ob_alloc(&g_lol.fn_out, LOL_FN_MAX) || !ob_alloc(&g_lol.main_out, LOL_OUT_MAX)) {
        os_mem_free(src_seg);
        ob_free(&g_lol.fn_out);
        ob_free(&g_lol.main_out);
        os_puts("LOLC: Out of memory allocating output buffers\n");
        return 0;
    }

    g_lol.in_fn       = 0;
    g_lol.line_no     = 0;
    g_lol.errors      = 0;
    g_lol.loop_depth  = 0;
    g_lol.if_depth    = 0;
    g_lol.had_hai     = 0;
    g_lol.used_gimmeh = 0;
    g_lol.var_count   = 0;
    g_lol.fn_var_base = 0;
    g_lol.cur         = &g_lol.main_out;

    while (pos < len) {
        uint16_t l = 0;
        g_lol.line_no++;
        /* Extract one line (or comma-separated sub-statement outside quotes) */
        {
            int in_q = 0;
            while (pos < len && src[pos] != '\n') {
                char c = src[pos++];
                if (c == '\r') continue;
                if (c == '"' && (l == 0 || line_buf[l - 1] != ':')) in_q = !in_q;
                if (c == ',' && !in_q) break; /* soft line break */
                if (l + 1 < sizeof(line_buf)) line_buf[l++] = c;
            }
            if (pos < len && src[pos] == '\n') pos++;
            line_buf[l] = '\0';
        }

        tokenize_line(line_buf);
        if (g_ntoks == 0) continue;

        if (in_obtw) {
            if (tok_is(0, "TLDR")) in_obtw = 0;
            continue;
        }
        if (tok_is(0, "OBTW")) {
            in_obtw = 1;
            continue;
        }

        transpile_stmt();
    }

    os_mem_free(src_seg);

    if (g_lol.fn_out.overflow || g_lol.main_out.overflow) {
        lol_err("Generated C output exceeds buffer limit");
    }

    if (g_lol.errors == 0) {
        const char *main_head = "int main(void) {\n    int _v_IT = 0;\n";
        const char *main_tail = "    return 0;\n}\n";
        ok = 1;
        if (!write_chunked(out_c, (const char __far *)s_c_preamble, s_len(s_c_preamble), &woff, &wstarted)) ok = 0;
        if (ok && g_lol.used_gimmeh) {
            if (!write_chunked(out_c, (const char __far *)s_c_gimmeh, s_len(s_c_gimmeh), &woff, &wstarted)) ok = 0;
        }
        if (ok && g_lol.fn_out.len > 0) {
            if (!write_chunked(out_c, g_lol.fn_out.buf, g_lol.fn_out.len, &woff, &wstarted)) ok = 0;
        }
        if (ok && !write_chunked(out_c, (const char __far *)main_head, s_len(main_head), &woff, &wstarted)) ok = 0;
        if (ok && g_lol.main_out.len > 0) {
            if (!write_chunked(out_c, g_lol.main_out.buf, g_lol.main_out.len, &woff, &wstarted)) ok = 0;
        }
        if (ok && !write_chunked(out_c, (const char __far *)main_tail, s_len(main_tail), &woff, &wstarted)) ok = 0;
        if (!ok) {
            os_puts("LOLC: Failed writing C output: ");
            os_puts(out_c);
            os_putc('\n');
        }
    }

    ob_free(&g_lol.fn_out);
    ob_free(&g_lol.main_out);
    return (ok && g_lol.errors == 0);
}

/* =========================================================================
 * CLI Driver & Entry Point
 * ========================================================================= */
static void replace_ext(const char *in, const char *ext, char *out, uint16_t max) {
    int i, dot = -1;
    s_cpy(out, in, max);
    for (i = 0; out[i]; i++) {
        if (out[i] == '.') dot = i;
        else if (out[i] == '/' || out[i] == '\\' || out[i] == ':') dot = -1;
    }
    if (dot >= 0) out[dot] = '\0';
    s_cat(out, ext, max);
}

static void print_usage(void) {
    os_puts("hobbyOS LOLCODE 1.2 Compiler (LOLC.BIN)\n");
    os_puts("Usage: lolc [options] <file.lol> [-o out]\n");
    os_puts("Options:\n");
    os_puts("  -C          Emit transpiled C89 (.C) only\n");
    os_puts("  -m80        Target Intel 8080 / CP/M-80 (.COM)\n");
    os_puts("  -mm         Target Medium Model x86 (.EXE)\n");
    os_puts("  -o <file>   Output file path\n");
    os_puts("  -v          Verbose progress\n");
    os_puts("  -h, /?      Show this help\n");
}

void app_main(void) {
    char args[128];
    char *argv[16];
    int argc = 0, i;
    const char *in_file = 0;
    char out_file[LOL_PATH_MAX];
    char c_file[LOL_PATH_MAX];
    char cc_args[128];
    uint8_t emit_c_only = 0;
    uint8_t mode_m80 = 0;
    uint8_t mode_mm = 0;
    uint8_t verbose = 0;

    out_file[0] = '\0';
    s_cpy(args, os_get_args(), sizeof(args));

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
        os_exit(0);
    }

    for (i = 0; i < argc; i++) {
        if (s_icmp(argv[i], "-h") == 0 || s_icmp(argv[i], "/?") == 0 ||
            s_icmp(argv[i], "--help") == 0) {
            print_usage();
            os_exit(0);
        } else if (s_cmp(argv[i], "-C") == 0 || s_cmp(argv[i], "-c") == 0) {
            emit_c_only = 1;
        } else if (s_icmp(argv[i], "-m80") == 0) {
            mode_m80 = 1;
        } else if (s_icmp(argv[i], "-mm") == 0) {
            mode_mm = 1;
        } else if (s_icmp(argv[i], "-v") == 0) {
            verbose = 1;
        } else if (s_icmp(argv[i], "-o") == 0 && i + 1 < argc) {
            s_cpy(out_file, argv[++i], sizeof(out_file));
        } else if (argv[i][0] == '-') {
            os_puts("LOLC: Unknown option: ");
            os_puts(argv[i]);
            os_putc('\n');
            os_exit(1);
        } else {
            in_file = argv[i];
        }
    }

    if (!in_file) {
        os_puts("LOLC: No input .LOL file specified\n");
        os_exit(1);
    }

    if (emit_c_only) {
        if (out_file[0] == '\0') replace_ext(in_file, ".C", out_file, sizeof(out_file));
        if (!transpile_file(in_file, out_file)) os_exit(1);
        if (verbose) {
            os_puts("LOLC: Transpiled ");
            os_puts(in_file);
            os_puts(" -> ");
            os_puts(out_file);
            os_putc('\n');
        }
        os_exit(0);
    }

    replace_ext(in_file, ".C", c_file, sizeof(c_file));
    if (out_file[0] == '\0') {
        if (mode_m80)     replace_ext(in_file, ".COM", out_file, sizeof(out_file));
        else if (mode_mm) replace_ext(in_file, ".EXE", out_file, sizeof(out_file));
        else              replace_ext(in_file, ".BIN", out_file, sizeof(out_file));
    }

    if (!transpile_file(in_file, c_file)) {
        os_exit(1);
    }
    if (verbose) {
        os_puts("LOLC: Transpiled ");
        os_puts(in_file);
        os_puts(" -> ");
        os_puts(c_file);
        os_putc('\n');
    }

    /* Chain into /BIN/CC.EXE (all MCB buffers already freed!) */
    cc_args[0] = '\0';
    if (verbose)  s_cat(cc_args, "-v ", sizeof(cc_args));
    if (mode_m80) s_cat(cc_args, "-m80 ", sizeof(cc_args));
    else if (mode_mm) s_cat(cc_args, "-mm ", sizeof(cc_args));
    s_cat(cc_args, c_file, sizeof(cc_args));
    s_cat(cc_args, " -o ", sizeof(cc_args));
    s_cat(cc_args, out_file, sizeof(cc_args));

    i = os_exec("/BIN/CC.EXE", cc_args);
    os_file_delete(c_file);
    if (i != 0) {
        os_puts("LOLC: CC.EXE failed\n");
        os_exit(1);
    }
    os_exit(0);
}
