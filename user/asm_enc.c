/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * hobbyOS Native 8086 Assembler (ASM.EXE) - Operand parser & 8086 encoder.
 */

#include "asm.h"

/* =========================================================================
 * Register Lookup Tables
 * ========================================================================= */
static const char * const s_reg8[8]  = { "al","cl","dl","bl","ah","ch","dh","bh" };
static const char * const s_reg16[8] = { "ax","cx","dx","bx","sp","bp","si","di" };
static const char * const s_sreg[4]  = { "es","cs","ss","ds" };

static int lookup_reg8(const char *s) {
    int i;
    for (i = 0; i < 8; i++) if (asm_stricmp(s, s_reg8[i]) == 0) return i;
    return -1;
}

static int lookup_reg16(const char *s) {
    int i;
    for (i = 0; i < 8; i++) if (asm_stricmp(s, s_reg16[i]) == 0) return i;
    return -1;
}

static int lookup_sreg(const char *s) {
    int i;
    for (i = 0; i < 4; i++) if (asm_stricmp(s, s_sreg[i]) == 0) return i;
    return -1;
}

static uint8_t sreg_to_prefix(int sr) {
    static const uint8_t pfx[4] = { SEG_ES, SEG_CS, SEG_SS, SEG_DS };
    return (sr >= 0 && sr < 4) ? pfx[sr] : 0;
}

/* =========================================================================
 * Relocation-aware 16-bit Emission Helpers
 * ========================================================================= */
static void emit_expr16(const asm_expr_t *e) {
    if (g_asm.fmt == ASM_FMT_OBJ && e->sym_idx >= 0) {
        int16_t addend = (int16_t)(e->val - (int16_t)g_asm.syms[e->sym_idx].value);
        asm_emit_reloc(HOBO_REL_ABS16, e->sym_idx, addend);
        asm_emit16(0);
    } else {
        asm_emit16((uint16_t)e->val);
    }
}

static void emit_rel16(const asm_expr_t *e) {
    uint16_t next_pc = (uint16_t)(asm_cur_pc() + 2u);
    if (g_asm.fmt == ASM_FMT_OBJ && e->sym_idx >= 0) {
        asm_sym_t __far *sym = &g_asm.syms[e->sym_idx];
        if ((sym->flags & HOBO_SYM_EXTERN) || sym->section != g_asm.cur_sec) {
            int16_t addend = (int16_t)(e->val - (int16_t)sym->value);
            asm_emit_reloc(HOBO_REL_REL16, e->sym_idx, addend);
            asm_emit16(0);
            return;
        }
    }
    asm_emit16((uint16_t)((int16_t)e->val - (int16_t)next_pc));
}

static void emit_rel8(const asm_expr_t *e) {
    uint16_t next_pc = (uint16_t)(asm_cur_pc() + 1u);
    int16_t diff;
    if (g_asm.fmt == ASM_FMT_OBJ && e->sym_idx >= 0) {
        asm_sym_t __far *sym = &g_asm.syms[e->sym_idx];
        if ((sym->flags & HOBO_SYM_EXTERN) || sym->section != g_asm.cur_sec) {
            int16_t addend = (int16_t)(e->val - (int16_t)sym->value);
            asm_emit_reloc(HOBO_REL_REL8, e->sym_idx, addend);
            asm_emit8(0);
            return;
        }
    }
    diff = (int16_t)(e->val - (int16_t)next_pc);
    if (g_asm.pass == 2 && e->known && (diff < -128 || diff > 127)) {
        asm_error("Short jump/branch target out of range (-128..+127)");
    }
    asm_emit8((uint8_t)(diff & 0xFF));
}

/* =========================================================================
 * ModR/M & Segment Override Emission
 * ========================================================================= */
static void emit_seg_override(const asm_op_t *op) {
    if (op->seg_ovr != SEG_NONE) {
        asm_emit8(op->seg_ovr);
    }
}

static void emit_modrm(uint8_t reg_field, const asm_op_t *rm_op) {
    uint8_t rf = (uint8_t)((reg_field & 7) << 3);

    if (rm_op->type == OP_REG8 || rm_op->type == OP_REG16) {
        asm_emit8((uint8_t)(0xC0 | rf | (rm_op->reg & 7)));
        return;
    }

    /* OP_MEM */
    if (rm_op->rm == 0xFF) {
        /* Direct [disp16] -> mod=00, rm=6 */
        asm_emit8((uint8_t)(0x00 | rf | 6));
        emit_expr16(&rm_op->disp);
        return;
    }

    if (!rm_op->has_disp || (rm_op->disp.is_const && rm_op->disp.known && rm_op->disp.val == 0)) {
        if (rm_op->rm == 6) {
            /* [bp] requires mod=01, disp8=0 */
            asm_emit8((uint8_t)(0x40 | rf | 6));
            asm_emit8(0);
        } else {
            asm_emit8((uint8_t)(0x00 | rf | (rm_op->rm & 7)));
        }
        return;
    }

    /* Phase-stable sizing: disp8 only for pure constants in [-128, 127] */
    if (rm_op->disp.is_const && rm_op->disp.known &&
        rm_op->disp.val >= -128 && rm_op->disp.val <= 127) {
        asm_emit8((uint8_t)(0x40 | rf | (rm_op->rm & 7)));
        asm_emit8((uint8_t)(rm_op->disp.val & 0xFF));
    } else {
        asm_emit8((uint8_t)(0x80 | rf | (rm_op->rm & 7)));
        emit_expr16(&rm_op->disp);
    }
}

/* =========================================================================
 * Operand Parser
 * ========================================================================= */
static int read_word_tok(const char **pp, char *buf, int max_len) {
    const char *p = asm_skip_ws(*pp);
    int k = 0;
    if (!asm_is_ident_start(*p)) return 0;
    while (asm_is_ident_char(*p)) {
        if (k < max_len - 1) buf[k++] = *p;
        p++;
    }
    buf[k] = '\0';
    *pp = p;
    return 1;
}

static int parse_mem_operand(const char **pp, asm_op_t *op) {
    const char *p = asm_skip_ws(*pp);
    int has_bx = 0, has_bp = 0, has_si = 0, has_di = 0;
    int sign = 1;
    asm_expr_t disp;
    int got_disp = 0;

    disp.val = 0;
    disp.known = 1;
    disp.is_const = 1;
    disp.sym_idx = -1;
    disp.section = HOBO_SEC_ABS;

    if (*p != '[') return 0;
    p = asm_skip_ws(p + 1);

    /* Optional segment override inside brackets: [es:bx+4] */
    {
        const char *save = p;
        char tok[16];
        if (read_word_tok(&p, tok, sizeof(tok))) {
            const char *p2 = asm_skip_ws(p);
            int sr = lookup_sreg(tok);
            if (sr >= 0 && *p2 == ':') {
                op->seg_ovr = sreg_to_prefix(sr);
                p = asm_skip_ws(p2 + 1);
            } else {
                p = save;
            }
        }
    }

    while (*p && *p != ']') {
        p = asm_skip_ws(p);
        if (*p == '+') { sign = 1; p = asm_skip_ws(p + 1); continue; }
        if (*p == '-') { sign = -1; p = asm_skip_ws(p + 1); continue; }

        /* Check if next token is an index/base register (bx, bp, si, di) */
        {
            const char *save = p;
            char tok[16];
            if (read_word_tok(&p, tok, sizeof(tok))) {
                const char *after = asm_skip_ws(p);
                int is_reg = 0;
                if (*after == ']' || *after == '+' || *after == '-') {
                    if (asm_stricmp(tok, "bx") == 0) { has_bx++; is_reg = 1; }
                    else if (asm_stricmp(tok, "bp") == 0) { has_bp++; is_reg = 1; }
                    else if (asm_stricmp(tok, "si") == 0) { has_si++; is_reg = 1; }
                    else if (asm_stricmp(tok, "di") == 0) { has_di++; is_reg = 1; }
                }
                if (is_reg) {
                    if (sign < 0) {
                        asm_error("Cannot subtract register in memory operand");
                        return 0;
                    }
                    sign = 1;
                    continue;
                }
            }
            p = save;
        }

        /* Otherwise parse a displacement expression up to + / - / ] */
        {
            asm_expr_t term;
            /* Parse primary/mul/shift/etc. using a mini slice up to ] or top-level +/-?
             * Actually, parse_expr handles + and -, so if we stop at registers, wait:
             * What if user writes [table+bx+2]? If we call asm_parse_expr, it would try
             * to parse 'bx' as a symbol! So parse term using a custom sub-buffer up to
             * any +reg/-reg or ]. Even cleaner: check if next '+' is followed by a base/index reg. */
            char sub[128];
            int k = 0;
            int paren = 0;
            while (*p && *p != ']') {
                if (*p == '(') paren++;
                else if (*p == ')') paren--;
                else if (paren == 0 && (*p == '+' || *p == '-') && k > 0) {
                    /* Peek ahead to see if next token is bx/bp/si/di */
                    const char *q = asm_skip_ws(p + 1);
                    char peek[16];
                    if (read_word_tok(&q, peek, sizeof(peek))) {
                        const char *qa = asm_skip_ws(q);
                        if ((*qa == ']' || *qa == '+' || *qa == '-') &&
                            (asm_stricmp(peek, "bx") == 0 || asm_stricmp(peek, "bp") == 0 ||
                             asm_stricmp(peek, "si") == 0 || asm_stricmp(peek, "di") == 0)) {
                            break;
                        }
                    }
                }
                if (k < (int)sizeof(sub) - 1) sub[k++] = *p;
                p++;
            }
            sub[k] = '\0';
            {
                const char *sp = sub;
                if (!asm_parse_expr(&sp, &term)) {
                    asm_error("Invalid displacement in memory operand");
                    return 0;
                }
            }
            if (sign < 0) {
                term.val = (int16_t)(-term.val);
                term.sym_idx = -1;
            }
            disp.val = (int16_t)(disp.val + term.val);
            disp.known = (uint8_t)(disp.known && term.known);
            if (!term.is_const) {
                disp.is_const = 0;
                if (term.sym_idx >= 0) {
                    disp.sym_idx = term.sym_idx;
                    disp.section = term.section;
                }
            }
            got_disp = 1;
            sign = 1;
        }
    }

    if (*p != ']') {
        asm_error("Missing ']' in memory operand");
        return 0;
    }
    *pp = p + 1;

    if ((has_bx + has_bp) > 1 || (has_si + has_di) > 1) {
        asm_error("Invalid 8086 base/index register combination");
        return 0;
    }

    op->type = OP_MEM;
    op->has_disp = (uint8_t)got_disp;
    op->disp = disp;

    if (has_bx && has_si)      op->rm = 0;
    else if (has_bx && has_di) op->rm = 1;
    else if (has_bp && has_si) op->rm = 2;
    else if (has_bp && has_di) op->rm = 3;
    else if (has_si)           op->rm = 4;
    else if (has_di)           op->rm = 5;
    else if (has_bp)           op->rm = 6;
    else if (has_bx)           op->rm = 7;
    else                       op->rm = 0xFF; /* direct [disp16] */

    return 1;
}

static int parse_operand(const char **pp, asm_op_t *op) {
    const char *p = asm_skip_ws(*pp);

    op->type     = OP_NONE;
    op->size     = SZ_NONE;
    op->reg      = 0;
    op->seg_ovr  = SEG_NONE;
    op->rm       = 0;
    op->has_disp = 0;
    op->disp.val = 0;
    op->disp.known = 1;
    op->disp.is_const = 1;
    op->disp.sym_idx = -1;
    op->disp.section = HOBO_SEC_ABS;

    if (*p == '\0' || *p == ';') return 0;

    /* Optional size/distance qualifiers: byte, word, short, near, far, ptr */
    for (;;) {
        const char *save = p;
        char tok[16];
        if (!read_word_tok(&p, tok, sizeof(tok))) break;
        if (asm_stricmp(tok, "byte") == 0)       { op->size = SZ_BYTE;  p = asm_skip_ws(p); continue; }
        if (asm_stricmp(tok, "word") == 0)       { op->size = SZ_WORD;  p = asm_skip_ws(p); continue; }
        if (asm_stricmp(tok, "short") == 0)      { op->size = SZ_SHORT; p = asm_skip_ws(p); continue; }
        if (asm_stricmp(tok, "near") == 0)       { op->size = SZ_NEAR;  p = asm_skip_ws(p); continue; }
        if (asm_stricmp(tok, "far") == 0)        { op->size = SZ_FAR;   p = asm_skip_ws(p); continue; }
        if (asm_stricmp(tok, "ptr") == 0)        { p = asm_skip_ws(p); continue; }

        /* Segment override before '[': e.g. es:[bx] */
        {
            const char *p2 = asm_skip_ws(p);
            int sr = lookup_sreg(tok);
            if (sr >= 0 && *p2 == ':') {
                op->seg_ovr = sreg_to_prefix(sr);
                p = asm_skip_ws(p2 + 1);
                break;
            }
        }
        p = save;
        break;
    }

    /* Memory operand [...] */
    if (*p == '[') {
        if (!parse_mem_operand(&p, op)) return 0;
        *pp = p;
        return 1;
    }

    /* Register operand (only if whole token is a register and not followed by expr op) */
    {
        const char *save = p;
        char tok[16];
        if (read_word_tok(&p, tok, sizeof(tok))) {
            const char *after = asm_skip_ws(p);
            if (*after == '\0' || *after == ',' || *after == ';') {
                int r = lookup_reg8(tok);
                if (r >= 0) { op->type = OP_REG8;  op->reg = (uint8_t)r; op->size = SZ_BYTE; *pp = p; return 1; }
                r = lookup_reg16(tok);
                if (r >= 0) { op->type = OP_REG16; op->reg = (uint8_t)r; op->size = SZ_WORD; *pp = p; return 1; }
                r = lookup_sreg(tok);
                if (r >= 0) { op->type = OP_SREG;  op->reg = (uint8_t)r; op->size = SZ_WORD; *pp = p; return 1; }
            }
        }
        p = save;
    }

    /* Immediate or far seg:off expression */
    if (!asm_parse_expr(&p, &op->disp)) {
        asm_error("Invalid operand");
        return 0;
    }
    p = asm_skip_ws(p);
    if (*p == ':') {
        /* Far immediate seg:off */
        op->far_seg = op->disp;
        p++;
        if (!asm_parse_expr(&p, &op->disp)) {
            asm_error("Invalid far offset");
            return 0;
        }
        op->type = OP_FARIMM;
    } else {
        op->type = OP_IMM;
    }
    *pp = p;
    return 1;
}

static int parse_operands(const char *args, asm_op_t *op1, asm_op_t *op2) {
    const char *p = asm_skip_ws(args);
    int n = 0;
    op1->type = OP_NONE;
    op2->type = OP_NONE;
    if (*p == '\0' || *p == ';') return 0;
    if (!parse_operand(&p, op1)) return -1;
    n = 1;
    p = asm_skip_ws(p);
    if (*p == ',') {
        p++;
        if (!parse_operand(&p, op2)) return -1;
        n = 2;
        p = asm_skip_ws(p);
    }
    if (*p != '\0' && *p != ';') {
        asm_error("Unexpected trailing tokens");
        return -1;
    }
    return n;
}

/* =========================================================================
 * Instruction Encoders
 * ========================================================================= */

typedef struct {
    const char *mnem;
    uint8_t     op;
} simple_op_t;

static const simple_op_t s_zero_ops[] = {
    { "nop",   0x90 }, { "hlt",   0xF4 }, { "wait",  0x9B }, { "fwait", 0x9B },
    { "clc",   0xF8 }, { "stc",   0xF9 }, { "cmc",   0xF5 },
    { "cld",   0xFC }, { "std",   0xFD }, { "cli",   0xFA },
    { "sti",   0xFB }, { "cbw",   0x98 }, { "cwd",   0x99 },
    { "aaa",   0x37 }, { "aas",   0x3F }, { "daa",   0x27 },
    { "das",   0x2F }, { "lahf",  0x9F }, { "sahf",  0x9E },
    { "pushf", 0x9C }, { "popf",  0x9D }, { "iret",  0xCF },
    { "into",  0xCE }, { "xlat",  0xD7 }, { "xlatb", 0xD7 },
    { "movsb", 0xA4 }, { "movsw", 0xA5 }, { "cmpsb", 0xA6 },
    { "cmpsw", 0xA7 }, { "scasb", 0xAE }, { "scasw", 0xAF },
    { "lodsb", 0xAC }, { "lodsw", 0xAD }, { "stosb", 0xAA },
    { "stosw", 0xAB }, { "salc",  0xD6 }, { "setalc",0xD6 },
    { 0, 0 }
};

static const simple_op_t s_jcc_ops[] = {
    { "jo",   0x70 }, { "jno",  0x71 },
    { "jb",   0x72 }, { "jnae", 0x72 }, { "jc",   0x72 },
    { "jnb",  0x73 }, { "jae",  0x73 }, { "jnc",  0x73 },
    { "jz",   0x74 }, { "je",   0x74 },
    { "jnz",  0x75 }, { "jne",  0x75 },
    { "jbe",  0x76 }, { "jna",  0x76 },
    { "jnbe", 0x77 }, { "ja",   0x77 },
    { "js",   0x78 }, { "jns",  0x79 },
    { "jp",   0x7A }, { "jpe",  0x7A },
    { "jnp",  0x7B }, { "jpo",  0x7B },
    { "jl",   0x7C }, { "jnge", 0x7C },
    { "jnl",  0x7D }, { "jge",  0x7D },
    { "jle",  0x7E }, { "jng",  0x7E },
    { "jnle", 0x7F }, { "jg",   0x7F },
    { "loopne", 0xE0 }, { "loopnz", 0xE0 },
    { "loope",  0xE1 }, { "loopz",  0xE1 },
    { "loop",   0xE2 }, { "jcxz",   0xE3 },
    { 0, 0 }
};

static const simple_op_t s_alu_ops[] = {
    { "add", 0 }, { "or",  1 }, { "adc", 2 }, { "sbb", 3 },
    { "and", 4 }, { "sub", 5 }, { "xor", 6 }, { "cmp", 7 },
    { 0, 0 }
};

static const simple_op_t s_shift_ops[] = {
    { "rol", 0 }, { "ror", 1 }, { "rcl", 2 }, { "rcr", 3 },
    { "shl", 4 }, { "sal", 4 }, { "shr", 5 }, { "sar", 7 },
    { 0, 0 }
};

static const simple_op_t s_unary_ops[] = {
    { "not", 2 }, { "neg", 3 }, { "mul", 4 },
    { "imul",5 }, { "div", 6 }, { "idiv",7 },
    { 0, 0 }
};

static int find_simple(const simple_op_t *tbl, const char *m) {
    int i;
    uint8_t c0 = (uint8_t)(m[0] | 0x20);
    for (i = 0; tbl[i].mnem; i++) {
        if ((uint8_t)(tbl[i].mnem[0] | 0x20) == c0 &&
            asm_stricmp(tbl[i].mnem, m) == 0) return tbl[i].op;
    }
    return -1;
}

static int enc_mov(const asm_op_t *d, const asm_op_t *s) {
    /* mov r/m, sreg */
    if (s->type == OP_SREG) {
        if (d->type != OP_REG16 && d->type != OP_MEM) {
            asm_error("Invalid destination for MOV from segment register");
            return 0;
        }
        emit_seg_override(d);
        asm_emit8(0x8C);
        emit_modrm(s->reg, d);
        return 1;
    }
    /* mov sreg, r/m */
    if (d->type == OP_SREG) {
        if (s->type != OP_REG16 && s->type != OP_MEM) {
            asm_error("Invalid source for MOV to segment register");
            return 0;
        }
        emit_seg_override(s);
        asm_emit8(0x8E);
        emit_modrm(d->reg, s);
        return 1;
    }
    /* mov reg8, imm */
    if (d->type == OP_REG8 && s->type == OP_IMM) {
        asm_emit8((uint8_t)(0xB0 + d->reg));
        asm_emit8((uint8_t)(s->disp.val & 0xFF));
        return 1;
    }
    /* mov reg16, imm */
    if (d->type == OP_REG16 && s->type == OP_IMM) {
        asm_emit8((uint8_t)(0xB8 + d->reg));
        emit_expr16(&s->disp);
        return 1;
    }
    /* mov mem, imm */
    if (d->type == OP_MEM && s->type == OP_IMM) {
        uint8_t sz = d->size ? d->size : s->size;
        if (sz == SZ_BYTE) {
            emit_seg_override(d);
            asm_emit8(0xC6);
            emit_modrm(0, d);
            asm_emit8((uint8_t)(s->disp.val & 0xFF));
            return 1;
        }
        if (sz == SZ_WORD) {
            emit_seg_override(d);
            asm_emit8(0xC7);
            emit_modrm(0, d);
            emit_expr16(&s->disp);
            return 1;
        }
        asm_error("MOV mem, imm requires 'byte' or 'word' size qualifier");
        return 0;
    }
    /* Short accumulator direct mem forms: mov al/ax, [disp16] and mov [disp16], al/ax */
    if (d->type == OP_REG8 && d->reg == 0 && s->type == OP_MEM && s->rm == 0xFF) {
        emit_seg_override(s);
        asm_emit8(0xA0);
        emit_expr16(&s->disp);
        return 1;
    }
    if (d->type == OP_REG16 && d->reg == 0 && s->type == OP_MEM && s->rm == 0xFF) {
        emit_seg_override(s);
        asm_emit8(0xA1);
        emit_expr16(&s->disp);
        return 1;
    }
    if (d->type == OP_MEM && d->rm == 0xFF && s->type == OP_REG8 && s->reg == 0) {
        emit_seg_override(d);
        asm_emit8(0xA2);
        emit_expr16(&d->disp);
        return 1;
    }
    if (d->type == OP_MEM && d->rm == 0xFF && s->type == OP_REG16 && s->reg == 0) {
        emit_seg_override(d);
        asm_emit8(0xA3);
        emit_expr16(&d->disp);
        return 1;
    }
    /* mov r/m, reg */
    if ((d->type == OP_REG8 || d->type == OP_MEM) && s->type == OP_REG8) {
        emit_seg_override(d);
        asm_emit8(0x88);
        emit_modrm(s->reg, d);
        return 1;
    }
    if ((d->type == OP_REG16 || d->type == OP_MEM) && s->type == OP_REG16) {
        emit_seg_override(d);
        asm_emit8(0x89);
        emit_modrm(s->reg, d);
        return 1;
    }
    /* mov reg, mem */
    if (d->type == OP_REG8 && s->type == OP_MEM) {
        emit_seg_override(s);
        asm_emit8(0x8A);
        emit_modrm(d->reg, s);
        return 1;
    }
    if (d->type == OP_REG16 && s->type == OP_MEM) {
        emit_seg_override(s);
        asm_emit8(0x8B);
        emit_modrm(d->reg, s);
        return 1;
    }
    asm_error("Invalid MOV operands");
    return 0;
}

static int enc_alu(uint8_t sub, const asm_op_t *d, const asm_op_t *s) {
    uint8_t base = (uint8_t)(sub << 3);

    /* alu r/m, reg */
    if ((d->type == OP_REG8 || d->type == OP_MEM) && s->type == OP_REG8) {
        emit_seg_override(d);
        asm_emit8((uint8_t)(base + 0));
        emit_modrm(s->reg, d);
        return 1;
    }
    if ((d->type == OP_REG16 || d->type == OP_MEM) && s->type == OP_REG16) {
        emit_seg_override(d);
        asm_emit8((uint8_t)(base + 1));
        emit_modrm(s->reg, d);
        return 1;
    }
    /* alu reg, mem */
    if (d->type == OP_REG8 && s->type == OP_MEM) {
        emit_seg_override(s);
        asm_emit8((uint8_t)(base + 2));
        emit_modrm(d->reg, s);
        return 1;
    }
    if (d->type == OP_REG16 && s->type == OP_MEM) {
        emit_seg_override(s);
        asm_emit8((uint8_t)(base + 3));
        emit_modrm(d->reg, s);
        return 1;
    }
    /* alu r/m, imm */
    if (s->type == OP_IMM) {
        if (d->type == OP_REG8 && d->reg == 0) {
            asm_emit8((uint8_t)(base + 4));
            asm_emit8((uint8_t)(s->disp.val & 0xFF));
            return 1;
        }
        if (d->type == OP_REG8 || (d->type == OP_MEM && (d->size == SZ_BYTE || s->size == SZ_BYTE))) {
            emit_seg_override(d);
            asm_emit8(0x80);
            emit_modrm(sub, d);
            asm_emit8((uint8_t)(s->disp.val & 0xFF));
            return 1;
        }
        if (d->type == OP_REG16 || (d->type == OP_MEM && (d->size == SZ_WORD || s->size == SZ_WORD))) {
            /* Sign-extended imm8 (0x83) if pure constant in [-128, 127] and not explicitly word */
            if (s->disp.is_const && s->disp.known && s->size != SZ_WORD &&
                s->disp.val >= -128 && s->disp.val <= 127) {
                emit_seg_override(d);
                asm_emit8(0x83);
                emit_modrm(sub, d);
                asm_emit8((uint8_t)(s->disp.val & 0xFF));
                return 1;
            }
            if (d->type == OP_REG16 && d->reg == 0) {
                asm_emit8((uint8_t)(base + 5));
                emit_expr16(&s->disp);
                return 1;
            }
            emit_seg_override(d);
            asm_emit8(0x81);
            emit_modrm(sub, d);
            emit_expr16(&s->disp);
            return 1;
        }
        asm_error("ALU mem, imm requires 'byte' or 'word' size qualifier");
        return 0;
    }
    asm_error("Invalid ALU operands");
    return 0;
}

static int enc_test(const asm_op_t *d, const asm_op_t *s) {
    if ((d->type == OP_REG8 || d->type == OP_MEM) && s->type == OP_REG8) {
        emit_seg_override(d);
        asm_emit8(0x84);
        emit_modrm(s->reg, d);
        return 1;
    }
    if ((d->type == OP_REG16 || d->type == OP_MEM) && s->type == OP_REG16) {
        emit_seg_override(d);
        asm_emit8(0x85);
        emit_modrm(s->reg, d);
        return 1;
    }
    if (d->type == OP_REG8 && s->type == OP_MEM) {
        emit_seg_override(s);
        asm_emit8(0x84);
        emit_modrm(d->reg, s);
        return 1;
    }
    if (d->type == OP_REG16 && s->type == OP_MEM) {
        emit_seg_override(s);
        asm_emit8(0x85);
        emit_modrm(d->reg, s);
        return 1;
    }
    if (s->type == OP_IMM) {
        if (d->type == OP_REG8 && d->reg == 0) {
            asm_emit8(0xA8);
            asm_emit8((uint8_t)(s->disp.val & 0xFF));
            return 1;
        }
        if (d->type == OP_REG16 && d->reg == 0) {
            asm_emit8(0xA9);
            emit_expr16(&s->disp);
            return 1;
        }
        if (d->type == OP_REG8 || (d->type == OP_MEM && (d->size == SZ_BYTE || s->size == SZ_BYTE))) {
            emit_seg_override(d);
            asm_emit8(0xF6);
            emit_modrm(0, d);
            asm_emit8((uint8_t)(s->disp.val & 0xFF));
            return 1;
        }
        if (d->type == OP_REG16 || (d->type == OP_MEM && (d->size == SZ_WORD || s->size == SZ_WORD))) {
            emit_seg_override(d);
            asm_emit8(0xF7);
            emit_modrm(0, d);
            emit_expr16(&s->disp);
            return 1;
        }
        asm_error("TEST mem, imm requires 'byte' or 'word'");
        return 0;
    }
    asm_error("Invalid TEST operands");
    return 0;
}

static int enc_xchg(const asm_op_t *d, const asm_op_t *s) {
    if (d->type == OP_REG16 && d->reg == 0 && s->type == OP_REG16) {
        asm_emit8((uint8_t)(0x90 + s->reg));
        return 1;
    }
    if (s->type == OP_REG16 && s->reg == 0 && d->type == OP_REG16) {
        asm_emit8((uint8_t)(0x90 + d->reg));
        return 1;
    }
    if ((d->type == OP_REG8 || d->type == OP_MEM) && s->type == OP_REG8) {
        emit_seg_override(d);
        asm_emit8(0x86);
        emit_modrm(s->reg, d);
        return 1;
    }
    if (d->type == OP_REG8 && s->type == OP_MEM) {
        emit_seg_override(s);
        asm_emit8(0x86);
        emit_modrm(d->reg, s);
        return 1;
    }
    if ((d->type == OP_REG16 || d->type == OP_MEM) && s->type == OP_REG16) {
        emit_seg_override(d);
        asm_emit8(0x87);
        emit_modrm(s->reg, d);
        return 1;
    }
    if (d->type == OP_REG16 && s->type == OP_MEM) {
        emit_seg_override(s);
        asm_emit8(0x87);
        emit_modrm(d->reg, s);
        return 1;
    }
    asm_error("Invalid XCHG operands");
    return 0;
}

static int enc_shift(uint8_t sub, const asm_op_t *d, const asm_op_t *s) {
    int is_word;
    int by_cl = 0;

    if (d->type == OP_REG8) is_word = 0;
    else if (d->type == OP_REG16) is_word = 1;
    else if (d->type == OP_MEM) {
        if (d->size == SZ_BYTE) is_word = 0;
        else if (d->size == SZ_WORD) is_word = 1;
        else { asm_error("Shift on memory requires 'byte' or 'word'"); return 0; }
    } else {
        asm_error("Invalid shift destination");
        return 0;
    }

    if (s->type == OP_REG8 && s->reg == 1) {
        by_cl = 1;
    } else if (s->type == OP_IMM && s->disp.known && s->disp.val == 1) {
        by_cl = 0;
    } else {
        asm_error("8086 shift count must be 1 or CL");
        return 0;
    }

    emit_seg_override(d);
    asm_emit8((uint8_t)((by_cl ? 0xD2 : 0xD0) | (is_word ? 1 : 0)));
    emit_modrm(sub, d);
    return 1;
}

/* =========================================================================
 * Main Instruction Dispatcher
 * ========================================================================= */
int asm_parse_instruction(const char *mnemonic, const char *args) {
    asm_op_t op1, op2;
    int n, code;

    /* Standalone or chained instruction prefixes */
    if (asm_stricmp(mnemonic, "rep") == 0 ||
        asm_stricmp(mnemonic, "repe") == 0 ||
        asm_stricmp(mnemonic, "repz") == 0 ||
        asm_stricmp(mnemonic, "repne") == 0 ||
        asm_stricmp(mnemonic, "repnz") == 0 ||
        asm_stricmp(mnemonic, "lock") == 0) {
        uint8_t pfx = 0xF3;
        const char *p = asm_skip_ws(args);
        if (asm_stricmp(mnemonic, "repne") == 0 || asm_stricmp(mnemonic, "repnz") == 0) pfx = 0xF2;
        else if (asm_stricmp(mnemonic, "lock") == 0) pfx = 0xF0;
        asm_emit8(pfx);
        if (*p && *p != ';') {
            char next_m[32];
            int k = 0;
            while (*p && !asm_is_space(*p) && *p != ';') {
                if (k < 31) next_m[k++] = *p;
                p++;
            }
            next_m[k] = '\0';
            return asm_parse_instruction(next_m, asm_skip_ws(p));
        }
        return 1;
    }

    /* Zero-operand instructions */
    code = find_simple(s_zero_ops, mnemonic);
    if (code >= 0) {
        const char *p = asm_skip_ws(args);
        if (*p && *p != ';') {
            asm_error("Instruction takes no operands");
            return 0;
        }
        asm_emit8((uint8_t)code);
        return 1;
    }

    /* Conditional jumps & loops (rel8, with 8086 Jcc near relaxation) */
    code = find_simple(s_jcc_ops, mnemonic);
    if (code >= 0) {
        n = parse_operands(args, &op1, &op2);
        if (n != 1 || op1.type != OP_IMM) {
            asm_error("Conditional jump requires a single label target");
            return 0;
        }
        /* On 8086, relax out-of-range Jcc (0x70..0x7F) or explicit 'near'
         * into 5-byte trampoline: <inv_jcc> +3 ; jmp near target */
        if (code >= 0x70 && code <= 0x7F && op1.size != SZ_SHORT) {
            int relax = 0;
            int is_ext = (op1.disp.sym_idx >= 0 &&
                          (g_asm.syms[op1.disp.sym_idx].flags & HOBO_SYM_EXTERN));
            if (op1.size == SZ_NEAR || is_ext) {
                relax = 1;
            } else if (!op1.disp.known) {
                g_asm.saw_fwd_branch = 1;
            } else if (g_asm.fmt == ASM_FMT_BIN || op1.disp.section == g_asm.cur_sec) {
                int16_t diff = (int16_t)(op1.disp.val - (int16_t)(asm_cur_pc() + 2u));
                if (diff < -128 || diff > 127) {
                    relax = 1;
                }
            } else if (g_asm.fmt == ASM_FMT_OBJ) {
                relax = 1;
            }
            if (relax) {
                asm_emit8((uint8_t)(code ^ 1));
                asm_emit8(0x03);
                asm_emit8(0xE9);
                emit_rel16(&op1.disp);
                return 1;
            }
        }
        asm_emit8((uint8_t)code);
        emit_rel8(&op1.disp);
        return 1;
    }

    /* ALU 2-operand group */
    code = find_simple(s_alu_ops, mnemonic);
    if (code >= 0) {
        n = parse_operands(args, &op1, &op2);
        if (n != 2) { asm_error("Instruction requires 2 operands"); return 0; }
        return enc_alu((uint8_t)code, &op1, &op2);
    }

    /* Shift / Rotate group */
    code = find_simple(s_shift_ops, mnemonic);
    if (code >= 0) {
        n = parse_operands(args, &op1, &op2);
        if (n != 2) { asm_error("Shift instruction requires 2 operands"); return 0; }
        return enc_shift((uint8_t)code, &op1, &op2);
    }

    /* Unary group (not, neg, mul, imul, div, idiv) */
    code = find_simple(s_unary_ops, mnemonic);
    if (code >= 0) {
        int is_word;
        n = parse_operands(args, &op1, &op2);
        if (n != 1) { asm_error("Unary instruction requires 1 operand"); return 0; }
        if (op1.type == OP_REG8) is_word = 0;
        else if (op1.type == OP_REG16) is_word = 1;
        else if (op1.type == OP_MEM) {
            if (op1.size == SZ_BYTE) is_word = 0;
            else if (op1.size == SZ_WORD) is_word = 1;
            else { asm_error("Memory operand requires 'byte' or 'word'"); return 0; }
        } else {
            asm_error("Invalid operand for unary instruction");
            return 0;
        }
        emit_seg_override(&op1);
        asm_emit8((uint8_t)(is_word ? 0xF7 : 0xF6));
        emit_modrm((uint8_t)code, &op1);
        return 1;
    }

    /* MOV */
    if (asm_stricmp(mnemonic, "mov") == 0) {
        n = parse_operands(args, &op1, &op2);
        if (n != 2) { asm_error("MOV requires 2 operands"); return 0; }
        return enc_mov(&op1, &op2);
    }

    /* TEST */
    if (asm_stricmp(mnemonic, "test") == 0) {
        n = parse_operands(args, &op1, &op2);
        if (n != 2) { asm_error("TEST requires 2 operands"); return 0; }
        return enc_test(&op1, &op2);
    }

    /* XCHG */
    if (asm_stricmp(mnemonic, "xchg") == 0) {
        n = parse_operands(args, &op1, &op2);
        if (n != 2) { asm_error("XCHG requires 2 operands"); return 0; }
        return enc_xchg(&op1, &op2);
    }

    /* PUSH */
    if (asm_stricmp(mnemonic, "push") == 0) {
        n = parse_operands(args, &op1, &op2);
        if (n != 1) { asm_error("PUSH requires 1 operand"); return 0; }
        if (op1.type == OP_REG16) {
            asm_emit8((uint8_t)(0x50 + op1.reg));
            return 1;
        }
        if (op1.type == OP_SREG) {
            static const uint8_t sop[4] = { 0x06, 0x0E, 0x16, 0x1E };
            asm_emit8(sop[op1.reg]);
            return 1;
        }
        if (op1.type == OP_MEM) {
            emit_seg_override(&op1);
            asm_emit8(0xFF);
            emit_modrm(6, &op1);
            return 1;
        }
        asm_error("Invalid PUSH operand (8086 does not support PUSH imm)");
        return 0;
    }

    /* POP */
    if (asm_stricmp(mnemonic, "pop") == 0) {
        n = parse_operands(args, &op1, &op2);
        if (n != 1) { asm_error("POP requires 1 operand"); return 0; }
        if (op1.type == OP_REG16) {
            asm_emit8((uint8_t)(0x58 + op1.reg));
            return 1;
        }
        if (op1.type == OP_SREG) {
            static const uint8_t sop[4] = { 0x07, 0x0F, 0x17, 0x1F };
            if (op1.reg == 1) { asm_error("Cannot POP CS"); return 0; }
            asm_emit8(sop[op1.reg]);
            return 1;
        }
        if (op1.type == OP_MEM) {
            emit_seg_override(&op1);
            asm_emit8(0x8F);
            emit_modrm(0, &op1);
            return 1;
        }
        asm_error("Invalid POP operand");
        return 0;
    }

    /* INC / DEC */
    if (asm_stricmp(mnemonic, "inc") == 0 || asm_stricmp(mnemonic, "dec") == 0) {
        int is_dec = (asm_stricmp(mnemonic, "dec") == 0);
        n = parse_operands(args, &op1, &op2);
        if (n != 1) { asm_error("INC/DEC requires 1 operand"); return 0; }
        if (op1.type == OP_REG16) {
            asm_emit8((uint8_t)((is_dec ? 0x48 : 0x40) + op1.reg));
            return 1;
        }
        if (op1.type == OP_REG8 || (op1.type == OP_MEM && op1.size == SZ_BYTE)) {
            emit_seg_override(&op1);
            asm_emit8(0xFE);
            emit_modrm((uint8_t)(is_dec ? 1 : 0), &op1);
            return 1;
        }
        if (op1.type == OP_MEM && op1.size == SZ_WORD) {
            emit_seg_override(&op1);
            asm_emit8(0xFF);
            emit_modrm((uint8_t)(is_dec ? 1 : 0), &op1);
            return 1;
        }
        asm_error("INC/DEC memory operand requires 'byte' or 'word'");
        return 0;
    }

    /* JMP */
    if (asm_stricmp(mnemonic, "jmp") == 0) {
        n = parse_operands(args, &op1, &op2);
        if (n != 1) { asm_error("JMP requires 1 operand"); return 0; }
        if (op1.type == OP_FARIMM) {
            asm_emit8(0xEA);
            emit_expr16(&op1.disp);
            emit_expr16(&op1.far_seg);
            return 1;
        }
        if (op1.type == OP_IMM) {
            if (op1.size == SZ_FAR) {
                asm_emit8(0xEA);
                emit_expr16(&op1.disp);
                if (g_asm.fmt == ASM_FMT_OBJ && op1.disp.sym_idx >= 0) {
                    asm_emit_reloc(HOBO_REL_SEG16, op1.disp.sym_idx, 0);
                }
                asm_emit16(0);
            } else if (op1.size == SZ_SHORT) {
                asm_emit8(0xEB);
                emit_rel8(&op1.disp);
            } else {
                int use_short = 0;
                if (g_asm.opt_short_jmp && op1.size != SZ_NEAR) {
                    int is_ext = (op1.disp.sym_idx >= 0 &&
                                  (g_asm.syms[op1.disp.sym_idx].flags & HOBO_SYM_EXTERN));
                    if (!op1.disp.known) {
                        g_asm.saw_fwd_branch = 1;
                    } else if (!is_ext &&
                               (g_asm.fmt == ASM_FMT_BIN || op1.disp.section == g_asm.cur_sec)) {
                        int16_t diff = (int16_t)(op1.disp.val - (int16_t)(asm_cur_pc() + 2u));
                        if (diff >= -128 && diff <= 127) {
                            use_short = 1;
                        }
                    }
                }
                if (use_short) {
                    asm_emit8(0xEB);
                    emit_rel8(&op1.disp);
                } else {
                    asm_emit8(0xE9);
                    emit_rel16(&op1.disp);
                }
            }
            return 1;
        }
        if (op1.type == OP_REG16 || op1.type == OP_MEM) {
            emit_seg_override(&op1);
            asm_emit8(0xFF);
            emit_modrm((uint8_t)(op1.size == SZ_FAR ? 5 : 4), &op1);
            return 1;
        }
        asm_error("Invalid JMP operand");
        return 0;
    }

    /* CALL */
    if (asm_stricmp(mnemonic, "call") == 0) {
        n = parse_operands(args, &op1, &op2);
        if (n != 1) { asm_error("CALL requires 1 operand"); return 0; }
        if (op1.type == OP_FARIMM) {
            asm_emit8(0x9A);
            emit_expr16(&op1.disp);
            emit_expr16(&op1.far_seg);
            return 1;
        }
        if (op1.type == OP_IMM) {
            if (op1.size == SZ_FAR) {
                asm_emit8(0x9A);
                emit_expr16(&op1.disp);
                if (g_asm.fmt == ASM_FMT_OBJ && op1.disp.sym_idx >= 0) {
                    asm_emit_reloc(HOBO_REL_SEG16, op1.disp.sym_idx, 0);
                }
                asm_emit16(0);
            } else {
                asm_emit8(0xE8);
                emit_rel16(&op1.disp);
            }
            return 1;
        }
        if (op1.type == OP_REG16 || op1.type == OP_MEM) {
            emit_seg_override(&op1);
            asm_emit8(0xFF);
            emit_modrm((uint8_t)(op1.size == SZ_FAR ? 3 : 2), &op1);
            return 1;
        }
        asm_error("Invalid CALL operand");
        return 0;
    }

    /* RET / RETN / RETF */
    if (asm_stricmp(mnemonic, "ret") == 0 ||
        asm_stricmp(mnemonic, "retn") == 0 ||
        asm_stricmp(mnemonic, "retf") == 0) {
        int is_far = (asm_stricmp(mnemonic, "retf") == 0);
        n = parse_operands(args, &op1, &op2);
        if (n == 0) {
            asm_emit8((uint8_t)(is_far ? 0xCB : 0xC3));
            return 1;
        }
        if (n == 1 && op1.type == OP_IMM) {
            asm_emit8((uint8_t)(is_far ? 0xCA : 0xC2));
            asm_emit16((uint16_t)op1.disp.val);
            return 1;
        }
        asm_error("Invalid RET operand");
        return 0;
    }

    /* INT */
    if (asm_stricmp(mnemonic, "int") == 0) {
        n = parse_operands(args, &op1, &op2);
        if (n != 1 || op1.type != OP_IMM) {
            asm_error("INT requires an immediate vector number");
            return 0;
        }
        if (op1.disp.is_const && op1.disp.known && op1.disp.val == 3) {
            asm_emit8(0xCC);
        } else {
            asm_emit8(0xCD);
            asm_emit8((uint8_t)(op1.disp.val & 0xFF));
        }
        return 1;
    }

    /* AAM / AAD (optional base immediate, default 10) */
    if (asm_stricmp(mnemonic, "aam") == 0 || asm_stricmp(mnemonic, "aad") == 0) {
        uint8_t op = (uint8_t)(asm_stricmp(mnemonic, "aam") == 0 ? 0xD4 : 0xD5);
        n = parse_operands(args, &op1, &op2);
        asm_emit8(op);
        if (n == 0) {
            asm_emit8(0x0A);
            return 1;
        }
        if (n == 1 && op1.type == OP_IMM) {
            asm_emit8((uint8_t)(op1.disp.val & 0xFF));
            return 1;
        }
        asm_error("Invalid AAM/AAD operand");
        return 0;
    }

    /* LEA / LDS / LES */
    if (asm_stricmp(mnemonic, "lea") == 0 ||
        asm_stricmp(mnemonic, "lds") == 0 ||
        asm_stricmp(mnemonic, "les") == 0) {
        uint8_t op = 0x8D;
        if (asm_stricmp(mnemonic, "lds") == 0) op = 0xC5;
        else if (asm_stricmp(mnemonic, "les") == 0) op = 0xC4;
        n = parse_operands(args, &op1, &op2);
        if (n != 2 || op1.type != OP_REG16 || op2.type != OP_MEM) {
            asm_error("LEA/LDS/LES requires reg16, [mem]");
            return 0;
        }
        emit_seg_override(&op2);
        asm_emit8(op);
        emit_modrm(op1.reg, &op2);
        return 1;
    }

    /* IN */
    if (asm_stricmp(mnemonic, "in") == 0) {
        n = parse_operands(args, &op1, &op2);
        if (n != 2) { asm_error("IN requires 2 operands"); return 0; }
        if (op1.type == OP_REG8 && op1.reg == 0) {
            if (op2.type == OP_IMM) {
                asm_emit8(0xE4);
                asm_emit8((uint8_t)(op2.disp.val & 0xFF));
                return 1;
            }
            if (op2.type == OP_REG16 && op2.reg == 2) {
                asm_emit8(0xEC);
                return 1;
            }
        }
        if (op1.type == OP_REG16 && op1.reg == 0) {
            if (op2.type == OP_IMM) {
                asm_emit8(0xE5);
                asm_emit8((uint8_t)(op2.disp.val & 0xFF));
                return 1;
            }
            if (op2.type == OP_REG16 && op2.reg == 2) {
                asm_emit8(0xED);
                return 1;
            }
        }
        asm_error("Invalid IN operands (expected AL/AX, imm8/DX)");
        return 0;
    }

    /* OUT */
    if (asm_stricmp(mnemonic, "out") == 0) {
        n = parse_operands(args, &op1, &op2);
        if (n != 2) { asm_error("OUT requires 2 operands"); return 0; }
        if (op2.type == OP_REG8 && op2.reg == 0) {
            if (op1.type == OP_IMM) {
                asm_emit8(0xE6);
                asm_emit8((uint8_t)(op1.disp.val & 0xFF));
                return 1;
            }
            if (op1.type == OP_REG16 && op1.reg == 2) {
                asm_emit8(0xEE);
                return 1;
            }
        }
        if (op2.type == OP_REG16 && op2.reg == 0) {
            if (op1.type == OP_IMM) {
                asm_emit8(0xE7);
                asm_emit8((uint8_t)(op1.disp.val & 0xFF));
                return 1;
            }
            if (op1.type == OP_REG16 && op1.reg == 2) {
                asm_emit8(0xEF);
                return 1;
            }
        }
        asm_error("Invalid OUT operands (expected imm8/DX, AL/AX)");
        return 0;
    }

    /* Minimal 8087 FPU control/init instructions */
    if (asm_stricmp(mnemonic, "fninit") == 0 || asm_stricmp(mnemonic, "finit") == 0) {
        if (asm_stricmp(mnemonic, "finit") == 0) asm_emit8(0x9B);
        asm_emit8(0xDB);
        asm_emit8(0xE3);
        return 1;
    }
    if (asm_stricmp(mnemonic, "fnclex") == 0 || asm_stricmp(mnemonic, "fclex") == 0) {
        if (asm_stricmp(mnemonic, "fclex") == 0) asm_emit8(0x9B);
        asm_emit8(0xDB);
        asm_emit8(0xE2);
        return 1;
    }
    if (asm_stricmp(mnemonic, "fnstsw") == 0 || asm_stricmp(mnemonic, "fstsw") == 0) {
        n = parse_operands(args, &op1, &op2);
        if (n != 1 || op1.type != OP_MEM) {
            asm_error("FNSTSW/FSTSW requires a memory operand [mem16]");
            return 0;
        }
        if (asm_stricmp(mnemonic, "fstsw") == 0) asm_emit8(0x9B);
        emit_seg_override(&op1);
        asm_emit8(0xDD);
        emit_modrm(7, &op1);
        return 1;
    }
    if (asm_stricmp(mnemonic, "fnstcw") == 0 || asm_stricmp(mnemonic, "fstcw") == 0) {
        n = parse_operands(args, &op1, &op2);
        if (n != 1 || op1.type != OP_MEM) {
            asm_error("FNSTCW/FSTCW requires a memory operand [mem16]");
            return 0;
        }
        if (asm_stricmp(mnemonic, "fstcw") == 0) asm_emit8(0x9B);
        emit_seg_override(&op1);
        asm_emit8(0xD9);
        emit_modrm(7, &op1);
        return 1;
    }
    if (asm_stricmp(mnemonic, "fldcw") == 0) {
        n = parse_operands(args, &op1, &op2);
        if (n != 1 || op1.type != OP_MEM) {
            asm_error("FLDCW requires a memory operand [mem16]");
            return 0;
        }
        emit_seg_override(&op1);
        asm_emit8(0xD9);
        emit_modrm(5, &op1);
        return 1;
    }

    asm_error_s("Unknown instruction", mnemonic);
    return 0;
}
