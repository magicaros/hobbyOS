/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * hobbyOS Native 8086 Assembler (ASM.EXE) - Shared definitions & HOBO v1 format.
 */

#ifndef HOBBYOS_ASM_H
#define HOBBYOS_ASM_H

#include "hobbyos.h"

/* =========================================================================
 * HOBO v1 Relocatable Object Format (.O)
 * ========================================================================= */
#define HOBO_MAGIC_0 'H'
#define HOBO_MAGIC_1 'O'
#define HOBO_MAGIC_2 'B'
#define HOBO_MAGIC_3 'O'
#define HOBO_VERSION 1

#define HOBO_SEC_TEXT 0
#define HOBO_SEC_DATA 1
#define HOBO_SEC_BSS  2
#define HOBO_SEC_ABS  0xFF

#define HOBO_SYM_LOCAL  0x00
#define HOBO_SYM_GLOBAL 0x01
#define HOBO_SYM_EXTERN 0x02

#define HOBO_REL_ABS16  1   /* 16-bit absolute offset */
#define HOBO_REL_REL16  2   /* 16-bit PC-relative displacement */
#define HOBO_REL_REL8   3   /* 8-bit PC-relative displacement */
#define HOBO_REL_SEG16  4   /* 16-bit segment fixup */

#pragma pack(push, 1)
typedef struct {
    char     magic[4];      /* "HOBO" */
    uint16_t version;       /* 1 */
    uint16_t flags;         /* 0 */
    uint16_t text_size;     /* bytes of .text */
    uint16_t data_size;     /* bytes of .data */
    uint16_t bss_size;      /* bytes of .bss */
    uint16_t sym_count;     /* number of hobo_sym_t records */
    uint16_t rel_count;     /* number of hobo_rel_t records */
    uint16_t strtab_size;   /* bytes of string table */
    uint16_t reserved[3];
} hobo_header_t;

typedef struct {
    uint16_t name_off;      /* offset into string table */
    uint16_t value;         /* offset in section or abs value */
    uint8_t  section;       /* HOBO_SEC_* */
    uint8_t  flags;         /* HOBO_SYM_* */
    uint16_t reserved;
} hobo_sym_t;

typedef struct {
    uint16_t offset;        /* byte offset in section to patch */
    uint16_t sym_idx;       /* index into symbol table */
    uint8_t  section;       /* HOBO_SEC_TEXT or HOBO_SEC_DATA */
    uint8_t  type;          /* HOBO_REL_* */
    int16_t  addend;        /* signed addend */
} hobo_rel_t;

/* =========================================================================
 * HLIB v1 Static Library Archive Format (.LIB)
 * ========================================================================= */
#define HLIB_MAGIC_0   'H'
#define HLIB_MAGIC_1   'L'
#define HLIB_MAGIC_2   'I'
#define HLIB_MAGIC_3   'B'
#define HLIB_VERSION   1
#define HLIB_NAME_LEN  16

typedef struct {
    char     magic[4];      /* "HLIB" */
    uint16_t version;       /* 1 */
    uint16_t flags;         /* 0 */
    uint16_t member_count;  /* number of hlib_member_t entries */
    uint16_t sym_count;     /* number of hlib_sym_t entries */
    uint32_t dir_off;       /* file offset of hlib_member_t[member_count] */
    uint32_t sym_off;       /* file offset of hlib_sym_t[sym_count] */
    uint16_t strtab_size;   /* byte size of symbol string table after sym table */
    uint16_t reserved;
} hlib_header_t;

typedef struct {
    char     name[HLIB_NAME_LEN]; /* null-terminated member name */
    uint32_t offset;              /* file offset of raw HOBO v1 .O blob */
    uint32_t size;                /* byte size of HOBO v1 .O blob */
} hlib_member_t;

typedef struct {
    uint16_t name_off;      /* offset into archive symbol string table */
    uint16_t member_idx;    /* index into hlib_member_t[] */
} hlib_sym_t;
#pragma pack(pop)

/* =========================================================================
 * Assembler Limits & Formats
 * ========================================================================= */
#define ASM_FMT_BIN       0
#define ASM_FMT_OBJ       1

#define ASM_MAX_SYMS          3072
#define ASM_SYM_POOL          32768u
#define ASM_MAX_RELS          4096
#define ASM_MAX_MACROS        192
#define ASM_MAX_MLMACROS      64
#define ASM_MLMACRO_POOL      8192u
#define ASM_MAX_MLMACRO_DEPTH 8
#define ASM_MAX_MLMACRO_ARGS  9
#define ASM_MLMACRO_ARG_LEN   64
#define ASM_MAX_COND_DEPTH    16
#define ASM_MAX_INCLUDES      6
#define ASM_SYM_NAME_LEN      48
#define ASM_MACRO_NAME        24
#define ASM_MACRO_VAL         64
#define ASM_LINE_MAX          256
#define ASM_PATH_MAX          64

#define ASM_TEXT_MAX      49152u  /* 48 KB max .text / .bin output */
#define ASM_DATA_MAX      16384u  /* 16 KB max .data output */

/* Internal symbol table entry (stored in far MCB segment) */
typedef struct {
    uint16_t name_off;      /* offset into g_asm.sym_names pool */
    uint16_t value;
    uint8_t  section;       /* HOBO_SEC_* */
    uint8_t  flags;         /* HOBO_SYM_* */
    uint8_t  defined;       /* 1 if defined */
    uint8_t  is_equ;        /* 1 if pure constant EQU */
    uint16_t obj_idx;       /* index in exported HOBO symtab */
    int16_t  next_hash;     /* next symbol index in hash bucket (-1 = end) */
} asm_sym_t;

/* Internal %define macro entry (stored in far MCB segment) */
typedef struct {
    char name[ASM_MACRO_NAME];
    char value[ASM_MACRO_VAL];
} asm_macro_t;

/* Internal multi-line %macro entry (stored in far MCB segment) */
typedef struct {
    char     name[ASM_MACRO_NAME];
    uint8_t  nparams;
    uint8_t  flags;
    uint16_t body_off;
    uint16_t body_len;
} asm_mlmacro_t;

/* Evaluated expression result */
typedef struct {
    int16_t  val;           /* 16-bit value (or addend if relocatable) */
    uint8_t  known;         /* 1 if resolved on current pass */
    uint8_t  is_const;      /* 1 if pure numeric constant (no labels) */
    int16_t  sym_idx;       /* >= 0 if references a relocatable symbol */
    uint8_t  section;       /* section of referenced symbol */
} asm_expr_t;

/* Operand types */
#define OP_NONE    0
#define OP_REG8    1
#define OP_REG16   2
#define OP_SREG    3
#define OP_MEM     4
#define OP_IMM     5
#define OP_FARIMM  6        /* seg:off literal */

/* Size qualifiers */
#define SZ_NONE    0
#define SZ_BYTE    1
#define SZ_WORD    2
#define SZ_SHORT   3
#define SZ_NEAR    4
#define SZ_FAR     5

/* Segment override codes (0 = none) */
#define SEG_NONE   0
#define SEG_ES     0x26
#define SEG_CS     0x2E
#define SEG_SS     0x36
#define SEG_DS     0x3E

typedef struct {
    uint8_t    type;        /* OP_* */
    uint8_t    size;        /* SZ_* */
    uint8_t    reg;         /* 0..7 for reg8/reg16, 0..3 for sreg */
    uint8_t    seg_ovr;     /* SEG_* override */
    uint8_t    rm;          /* 0..7 for OP_MEM (or 0xFF if direct [disp16]) */
    uint8_t    has_disp;    /* 1 if memory operand has displacement */
    asm_expr_t disp;        /* displacement or immediate or far offset */
    asm_expr_t far_seg;     /* far segment for OP_FARIMM */
} asm_op_t;

/* Global assembler state */
typedef struct {
    uint8_t  fmt;           /* ASM_FMT_BIN or ASM_FMT_OBJ */
    uint8_t  pass;          /* 1 (sizing) or 2 (emit) */
    uint8_t  sizing_pass;   /* 1..5 converging sizing iteration */
    uint8_t  opt_short_jmp; /* 1 = shrink in-range jmp to EB rel8 (default) */
    uint8_t  label_shifted; /* 1 if any label address changed during sizing */
    uint8_t  saw_fwd_branch;/* 1 if Pass 1 saw an unresolved forward branch */
    uint8_t  verbose;
    uint8_t  cur_sec;       /* HOBO_SEC_TEXT, DATA, BSS */
    uint16_t org;           /* ORG base address (bin mode) */
    uint16_t org_set;
    uint16_t sec_pos[3];    /* current offset in TEXT, DATA, BSS */
    uint16_t sec_size[3];   /* final sizes after pass 1 */
    uint16_t line_pc;       /* PC at start of current statement ($) */

    uint16_t errors;
    uint16_t warnings;
    char     cur_file[ASM_PATH_MAX];
    uint16_t cur_line;
    char     last_global_label[ASM_SYM_NAME_LEN];

    /* Far MCB buffers */
    uint16_t seg_text;
    uint16_t seg_data;
    uint16_t seg_syms;
    uint16_t seg_sympool;
    uint16_t seg_rels;
    uint16_t seg_macros;
    uint16_t seg_mlmacros;
    uint16_t seg_mlpool;

    uint8_t __far       *buf_text;
    uint8_t __far       *buf_data;
    asm_sym_t __far     *syms;
    char __far          *sym_names;
    hobo_rel_t __far    *rels;
    asm_macro_t __far   *macros;
    asm_mlmacro_t __far *mlmacros;
    char __far          *mlmacro_pool;

    uint16_t sym_count;
    uint16_t sym_pool_used;
    uint16_t rel_count;
    uint16_t macro_count;
    uint16_t mlmacro_count;
    uint16_t mlmacro_pool_used;

    /* Listing capture for current line */
    uint8_t  do_list;
    uint8_t  list_bytes[16];
    uint8_t  list_nbytes;
    uint16_t list_addr;
    uint8_t  list_sec;
} asm_state_t;

extern asm_state_t g_asm;

/* =========================================================================
 * Utility & Diagnostics (asm.c)
 * ========================================================================= */
void asm_error(const char *msg);
void asm_error_s(const char *msg, const char *arg);
void asm_emit8(uint8_t b);
void asm_emit16(uint16_t w);
void asm_emit_reloc(uint8_t type, int16_t sym_idx, int16_t addend);
uint16_t asm_cur_pc(void);

/* String helpers (freestanding, no libc) */
int  asm_strlen(const char *s);
int  asm_strcmp(const char *a, const char *b);
int  asm_stricmp(const char *a, const char *b);
int  asm_strnicmp(const char *a, const char *b, int n);
void asm_strcpy(char *dst, const char *src, int max_len);
char asm_toupper(char c);
int  asm_is_space(char c);
int  asm_is_alpha(char c);
int  asm_is_digit(char c);
int  asm_is_alnum(char c);
int  asm_is_ident_start(char c);
int  asm_is_ident_char(char c);
void asm_print_uint(uint16_t v);
void asm_print_hex16(uint16_t v);
void asm_print_hex8(uint8_t v);

/* =========================================================================
 * Symbols, Macros, and Expressions (asm_expr.c)
 * ========================================================================= */
const char *asm_skip_ws(const char *p);
void asm_symtab_init(void);
int  asm_find_sym(const char *name);
int  asm_add_sym(const char *name);
void asm_expand_local(const char *name, char *out, int max_len);
int  asm_define_macro(const char *name, const char *val);
int  asm_find_macro(const char *name);
void asm_undef_macro(const char *name);
void asm_expand_macros(const char *src, char *dst, int max_len);
int  asm_find_mlmacro(const char *name);
int  asm_begin_mlmacro(const char *name, uint8_t nparams);
int  asm_append_mlmacro_line(int idx, const char *line);
int  asm_parse_expr(const char **pp, asm_expr_t *out);

/* =========================================================================
 * Operand Parser & 8086 Instruction Encoder (asm_enc.c)
 * ========================================================================= */
int  asm_parse_instruction(const char *mnemonic, const char *args);

#endif /* HOBBYOS_ASM_H */
