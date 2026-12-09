/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * hobbyOS Native C Compiler (CC.EXE) - Recursive-Descent Parser & IR Emitter.
 */

#include "cc.h"

typedef struct {
    cc_type_t type;
    uint8_t   is_lval;
    uint8_t   is_far_lval; /* 1 if lvalue address on stack is 32-bit seg:off */
} cc_val_t;

typedef struct {
    uint16_t break_lbl;
    uint16_t cont_lbl;     /* 0 if switch (continue passes through to enclosing loop) */
    uint8_t  is_switch;
    int16_t  sw_vals[CC_MAX_SWITCH_CASE];
    uint16_t sw_lbls[CC_MAX_SWITCH_CASE];
    uint16_t sw_count;
    uint16_t sw_default_lbl;
} cc_ctrl_t;

static cc_ctrl_t s_ctrl[CC_MAX_LOOP_DEPTH];
static int       s_ctrl_depth = 0;
static uint8_t   s_cur_func_far = 0;

static int far_strcmp_near(const char __far *a, const char *b) {
    while (*a && *b && *a == *b) { a++; b++; }
    return (int)(uint8_t)*a - (int)(uint8_t)*b;
}

static void far_strcpy_from_near(char __far *dst, const char *src, int max_len) {
    int i = 0;
    while (i < max_len - 1 && src[i]) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

/* =========================================================================
 * Type Helpers
 * ========================================================================= */
static cc_type_t make_type(uint8_t base, uint8_t ptr, int16_t sid, uint16_t arr) {
    cc_type_t t;
    t.base        = base;
    t.ptr_depth   = ptr;
    t.is_func_ptr = 0;
    t.is_far      = 0;
    t.struct_id   = sid;
    t.array_len   = arr;
    t.array_len2  = 0;
    return t;
}

uint16_t cc_elem_size(cc_type_t t) {
    if (t.array_len > 0) {
        if (t.array_len2 > 0) {
            t.array_len  = t.array_len2;
            t.array_len2 = 0;
            return cc_type_size(t);
        }
        t.array_len = 0;
        return cc_type_size(t);
    }
    if (t.is_func_ptr) return 2;
    if (t.ptr_depth > 1) return 2;
    if (t.ptr_depth == 1) {
        t.ptr_depth = 0;
        t.is_far    = 0;
        if (t.base == TY_VOID) return 1;
        return cc_type_size(t);
    }
    return 1;
}

uint16_t cc_type_size(cc_type_t t) {
    uint16_t base_sz;
    if (t.is_func_ptr) {
        base_sz = 2;
    } else if (t.ptr_depth > 0) {
        base_sz = t.is_far ? 4 : 2;
    } else if (t.base == TY_CHAR || t.base == TY_UCHAR) {
        base_sz = 1;
    } else if (t.base == TY_INT || t.base == TY_UINT) {
        base_sz = 2;
    } else if (t.base == TY_LONG || t.base == TY_ULONG) {
        base_sz = 4;
    } else if (t.base == TY_STRUCT && t.struct_id >= 0 && t.struct_id < (int16_t)g_cc.struct_count) {
        base_sz = g_cc.structs[t.struct_id].size;
    } else {
        base_sz = 0;
    }
    if (t.array_len > 0) {
        uint16_t sz = (uint16_t)(base_sz * t.array_len);
        if (t.array_len2 > 0) sz = (uint16_t)(sz * t.array_len2);
        return sz;
    }
    return base_sz;
}

int cc_type_is_unsigned(cc_type_t t) {
    if (t.is_func_ptr || t.ptr_depth > 0 || t.array_len > 0) return 1;
    return (t.base == TY_UCHAR || t.base == TY_UINT || t.base == TY_ULONG);
}

int cc_type_is_long(cc_type_t t) {
    return (!t.is_func_ptr && t.ptr_depth == 0 && t.array_len == 0 &&
            (t.base == TY_LONG || t.base == TY_ULONG));
}

static int cc_type_is_far_ptr(cc_type_t t) {
    return (!t.is_func_ptr && t.ptr_depth > 0 && t.array_len == 0 && t.is_far);
}

static int cc_type_is_32(cc_type_t t) {
    return (cc_type_is_long(t) || cc_type_is_far_ptr(t));
}

static int cc_type_is_struct_val(cc_type_t t) {
    return (t.base == TY_STRUCT && t.ptr_depth == 0 && t.array_len == 0 && !t.is_func_ptr);
}

int cc_type_is_ptr_or_arr(cc_type_t t) {
    return (t.ptr_depth > 0 || t.array_len > 0);
}

static int is_byte_scalar(cc_type_t t) {
    return (t.ptr_depth == 0 && t.array_len == 0 &&
            (t.base == TY_CHAR || t.base == TY_UCHAR));
}

/* =========================================================================
 * IR Emission Helpers
 * ========================================================================= */
static uint16_t new_label(void) {
    return ++g_cc.next_label;
}

static void emit_ir(uint8_t op, int16_t arg, uint8_t arg2) {
    if (g_cc.ir_count >= CC_MAX_IR) {
        cc_error("Function IR buffer full (split function)");
        return;
    }
    g_cc.ir[g_cc.ir_count].op   = op;
    g_cc.ir[g_cc.ir_count].arg  = arg;
    g_cc.ir[g_cc.ir_count].arg2 = arg2;
    g_cc.ir_count++;
}

static void emit_const32(int16_t lo, int16_t hi) {
    emit_ir(IR_CONST32, lo, 0);
    emit_ir(IR_NOP, hi, 0);
}

static void insert_ir_at(uint16_t pos, uint8_t op, int16_t arg, uint8_t arg2) {
    uint16_t i;
    if (g_cc.ir_count >= CC_MAX_IR) {
        cc_error("Function IR buffer full");
        return;
    }
    for (i = g_cc.ir_count; i > pos; i--) {
        g_cc.ir[i] = g_cc.ir[i - 1u];
    }
    g_cc.ir[pos].op   = op;
    g_cc.ir[pos].arg  = arg;
    g_cc.ir[pos].arg2 = arg2;
    g_cc.ir_count++;
}

static void emit_pop(cc_type_t t) {
    if (t.base == TY_STRUCT && t.ptr_depth == 0 && t.array_len == 0 && !t.is_func_ptr) return;
    emit_ir(cc_type_is_32(t) ? IR_POP32 : IR_POP, 0, 0);
}

static void emit_jz(cc_type_t t, uint16_t lbl) {
    emit_ir(cc_type_is_32(t) ? IR_JZ32 : IR_JZ, (int16_t)lbl, 0);
}

static void emit_jnz(cc_type_t t, uint16_t lbl) {
    emit_ir(cc_type_is_32(t) ? IR_JNZ32 : IR_JNZ, (int16_t)lbl, 0);
}

static void coerce_val(cc_val_t *v, cc_type_t dst) {
    int src_32 = cc_type_is_32(v->type);
    int dst_32 = cc_type_is_32(dst);
    if (!src_32 && dst_32) {
        if (cc_type_is_far_ptr(dst) && cc_type_is_ptr_or_arr(v->type)) {
            emit_ir(IR_NEAR_TO_FAR, 0, 0);
        } else {
            emit_ir(cc_type_is_unsigned(v->type) || cc_type_is_far_ptr(dst)
                    ? IR_ZEXT16_32 : IR_SEXT16_32, 0, 0);
        }
        v->type = dst;
    } else if (src_32 && !dst_32) {
        emit_ir(IR_TRUNC32_16, 0, 0);
        v->type = dst;
    }
}

static int promote_bin32(uint16_t l_end_ir, cc_val_t *l, cc_val_t *r) {
    int ll = cc_type_is_32(l->type);
    int rl = cc_type_is_32(r->type);
    if (!ll && !rl) return 0;
    if (!ll && rl) {
        uint8_t op = (cc_type_is_far_ptr(r->type) && cc_type_is_ptr_or_arr(l->type))
                     ? IR_NEAR_TO_FAR
                     : (uint8_t)((cc_type_is_unsigned(l->type) || cc_type_is_far_ptr(r->type))
                                 ? IR_ZEXT16_32 : IR_SEXT16_32);
        insert_ir_at(l_end_ir, op, 0, 0);
    } else if (ll && !rl) {
        uint8_t op = (cc_type_is_far_ptr(l->type) && cc_type_is_ptr_or_arr(r->type))
                     ? IR_NEAR_TO_FAR
                     : (uint8_t)((cc_type_is_unsigned(r->type) || cc_type_is_far_ptr(l->type))
                                 ? IR_ZEXT16_32 : IR_SEXT16_32);
        emit_ir(op, 0, 0);
    }
    return 1;
}

static void reverse_ir_range(uint16_t lo, uint16_t hi) {
    while (lo < hi) {
        cc_ir_t tmp = g_cc.ir[lo];
        g_cc.ir[lo] = g_cc.ir[hi];
        g_cc.ir[hi] = tmp;
        lo++;
        hi--;
    }
}

static int add_string_literal(const char *s, uint16_t len) {
    uint16_t i;
    int id;
    /* Deduplicate identical string literals to save .data and string slots */
    for (i = 0; i < g_cc.str_count; i++) {
        if (g_cc.strings[i].len == len) {
            uint16_t k, off = g_cc.strings[i].off;
            int eq = 1;
            for (k = 0; k < len; k++) {
                if (g_cc.strpool[off + k] != s[k]) { eq = 0; break; }
            }
            if (eq) return (int)i;
        }
    }
    if (g_cc.str_count >= CC_MAX_STRINGS) {
        cc_error("String literal table full");
        return 0;
    }
    if ((uint16_t)(g_cc.strpool_used + len + 1u) > CC_STRPOOL_MAX ||
        (uint16_t)(g_cc.strpool_used + len + 1u) < g_cc.strpool_used) {
        cc_error("String literal pool full");
        return 0;
    }
    id = (int)g_cc.str_count++;
    g_cc.strings[id].off = g_cc.strpool_used;
    g_cc.strings[id].len = len;
    for (i = 0; i < len; i++) g_cc.strpool[g_cc.strpool_used++] = s[i];
    g_cc.strpool[g_cc.strpool_used++] = '\0';
    return id;
}

/* =========================================================================
 * Symbol, Struct & Typedef Tables
 * ========================================================================= */
int cc_find_gsym(const char *name) {
    uint16_t i;
    char c0 = name[0];
    for (i = 0; i < g_cc.gsym_count; i++) {
        if (g_cc.gsyms[i].name[0] == c0 &&
            far_strcmp_near(g_cc.gsyms[i].name, name) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static int add_gsym(const char *name, cc_type_t type, uint8_t kind) {
    int idx = cc_find_gsym(name);
    if (idx >= 0) return idx;
    if (g_cc.gsym_count >= CC_MAX_GSYMS) {
        cc_error("Global symbol table full");
        return -1;
    }
    idx = (int)g_cc.gsym_count++;
    far_strcpy_from_near(g_cc.gsyms[idx].name, name, CC_NAME_LEN);
    g_cc.gsyms[idx].type       = type;
    g_cc.gsyms[idx].kind       = kind;
    g_cc.gsyms[idx].is_static  = 0;
    g_cc.gsyms[idx].is_extern  = 0;
    g_cc.gsyms[idx].is_defined     = 0;
    g_cc.gsyms[idx].enum_val        = 0;
    g_cc.gsyms[idx].far_param_mask  = 0;
    g_cc.gsyms[idx].long_param_mask = 0;
    return idx;
}

static int find_lsym(const char *name) {
    int i;
    char c0 = name[0];
    for (i = (int)g_cc.lsym_count - 1; i >= 0; i--) {
        if (g_cc.lsyms[i].name[0] == c0 &&
            far_strcmp_near(g_cc.lsyms[i].name, name) == 0) {
            return i;
        }
    }
    return -1;
}

static int add_lsym(const char *name, cc_type_t type, int16_t bp_off) {
    int idx;
    if (g_cc.lsym_count >= CC_MAX_LSYMS) {
        cc_error("Local symbol table full");
        return -1;
    }
    idx = (int)g_cc.lsym_count++;
    far_strcpy_from_near(g_cc.lsyms[idx].name, name, CC_NAME_LEN);
    g_cc.lsyms[idx].type        = type;
    g_cc.lsyms[idx].bp_off      = bp_off;
    g_cc.lsyms[idx].static_gsym = -1;
    g_cc.lsyms[idx].scope_depth = g_cc.scope_depth;
    return idx;
}

static int find_struct(const char *name) {
    uint16_t i;
    for (i = 0; i < g_cc.struct_count; i++) {
        if (cc_strcmp(g_cc.structs[i].name, name) == 0) return (int)i;
    }
    return -1;
}

static int find_typedef(const char *name) {
    uint16_t i;
    for (i = 0; i < g_cc.typedef_count; i++) {
        if (cc_strcmp(g_cc.typedefs[i].name, name) == 0) return (int)i;
    }
    return -1;
}

static int expect(uint8_t tk, const char *what) {
    if (g_cc.tok != tk) {
        cc_error_s("Expected", what);
        return 0;
    }
    cc_lex_next();
    return 1;
}

static int is_type_start(void) {
    uint8_t t = g_cc.tok;
    if (t == TK_VOID || t == TK_CHAR || t == TK_SHORT || t == TK_INT || t == TK_LONG ||
        t == TK_UNSIGNED || t == TK_SIGNED || t == TK_STRUCT || t == TK_UNION || t == TK_ENUM ||
        t == TK_STATIC || t == TK_EXTERN || t == TK_CONST || t == TK_TYPEDEF) {
        return 1;
    }
    if (t == TK_IDENT && find_typedef(g_cc.tok_str) >= 0) return 1;
    return 0;
}

/* =========================================================================
 * Constant Integer Expression Evaluator (for enums, array sizes, case, global init)
 * ========================================================================= */
static int16_t parse_const_expr(void);

static int16_t parse_const_primary(void) {
    if (g_cc.tok == TK_NUM) {
        int16_t v = g_cc.tok_num;
        cc_lex_next();
        return v;
    }
    if (g_cc.tok == TK_IDENT) {
        int idx = cc_find_gsym(g_cc.tok_str);
        if (idx >= 0 && g_cc.gsyms[idx].kind == SYM_ENUM) {
            int16_t v = g_cc.gsyms[idx].enum_val;
            cc_lex_next();
            return v;
        }
        cc_error_s("Expected constant expression, got", g_cc.tok_str);
        cc_lex_next();
        return 0;
    }
    if (g_cc.tok == TK_LPAREN) {
        int16_t v;
        cc_lex_next();
        v = parse_const_expr();
        expect(TK_RPAREN, "')'");
        return v;
    }
    if (g_cc.tok == TK_MINUS) { cc_lex_next(); return (int16_t)(-parse_const_primary()); }
    if (g_cc.tok == TK_PLUS)  { cc_lex_next(); return parse_const_primary(); }
    if (g_cc.tok == TK_TILDE) { cc_lex_next(); return (int16_t)(~parse_const_primary()); }
    if (g_cc.tok == TK_BANG)  { cc_lex_next(); return (int16_t)(!parse_const_primary()); }
    cc_error("Invalid constant expression");
    return 0;
}

static int16_t parse_const_mul(void) {
    int16_t v = parse_const_primary();
    while (g_cc.tok == TK_STAR || g_cc.tok == TK_SLASH || g_cc.tok == TK_PERCENT) {
        uint8_t op = g_cc.tok;
        int16_t r;
        cc_lex_next();
        r = parse_const_primary();
        if (op == TK_STAR) v = (int16_t)(v * r);
        else if (r != 0)   v = (op == TK_SLASH) ? (int16_t)(v / r) : (int16_t)(v % r);
    }
    return v;
}

static int16_t parse_const_add(void) {
    int16_t v = parse_const_mul();
    while (g_cc.tok == TK_PLUS || g_cc.tok == TK_MINUS) {
        uint8_t op = g_cc.tok;
        int16_t r;
        cc_lex_next();
        r = parse_const_mul();
        v = (op == TK_PLUS) ? (int16_t)(v + r) : (int16_t)(v - r);
    }
    return v;
}

static int16_t parse_const_expr(void) {
    int16_t v = parse_const_add();
    while (g_cc.tok == TK_SHL || g_cc.tok == TK_SHR ||
           g_cc.tok == TK_AMP || g_cc.tok == TK_PIPE || g_cc.tok == TK_CARET) {
        uint8_t op = g_cc.tok;
        int16_t r;
        cc_lex_next();
        r = parse_const_add();
        if (op == TK_SHL)        v = (int16_t)(v << (uint8_t)(r & 15));
        else if (op == TK_SHR)   v = (int16_t)(v >> (uint8_t)(r & 15));
        else if (op == TK_AMP)   v = (int16_t)(v & r);
        else if (op == TK_PIPE)  v = (int16_t)(v | r);
        else                     v = (int16_t)(v ^ r);
    }
    return v;
}

/* =========================================================================
 * Type Specifier & Declarator Parsing
 * ========================================================================= */
static cc_type_t parse_base_type(uint8_t *out_static, uint8_t *out_extern, uint8_t *out_typedef);

/* Skip balanced (...) parameter list in function-pointer declarators */
static void skip_paren_list(void) {
    int depth = 0;
    if (g_cc.tok != TK_LPAREN) return;
    depth = 1;
    cc_lex_next();
    while (depth > 0 && g_cc.tok != TK_EOF) {
        if (g_cc.tok == TK_LPAREN) depth++;
        else if (g_cc.tok == TK_RPAREN) depth--;
        cc_lex_next();
    }
}

/* Parse declarator: handles *ptrs, (*fn_ptr)(...), name, and [N] / [R][C] */
static int parse_declarator(cc_type_t *t, char *out_name) {
    out_name[0] = '\0';
    while (g_cc.tok == TK_STAR || g_cc.tok == TK_FAR || g_cc.tok == TK_CONST) {
        if (g_cc.tok == TK_FAR) t->is_far = 1;
        else if (g_cc.tok == TK_STAR) t->ptr_depth++;
        cc_lex_next();
    }
    if (g_cc.tok == TK_LPAREN) {
        /* Function pointer declarator: (*name)(params) or (*name[N])(params) */
        cc_lex_next();
        if (g_cc.tok == TK_STAR) cc_lex_next();
        if (g_cc.tok != TK_IDENT) { cc_error("Expected function pointer name"); return 0; }
        cc_strcpy(out_name, g_cc.tok_str, CC_NAME_LEN);
        cc_lex_next();
        if (g_cc.tok == TK_LBRACK) {
            cc_lex_next();
            if (g_cc.tok != TK_RBRACK) t->array_len = (uint16_t)parse_const_expr();
            expect(TK_RBRACK, "']'");
        }
        expect(TK_RPAREN, "')'");
        t->is_func_ptr = 1;
        if (g_cc.tok == TK_LPAREN) skip_paren_list();
        return 1;
    }
    if (g_cc.tok != TK_IDENT) return 0;
    cc_strcpy(out_name, g_cc.tok_str, CC_NAME_LEN);
    cc_lex_next();
    return 1;
}

static int parse_struct_def(int is_union) {
    char sname[CC_NAME_LEN];
    int sid = -1;
    sname[0] = '\0';

    if (g_cc.tok == TK_IDENT) {
        cc_strcpy(sname, g_cc.tok_str, CC_NAME_LEN);
        cc_lex_next();
        sid = find_struct(sname);
    }
    if (sid < 0) {
        if (g_cc.struct_count >= CC_MAX_STRUCTS) {
            cc_error("Too many struct/union definitions");
            return 0;
        }
        sid = (int)g_cc.struct_count++;
        cc_strcpy(g_cc.structs[sid].name, sname, CC_NAME_LEN);
        g_cc.structs[sid].size        = 0;
        g_cc.structs[sid].field_start = g_cc.field_count;
        g_cc.structs[sid].field_count = 0;
        g_cc.structs[sid].defined     = 0;
    }

    if (g_cc.tok == TK_LBRACE) {
        uint16_t cur_off = 0;
        uint16_t max_sz  = 0;
        cc_lex_next();
        g_cc.structs[sid].field_start = g_cc.field_count;
        g_cc.structs[sid].field_count = 0;
        while (g_cc.tok != TK_RBRACE && g_cc.tok != TK_EOF) {
            cc_type_t base = parse_base_type(0, 0, 0);
            for (;;) {
                cc_type_t ft = base;
                char fname[CC_NAME_LEN];
                if (!parse_declarator(&ft, fname)) { cc_error("Expected struct/union member name"); break; }
                if (g_cc.tok == TK_LBRACK) {
                    cc_lex_next();
                    ft.array_len = (uint16_t)parse_const_expr();
                    expect(TK_RBRACK, "']'");
                    if (g_cc.tok == TK_LBRACK) {
                        cc_lex_next();
                        ft.array_len2 = (uint16_t)parse_const_expr();
                        expect(TK_RBRACK, "']'");
                    }
                }
                if (g_cc.field_count >= CC_MAX_FIELDS) {
                    cc_error("Too many struct/union fields");
                } else {
                    uint16_t fidx = g_cc.field_count++;
                    uint16_t fsz  = cc_type_size(ft);
                    far_strcpy_from_near(g_cc.fields[fidx].name, fname, CC_NAME_LEN);
                    g_cc.fields[fidx].type   = ft;
                    g_cc.fields[fidx].offset = is_union ? 0u : cur_off;
                    if (is_union) {
                        if (fsz > max_sz) max_sz = fsz;
                    } else {
                        cur_off = (uint16_t)(cur_off + fsz);
                    }
                    g_cc.structs[sid].field_count++;
                }
                if (g_cc.tok == TK_COMMA) { cc_lex_next(); continue; }
                break;
            }
            expect(TK_SEMI, "';'");
        }
        expect(TK_RBRACE, "'}'");
        g_cc.structs[sid].size    = is_union ? max_sz : cur_off;
        g_cc.structs[sid].defined = 1;
    }
    return sid;
}

static void parse_enum_def(void) {
    if (g_cc.tok == TK_IDENT) cc_lex_next();
    if (g_cc.tok == TK_LBRACE) {
        int16_t val = 0;
        cc_lex_next();
        while (g_cc.tok != TK_RBRACE && g_cc.tok != TK_EOF) {
            char ename[CC_NAME_LEN];
            int idx;
            if (g_cc.tok != TK_IDENT) { cc_error("Expected enum identifier"); break; }
            cc_strcpy(ename, g_cc.tok_str, CC_NAME_LEN);
            cc_lex_next();
            if (g_cc.tok == TK_ASSIGN) {
                cc_lex_next();
                val = parse_const_expr();
            }
            idx = add_gsym(ename, make_type(TY_INT, 0, -1, 0), SYM_ENUM);
            if (idx >= 0) g_cc.gsyms[idx].enum_val = val;
            val++;
            if (g_cc.tok == TK_COMMA) cc_lex_next();
        }
        expect(TK_RBRACE, "'}'");
    }
}

static cc_type_t parse_base_type(uint8_t *out_static, uint8_t *out_extern, uint8_t *out_typedef) {
    int is_unsigned = 0, is_signed = 0;
    int got_type = 0;
    cc_type_t t = make_type(TY_INT, 0, -1, 0);

    if (out_static)  *out_static = 0;
    if (out_extern)  *out_extern = 0;
    if (out_typedef) *out_typedef = 0;

    for (;;) {
        if (g_cc.tok == TK_STATIC)   { if (out_static)  *out_static = 1;  cc_lex_next(); continue; }
        if (g_cc.tok == TK_EXTERN)   { if (out_extern)  *out_extern = 1;  cc_lex_next(); continue; }
        if (g_cc.tok == TK_TYPEDEF)  { if (out_typedef) *out_typedef = 1; cc_lex_next(); continue; }
        if (g_cc.tok == TK_CONST)    { cc_lex_next(); continue; }
        if (g_cc.tok == TK_UNSIGNED) { is_unsigned = 1; cc_lex_next(); continue; }
        if (g_cc.tok == TK_SIGNED)   { is_signed = 1;   cc_lex_next(); continue; }
        if (g_cc.tok == TK_VOID)     { t = make_type(TY_VOID, 0, -1, 0); got_type = 1; cc_lex_next(); continue; }
        if (g_cc.tok == TK_CHAR)     { t = make_type(is_unsigned ? TY_UCHAR : TY_CHAR, 0, -1, 0); got_type = 1; cc_lex_next(); continue; }
        if (g_cc.tok == TK_SHORT || g_cc.tok == TK_INT) {
            if (!got_type) {
                t = make_type(is_unsigned ? TY_UINT : TY_INT, 0, -1, 0);
                got_type = 1;
            }
            cc_lex_next();
            continue;
        }
        if (g_cc.tok == TK_LONG) {
            t = make_type(is_unsigned ? TY_ULONG : TY_LONG, 0, -1, 0);
            got_type = 1;
            cc_lex_next();
            continue;
        }
        if (g_cc.tok == TK_STRUCT || g_cc.tok == TK_UNION) {
            int is_u = (g_cc.tok == TK_UNION);
            int sid;
            cc_lex_next();
            sid = parse_struct_def(is_u);
            t = make_type(TY_STRUCT, 0, (int16_t)sid, 0);
            got_type = 1;
            break;
        }
        if (g_cc.tok == TK_ENUM) {
            cc_lex_next();
            parse_enum_def();
            t = make_type(TY_INT, 0, -1, 0);
            got_type = 1;
            break;
        }
        if (!got_type && g_cc.tok == TK_IDENT) {
            int tid = find_typedef(g_cc.tok_str);
            if (tid >= 0) {
                t = g_cc.typedefs[tid].type;
                got_type = 1;
                cc_lex_next();
                continue;
            }
        }
        break;
    }

    if (!got_type && (is_unsigned || is_signed)) {
        t = make_type(is_unsigned ? TY_UINT : TY_INT, 0, -1, 0);
    } else if (is_unsigned && t.ptr_depth == 0) {
        if (t.base == TY_CHAR) t.base = TY_UCHAR;
        else if (t.base == TY_INT) t.base = TY_UINT;
        else if (t.base == TY_LONG) t.base = TY_ULONG;
    }
    return t;
}

/* =========================================================================
 * Expression Parser & IR Emitter
 * ========================================================================= */
static cc_val_t parse_expr(void);
static cc_val_t parse_assign(void);
static cc_val_t parse_unary(void);

static void val_to_rval(cc_val_t *v) {
    if (!v->is_lval) return;
    if (cc_type_is_struct_val(v->type)) return;
    if (v->type.array_len > 0) {
        /* Array decays to pointer to first element (address already on stack) */
        v->type.array_len = 0;
        v->type.ptr_depth++;
        if (v->is_far_lval) v->type.is_far = 1;
        v->is_lval     = 0;
        v->is_far_lval = 0;
        return;
    }
    if (v->is_far_lval) {
        if (v->type.ptr_depth == 0 && v->type.base == TY_CHAR)       emit_ir(IR_FLOAD8, 0, 0);
        else if (v->type.ptr_depth == 0 && v->type.base == TY_UCHAR) emit_ir(IR_FLOADU8, 0, 0);
        else if (cc_type_is_32(v->type))                             emit_ir(IR_FLOAD32, 0, 0);
        else                                                         emit_ir(IR_FLOAD16, 0, 0);
    } else {
        if (v->type.ptr_depth == 0 && v->type.base == TY_CHAR)       emit_ir(IR_LOAD8, 0, 0);
        else if (v->type.ptr_depth == 0 && v->type.base == TY_UCHAR) emit_ir(IR_LOADU8, 0, 0);
        else if (cc_type_is_32(v->type))                             emit_ir(IR_LOAD32, 0, 0);
        else                                                         emit_ir(IR_LOAD16, 0, 0);
    }
    v->is_lval     = 0;
    v->is_far_lval = 0;
}

static void emit_store_lval(cc_type_t t, uint8_t is_far_lval) {
    if (is_far_lval) {
        if (is_byte_scalar(t))       emit_ir(IR_FSTORE8, 0, 0);
        else if (cc_type_is_32(t))   emit_ir(IR_FSTORE32, 0, 0);
        else                         emit_ir(IR_FSTORE16, 0, 0);
    } else {
        if (is_byte_scalar(t))       emit_ir(IR_STORE8, 0, 0);
        else if (cc_type_is_32(t))   emit_ir(IR_STORE32, 0, 0);
        else                         emit_ir(IR_STORE16, 0, 0);
    }
}

static void emit_store(cc_type_t t) {
    emit_store_lval(t, 0);
}

static void emit_load_lval(cc_type_t t, uint8_t is_far_lval) {
    if (is_far_lval) {
        if (t.ptr_depth == 0 && t.array_len == 0 && t.base == TY_CHAR)       emit_ir(IR_FLOAD8, 0, 0);
        else if (t.ptr_depth == 0 && t.array_len == 0 && t.base == TY_UCHAR) emit_ir(IR_FLOADU8, 0, 0);
        else if (cc_type_is_32(t))                                           emit_ir(IR_FLOAD32, 0, 0);
        else                                                                 emit_ir(IR_FLOAD16, 0, 0);
    } else {
        if (t.ptr_depth == 0 && t.array_len == 0 && t.base == TY_CHAR)       emit_ir(IR_LOAD8, 0, 0);
        else if (t.ptr_depth == 0 && t.array_len == 0 && t.base == TY_UCHAR) emit_ir(IR_LOADU8, 0, 0);
        else if (cc_type_is_32(t))                                           emit_ir(IR_LOAD32, 0, 0);
        else                                                                 emit_ir(IR_LOAD16, 0, 0);
    }
}

static void emit_load(cc_type_t t) {
    emit_load_lval(t, 0);
}

static cc_val_t parse_primary(void) {
    cc_val_t v;
    v.type        = make_type(TY_INT, 0, -1, 0);
    v.is_lval     = 0;
    v.is_far_lval = 0;

    if (g_cc.tok == TK_NUM) {
        if (g_cc.tok_long) {
            emit_const32(g_cc.tok_num, g_cc.tok_num_hi);
            v.type = make_type(g_cc.tok_unsigned ? TY_ULONG : TY_LONG, 0, -1, 0);
        } else {
            emit_ir(IR_CONST, g_cc.tok_num, 0);
            v.type = make_type(g_cc.tok_unsigned ? TY_UINT : TY_INT, 0, -1, 0);
        }
        cc_lex_next();
        return v;
    }

    if (g_cc.tok == TK_STR) {
        int sid = add_string_literal(g_cc.tok_str, g_cc.tok_str_len);
        emit_ir(IR_ADDR_STR, (int16_t)sid, 0);
        v.type = make_type(TY_CHAR, 1, -1, 0);
        cc_lex_next();
        return v;
    }

    if (g_cc.tok == TK_LPAREN) {
        cc_lex_next();
        v = parse_expr();
        expect(TK_RPAREN, "')'");
        return v;
    }

    if (g_cc.tok == TK_IDENT) {
        char name[CC_NAME_LEN];
        int idx;
        cc_strcpy(name, g_cc.tok_str, CC_NAME_LEN);
        cc_lex_next();

        /* Direct function call? (Only if NOT a local/global function-pointer variable) */
        if (g_cc.tok == TK_LPAREN) {
            int lidx = find_lsym(name);
            int gidx = (lidx < 0) ? cc_find_gsym(name) : -1;
            int is_fp_var = (lidx >= 0 && g_cc.lsyms[lidx].type.is_func_ptr) ||
                            (gidx >= 0 && g_cc.gsyms[gidx].kind == SYM_VAR && g_cc.gsyms[gidx].type.is_func_ptr);
            if (!is_fp_var) {
                uint16_t arg_start[12], arg_end[12];
                uint8_t nargs = 0, arg_words = 0;
                if (gidx < 0) {
                    gidx = add_gsym(name, make_type(TY_INT, 0, -1, 0), SYM_FUNC);
                    if (gidx >= 0) g_cc.gsyms[gidx].is_extern = 1;
                }
                cc_lex_next(); /* consume '(' */
                while (g_cc.tok != TK_RPAREN && g_cc.tok != TK_EOF) {
                    cc_val_t av;
                    if (nargs >= 12) { cc_error("Too many function arguments (max 12)"); break; }
                    arg_start[nargs] = g_cc.ir_count;
                    av = parse_assign();
                    if (cc_type_is_struct_val(av.type)) {
                        uint16_t ssz = cc_type_size(av.type);
                        emit_ir(IR_PUSH_STRUCT, (int16_t)ssz, av.is_far_lval);
                        arg_end[nargs] = g_cc.ir_count;
                        arg_words = (uint8_t)(arg_words + (uint8_t)((ssz + 1u) >> 1));
                    } else {
                        val_to_rval(&av);
                        if (gidx >= 0 && nargs < 16 &&
                            (g_cc.gsyms[gidx].far_param_mask & (uint16_t)(1u << nargs)) &&
                            !cc_type_is_32(av.type)) {
                            if (cc_type_is_ptr_or_arr(av.type)) {
                                emit_ir(IR_NEAR_TO_FAR, 0, 0);
                            } else {
                                emit_ir(IR_ZEXT16_32, 0, 0);
                            }
                            av.type.is_far = 1;
                            if (av.type.ptr_depth == 0) av.type.ptr_depth = 1;
                        } else if (gidx >= 0 && nargs < 16 &&
                                   (g_cc.gsyms[gidx].long_param_mask & (uint16_t)(1u << nargs)) &&
                                   !cc_type_is_32(av.type)) {
                            emit_ir(cc_type_is_unsigned(av.type) ? IR_ZEXT16_32 : IR_SEXT16_32, 0, 0);
                            av.type = make_type(cc_type_is_unsigned(av.type) ? TY_ULONG : TY_LONG, 0, -1, 0);
                        }
                        arg_end[nargs] = g_cc.ir_count;
                        arg_words = (uint8_t)(arg_words + (cc_type_is_32(av.type) ? 2u : 1u));
                    }
                    nargs++;
                    if (g_cc.tok == TK_COMMA) cc_lex_next();
                    else break;
                }
                expect(TK_RPAREN, "')'");

                if (nargs >= 2) {
                    uint8_t k;
                    for (k = 0; k < nargs; k++) {
                        if (arg_end[k] > arg_start[k]) {
                            reverse_ir_range(arg_start[k], (uint16_t)(arg_end[k] - 1u));
                        }
                    }
                    if (arg_end[nargs - 1] > arg_start[0]) {
                        reverse_ir_range(arg_start[0], (uint16_t)(arg_end[nargs - 1] - 1u));
                    }
                }

                v.type = (gidx >= 0) ? g_cc.gsyms[gidx].type : make_type(TY_INT, 0, -1, 0);
                if (cc_type_is_struct_val(v.type)) {
                    uint16_t rsz = (uint16_t)((cc_type_size(v.type) + 1u) & 0xFFFEu);
                    int16_t tmp_off;
                    if (rsz < 2) rsz = 2;
                    g_cc.local_bytes = (uint16_t)(g_cc.local_bytes + rsz);
                    tmp_off = (int16_t)(-(int16_t)g_cc.local_bytes);
                    emit_ir(IR_ADDR_LOCAL, tmp_off, 0);
                    arg_words = (uint8_t)(arg_words + 1u);
                    emit_ir(IR_CALL, (int16_t)gidx, arg_words);
                    v.is_lval = 1;
                    v.is_far_lval = 0;
                } else {
                    emit_ir(cc_type_is_32(v.type) ? IR_CALL32 : IR_CALL, (int16_t)gidx, arg_words);
                    v.is_lval = 0;
                    v.is_far_lval = 0;
                }
                return v;
            }
        }

        /* Local variable / parameter (or static local) */
        idx = find_lsym(name);
        if (idx >= 0) {
            if (g_cc.lsyms[idx].static_gsym >= 0) {
                emit_ir(IR_ADDR_GLOBAL, g_cc.lsyms[idx].static_gsym, 0);
            } else {
                emit_ir(IR_ADDR_LOCAL, g_cc.lsyms[idx].bp_off, 0);
            }
            v.type    = g_cc.lsyms[idx].type;
            v.is_lval = 1;
            return v;
        }

        /* Global variable, function address, or enum constant */
        idx = cc_find_gsym(name);
        if (idx >= 0) {
            if (g_cc.gsyms[idx].kind == SYM_ENUM) {
                emit_ir(IR_CONST, g_cc.gsyms[idx].enum_val, 0);
                v.type    = make_type(TY_INT, 0, -1, 0);
                v.is_lval = 0;
                return v;
            }
            emit_ir(IR_ADDR_GLOBAL, (int16_t)idx, 0);
            v.type = g_cc.gsyms[idx].type;
            if (g_cc.gsyms[idx].kind == SYM_FUNC) {
                v.type.is_func_ptr = 1;
                v.is_lval = 0;
            } else {
                v.is_lval = 1;
            }
            return v;
        }

        cc_error_s("Undeclared identifier", name);
        emit_ir(IR_CONST, 0, 0);
        return v;
    }

    cc_error("Expected expression");
    emit_ir(IR_CONST, 0, 0);
    return v;
}

/* Emit indirect function call through a function-pointer expression in IR[v_start..v_end) */
static cc_val_t parse_indirect_call(uint16_t v_start, cc_val_t v) {
    uint16_t v_end, args_start, args_end;
    uint16_t arg_start[12], arg_end[12];
    uint8_t nargs = 0, arg_words = 0;

    val_to_rval(&v);
    v_end = g_cc.ir_count;
    args_start = v_end;

    cc_lex_next(); /* consume '(' */
    while (g_cc.tok != TK_RPAREN && g_cc.tok != TK_EOF) {
        cc_val_t av;
        if (nargs >= 12) { cc_error("Too many function arguments (max 12)"); break; }
        arg_start[nargs] = g_cc.ir_count;
        av = parse_assign();
        val_to_rval(&av);
        arg_end[nargs] = g_cc.ir_count;
        arg_words = (uint8_t)(arg_words + (cc_type_is_32(av.type) ? 2u : 1u));
        nargs++;
        if (g_cc.tok == TK_COMMA) cc_lex_next();
        else break;
    }
    expect(TK_RPAREN, "')'");
    args_end = g_cc.ir_count;

    /* Reorder argument slices right-to-left */
    if (nargs >= 2) {
        uint8_t k;
        for (k = 0; k < nargs; k++) {
            if (arg_end[k] > arg_start[k]) {
                reverse_ir_range(arg_start[k], (uint16_t)(arg_end[k] - 1u));
            }
        }
        if (args_end > args_start) {
            reverse_ir_range(args_start, (uint16_t)(args_end - 1u));
        }
    }

    /* Rotate callee IR [v_start..v_end) to AFTER args so callee addr is on top of stack */
    if (v_end > v_start && args_end > args_start) {
        reverse_ir_range(v_start, (uint16_t)(v_end - 1u));
        reverse_ir_range(args_start, (uint16_t)(args_end - 1u));
        reverse_ir_range(v_start, (uint16_t)(args_end - 1u));
    }

    v.type.is_func_ptr = 0;
    emit_ir(cc_type_is_32(v.type) ? IR_CALL_IND32 : IR_CALL_IND, 0, arg_words);
    v.is_lval     = 0;
    v.is_far_lval = 0;
    return v;
}

static cc_val_t parse_postfix(void) {
    uint16_t v_start = g_cc.ir_count;
    cc_val_t v = parse_primary();
    for (;;) {
        if (g_cc.tok == TK_LPAREN && v.type.is_func_ptr) {
            v = parse_indirect_call(v_start, v);
            continue;
        }
        if (g_cc.tok == TK_LBRACK) {
            cc_val_t idx;
            uint16_t esz;
            if (v.type.array_len > 0) {
                /* 1D or 2D array subscript: base address is already on stack;
                 * preserve element's is_far qualifier (e.g. array of __far pointers). */
                esz = cc_elem_size(v.type);
                cc_lex_next();
                idx = parse_expr();
                val_to_rval(&idx);
                if (cc_type_is_32(idx.type)) emit_ir(IR_TRUNC32_16, 0, 0);
                expect(TK_RBRACK, "']'");
                if (esz > 1) {
                    emit_ir(IR_CONST, (int16_t)esz, 0);
                    emit_ir(IR_MUL, 0, 0);
                }
                emit_ir(v.is_far_lval ? IR_FADD_OFF : IR_ADD, 0, 0);
                if (v.type.array_len2 > 0) {
                    v.type.array_len  = v.type.array_len2;
                    v.type.array_len2 = 0;
                } else {
                    v.type.array_len = 0;
                }
                v.is_lval = 1;
                continue;
            }
            val_to_rval(&v);
            if (!cc_type_is_ptr_or_arr(v.type)) cc_error("Subscript requires pointer or array");
            esz = cc_elem_size(v.type);
            cc_lex_next();
            idx = parse_expr();
            val_to_rval(&idx);
            if (cc_type_is_32(idx.type)) emit_ir(IR_TRUNC32_16, 0, 0);
            expect(TK_RBRACK, "']'");
            if (esz > 1) {
                emit_ir(IR_CONST, (int16_t)esz, 0);
                emit_ir(IR_MUL, 0, 0);
            }
            if (cc_type_is_far_ptr(v.type)) {
                emit_ir(IR_FADD_OFF, 0, 0);
                v.type.ptr_depth--;
                v.type.is_far = 0;
                v.is_lval     = 1;
                v.is_far_lval = 1;
            } else {
                emit_ir(IR_ADD, 0, 0);
                if (v.type.ptr_depth > 0) v.type.ptr_depth--;
                v.is_lval     = 1;
                v.is_far_lval = 0;
            }
            continue;
        }
        if (g_cc.tok == TK_DOT || g_cc.tok == TK_ARROW) {
            int is_arrow = (g_cc.tok == TK_ARROW);
            char fname[CC_NAME_LEN];
            int16_t sid;
            uint16_t i, fstart, fcnt;
            int found = 0;
            uint8_t base_far = 0;

            if (is_arrow) {
                val_to_rval(&v);
                if (v.type.base != TY_STRUCT || v.type.ptr_depth != 1) {
                    cc_error("'->' requires pointer to struct");
                }
                base_far = v.type.is_far;
            } else {
                if (!v.is_lval || v.type.base != TY_STRUCT || v.type.ptr_depth != 0) {
                    cc_error("'.' requires struct lvalue");
                }
                base_far = v.is_far_lval;
            }
            sid = v.type.struct_id;
            cc_lex_next();
            if (g_cc.tok != TK_IDENT) { cc_error("Expected struct member name"); break; }
            cc_strcpy(fname, g_cc.tok_str, CC_NAME_LEN);
            cc_lex_next();

            if (sid >= 0 && sid < (int16_t)g_cc.struct_count) {
                fstart = g_cc.structs[sid].field_start;
                fcnt   = g_cc.structs[sid].field_count;
                for (i = 0; i < fcnt; i++) {
                    if (far_strcmp_near(g_cc.fields[fstart + i].name, fname) == 0) {
                        uint16_t foff = g_cc.fields[fstart + i].offset;
                        if (foff > 0) {
                            emit_ir(IR_CONST, (int16_t)foff, 0);
                            emit_ir(base_far ? IR_FADD_OFF : IR_ADD, 0, 0);
                        }
                        v.type        = g_cc.fields[fstart + i].type;
                        v.is_lval     = 1;
                        v.is_far_lval = base_far;
                        found = 1;
                        break;
                    }
                }
            }
            if (!found) cc_error_s("Unknown struct member", fname);
            continue;
        }
        if (g_cc.tok == TK_INC || g_cc.tok == TK_DEC) {
            int is_inc = (g_cc.tok == TK_INC);
            if (!v.is_lval) cc_error("Postfix ++/-- requires lvalue");
            cc_lex_next();
            if (cc_type_is_far_ptr(v.type)) {
                uint16_t step = cc_elem_size(v.type);
                emit_ir(v.is_far_lval ? IR_DUP32 : IR_DUP, 0, 0);
                emit_load_lval(v.type, v.is_far_lval);
                emit_ir(IR_CONST, (int16_t)step, 0);
                emit_ir(is_inc ? IR_FADD_OFF : IR_FSUB_OFF, 0, 0);
                emit_store_lval(v.type, v.is_far_lval);
                emit_ir(IR_CONST, (int16_t)step, 0);
                emit_ir(is_inc ? IR_FSUB_OFF : IR_FADD_OFF, 0, 0);
            } else if (cc_type_is_long(v.type)) {
                emit_ir(v.is_far_lval ? IR_DUP32 : IR_DUP, 0, 0);
                emit_load_lval(v.type, v.is_far_lval);
                emit_const32(1, 0);
                emit_ir(is_inc ? IR_ADD32 : IR_SUB32, 0, 0);
                emit_store_lval(v.type, v.is_far_lval);
                emit_const32(1, 0);
                emit_ir(is_inc ? IR_SUB32 : IR_ADD32, 0, 0);
            } else if (v.is_far_lval) {
                uint16_t step = (v.type.ptr_depth > 0) ? cc_elem_size(v.type) : 1u;
                emit_ir(IR_DUP32, 0, 0);
                emit_load_lval(v.type, 1);
                emit_ir(IR_CONST, (int16_t)step, 0);
                emit_ir(is_inc ? IR_ADD : IR_SUB, 0, 0);
                emit_store_lval(v.type, 1);
                emit_ir(IR_CONST, (int16_t)step, 0);
                emit_ir(is_inc ? IR_SUB : IR_ADD, 0, 0);
            } else {
                uint8_t op = is_inc ? IR_ADD : IR_SUB;
                uint16_t step = (v.type.ptr_depth > 0) ? cc_elem_size(v.type) : 1u;
                emit_ir(IR_DUP, 0, 0);
                emit_load(v.type);
                emit_ir(IR_SWAP, 0, 0);
                emit_ir(IR_DUP, 0, 0);
                emit_load(v.type);
                emit_ir(IR_CONST, (int16_t)step, 0);
                emit_ir(op, 0, 0);
                emit_store(v.type);
                emit_ir(IR_POP, 0, 0);
            }
            v.is_lval     = 0;
            v.is_far_lval = 0;
            continue;
        }
        break;
    }
    return v;
}

static cc_val_t parse_unary(void) {
    cc_val_t v;
    if (g_cc.tok == TK_PLUS) {
        cc_lex_next();
        v = parse_unary();
        val_to_rval(&v);
        return v;
    }
    if (g_cc.tok == TK_MINUS) {
        cc_lex_next();
        v = parse_unary();
        val_to_rval(&v);
        emit_ir(cc_type_is_long(v.type) ? IR_NEG32 : IR_NEG, 0, 0);
        return v;
    }
    if (g_cc.tok == TK_TILDE) {
        cc_lex_next();
        v = parse_unary();
        val_to_rval(&v);
        emit_ir(cc_type_is_long(v.type) ? IR_NOT32 : IR_NOT, 0, 0);
        return v;
    }
    if (g_cc.tok == TK_BANG) {
        cc_lex_next();
        v = parse_unary();
        val_to_rval(&v);
        emit_ir(cc_type_is_32(v.type) ? IR_LNOT32 : IR_LNOT, 0, 0);
        v.type = make_type(TY_INT, 0, -1, 0);
        return v;
    }
    if (g_cc.tok == TK_STAR) {
        cc_lex_next();
        v = parse_unary();
        val_to_rval(&v);
        if (v.type.is_func_ptr) {
            /* Dereferencing a function pointer (*fn) yields the same function pointer */
            v.is_lval = 0;
            v.is_far_lval = 0;
            return v;
        }
        if (v.type.ptr_depth == 0) cc_error("Cannot dereference non-pointer");
        else {
            v.is_far_lval = v.type.is_far;
            v.type.ptr_depth--;
            v.type.is_far = 0;
        }
        v.is_lval = 1;
        return v;
    }
    if (g_cc.tok == TK_AMP) {
        cc_lex_next();
        v = parse_unary();
        if (!v.is_lval) cc_error("Unary '&' requires lvalue");
        v.type.array_len = 0;
        v.type.ptr_depth++;
        v.type.is_far = v.is_far_lval;
        v.is_lval     = 0;
        v.is_far_lval = 0;
        return v;
    }
    if (g_cc.tok == TK_INC || g_cc.tok == TK_DEC) {
        int is_inc = (g_cc.tok == TK_INC);
        cc_lex_next();
        v = parse_unary();
        if (!v.is_lval) cc_error("Prefix ++/-- requires lvalue");
        if (cc_type_is_far_ptr(v.type)) {
            uint16_t step = cc_elem_size(v.type);
            emit_ir(v.is_far_lval ? IR_DUP32 : IR_DUP, 0, 0);
            emit_load_lval(v.type, v.is_far_lval);
            emit_ir(IR_CONST, (int16_t)step, 0);
            emit_ir(is_inc ? IR_FADD_OFF : IR_FSUB_OFF, 0, 0);
            emit_store_lval(v.type, v.is_far_lval);
        } else if (cc_type_is_long(v.type)) {
            emit_ir(v.is_far_lval ? IR_DUP32 : IR_DUP, 0, 0);
            emit_load_lval(v.type, v.is_far_lval);
            emit_const32(1, 0);
            emit_ir(is_inc ? IR_ADD32 : IR_SUB32, 0, 0);
            emit_store_lval(v.type, v.is_far_lval);
        } else {
            uint16_t step = (v.type.ptr_depth > 0) ? cc_elem_size(v.type) : 1u;
            emit_ir(v.is_far_lval ? IR_DUP32 : IR_DUP, 0, 0);
            emit_load_lval(v.type, v.is_far_lval);
            emit_ir(IR_CONST, (int16_t)step, 0);
            emit_ir(is_inc ? IR_ADD : IR_SUB, 0, 0);
            emit_store_lval(v.type, v.is_far_lval);
        }
        v.is_lval     = 0;
        v.is_far_lval = 0;
        return v;
    }
    if (g_cc.tok == TK_SIZEOF) {
        uint16_t sz = 2;
        cc_lex_next();
        if (g_cc.tok == TK_LPAREN) {
            cc_lex_next();
            if (is_type_start()) {
                cc_type_t t = parse_base_type(0, 0, 0);
                while (g_cc.tok == TK_STAR || g_cc.tok == TK_FAR || g_cc.tok == TK_CONST) {
                    if (g_cc.tok == TK_FAR) t.is_far = 1;
                    else if (g_cc.tok == TK_STAR) t.ptr_depth++;
                    cc_lex_next();
                }
                sz = cc_type_size(t);
            } else {
                uint16_t save_ir = g_cc.ir_count;
                cc_val_t ev = parse_expr();
                g_cc.ir_count = save_ir; /* discard side-effect-free IR */
                sz = cc_type_size(ev.type);
            }
            expect(TK_RPAREN, "')'");
        } else {
            uint16_t save_ir = g_cc.ir_count;
            cc_val_t ev = parse_unary();
            g_cc.ir_count = save_ir;
            sz = cc_type_size(ev.type);
        }
        emit_ir(IR_CONST, (int16_t)sz, 0);
        v.type        = make_type(TY_UINT, 0, -1, 0);
        v.is_lval     = 0;
        v.is_far_lval = 0;
        return v;
    }
    /* Explicit cast: (type)unary */
    if (g_cc.tok == TK_LPAREN) {
        /* Peek: if next token starts a type, it's a cast; else parenthesized expr */
        cc_lex_next();
        if (is_type_start()) {
            cc_type_t ct = parse_base_type(0, 0, 0);
            while (g_cc.tok == TK_STAR || g_cc.tok == TK_FAR || g_cc.tok == TK_CONST) {
                if (g_cc.tok == TK_FAR) ct.is_far = 1;
                else if (g_cc.tok == TK_STAR) ct.ptr_depth++;
                cc_lex_next();
            }
            expect(TK_RPAREN, "')'");
            v = parse_unary();
            val_to_rval(&v);
            coerce_val(&v, ct);
            if (ct.ptr_depth == 0 && ct.base == TY_CHAR)  emit_ir(IR_SEXT8, 0, 0);
            if (ct.ptr_depth == 0 && ct.base == TY_UCHAR) emit_ir(IR_ZEXT8, 0, 0);
            v.type = ct;
            return v;
        }
        /* Not a type: normal parenthesized expression (plus postfix!) */
        {
            uint16_t p_start = g_cc.ir_count;
            v = parse_expr();
            expect(TK_RPAREN, "')'");
            if (g_cc.tok == TK_LPAREN && v.type.is_func_ptr) {
                v = parse_indirect_call(p_start, v);
                return v;
            }
        }
        /* Allow postfix ops like (p)->x, (a+1)[0], or (*pp)++ */
        if (g_cc.tok == TK_LBRACK || g_cc.tok == TK_DOT || g_cc.tok == TK_ARROW) {
            /* Handle common postfix directly */
            while (g_cc.tok == TK_ARROW || g_cc.tok == TK_LBRACK) {
                if (g_cc.tok == TK_LBRACK) {
                    cc_val_t idx;
                    uint16_t esz;
                    val_to_rval(&v);
                    esz = cc_elem_size(v.type);
                    cc_lex_next();
                    idx = parse_expr();
                    val_to_rval(&idx);
                    expect(TK_RBRACK, "']'");
                    if (esz > 1) { emit_ir(IR_CONST, (int16_t)esz, 0); emit_ir(IR_MUL, 0, 0); }
                    if (cc_type_is_far_ptr(v.type)) {
                        emit_ir(IR_FADD_OFF, 0, 0);
                        v.type.ptr_depth--;
                        v.type.is_far = 0;
                        v.is_far_lval = 1;
                    } else {
                        emit_ir(IR_ADD, 0, 0);
                        if (v.type.ptr_depth > 0) v.type.ptr_depth--;
                        v.is_far_lval = 0;
                    }
                    v.is_lval = 1;
                } else {
                    char fname[CC_NAME_LEN];
                    int16_t sid;
                    uint16_t i, fstart, fcnt;
                    uint8_t base_far;
                    val_to_rval(&v);
                    base_far = v.type.is_far;
                    sid = v.type.struct_id;
                    cc_lex_next();
                    cc_strcpy(fname, g_cc.tok_str, CC_NAME_LEN);
                    cc_lex_next();
                    if (sid >= 0 && sid < (int16_t)g_cc.struct_count) {
                        fstart = g_cc.structs[sid].field_start;
                        fcnt   = g_cc.structs[sid].field_count;
                        for (i = 0; i < fcnt; i++) {
                            if (far_strcmp_near(g_cc.fields[fstart + i].name, fname) == 0) {
                                if (g_cc.fields[fstart + i].offset > 0) {
                                    emit_ir(IR_CONST, (int16_t)g_cc.fields[fstart + i].offset, 0);
                                    emit_ir(base_far ? IR_FADD_OFF : IR_ADD, 0, 0);
                                }
                                v.type        = g_cc.fields[fstart + i].type;
                                v.is_lval     = 1;
                                v.is_far_lval = base_far;
                                break;
                            }
                        }
                    }
                }
            }
        }
        if (g_cc.tok == TK_INC || g_cc.tok == TK_DEC) {
            int is_inc = (g_cc.tok == TK_INC);
            if (!v.is_lval) cc_error("Postfix ++/-- requires lvalue");
            cc_lex_next();
            if (cc_type_is_far_ptr(v.type)) {
                uint16_t step = cc_elem_size(v.type);
                emit_ir(v.is_far_lval ? IR_DUP32 : IR_DUP, 0, 0);
                emit_load_lval(v.type, v.is_far_lval);
                emit_ir(IR_CONST, (int16_t)step, 0);
                emit_ir(is_inc ? IR_FADD_OFF : IR_FSUB_OFF, 0, 0);
                emit_store_lval(v.type, v.is_far_lval);
                emit_ir(IR_CONST, (int16_t)step, 0);
                emit_ir(is_inc ? IR_FSUB_OFF : IR_FADD_OFF, 0, 0);
            } else if (cc_type_is_long(v.type)) {
                emit_ir(v.is_far_lval ? IR_DUP32 : IR_DUP, 0, 0);
                emit_load_lval(v.type, v.is_far_lval);
                emit_const32(1, 0);
                emit_ir(is_inc ? IR_ADD32 : IR_SUB32, 0, 0);
                emit_store_lval(v.type, v.is_far_lval);
                emit_const32(1, 0);
                emit_ir(is_inc ? IR_SUB32 : IR_ADD32, 0, 0);
            } else if (v.is_far_lval) {
                uint16_t step = (v.type.ptr_depth > 0) ? cc_elem_size(v.type) : 1u;
                emit_ir(IR_DUP32, 0, 0);
                emit_load_lval(v.type, 1);
                emit_ir(IR_CONST, (int16_t)step, 0);
                emit_ir(is_inc ? IR_ADD : IR_SUB, 0, 0);
                emit_store_lval(v.type, 1);
                emit_ir(IR_CONST, (int16_t)step, 0);
                emit_ir(is_inc ? IR_SUB : IR_ADD, 0, 0);
            } else {
                uint8_t op = is_inc ? IR_ADD : IR_SUB;
                uint16_t step = (v.type.ptr_depth > 0) ? cc_elem_size(v.type) : 1u;
                emit_ir(IR_DUP, 0, 0);
                emit_load(v.type);
                emit_ir(IR_SWAP, 0, 0);
                emit_ir(IR_DUP, 0, 0);
                emit_load(v.type);
                emit_ir(IR_CONST, (int16_t)step, 0);
                emit_ir(op, 0, 0);
                emit_store(v.type);
                emit_ir(IR_POP, 0, 0);
            }
            v.is_lval     = 0;
            v.is_far_lval = 0;
        }
        return v;
    }
    return parse_postfix();
}

static cc_val_t parse_mul(void) {
    cc_val_t l = parse_unary();
    while (g_cc.tok == TK_STAR || g_cc.tok == TK_SLASH || g_cc.tok == TK_PERCENT) {
        uint8_t op = g_cc.tok;
        uint16_t l_end;
        cc_val_t r;
        int uns, is32;
        val_to_rval(&l);
        l_end = g_cc.ir_count;
        cc_lex_next();
        r = parse_unary();
        val_to_rval(&r);
        uns  = (cc_type_is_unsigned(l.type) || cc_type_is_unsigned(r.type));
        is32 = promote_bin32(l_end, &l, &r);
        if (is32) {
            if (op == TK_STAR)       emit_ir(IR_MUL32, 0, 0);
            else if (op == TK_SLASH) emit_ir(uns ? IR_UDIV32 : IR_DIV32, 0, 0);
            else                     emit_ir(uns ? IR_UMOD32 : IR_MOD32, 0, 0);
            l.type = make_type(uns ? TY_ULONG : TY_LONG, 0, -1, 0);
        } else {
            if (op == TK_STAR)       emit_ir(IR_MUL, 0, 0);
            else if (op == TK_SLASH) emit_ir(uns ? IR_UDIV : IR_DIV, 0, 0);
            else                     emit_ir(uns ? IR_UMOD : IR_MOD, 0, 0);
            l.type = make_type(uns ? TY_UINT : TY_INT, 0, -1, 0);
        }
    }
    return l;
}

static cc_val_t parse_add(void) {
    cc_val_t l = parse_mul();
    while (g_cc.tok == TK_PLUS || g_cc.tok == TK_MINUS) {
        uint8_t op = g_cc.tok;
        uint16_t l_end;
        cc_val_t r;
        int lp, rp;
        val_to_rval(&l);
        l_end = g_cc.ir_count;
        cc_lex_next();
        r = parse_mul();
        val_to_rval(&r);
        lp = (l.type.ptr_depth > 0);
        rp = (r.type.ptr_depth > 0);

        if (op == TK_PLUS && lp && !rp) {
            uint16_t esz = cc_elem_size(l.type);
            if (cc_type_is_32(r.type)) emit_ir(IR_TRUNC32_16, 0, 0);
            if (esz > 1) { emit_ir(IR_CONST, (int16_t)esz, 0); emit_ir(IR_MUL, 0, 0); }
            emit_ir(cc_type_is_far_ptr(l.type) ? IR_FADD_OFF : IR_ADD, 0, 0);
        } else if (op == TK_PLUS && !lp && rp) {
            uint16_t esz = cc_elem_size(r.type);
            if (cc_type_is_32(l.type)) insert_ir_at(l_end, IR_TRUNC32_16, 0, 0);
            if (esz > 1) {
                emit_ir(IR_SWAP, 0, 0);
                emit_ir(IR_CONST, (int16_t)esz, 0);
                emit_ir(IR_MUL, 0, 0);
                emit_ir(IR_SWAP, 0, 0);
            }
            emit_ir(cc_type_is_far_ptr(r.type) ? IR_FADD_OFF : IR_ADD, 0, 0);
            l.type = r.type;
        } else if (op == TK_MINUS && lp && !rp) {
            uint16_t esz = cc_elem_size(l.type);
            if (cc_type_is_32(r.type)) emit_ir(IR_TRUNC32_16, 0, 0);
            if (esz > 1) { emit_ir(IR_CONST, (int16_t)esz, 0); emit_ir(IR_MUL, 0, 0); }
            emit_ir(cc_type_is_far_ptr(l.type) ? IR_FSUB_OFF : IR_SUB, 0, 0);
        } else if (op == TK_MINUS && lp && rp) {
            uint16_t esz = cc_elem_size(l.type);
            if (cc_type_is_far_ptr(l.type)) insert_ir_at(l_end, IR_TRUNC32_16, 0, 0);
            if (cc_type_is_far_ptr(r.type)) emit_ir(IR_TRUNC32_16, 0, 0);
            emit_ir(IR_SUB, 0, 0);
            if (esz > 1) { emit_ir(IR_CONST, (int16_t)esz, 0); emit_ir(IR_DIV, 0, 0); }
            l.type = make_type(TY_INT, 0, -1, 0);
        } else {
            int uns  = (cc_type_is_unsigned(l.type) || cc_type_is_unsigned(r.type));
            int is32 = promote_bin32(l_end, &l, &r);
            if (is32) {
                emit_ir(op == TK_PLUS ? IR_ADD32 : IR_SUB32, 0, 0);
                l.type = make_type(uns ? TY_ULONG : TY_LONG, 0, -1, 0);
            } else {
                emit_ir(op == TK_PLUS ? IR_ADD : IR_SUB, 0, 0);
                l.type = make_type(uns ? TY_UINT : TY_INT, 0, -1, 0);
            }
        }
    }
    return l;
}

static cc_val_t parse_shift(void) {
    cc_val_t l = parse_add();
    while (g_cc.tok == TK_SHL || g_cc.tok == TK_SHR) {
        uint8_t op = g_cc.tok;
        cc_val_t r;
        int uns, is32;
        val_to_rval(&l);
        is32 = cc_type_is_long(l.type);
        uns  = cc_type_is_unsigned(l.type);
        cc_lex_next();
        r = parse_add();
        val_to_rval(&r);
        if (cc_type_is_long(r.type)) emit_ir(IR_TRUNC32_16, 0, 0);
        if (is32) {
            if (op == TK_SHL) emit_ir(IR_SHL32, 0, 0);
            else              emit_ir(uns ? IR_USHR32 : IR_SHR32, 0, 0);
            l.type = make_type(uns ? TY_ULONG : TY_LONG, 0, -1, 0);
        } else {
            if (op == TK_SHL) emit_ir(IR_SHL, 0, 0);
            else              emit_ir(uns ? IR_USHR : IR_SHR, 0, 0);
            l.type = make_type(uns ? TY_UINT : TY_INT, 0, -1, 0);
        }
    }
    return l;
}

static cc_val_t parse_rel(void) {
    cc_val_t l = parse_shift();
    while (g_cc.tok == TK_LT || g_cc.tok == TK_LE || g_cc.tok == TK_GT || g_cc.tok == TK_GE) {
        uint8_t op = g_cc.tok;
        uint16_t l_end;
        cc_val_t r;
        int uns, is32;
        val_to_rval(&l);
        l_end = g_cc.ir_count;
        cc_lex_next();
        r = parse_shift();
        val_to_rval(&r);
        uns  = (cc_type_is_unsigned(l.type) || cc_type_is_unsigned(r.type));
        is32 = promote_bin32(l_end, &l, &r);
        if (is32) {
            if (op == TK_LT)      emit_ir(uns ? IR_ULT32 : IR_LT32, 0, 0);
            else if (op == TK_LE) emit_ir(uns ? IR_ULE32 : IR_LE32, 0, 0);
            else if (op == TK_GT) emit_ir(uns ? IR_UGT32 : IR_GT32, 0, 0);
            else                  emit_ir(uns ? IR_UGE32 : IR_GE32, 0, 0);
        } else {
            if (op == TK_LT)      emit_ir(uns ? IR_ULT : IR_LT, 0, 0);
            else if (op == TK_LE) emit_ir(uns ? IR_ULE : IR_LE, 0, 0);
            else if (op == TK_GT) emit_ir(uns ? IR_UGT : IR_GT, 0, 0);
            else                  emit_ir(uns ? IR_UGE : IR_GE, 0, 0);
        }
        l.type = make_type(TY_INT, 0, -1, 0);
    }
    return l;
}

static cc_val_t parse_eq(void) {
    cc_val_t l = parse_rel();
    while (g_cc.tok == TK_EQ || g_cc.tok == TK_NE) {
        uint8_t op = g_cc.tok;
        uint16_t l_end;
        cc_val_t r;
        int is32;
        val_to_rval(&l);
        l_end = g_cc.ir_count;
        cc_lex_next();
        r = parse_rel();
        val_to_rval(&r);
        is32 = promote_bin32(l_end, &l, &r);
        if (is32) emit_ir(op == TK_EQ ? IR_EQ32 : IR_NE32, 0, 0);
        else      emit_ir(op == TK_EQ ? IR_EQ   : IR_NE, 0, 0);
        l.type = make_type(TY_INT, 0, -1, 0);
    }
    return l;
}

static cc_val_t parse_bitand(void) {
    cc_val_t l = parse_eq();
    while (g_cc.tok == TK_AMP) {
        uint16_t l_end;
        cc_val_t r;
        int is32;
        val_to_rval(&l);
        l_end = g_cc.ir_count;
        cc_lex_next();
        r = parse_eq();
        val_to_rval(&r);
        is32 = promote_bin32(l_end, &l, &r);
        emit_ir(is32 ? IR_AND32 : IR_AND, 0, 0);
        l.type = make_type(is32 ? TY_LONG : TY_INT, 0, -1, 0);
    }
    return l;
}

static cc_val_t parse_bitxor(void) {
    cc_val_t l = parse_bitand();
    while (g_cc.tok == TK_CARET) {
        uint16_t l_end;
        cc_val_t r;
        int is32;
        val_to_rval(&l);
        l_end = g_cc.ir_count;
        cc_lex_next();
        r = parse_bitand();
        val_to_rval(&r);
        is32 = promote_bin32(l_end, &l, &r);
        emit_ir(is32 ? IR_XOR32 : IR_XOR, 0, 0);
        l.type = make_type(is32 ? TY_LONG : TY_INT, 0, -1, 0);
    }
    return l;
}

static cc_val_t parse_bitor(void) {
    cc_val_t l = parse_bitxor();
    while (g_cc.tok == TK_PIPE) {
        uint16_t l_end;
        cc_val_t r;
        int is32;
        val_to_rval(&l);
        l_end = g_cc.ir_count;
        cc_lex_next();
        r = parse_bitxor();
        val_to_rval(&r);
        is32 = promote_bin32(l_end, &l, &r);
        emit_ir(is32 ? IR_OR32 : IR_OR, 0, 0);
        l.type = make_type(is32 ? TY_LONG : TY_INT, 0, -1, 0);
    }
    return l;
}

static cc_val_t parse_land(void) {
    cc_val_t l = parse_bitor();
    while (g_cc.tok == TK_LAND) {
        uint16_t lbl_false = new_label();
        uint16_t lbl_end   = new_label();
        cc_val_t r;
        val_to_rval(&l);
        emit_jz(l.type, lbl_false);
        cc_lex_next();
        r = parse_bitor();
        val_to_rval(&r);
        emit_jz(r.type, lbl_false);
        emit_ir(IR_CONST, 1, 0);
        emit_ir(IR_JMP, (int16_t)lbl_end, 0);
        emit_ir(IR_LABEL, (int16_t)lbl_false, 0);
        emit_ir(IR_CONST, 0, 0);
        emit_ir(IR_LABEL, (int16_t)lbl_end, 0);
        l.type = make_type(TY_INT, 0, -1, 0);
    }
    return l;
}

static cc_val_t parse_lor(void) {
    cc_val_t l = parse_land();
    while (g_cc.tok == TK_LOR) {
        uint16_t lbl_true = new_label();
        uint16_t lbl_end  = new_label();
        cc_val_t r;
        val_to_rval(&l);
        emit_jnz(l.type, lbl_true);
        cc_lex_next();
        r = parse_land();
        val_to_rval(&r);
        emit_jnz(r.type, lbl_true);
        emit_ir(IR_CONST, 0, 0);
        emit_ir(IR_JMP, (int16_t)lbl_end, 0);
        emit_ir(IR_LABEL, (int16_t)lbl_true, 0);
        emit_ir(IR_CONST, 1, 0);
        emit_ir(IR_LABEL, (int16_t)lbl_end, 0);
        l.type = make_type(TY_INT, 0, -1, 0);
    }
    return l;
}

static cc_val_t parse_cond(void) {
    cc_val_t c = parse_lor();
    if (g_cc.tok == TK_QUEST) {
        uint16_t lbl_else = new_label();
        uint16_t lbl_end  = new_label();
        cc_val_t t, f;
        val_to_rval(&c);
        emit_jz(c.type, lbl_else);
        cc_lex_next();
        t = parse_expr();
        val_to_rval(&t);
        expect(TK_COLON, "':'");
        emit_ir(IR_JMP, (int16_t)lbl_end, 0);
        emit_ir(IR_LABEL, (int16_t)lbl_else, 0);
        f = parse_cond();
        val_to_rval(&f);
        coerce_val(&f, t.type);
        emit_ir(IR_LABEL, (int16_t)lbl_end, 0);
        return t;
    }
    return c;
}

static cc_val_t parse_assign(void) {
    uint16_t lhs_start = g_cc.ir_count;
    cc_val_t l = parse_cond();
    uint8_t op = g_cc.tok;

    if (op == TK_ASSIGN) {
        cc_val_t r;
        int direct_kind = 0; /* 1 = local, 2 = global */
        int16_t direct_arg = 0;
        if (!l.is_lval) cc_error("Assignment target must be an lvalue");
        if (!l.is_far_lval &&
            !(l.type.base == TY_STRUCT && l.type.ptr_depth == 0 && l.type.array_len == 0) &&
            g_cc.ir_count == (uint16_t)(lhs_start + 1u)) {
            if (g_cc.ir[lhs_start].op == IR_ADDR_LOCAL) {
                direct_kind = 1;
                direct_arg  = g_cc.ir[lhs_start].arg;
                g_cc.ir_count = lhs_start;
            } else if (g_cc.ir[lhs_start].op == IR_ADDR_GLOBAL) {
                direct_kind = 2;
                direct_arg  = g_cc.ir[lhs_start].arg;
                g_cc.ir_count = lhs_start;
            }
        }
        cc_lex_next();
        r = parse_assign();
        if (l.type.base == TY_STRUCT && l.type.ptr_depth == 0 && l.type.array_len == 0) {
            uint8_t flags = (uint8_t)((l.is_far_lval ? 2u : 0u) | (r.is_far_lval ? 1u : 0u));
            emit_ir(IR_COPY, (int16_t)cc_type_size(l.type), flags);
            l.is_lval     = 0;
            l.is_far_lval = 0;
            return l;
        }
        val_to_rval(&r);
        coerce_val(&r, l.type);
        if (direct_kind == 1) {
            if (is_byte_scalar(l.type))     emit_ir(IR_STORE_LOCAL8, direct_arg, 0);
            else if (cc_type_is_32(l.type)) emit_ir(IR_STORE_LOCAL32, direct_arg, 0);
            else                            emit_ir(IR_STORE_LOCAL16, direct_arg, 0);
        } else if (direct_kind == 2) {
            if (is_byte_scalar(l.type))     emit_ir(IR_STORE_GLOBAL8, direct_arg, 0);
            else if (cc_type_is_32(l.type)) emit_ir(IR_STORE_GLOBAL32, direct_arg, 0);
            else                            emit_ir(IR_STORE_GLOBAL16, direct_arg, 0);
        } else {
            emit_store_lval(l.type, l.is_far_lval);
        }
        l.is_lval     = 0;
        l.is_far_lval = 0;
        return l;
    }

    if (op == TK_PLUSEQ || op == TK_MINUSEQ || op == TK_STAREQ || op == TK_SLASHEQ ||
        op == TK_MODEQ  || op == TK_ANDEQ   || op == TK_OREQ   || op == TK_XOREQ   ||
        op == TK_SHLEQ  || op == TK_SHREQ) {
        cc_val_t r;
        int uns  = cc_type_is_unsigned(l.type);
        int is32 = cc_type_is_long(l.type);
        if (!l.is_lval) cc_error("Compound assignment requires lvalue");
        cc_lex_next();
        emit_ir(l.is_far_lval ? IR_DUP32 : IR_DUP, 0, 0);
        emit_load_lval(l.type, l.is_far_lval);
        r = parse_assign();
        val_to_rval(&r);
        if (cc_type_is_far_ptr(l.type)) {
            uint16_t esz = cc_elem_size(l.type);
            if (cc_type_is_32(r.type)) emit_ir(IR_TRUNC32_16, 0, 0);
            if (esz > 1) { emit_ir(IR_CONST, (int16_t)esz, 0); emit_ir(IR_MUL, 0, 0); }
            emit_ir(op == TK_PLUSEQ ? IR_FADD_OFF : IR_FSUB_OFF, 0, 0);
        } else if (is32) {
            if (op == TK_SHLEQ || op == TK_SHREQ) {
                if (cc_type_is_32(r.type)) emit_ir(IR_TRUNC32_16, 0, 0);
                emit_ir(op == TK_SHLEQ ? IR_SHL32 : (uns ? IR_USHR32 : IR_SHR32), 0, 0);
            } else {
                coerce_val(&r, l.type);
                if (op == TK_PLUSEQ)       emit_ir(IR_ADD32, 0, 0);
                else if (op == TK_MINUSEQ) emit_ir(IR_SUB32, 0, 0);
                else if (op == TK_STAREQ)  emit_ir(IR_MUL32, 0, 0);
                else if (op == TK_SLASHEQ) emit_ir(uns ? IR_UDIV32 : IR_DIV32, 0, 0);
                else if (op == TK_MODEQ)   emit_ir(uns ? IR_UMOD32 : IR_MOD32, 0, 0);
                else if (op == TK_ANDEQ)   emit_ir(IR_AND32, 0, 0);
                else if (op == TK_OREQ)    emit_ir(IR_OR32, 0, 0);
                else                       emit_ir(IR_XOR32, 0, 0);
            }
        } else {
            if (cc_type_is_32(r.type)) emit_ir(IR_TRUNC32_16, 0, 0);
            if ((op == TK_PLUSEQ || op == TK_MINUSEQ) && l.type.ptr_depth > 0) {
                uint16_t esz = cc_elem_size(l.type);
                if (esz > 1) { emit_ir(IR_CONST, (int16_t)esz, 0); emit_ir(IR_MUL, 0, 0); }
            }
            if (op == TK_PLUSEQ)       emit_ir(IR_ADD, 0, 0);
            else if (op == TK_MINUSEQ) emit_ir(IR_SUB, 0, 0);
            else if (op == TK_STAREQ)  emit_ir(IR_MUL, 0, 0);
            else if (op == TK_SLASHEQ) emit_ir(uns ? IR_UDIV : IR_DIV, 0, 0);
            else if (op == TK_MODEQ)   emit_ir(uns ? IR_UMOD : IR_MOD, 0, 0);
            else if (op == TK_ANDEQ)   emit_ir(IR_AND, 0, 0);
            else if (op == TK_OREQ)    emit_ir(IR_OR, 0, 0);
            else if (op == TK_XOREQ)   emit_ir(IR_XOR, 0, 0);
            else if (op == TK_SHLEQ)   emit_ir(IR_SHL, 0, 0);
            else                       emit_ir(uns ? IR_USHR : IR_SHR, 0, 0);
        }
        emit_store_lval(l.type, l.is_far_lval);
        l.is_lval     = 0;
        l.is_far_lval = 0;
        return l;
    }

    return l;
}

static cc_val_t parse_expr(void) {
    cc_val_t v = parse_assign();
    while (g_cc.tok == TK_COMMA) {
        val_to_rval(&v);
        emit_pop(v.type);
        cc_lex_next();
        v = parse_assign();
    }
    return v;
}

/* =========================================================================
 * Statement Parser
 * ========================================================================= */
static void parse_stmt(void);

static uint16_t s_static_id = 0;

static void make_static_local_name(const char *vname, char *out, int max_len) {
    char num[8];
    int nk = 0, k = 0, i = 0;
    uint16_t id = ++s_static_id;
    out[k++] = 'L';
    while (id > 0 && nk < 6) { num[nk++] = (char)('0' + (id % 10u)); id /= 10u; }
    while (nk > 0 && k < max_len - 2) out[k++] = num[--nk];
    if (k < max_len - 2) out[k++] = '_';
    while (vname[i] && k < max_len - 1) out[k++] = vname[i++];
    out[k] = '\0';
}

static void parse_local_decl(void) {
    uint8_t is_static = 0;
    cc_type_t base = parse_base_type(&is_static, 0, 0);
    if (g_cc.tok == TK_SEMI) { cc_lex_next(); return; }
    for (;;) {
        cc_type_t vt = base;
        char vname[CC_NAME_LEN];
        int has_arr = 0;
        if (!parse_declarator(&vt, vname)) { cc_error("Expected local variable name"); break; }
        if (g_cc.tok == TK_LBRACK) {
            has_arr = 1;
            cc_lex_next();
            if (g_cc.tok != TK_RBRACK) vt.array_len = (uint16_t)parse_const_expr();
            expect(TK_RBRACK, "']'");
            if (g_cc.tok == TK_LBRACK) {
                cc_lex_next();
                vt.array_len2 = (uint16_t)parse_const_expr();
                expect(TK_RBRACK, "']'");
            }
        }

        if (is_static) {
            /* Static local variable: backed by a unique private global in .data/.bss */
            char gname[CC_NAME_LEN];
            int has_init = 0, init_str_id = -1;
            int16_t init_vals[64], init_hi[64];
            uint16_t init_cnt = 0;
            int gidx, lidx;

            make_static_local_name(vname, gname, CC_NAME_LEN);
            if (g_cc.tok == TK_ASSIGN) {
                has_init = 1;
                cc_lex_next();
                if (g_cc.tok == TK_STR) {
                    init_str_id = add_string_literal(g_cc.tok_str, g_cc.tok_str_len);
                    if (has_arr && vt.array_len == 0) vt.array_len = (uint16_t)(g_cc.tok_str_len + 1u);
                    cc_lex_next();
                } else if (g_cc.tok == TK_LBRACE) {
                    cc_lex_next();
                    while (g_cc.tok != TK_RBRACE && g_cc.tok != TK_EOF) {
                        if (init_cnt < 64) {
                            int16_t v = parse_const_expr();
                            init_vals[init_cnt] = v;
                            init_hi[init_cnt]   = (int16_t)(v < 0 ? -1 : 0);
                            init_cnt++;
                        } else {
                            parse_const_expr();
                        }
                        if (g_cc.tok == TK_COMMA) cc_lex_next();
                        else break;
                    }
                    expect(TK_RBRACE, "'}'");
                    if (has_arr && vt.array_len == 0) vt.array_len = init_cnt;
                } else {
                    int neg = 0;
                    if (g_cc.tok == TK_MINUS) { neg = 1; cc_lex_next(); }
                    if (g_cc.tok == TK_NUM && g_cc.tok_long) {
                        uint16_t lo = (uint16_t)g_cc.tok_num;
                        uint16_t hi = (uint16_t)g_cc.tok_num_hi;
                        if (neg) { lo = (uint16_t)(0u - lo); hi = (uint16_t)(0u - hi - (lo != 0 ? 1u : 0u)); }
                        init_vals[0] = (int16_t)lo;
                        init_hi[0]   = (int16_t)hi;
                        cc_lex_next();
                    } else {
                        int16_t v = parse_const_expr();
                        if (neg) v = (int16_t)(-v);
                        init_vals[0] = v;
                        init_hi[0]   = (int16_t)(v < 0 ? -1 : 0);
                    }
                    init_cnt = 1;
                }
            }

            gidx = add_gsym(gname, vt, SYM_VAR);
            if (gidx >= 0) {
                int elem_bytes = 2;
                if (vt.ptr_depth == 0 && (vt.base == TY_CHAR || vt.base == TY_UCHAR)) elem_bytes = 1;
                else if (vt.ptr_depth == 0 && (vt.base == TY_LONG || vt.base == TY_ULONG)) elem_bytes = 4;
                g_cc.gsyms[gidx].is_static  = 1;
                g_cc.gsyms[gidx].is_defined = 1;
                cc_x86_emit_global_var(gname, 1, cc_type_size(vt),
                                       has_init, init_vals, init_hi, init_cnt,
                                       elem_bytes, init_str_id);
            }
            lidx = add_lsym(vname, vt, 0);
            if (lidx >= 0) g_cc.lsyms[lidx].static_gsym = (int16_t)gidx;
        } else if (g_cc.tok == TK_ASSIGN && (has_arr || (vt.ptr_depth == 0 && vt.base == TY_STRUCT))) {
            /* Local array or struct initializer */
            uint16_t sz;
            int16_t off;
            cc_lex_next(); /* consume '=' */

            if (g_cc.tok == TK_STR && has_arr) {
                /* char s[N] = "hello" or char s[] = "hello" */
                uint16_t slen = g_cc.tok_str_len;
                uint16_t k;
                if (vt.array_len == 0) vt.array_len = (uint16_t)(slen + 1u);
                sz = cc_type_size(vt);
                if (sz < 2) sz = 2;
                sz = (uint16_t)((sz + 1u) & 0xFFFEu);
                g_cc.local_bytes = (uint16_t)(g_cc.local_bytes + sz);
                off = (int16_t)(-(int16_t)g_cc.local_bytes);
                add_lsym(vname, vt, off);
                for (k = 0; k < vt.array_len; k++) {
                    uint8_t ch = (k < slen) ? (uint8_t)g_cc.tok_str[k] : 0u;
                    emit_ir(IR_ADDR_LOCAL, (int16_t)(off + (int16_t)k), 0);
                    emit_ir(IR_CONST, (int16_t)ch, 0);
                    emit_ir(IR_STORE8, 0, 0);
                    emit_ir(IR_POP, 0, 0);
                }
                cc_lex_next();
            } else if (g_cc.tok == TK_LBRACE) {
                cc_lex_next(); /* consume '{' */
                if (has_arr) {
                    cc_type_t et = vt;
                    uint16_t esz, k = 0;
                    et.array_len = 0;
                    et.array_len2 = 0;
                    esz = cc_type_size(et);
                    if (vt.array_len == 0) vt.array_len = 16; /* fallback if unsized */
                    sz = cc_type_size(vt);
                    if (sz < 2) sz = 2;
                    sz = (uint16_t)((sz + 1u) & 0xFFFEu);
                    g_cc.local_bytes = (uint16_t)(g_cc.local_bytes + sz);
                    off = (int16_t)(-(int16_t)g_cc.local_bytes);
                    add_lsym(vname, vt, off);
                    while (g_cc.tok != TK_RBRACE && g_cc.tok != TK_EOF) {
                        cc_val_t rv;
                        emit_ir(IR_ADDR_LOCAL, (int16_t)(off + (int16_t)(k * esz)), 0);
                        rv = parse_assign();
                        val_to_rval(&rv);
                        coerce_val(&rv, et);
                        emit_store(et);
                        emit_pop(et);
                        k++;
                        if (g_cc.tok == TK_COMMA) cc_lex_next();
                        else break;
                    }
                    expect(TK_RBRACE, "'}'");
                    /* Zero remaining array elements */
                    {
                        uint16_t total = vt.array_len2 > 0 ? (uint16_t)(vt.array_len * vt.array_len2) : vt.array_len;
                        while (k < total) {
                            emit_ir(IR_ADDR_LOCAL, (int16_t)(off + (int16_t)(k * esz)), 0);
                            if (cc_type_is_long(et)) emit_const32(0, 0);
                            else                     emit_ir(IR_CONST, 0, 0);
                            emit_store(et);
                            emit_pop(et);
                            k++;
                        }
                    }
                } else {
                    /* Local struct initializer: Point p = { 5, 7, 'A' }; */
                    int16_t sid = vt.struct_id;
                    uint16_t fstart = g_cc.structs[sid].field_start;
                    uint16_t fcnt   = g_cc.structs[sid].field_count;
                    uint16_t k = 0;
                    sz = cc_type_size(vt);
                    if (sz < 2) sz = 2;
                    sz = (uint16_t)((sz + 1u) & 0xFFFEu);
                    g_cc.local_bytes = (uint16_t)(g_cc.local_bytes + sz);
                    off = (int16_t)(-(int16_t)g_cc.local_bytes);
                    add_lsym(vname, vt, off);
                    while (g_cc.tok != TK_RBRACE && g_cc.tok != TK_EOF && k < fcnt) {
                        cc_type_t ft = g_cc.fields[fstart + k].type;
                        uint16_t foff = g_cc.fields[fstart + k].offset;
                        cc_val_t rv;
                        emit_ir(IR_ADDR_LOCAL, (int16_t)(off + (int16_t)foff), 0);
                        rv = parse_assign();
                        val_to_rval(&rv);
                        coerce_val(&rv, ft);
                        emit_store(ft);
                        emit_pop(ft);
                        k++;
                        if (g_cc.tok == TK_COMMA) cc_lex_next();
                        else break;
                    }
                    expect(TK_RBRACE, "'}'");
                    while (k < fcnt) {
                        cc_type_t ft = g_cc.fields[fstart + k].type;
                        uint16_t foff = g_cc.fields[fstart + k].offset;
                        emit_ir(IR_ADDR_LOCAL, (int16_t)(off + (int16_t)foff), 0);
                        if (cc_type_is_32(ft)) emit_const32(0, 0);
                        else                   emit_ir(IR_CONST, 0, 0);
                        emit_store(ft);
                        emit_pop(ft);
                        k++;
                    }
                }
            } else if (!has_arr && vt.ptr_depth == 0 && vt.base == TY_STRUCT) {
                /* Local struct copy initializer: hobo_rel_t hr = g_asm.rels[i]; */
                cc_val_t rv;
                sz = cc_type_size(vt);
                if (sz < 2) sz = 2;
                sz = (uint16_t)((sz + 1u) & 0xFFFEu);
                g_cc.local_bytes = (uint16_t)(g_cc.local_bytes + sz);
                off = (int16_t)(-(int16_t)g_cc.local_bytes);
                add_lsym(vname, vt, off);
                emit_ir(IR_ADDR_LOCAL, off, 0);
                rv = parse_assign();
                emit_ir(IR_COPY, (int16_t)cc_type_size(vt), (uint8_t)(rv.is_far_lval ? 1u : 0u));
            }
        } else {
            uint16_t sz = cc_type_size(vt);
            int16_t off;
            if (sz < 2) sz = 2;
            sz = (uint16_t)((sz + 1u) & 0xFFFEu);
            g_cc.local_bytes = (uint16_t)(g_cc.local_bytes + sz);
            off = (int16_t)(-(int16_t)g_cc.local_bytes);
            add_lsym(vname, vt, off);

            if (g_cc.tok == TK_ASSIGN) {
                cc_val_t rv;
                cc_lex_next();
                emit_ir(IR_ADDR_LOCAL, off, 0);
                rv = parse_assign();
                val_to_rval(&rv);
                coerce_val(&rv, vt);
                emit_store(vt);
                emit_pop(vt);
            }
        }
        if (g_cc.tok == TK_COMMA) { cc_lex_next(); continue; }
        break;
    }
    expect(TK_SEMI, "';'");
}

static void parse_block(void) {
    uint16_t saved_lsyms = g_cc.lsym_count;
    expect(TK_LBRACE, "'{'");
    g_cc.scope_depth++;
    while (g_cc.tok != TK_RBRACE && g_cc.tok != TK_EOF && g_cc.errors < 25) {
        if (is_type_start()) parse_local_decl();
        else                 parse_stmt();
    }
    expect(TK_RBRACE, "'}'");
    g_cc.scope_depth--;
    g_cc.lsym_count = saved_lsyms;
}

static void parse_stmt(void) {
    if (g_cc.tok == TK_LBRACE) {
        parse_block();
        return;
    }
    if (g_cc.tok == TK_SEMI) {
        cc_lex_next();
        return;
    }
    if (g_cc.tok == TK_IF) {
        uint16_t lbl_else = new_label();
        uint16_t lbl_end;
        cc_val_t c;
        cc_lex_next();
        expect(TK_LPAREN, "'('");
        c = parse_expr();
        val_to_rval(&c);
        expect(TK_RPAREN, "')'");
        emit_jz(c.type, lbl_else);
        parse_stmt();
        if (g_cc.tok == TK_ELSE) {
            lbl_end = new_label();
            emit_ir(IR_JMP, (int16_t)lbl_end, 0);
            emit_ir(IR_LABEL, (int16_t)lbl_else, 0);
            cc_lex_next();
            parse_stmt();
            emit_ir(IR_LABEL, (int16_t)lbl_end, 0);
        } else {
            emit_ir(IR_LABEL, (int16_t)lbl_else, 0);
        }
        return;
    }
    if (g_cc.tok == TK_WHILE) {
        uint16_t lbl_top = new_label();
        uint16_t lbl_end = new_label();
        cc_val_t c;
        cc_lex_next();
        expect(TK_LPAREN, "'('");
        emit_ir(IR_LABEL, (int16_t)lbl_top, 0);
        c = parse_expr();
        val_to_rval(&c);
        expect(TK_RPAREN, "')'");
        emit_jz(c.type, lbl_end);
        if (s_ctrl_depth < CC_MAX_LOOP_DEPTH) {
            s_ctrl[s_ctrl_depth].break_lbl = lbl_end;
            s_ctrl[s_ctrl_depth].cont_lbl  = lbl_top;
            s_ctrl[s_ctrl_depth].is_switch = 0;
            s_ctrl_depth++;
            parse_stmt();
            s_ctrl_depth--;
        }
        emit_ir(IR_JMP, (int16_t)lbl_top, 0);
        emit_ir(IR_LABEL, (int16_t)lbl_end, 0);
        return;
    }
    if (g_cc.tok == TK_DO) {
        uint16_t lbl_top  = new_label();
        uint16_t lbl_cond = new_label();
        uint16_t lbl_end  = new_label();
        cc_val_t c;
        cc_lex_next();
        emit_ir(IR_LABEL, (int16_t)lbl_top, 0);
        if (s_ctrl_depth < CC_MAX_LOOP_DEPTH) {
            s_ctrl[s_ctrl_depth].break_lbl = lbl_end;
            s_ctrl[s_ctrl_depth].cont_lbl  = lbl_cond;
            s_ctrl[s_ctrl_depth].is_switch = 0;
            s_ctrl_depth++;
            parse_stmt();
            s_ctrl_depth--;
        }
        expect(TK_WHILE, "'while'");
        expect(TK_LPAREN, "'('");
        emit_ir(IR_LABEL, (int16_t)lbl_cond, 0);
        c = parse_expr();
        val_to_rval(&c);
        expect(TK_RPAREN, "')'");
        expect(TK_SEMI, "';'");
        emit_jnz(c.type, lbl_top);
        emit_ir(IR_LABEL, (int16_t)lbl_end, 0);
        return;
    }
    if (g_cc.tok == TK_FOR) {
        uint16_t lbl_cond = new_label();
        uint16_t lbl_step = new_label();
        uint16_t lbl_body = new_label();
        uint16_t lbl_end  = new_label();
        cc_lex_next();
        expect(TK_LPAREN, "'('");
        if (g_cc.tok != TK_SEMI) {
            cc_val_t iv = parse_expr();
            val_to_rval(&iv);
            emit_pop(iv.type);
        }
        expect(TK_SEMI, "';'");
        emit_ir(IR_LABEL, (int16_t)lbl_cond, 0);
        if (g_cc.tok != TK_SEMI) {
            cc_val_t cv = parse_expr();
            val_to_rval(&cv);
            emit_jz(cv.type, lbl_end);
        }
        expect(TK_SEMI, "';'");
        emit_ir(IR_JMP, (int16_t)lbl_body, 0);
        emit_ir(IR_LABEL, (int16_t)lbl_step, 0);
        if (g_cc.tok != TK_RPAREN) {
            cc_val_t sv = parse_expr();
            val_to_rval(&sv);
            emit_pop(sv.type);
        }
        expect(TK_RPAREN, "')'");
        emit_ir(IR_JMP, (int16_t)lbl_cond, 0);
        emit_ir(IR_LABEL, (int16_t)lbl_body, 0);
        if (s_ctrl_depth < CC_MAX_LOOP_DEPTH) {
            s_ctrl[s_ctrl_depth].break_lbl = lbl_end;
            s_ctrl[s_ctrl_depth].cont_lbl  = lbl_step;
            s_ctrl[s_ctrl_depth].is_switch = 0;
            s_ctrl_depth++;
            parse_stmt();
            s_ctrl_depth--;
        }
        emit_ir(IR_JMP, (int16_t)lbl_step, 0);
        emit_ir(IR_LABEL, (int16_t)lbl_end, 0);
        return;
    }
    if (g_cc.tok == TK_SWITCH) {
        uint16_t lbl_disp = new_label();
        uint16_t lbl_end  = new_label();
        int16_t  sw_off;
        cc_val_t sv;
        uint16_t i;

        cc_lex_next();
        expect(TK_LPAREN, "'('");
        /* Allocate hidden 2-byte local slot for switch value */
        g_cc.local_bytes = (uint16_t)(g_cc.local_bytes + 2u);
        sw_off = (int16_t)(-(int16_t)g_cc.local_bytes);
        emit_ir(IR_ADDR_LOCAL, sw_off, 0);
        sv = parse_expr();
        val_to_rval(&sv);
        if (cc_type_is_long(sv.type)) emit_ir(IR_TRUNC32_16, 0, 0);
        emit_ir(IR_STORE16, 0, 0);
        emit_ir(IR_POP, 0, 0);
        expect(TK_RPAREN, "')'");

        emit_ir(IR_JMP, (int16_t)lbl_disp, 0);

        if (s_ctrl_depth < CC_MAX_LOOP_DEPTH) {
            cc_ctrl_t *cf = &s_ctrl[s_ctrl_depth++];
            cf->break_lbl      = lbl_end;
            cf->cont_lbl       = 0;
            cf->is_switch      = 1;
            cf->sw_count       = 0;
            cf->sw_default_lbl = 0;

            parse_stmt();

            emit_ir(IR_JMP, (int16_t)lbl_end, 0);
            emit_ir(IR_LABEL, (int16_t)lbl_disp, 0);
            for (i = 0; i < cf->sw_count; i++) {
                emit_ir(IR_ADDR_LOCAL, sw_off, 0);
                emit_ir(IR_LOAD16, 0, 0);
                emit_ir(IR_CONST, cf->sw_vals[i], 0);
                emit_ir(IR_EQ, 0, 0);
                emit_ir(IR_JNZ, (int16_t)cf->sw_lbls[i], 0);
            }
            if (cf->sw_default_lbl) {
                emit_ir(IR_JMP, (int16_t)cf->sw_default_lbl, 0);
            }
            s_ctrl_depth--;
        }
        emit_ir(IR_LABEL, (int16_t)lbl_end, 0);
        return;
    }
    if (g_cc.tok == TK_CASE) {
        int16_t val;
        uint16_t lbl = new_label();
        int i;
        cc_lex_next();
        val = parse_const_expr();
        expect(TK_COLON, "':'");
        for (i = s_ctrl_depth - 1; i >= 0; i--) {
            if (s_ctrl[i].is_switch) {
                if (s_ctrl[i].sw_count < CC_MAX_SWITCH_CASE) {
                    uint16_t k = s_ctrl[i].sw_count++;
                    s_ctrl[i].sw_vals[k] = val;
                    s_ctrl[i].sw_lbls[k] = lbl;
                } else {
                    cc_error("Too many switch cases");
                }
                break;
            }
        }
        emit_ir(IR_LABEL, (int16_t)lbl, 0);
        return;
    }
    if (g_cc.tok == TK_DEFAULT) {
        uint16_t lbl = new_label();
        int i;
        cc_lex_next();
        expect(TK_COLON, "':'");
        for (i = s_ctrl_depth - 1; i >= 0; i--) {
            if (s_ctrl[i].is_switch) {
                s_ctrl[i].sw_default_lbl = lbl;
                break;
            }
        }
        emit_ir(IR_LABEL, (int16_t)lbl, 0);
        return;
    }
    if (g_cc.tok == TK_BREAK) {
        cc_lex_next();
        expect(TK_SEMI, "';'");
        if (s_ctrl_depth > 0) emit_ir(IR_JMP, (int16_t)s_ctrl[s_ctrl_depth - 1].break_lbl, 0);
        else cc_error("'break' outside loop or switch");
        return;
    }
    if (g_cc.tok == TK_CONTINUE) {
        int i;
        cc_lex_next();
        expect(TK_SEMI, "';'");
        for (i = s_ctrl_depth - 1; i >= 0; i--) {
            if (s_ctrl[i].cont_lbl != 0) {
                emit_ir(IR_JMP, (int16_t)s_ctrl[i].cont_lbl, 0);
                return;
            }
        }
        cc_error("'continue' outside loop");
        return;
    }
    if (g_cc.tok == TK_RETURN) {
        cc_lex_next();
        if (g_cc.tok == TK_SEMI) {
            cc_lex_next();
            emit_ir(IR_RET_VOID, 0, 0);
        } else if (cc_type_is_struct_val(g_cc.cur_func_ret)) {
            int16_t sret_off = s_cur_func_far ? 6 : 4;
            cc_val_t rv;
            emit_ir(IR_ADDR_LOCAL, sret_off, 0);
            emit_ir(IR_LOAD16, 0, 0);
            rv = parse_expr();
            expect(TK_SEMI, "';'");
            emit_ir(IR_COPY, (int16_t)cc_type_size(g_cc.cur_func_ret), (uint8_t)(rv.is_far_lval ? 1u : 0u));
            emit_ir(IR_ADDR_LOCAL, sret_off, 0);
            emit_ir(IR_LOAD16, 0, 0);
            emit_ir(IR_RET, 0, 0);
        } else {
            cc_val_t rv = parse_expr();
            val_to_rval(&rv);
            coerce_val(&rv, g_cc.cur_func_ret);
            expect(TK_SEMI, "';'");
            emit_ir(cc_type_is_32(g_cc.cur_func_ret) ? IR_RET32 : IR_RET, 0, 0);
        }
        return;
    }

    /* Expression statement */
    {
        cc_val_t ev = parse_expr();
        if (cc_type_is_struct_val(ev.type)) {
            if (ev.is_lval) emit_ir(IR_POP, 0, 0);
        } else {
            val_to_rval(&ev);
            emit_pop(ev.type);
        }
        expect(TK_SEMI, "';'");
    }
}

/* =========================================================================
 * Streaming Global Initializer Emitter (Pointer Arrays & Struct / Struct Arrays)
 * ========================================================================= */
static void emit_const_field_data(cc_type_t ft) {
    if (ft.ptr_depth > 0 && !ft.is_far && g_cc.tok == TK_STR) {
        int sid = add_string_literal(g_cc.tok_str, g_cc.tok_str_len);
        cc_lex_next();
        asm_out_puts("    dw __S"); asm_out_uint((uint16_t)sid); asm_out_putc('\n');
        return;
    }
    if (ft.ptr_depth == 0 && (ft.base == TY_CHAR || ft.base == TY_UCHAR)) {
        int16_t v = parse_const_expr();
        asm_out_puts("    db "); asm_out_int(v); asm_out_putc('\n');
        return;
    }
    if (cc_type_is_32(ft)) {
        int neg = 0;
        uint16_t lo = 0, hi = 0;
        if (g_cc.tok == TK_MINUS) { neg = 1; cc_lex_next(); }
        if (g_cc.tok == TK_NUM && g_cc.tok_long) {
            lo = (uint16_t)g_cc.tok_num;
            hi = (uint16_t)g_cc.tok_num_hi;
            if (neg) { lo = (uint16_t)(0u - lo); hi = (uint16_t)(0u - hi - (lo != 0 ? 1u : 0u)); }
            cc_lex_next();
        } else {
            int16_t v = parse_const_expr();
            if (neg) v = (int16_t)(-v);
            lo = (uint16_t)v;
            hi = (uint16_t)(v < 0 ? 0xFFFFu : 0u);
        }
        asm_out_puts("    dw "); asm_out_int((int16_t)lo);
        asm_out_puts(", "); asm_out_int((int16_t)hi); asm_out_putc('\n');
        return;
    }
    {
        int16_t v = parse_const_expr();
        asm_out_puts("    dw "); asm_out_int(v); asm_out_putc('\n');
    }
}

static void emit_struct_elem_data(int16_t sid) {
    uint16_t fstart = g_cc.structs[sid].field_start;
    uint16_t fcnt   = g_cc.structs[sid].field_count;
    uint16_t k = 0;
    while (g_cc.tok != TK_RBRACE && g_cc.tok != TK_EOF && k < fcnt) {
        emit_const_field_data(g_cc.fields[fstart + k].type);
        k++;
        if (g_cc.tok == TK_COMMA) cc_lex_next();
        else break;
    }
    while (k < fcnt) {
        uint16_t fsz = cc_type_size(g_cc.fields[fstart + k].type);
        if (fsz > 0) {
            asm_out_puts("    times "); asm_out_uint(fsz); asm_out_puts(" db 0\n");
        }
        k++;
    }
}

static void emit_global_stream_init(const char *name, uint8_t is_static, cc_type_t *dt, int has_arr) {
    asm_out_puts("section .data\n");
    if (!is_static) { asm_out_puts("global _"); asm_out_puts(name); asm_out_putc('\n'); }
    asm_out_putc('_'); asm_out_puts(name); asm_out_puts(":\n");

    cc_lex_next(); /* consume '{' */
    if (dt->base == TY_STRUCT && dt->ptr_depth == 0) {
        int16_t sid = dt->struct_id;
        if (has_arr) {
            uint16_t cnt = 0;
            while (g_cc.tok != TK_RBRACE && g_cc.tok != TK_EOF) {
                expect(TK_LBRACE, "'{'");
                emit_struct_elem_data(sid);
                expect(TK_RBRACE, "'}'");
                cnt++;
                if (g_cc.tok == TK_COMMA) cc_lex_next();
                else break;
            }
            expect(TK_RBRACE, "'}'");
            if (dt->array_len == 0) dt->array_len = cnt;
            if (cnt < dt->array_len) {
                uint16_t pad = (uint16_t)((dt->array_len - cnt) * g_cc.structs[sid].size);
                if (pad > 0) {
                    asm_out_puts("    times "); asm_out_uint(pad); asm_out_puts(" db 0\n");
                }
            }
        } else {
            emit_struct_elem_data(sid);
            expect(TK_RBRACE, "'}'");
        }
    } else {
        /* Pointer array (e.g. const char * const tbl[8] = { "al", ... };) */
        cc_type_t et = *dt;
        uint16_t cnt = 0;
        et.array_len  = 0;
        et.array_len2 = 0;
        while (g_cc.tok != TK_RBRACE && g_cc.tok != TK_EOF) {
            emit_const_field_data(et);
            cnt++;
            if (g_cc.tok == TK_COMMA) cc_lex_next();
            else break;
        }
        expect(TK_RBRACE, "'}'");
        if (dt->array_len == 0) dt->array_len = cnt;
        if (cnt < dt->array_len) {
            uint16_t pad = (uint16_t)((dt->array_len - cnt) * cc_type_size(et));
            if (pad > 0) {
                asm_out_puts("    times "); asm_out_uint(pad); asm_out_puts(" db 0\n");
            }
        }
    }
    asm_out_putc('\n');
}

/* =========================================================================
 * Top-Level Translation Unit Parser
 * ========================================================================= */
int cc_parse_translation_unit(void) {
    if (g_cc.target_8080) cc_8080_emit_header();
    else                  cc_x86_emit_header();
    cc_lex_next();

    while (g_cc.tok != TK_EOF && g_cc.errors < 25) {
        uint8_t is_static = 0, is_extern = 0, is_typedef = 0;
        cc_type_t base;

        if (g_cc.tok == TK_SEMI) { cc_lex_next(); continue; }

        base = parse_base_type(&is_static, &is_extern, &is_typedef);
        if (g_cc.tok == TK_SEMI) { cc_lex_next(); continue; }

        for (;;) {
            cc_type_t dt = base;
            char name[CC_NAME_LEN];
            if (!parse_declarator(&dt, name)) {
                cc_error("Expected top-level identifier");
                cc_lex_next();
                break;
            }

            /* Typedef declaration */
            if (is_typedef) {
                if (g_cc.tok == TK_LBRACK) {
                    cc_lex_next();
                    dt.array_len = (uint16_t)parse_const_expr();
                    expect(TK_RBRACK, "']'");
                }
                if (g_cc.typedef_count >= CC_MAX_TYPEDEFS) {
                    cc_error("Typedef table full");
                } else {
                    uint16_t tid = g_cc.typedef_count++;
                    cc_strcpy(g_cc.typedefs[tid].name, name, CC_NAME_LEN);
                    g_cc.typedefs[tid].type = dt;
                }
                if (g_cc.tok == TK_COMMA) { cc_lex_next(); continue; }
                expect(TK_SEMI, "';'");
                break;
            }

            /* Function declaration or definition */
            if (g_cc.tok == TK_LPAREN) {
                int gidx = add_gsym(name, dt, SYM_FUNC);
                uint8_t fn_static = (uint8_t)(is_static || (gidx >= 0 && g_cc.gsyms[gidx].is_static));
                int16_t base_off = (g_cc.medium_model && !fn_static) ? 6 : 4;
                int16_t param_off = cc_type_is_struct_val(dt) ? (int16_t)(base_off + 2) : base_off;
                uint16_t far_mask = 0, long_mask = 0;
                uint8_t  pidx = 0;

                s_cur_func_far   = (uint8_t)(g_cc.medium_model && !fn_static);
                is_static        = fn_static;

                g_cc.lsym_count  = 0;
                g_cc.ir_count    = 0;
                g_cc.local_bytes = 0;
                g_cc.scope_depth = 0;
                s_ctrl_depth     = 0;

                cc_lex_next(); /* consume '(' */
                if (g_cc.tok != TK_RPAREN) {
                    /* Handle f(void) or f(void [__far] *p, ...) */
                    if (g_cc.tok == TK_VOID) {
                        cc_lex_next();
                        if (g_cc.tok != TK_RPAREN) {
                            cc_type_t pt = make_type(TY_VOID, 0, -1, 0);
                            while (g_cc.tok == TK_STAR || g_cc.tok == TK_FAR || g_cc.tok == TK_CONST) {
                                if (g_cc.tok == TK_FAR) pt.is_far = 1;
                                else if (g_cc.tok == TK_STAR) pt.ptr_depth++;
                                cc_lex_next();
                            }
                            if (g_cc.tok == TK_IDENT) {
                                add_lsym(g_cc.tok_str, pt, param_off);
                                cc_lex_next();
                            }
                            if (cc_type_is_far_ptr(pt)) far_mask |= (uint16_t)(1u << pidx);
                            param_off = (int16_t)(param_off + (cc_type_is_32(pt) ? 4 : 2));
                            pidx++;
                            if (g_cc.tok == TK_COMMA) cc_lex_next();
                        }
                    }
                    while (g_cc.tok != TK_RPAREN && g_cc.tok != TK_EOF) {
                        cc_type_t pt;
                        char pname[CC_NAME_LEN];
                        if (g_cc.tok == TK_ELLIPSIS) { cc_lex_next(); break; }
                        pt = parse_base_type(0, 0, 0);
                        if (parse_declarator(&pt, pname)) {
                            if (g_cc.tok == TK_LBRACK) {
                                cc_lex_next();
                                if (g_cc.tok != TK_RBRACK) parse_const_expr();
                                expect(TK_RBRACK, "']'");
                                pt.ptr_depth++;
                            }
                            add_lsym(pname, pt, param_off);
                        }
                        if (cc_type_is_far_ptr(pt) && pidx < 16) far_mask |= (uint16_t)(1u << pidx);
                        else if (cc_type_is_long(pt) && pidx < 16) long_mask |= (uint16_t)(1u << pidx);
                        if (cc_type_is_struct_val(pt)) {
                            uint16_t ssz = (uint16_t)((cc_type_size(pt) + 1u) & 0xFFFEu);
                            param_off = (int16_t)(param_off + (int16_t)(ssz < 2 ? 2 : ssz));
                        } else {
                            param_off = (int16_t)(param_off + (cc_type_is_32(pt) ? 4 : 2));
                        }
                        pidx++;
                        if (g_cc.tok == TK_COMMA) cc_lex_next();
                        else break;
                    }
                }
                expect(TK_RPAREN, "')'");
                if (gidx >= 0) {
                    g_cc.gsyms[gidx].far_param_mask  = far_mask;
                    g_cc.gsyms[gidx].long_param_mask = long_mask;
                }

                if (g_cc.tok == TK_SEMI) {
                    /* Prototype only */
                    if (gidx >= 0) {
                        if (is_extern) g_cc.gsyms[gidx].is_extern = 1;
                        if (is_static) g_cc.gsyms[gidx].is_static = 1;
                    }
                    cc_lex_next();
                    break;
                }

                /* Function definition */
                if (gidx >= 0) {
                    g_cc.gsyms[gidx].is_static  = is_static;
                    g_cc.gsyms[gidx].is_extern  = 0;
                    g_cc.gsyms[gidx].is_defined = 1;
                }
                cc_strcpy(g_cc.cur_func_name, name, CC_NAME_LEN);
                g_cc.cur_func_ret = dt;

                parse_block();

                /* Emit function assembly immediately and reset local arenas */
                if (g_cc.target_8080) cc_8080_emit_func(name, is_static, g_cc.local_bytes);
                else                  cc_x86_emit_func(name, is_static, g_cc.local_bytes);
                g_cc.lsym_count = 0;
                g_cc.ir_count   = 0;
                break;
            }

            /* Global variable */
            {
                int has_arr = 0;
                int has_init = 0;
                int streamed = 0;
                int init_str_id = -1;
                int16_t init_vals[64];
                int16_t init_hi[64];
                uint16_t init_cnt = 0;
                int gidx;

                if (g_cc.tok == TK_LBRACK) {
                    has_arr = 1;
                    cc_lex_next();
                    if (g_cc.tok != TK_RBRACK) {
                        dt.array_len = (uint16_t)parse_const_expr();
                    }
                    expect(TK_RBRACK, "']'");
                    if (g_cc.tok == TK_LBRACK) {
                        cc_lex_next();
                        dt.array_len2 = (uint16_t)parse_const_expr();
                        expect(TK_RBRACK, "']'");
                    }
                }

                if (g_cc.tok == TK_ASSIGN) {
                    has_init = 1;
                    cc_lex_next();
                    if (g_cc.tok == TK_LBRACE &&
                        ((dt.base == TY_STRUCT && dt.ptr_depth == 0) ||
                         (has_arr && dt.ptr_depth > 0))) {
                        emit_global_stream_init(name, is_static, &dt, has_arr);
                        streamed = 1;
                    } else if (g_cc.tok == TK_STR) {
                        init_str_id = add_string_literal(g_cc.tok_str, g_cc.tok_str_len);
                        if (has_arr && dt.array_len == 0) {
                            dt.array_len = (uint16_t)(g_cc.tok_str_len + 1u);
                        }
                        cc_lex_next();
                    } else if (g_cc.tok == TK_LBRACE) {
                        cc_lex_next();
                        while (g_cc.tok != TK_RBRACE && g_cc.tok != TK_EOF) {
                            if (init_cnt < 64) {
                                int neg = 0;
                                if (g_cc.tok == TK_MINUS) { neg = 1; cc_lex_next(); }
                                if (g_cc.tok == TK_NUM && g_cc.tok_long) {
                                    uint16_t lo = (uint16_t)g_cc.tok_num;
                                    uint16_t hi = (uint16_t)g_cc.tok_num_hi;
                                    if (neg) {
                                        lo = (uint16_t)(0u - lo);
                                        hi = (uint16_t)(0u - hi - (lo != 0 ? 1u : 0u));
                                    }
                                    init_vals[init_cnt] = (int16_t)lo;
                                    init_hi[init_cnt]   = (int16_t)hi;
                                    cc_lex_next();
                                } else {
                                    int16_t v = parse_const_expr();
                                    if (neg) v = (int16_t)(-v);
                                    init_vals[init_cnt] = v;
                                    init_hi[init_cnt]   = (int16_t)(v < 0 ? -1 : 0);
                                }
                                init_cnt++;
                            } else {
                                parse_const_expr();
                            }
                            if (g_cc.tok == TK_COMMA) cc_lex_next();
                            else break;
                        }
                        expect(TK_RBRACE, "'}'");
                        if (has_arr && dt.array_len == 0) dt.array_len = init_cnt;
                    } else {
                        int neg = 0;
                        if (g_cc.tok == TK_MINUS) { neg = 1; cc_lex_next(); }
                        if (g_cc.tok == TK_NUM && g_cc.tok_long) {
                            uint16_t lo = (uint16_t)g_cc.tok_num;
                            uint16_t hi = (uint16_t)g_cc.tok_num_hi;
                            if (neg) {
                                lo = (uint16_t)(0u - lo);
                                hi = (uint16_t)(0u - hi - (lo != 0 ? 1u : 0u));
                            }
                            init_vals[0] = (int16_t)lo;
                            init_hi[0]   = (int16_t)hi;
                            cc_lex_next();
                        } else {
                            int16_t v = parse_const_expr();
                            if (neg) v = (int16_t)(-v);
                            init_vals[0] = v;
                            init_hi[0]   = (int16_t)(v < 0 ? -1 : 0);
                        }
                        init_cnt = 1;
                    }
                }

                gidx = add_gsym(name, dt, SYM_VAR);
                if (gidx >= 0) {
                    g_cc.gsyms[gidx].type = dt;
                    if (is_extern) {
                        g_cc.gsyms[gidx].is_extern = 1;
                    } else {
                        int elem_bytes = 2;
                        if (dt.ptr_depth == 0 && (dt.base == TY_CHAR || dt.base == TY_UCHAR)) elem_bytes = 1;
                        else if (dt.ptr_depth == 0 && (dt.base == TY_LONG || dt.base == TY_ULONG)) elem_bytes = 4;
                        g_cc.gsyms[gidx].is_static  = is_static;
                        g_cc.gsyms[gidx].is_defined = 1;
                        if (!streamed) {
                            cc_x86_emit_global_var(name, is_static, cc_type_size(dt),
                                                   has_init, init_vals, init_hi, init_cnt,
                                                   elem_bytes, init_str_id);
                        }
                    }
                }
            }

            if (g_cc.tok == TK_COMMA) { cc_lex_next(); continue; }
            expect(TK_SEMI, "';'");
            break;
        }
    }

    cc_x86_emit_strings_and_externs();
    return (g_cc.errors == 0);
}
