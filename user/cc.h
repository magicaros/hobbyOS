/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * hobbyOS Native C Compiler (CC.EXE) - Shared Tokens, Types, IR & State.
 * Architecture: Frontend (cc_lex, cc_parse) -> Compact Stack IR -> Backend (cc_x86; future 8080).
 */

#ifndef HOBBYOS_CC_H
#define HOBBYOS_CC_H

#include "hobbyos.h"

/* =========================================================================
 * Compiler Limits & Arena Sizes
 * ========================================================================= */
#define CC_NAME_LEN        32
#define CC_PATH_MAX        64
#define CC_MAX_INCLUDES    6
#define CC_MAX_COND_DEPTH  16
#define CC_MAX_MACROS      192
#define CC_MACRO_VAL_LEN   128
#define CC_MAX_MACRO_ARGS  6

#define CC_MAX_GSYMS       512
#define CC_MAX_LSYMS       128
#define CC_MAX_STRUCTS     64
#define CC_MAX_FIELDS      256
#define CC_MAX_TYPEDEFS    64
#define CC_MAX_IR          6144
#define CC_STRPOOL_MAX     8192u
#define CC_MAX_STRINGS     384
#define CC_MAX_SWITCH_CASE 160
#define CC_MAX_LOOP_DEPTH  16

/* =========================================================================
 * Tokens
 * ========================================================================= */
enum {
    TK_EOF = 0,
    TK_IDENT,
    TK_NUM,
    TK_STR,

    /* Keywords */
    TK_VOID, TK_CHAR, TK_SHORT, TK_INT, TK_LONG, TK_UNSIGNED, TK_SIGNED,
    TK_STRUCT, TK_UNION, TK_TYPEDEF, TK_ENUM, TK_STATIC, TK_EXTERN, TK_CONST,
    TK_FAR,
    TK_IF, TK_ELSE, TK_WHILE, TK_DO, TK_FOR,
    TK_SWITCH, TK_CASE, TK_DEFAULT, TK_BREAK, TK_CONTINUE, TK_RETURN,
    TK_SIZEOF,

    /* Punctuation & Operators */
    TK_LPAREN, TK_RPAREN, TK_LBRACE, TK_RBRACE, TK_LBRACK, TK_RBRACK,
    TK_SEMI, TK_COMMA, TK_DOT, TK_ELLIPSIS, TK_ARROW, TK_COLON, TK_QUEST,

    TK_PLUS, TK_MINUS, TK_STAR, TK_SLASH, TK_PERCENT,
    TK_AMP, TK_PIPE, TK_CARET, TK_TILDE, TK_BANG,
    TK_ASSIGN,
    TK_EQ, TK_NE, TK_LT, TK_LE, TK_GT, TK_GE,
    TK_LAND, TK_LOR,
    TK_SHL, TK_SHR,
    TK_INC, TK_DEC,
    TK_PLUSEQ, TK_MINUSEQ, TK_STAREQ, TK_SLASHEQ, TK_MODEQ,
    TK_ANDEQ, TK_OREQ, TK_XOREQ, TK_SHLEQ, TK_SHREQ
};

/* =========================================================================
 * Types
 * ========================================================================= */
#define TY_VOID    0
#define TY_CHAR    1
#define TY_UCHAR   2
#define TY_INT     3
#define TY_UINT    4
#define TY_LONG    5
#define TY_ULONG   6
#define TY_STRUCT  7

typedef struct {
    uint8_t  base;        /* TY_* */
    uint8_t  ptr_depth;   /* 0 = value, 1 = T*, 2 = T**, ... */
    uint8_t  is_func_ptr; /* 1 if function pointer returning (base, ptr_depth) */
    uint8_t  is_far;      /* 1 if top-level pointer is 32-bit seg:off __far pointer */
    int16_t  struct_id;   /* >= 0 if base == TY_STRUCT */
    uint16_t array_len;   /* > 0 if 1D/2D array (outer dimension) */
    uint16_t array_len2;  /* > 0 if 2D array (inner dimension) */
} cc_type_t;

typedef struct {
    char      name[CC_NAME_LEN];
    cc_type_t type;
    uint16_t  offset;
} cc_field_t;

typedef struct {
    char     name[CC_NAME_LEN];
    uint16_t size;
    uint16_t field_start;
    uint16_t field_count;
    uint8_t  defined;
} cc_struct_t;

typedef struct {
    char      name[CC_NAME_LEN];
    cc_type_t type;
} cc_typedef_t;

/* =========================================================================
 * Symbols
 * ========================================================================= */
#define SYM_VAR    0
#define SYM_FUNC   1
#define SYM_ENUM   2

typedef struct {
    char      name[CC_NAME_LEN];
    cc_type_t type;
    uint8_t   kind;       /* SYM_VAR, SYM_FUNC, SYM_ENUM */
    uint8_t   is_static;
    uint8_t   is_extern;
    uint8_t   is_defined;
    int16_t   enum_val;        /* value if kind == SYM_ENUM */
    uint16_t  far_param_mask;  /* bit k = 1 if param k of SYM_FUNC is __far * */
    uint16_t  long_param_mask; /* bit k = 1 if param k of SYM_FUNC is 32-bit long */
} cc_gsym_t;

typedef struct {
    char      name[CC_NAME_LEN];
    cc_type_t type;
    int16_t   bp_off;     /* positive for params (+4,+6..), negative for locals (-2,-4..) */
    int16_t   static_gsym;/* >= 0 if static local backed by global symbol */
    uint8_t   scope_depth;
} cc_lsym_t;

/* =========================================================================
 * Compact Stack-Based IR (Target-Independent: 8086 now, 8080 later)
 * ========================================================================= */
enum {
    IR_NOP = 0,
    IR_CONST,        /* push 16-bit immediate (arg) */
    IR_ADDR_LOCAL,   /* push &local (BP + arg) */
    IR_ADDR_GLOBAL,  /* push &global (gsym_idx = arg) */
    IR_ADDR_STR,     /* push &__S<arg> */
    IR_LOAD8,        /* pop addr, push sign-extended int8 */
    IR_LOADU8,       /* pop addr, push zero-extended uint8 */
    IR_LOAD16,       /* pop addr, push 16-bit word */
    IR_STORE8,       /* pop val, pop addr, *(byte*)addr = val, push val */
    IR_STORE16,      /* pop val, pop addr, *(word*)addr = val, push val */
    IR_DUP,          /* dup top of stack */
    IR_SWAP,         /* swap top two words */
    IR_POP,          /* discard top of stack */
    IR_ADD, IR_SUB, IR_MUL, IR_DIV, IR_UDIV, IR_MOD, IR_UMOD,
    IR_AND, IR_OR, IR_XOR, IR_SHL, IR_SHR, IR_USHR,
    IR_NEG, IR_NOT, IR_LNOT,
    IR_SEXT8, IR_ZEXT8,
    IR_EQ, IR_NE, IR_LT, IR_LE, IR_GT, IR_GE,
    IR_ULT, IR_ULE, IR_UGT, IR_UGE,
    IR_LABEL,        /* emit .L<arg>: */
    IR_JMP,          /* jmp .L<arg> */
    IR_JZ,           /* pop val; if == 0 jmp .L<arg> */
    IR_JNZ,          /* pop val; if != 0 jmp .L<arg> */
    IR_CALL,         /* call _gsym[arg], clean arg2*2 bytes, push AX */
    IR_RET,          /* pop AX, jmp epilogue */
    IR_RET_VOID,     /* jmp epilogue */

    /* 32-bit long IR opcodes (stack layout: [sp]=lo, [sp+2]=hi; return in DX:AX) */
    IR_CONST32,      /* push 32-bit immediate (arg=lo, next ir.arg=hi) */
    IR_LOAD32,       /* pop addr, push hi then lo */
    IR_STORE32,      /* pop lo, pop hi, pop addr, store 32-bit, push hi then lo */
    IR_DUP32,        /* dup top 32-bit value */
    IR_POP32,        /* discard top 32-bit value (add sp, 4) */
    IR_SEXT16_32,    /* sign-extend 16-bit to 32-bit */
    IR_ZEXT16_32,    /* zero-extend 16-bit to 32-bit */
    IR_TRUNC32_16,   /* truncate 32-bit to 16-bit */
    IR_ADD32, IR_SUB32, IR_MUL32, IR_DIV32, IR_UDIV32, IR_MOD32, IR_UMOD32,
    IR_AND32, IR_OR32, IR_XOR32, IR_SHL32, IR_SHR32, IR_USHR32,
    IR_NEG32, IR_NOT32, IR_LNOT32,
    IR_EQ32, IR_NE32, IR_LT32, IR_LE32, IR_GT32, IR_GE32,
    IR_ULT32, IR_ULE32, IR_UGT32, IR_UGE32,
    IR_JZ32, IR_JNZ32,
    IR_CALL32,       /* call _gsym[arg], clean arg2*2 bytes, push DX then AX */
    IR_CALL_IND,     /* pop bx; call bx; clean arg2*2 bytes; push AX */
    IR_CALL_IND32,   /* pop bx; call bx; clean arg2*2 bytes; push DX then AX */
    IR_RET32,        /* pop AX, pop DX, jmp epilogue */

    /* Far pointer (32-bit seg:off) IR opcodes (stack: [sp]=off, [sp+2]=seg) */
    IR_NEAR_TO_FAR,  /* pop off; push ds; push off */
    IR_FLOAD8,       /* pop off, pop es; push sext(byte [es:off]) */
    IR_FLOADU8,      /* pop off, pop es; push zext(byte [es:off]) */
    IR_FLOAD16,      /* pop off, pop es; push word [es:off] */
    IR_FLOAD32,      /* pop off, pop es; push word [es:off+2], word [es:off] */
    IR_FSTORE8,      /* pop val, pop off, pop es; mov [es:off], al; push val */
    IR_FSTORE16,     /* pop val, pop off, pop es; mov [es:off], ax; push val */
    IR_FSTORE32,     /* pop lo, pop hi, pop off, pop es; store 32-bit; push hi, lo */
    IR_FADD_OFF,     /* pop delta16, pop off, pop seg; push seg; push (off + delta16) */
    IR_FSUB_OFF,     /* pop delta16, pop off, pop seg; push seg; push (off - delta16) */
    IR_COPY,         /* copy arg bytes from src addr (top) to dst addr (below); arg2: bit0=src_far, bit1=dst_far */
    IR_PUSH_STRUCT,  /* pop src addr (arg2=src_far), push ((arg+1)&~1) bytes onto stack */
    IR_STORE_LOCAL8, /* store byte TOS into [bp + arg], leave TOS */
    IR_STORE_LOCAL16,/* store word TOS into [bp + arg], leave TOS */
    IR_STORE_LOCAL32,/* store 32-bit TOS into [bp + arg], leave TOS */
    IR_STORE_GLOBAL8,/* store byte TOS into [_gsym[arg]], leave TOS */
    IR_STORE_GLOBAL16,/* store word TOS into [_gsym[arg]], leave TOS */
    IR_STORE_GLOBAL32 /* store 32-bit TOS into [_gsym[arg]], leave TOS */
};

typedef struct {
    uint8_t  op;
    uint8_t  arg2;   /* nargs for IR_CALL */
    int16_t  arg;    /* immediate / bp_off / sym_idx / label_id / str_id */
} cc_ir_t;

typedef struct {
    char   name[CC_NAME_LEN];
    int8_t nparams;       /* -1 = object-like, 0..6 = function-like */
    char   val[CC_MACRO_VAL_LEN];
} cc_macro_t;

typedef struct {
    uint16_t off;
    uint16_t len;
} cc_strref_t;

/* =========================================================================
 * Global Compiler State
 * ========================================================================= */
typedef struct {
    uint16_t errors;
    uint8_t  medium_model; /* 1 = -mm (far calls, retf, [bp+6] params) */
    uint8_t  target_8080;  /* 1 = -m80 (Intel 8080 / CP/M-80 .COM backend) */
    char     cur_file[CC_PATH_MAX];
    uint16_t cur_line;
    char     inc_dir[CC_PATH_MAX];

    /* Current token */
    uint8_t  tok;
    int16_t  tok_num;
    int16_t  tok_num_hi;
    uint8_t  tok_unsigned;
    uint8_t  tok_long;
    char     tok_str[128];
    uint16_t tok_str_len;

    /* Function state */
    char     cur_func_name[CC_NAME_LEN];
    cc_type_t cur_func_ret;
    uint16_t local_bytes;
    uint16_t next_label;
    uint8_t  scope_depth;

    /* Far MCB arenas */
    uint16_t seg_gsyms;
    uint16_t seg_lsyms;
    uint16_t seg_ir;
    uint16_t seg_strpool;
    uint16_t seg_macros;
    uint16_t seg_fields;

    cc_gsym_t __far  *gsyms;
    cc_lsym_t __far  *lsyms;
    cc_ir_t __far    *ir;
    char __far       *strpool;
    cc_macro_t __far *macros;
    cc_field_t __far *fields;

    uint16_t gsym_count;
    uint16_t lsym_count;
    uint16_t ir_count;
    uint16_t strpool_used;
    uint16_t str_count;
    uint16_t macro_count;
    uint16_t struct_count;
    uint16_t field_count;
    uint16_t typedef_count;

    cc_struct_t  structs[CC_MAX_STRUCTS];
    cc_typedef_t typedefs[CC_MAX_TYPEDEFS];
    cc_strref_t  strings[CC_MAX_STRINGS];

    /* Buffered ASM output writer */
    char     asm_path[CC_PATH_MAX];
} cc_state_t;

extern cc_state_t g_cc;

/* =========================================================================
 * Utilities & Output Writer (cc.c)
 * ========================================================================= */
int  cc_strlen(const char *s);
int  cc_strcmp(const char *a, const char *b);
int  cc_stricmp(const char *a, const char *b);
void cc_strcpy(char *dst, const char *src, int max_len);
void cc_error(const char *msg);
void cc_error_s(const char *msg, const char *arg);
void cc_print_uint(uint16_t v);

void asm_out_open(const char *path);
void asm_out_close(void);
void asm_out_putc(char c);
void asm_out_puts(const char *s);
void asm_out_putsf(const char __far *s);
void asm_out_int(int16_t v);
void asm_out_uint(uint16_t v);

/* =========================================================================
 * Lexer & Preprocessor (cc_lex.c)
 * ========================================================================= */
int  cc_lex_open(const char *path);
void cc_lex_next(void);
int  cc_find_macro(const char *name);
int  cc_define_macro(const char *name, const char *val);
int  cc_define_fn_macro(const char *name, int8_t nparams, const char *val);
void cc_undef_macro(const char *name);

/* =========================================================================
 * Parser & IR Emitter (cc_parse.c)
 * ========================================================================= */
uint16_t cc_type_size(cc_type_t t);
uint16_t cc_elem_size(cc_type_t t);
int      cc_type_is_unsigned(cc_type_t t);
int      cc_type_is_long(cc_type_t t);
int      cc_type_is_ptr_or_arr(cc_type_t t);
int      cc_find_gsym(const char *name);
int      cc_parse_translation_unit(void);

/* =========================================================================
 * Intel 8086 Codegen Backend (cc_x86.c)
 * ========================================================================= */
void cc_x86_emit_header(void);
void cc_x86_emit_func(const char *name, uint8_t is_static, uint16_t local_bytes);
void cc_x86_emit_global_var(const char *name, uint8_t is_static, uint16_t size,
                            int has_init, const int16_t *init_vals, const int16_t *init_hi,
                            uint16_t init_count, int init_elem_bytes, int init_str_id);
void cc_x86_emit_strings_and_externs(void);

/* Intel 8080 / CP/M-80 Codegen Backend (cc_8080.c) */
void cc_8080_emit_header(void);
void cc_8080_emit_func(const char *name, uint8_t is_static, uint16_t local_bytes);

#endif /* HOBBYOS_CC_H */
