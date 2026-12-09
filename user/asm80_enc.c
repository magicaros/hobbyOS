/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * hobbyOS Native Intel 8080 Assembler (ASM80.EXE) - Complete 8080 ISA Encoder.
 * Shares asm.c + asm_expr.c (macros, %include, expressions, HOBO v1 .O output).
 */

#include "asm.h"

typedef struct {
    const char *mn;
    uint8_t     op;
} op80_t;

static const op80_t s_ops_noarg[] = {
    { "nop",  0x00 }, { "rlc",  0x07 }, { "rrc",  0x0F }, { "ral",  0x17 },
    { "rar",  0x1F }, { "daa",  0x27 }, { "cma",  0x2F }, { "stc",  0x37 },
    { "cmc",  0x3F }, { "hlt",  0x76 },
    { "rnz",  0xC0 }, { "rz",   0xC8 }, { "ret",  0xC9 }, { "rnc",  0xD0 },
    { "rc",   0xD8 }, { "rpo",  0xE0 }, { "xthl", 0xE3 }, { "rpe",  0xE8 },
    { "pchl", 0xE9 }, { "xchg", 0xEB }, { "rp",   0xF0 }, { "di",   0xF3 },
    { "rm",   0xF8 }, { "sphl", 0xF9 }, { "ei",   0xFB },
    { 0, 0 }
};

static const op80_t s_ops_alu_r[] = {
    { "add", 0x80 }, { "adc", 0x88 }, { "sub", 0x90 }, { "sbb", 0x98 },
    { "ana", 0xA0 }, { "xra", 0xA8 }, { "ora", 0xB0 }, { "cmp", 0xB8 },
    { 0, 0 }
};

static const op80_t s_ops_imm8[] = {
    { "adi", 0xC6 }, { "aci", 0xCE }, { "sui", 0xD6 }, { "sbi", 0xDE },
    { "ani", 0xE6 }, { "xri", 0xEE }, { "ori", 0xF6 }, { "cpi", 0xFE },
    { "out", 0xD3 }, { "in",  0xDB },
    { 0, 0 }
};

static const op80_t s_ops_addr16[] = {
    { "shld", 0x22 }, { "lhld", 0x2A }, { "sta",  0x32 }, { "lda",  0x3A },
    { "jnz",  0xC2 }, { "jmp",  0xC3 }, { "cnz",  0xC4 }, { "jz",   0xCA },
    { "cz",   0xCC }, { "call", 0xCD }, { "jnc",  0xD2 }, { "cnc",  0xD4 },
    { "jc",   0xDA }, { "cc",   0xDC }, { "jpo",  0xE2 }, { "cpo",  0xE4 },
    { "jpe",  0xEA }, { "cpe",  0xEC }, { "jp",   0xF2 }, { "cp",   0xF4 },
    { "jm",   0xFA }, { "cm",   0xFC },
    { 0, 0 }
};

static int lookup_op(const op80_t *tbl, const char *mn, uint8_t *out_op) {
    int i;
    for (i = 0; tbl[i].mn; i++) {
        if (asm_stricmp(mn, tbl[i].mn) == 0) {
            *out_op = tbl[i].op;
            return 1;
        }
    }
    return 0;
}

static void trim_token(const char *src, char *dst, int max_len) {
    int k = 0, in_sq = 0, in_dq = 0;
    src = asm_skip_ws(src);
    while (*src && k < max_len - 1) {
        if (*src == '\'' && !in_dq) in_sq = !in_sq;
        else if (*src == '"' && !in_sq) in_dq = !in_dq;
        else if (*src == ';' && !in_sq && !in_dq) break;
        dst[k++] = *src++;
    }
    while (k > 0 && asm_is_space(dst[k - 1])) k--;
    dst[k] = '\0';
}

static int split_two_ops(const char *args, char *op1, int m1, char *op2, int m2) {
    const char *p = asm_skip_ws(args);
    int in_sq = 0, in_dq = 0, depth = 0, k = 0;

    op1[0] = '\0';
    op2[0] = '\0';
    if (!*p || *p == ';') return 0;

    while (*p) {
        if (*p == '\'' && !in_dq) in_sq = !in_sq;
        else if (*p == '"' && !in_sq) in_dq = !in_dq;
        else if (!in_sq && !in_dq) {
            if (*p == ';') break;
            if (*p == '(') depth++;
            else if (*p == ')' && depth > 0) depth--;
            else if (*p == ',' && depth == 0) {
                op1[k] = '\0';
                while (k > 0 && asm_is_space(op1[k - 1])) op1[--k] = '\0';
                trim_token(p + 1, op2, m2);
                return 2;
            }
        }
        if (k < m1 - 1) op1[k++] = *p;
        p++;
    }
    op1[k] = '\0';
    while (k > 0 && asm_is_space(op1[k - 1])) op1[--k] = '\0';
    return 1;
}

/* 8-bit register: B=0, C=1, D=2, E=3, H=4, L=5, M=6, A=7 */
static int parse_reg8(const char *s) {
    if (!s[0] || s[1] != '\0') return -1;
    switch (asm_toupper(s[0])) {
        case 'B': return 0;
        case 'C': return 1;
        case 'D': return 2;
        case 'E': return 3;
        case 'H': return 4;
        case 'L': return 5;
        case 'M': return 6;
        case 'A': return 7;
        default:  return -1;
    }
}

/* 16-bit register pair: B/BC=0, D/DE=1, H/HL=2, SP=3 (or PSW/AF=3 when allow_psw=1) */
static int parse_rp(const char *s, int allow_psw) {
    if (asm_stricmp(s, "b") == 0 || asm_stricmp(s, "bc") == 0) return 0;
    if (asm_stricmp(s, "d") == 0 || asm_stricmp(s, "de") == 0) return 1;
    if (asm_stricmp(s, "h") == 0 || asm_stricmp(s, "hl") == 0) return 2;
    if (!allow_psw && asm_stricmp(s, "sp") == 0) return 3;
    if (allow_psw && (asm_stricmp(s, "psw") == 0 || asm_stricmp(s, "af") == 0)) return 3;
    return -1;
}

static int emit_expr8(const char *s) {
    const char *p = s;
    asm_expr_t ex;
    if (!asm_parse_expr(&p, &ex)) {
        asm_error_s("Invalid 8-bit immediate", s);
        asm_emit8(0);
        return 0;
    }
    if (g_asm.pass == 2 && !ex.known) {
        asm_error_s("Undefined symbol in 8-bit immediate", s);
    }
    asm_emit8((uint8_t)(ex.val & 0xFF));
    return 1;
}

static int emit_expr16(const char *s) {
    const char *p = s;
    asm_expr_t ex;
    if (!asm_parse_expr(&p, &ex)) {
        asm_error_s("Invalid 16-bit expression", s);
        asm_emit16(0);
        return 0;
    }
    if (g_asm.fmt == ASM_FMT_OBJ && g_asm.pass == 2 && ex.sym_idx >= 0) {
        int16_t addend = (int16_t)(ex.val - (int16_t)g_asm.syms[ex.sym_idx].value);
        asm_emit_reloc(HOBO_REL_ABS16, ex.sym_idx, addend);
        asm_emit16(0);
        return 1;
    }
    if (g_asm.pass == 2 && !ex.known) {
        asm_error_s("Undefined symbol", s);
    }
    asm_emit16((uint16_t)ex.val);
    return 1;
}

int asm_parse_instruction(const char *mnemonic, const char *args) {
    uint8_t op;
    char o1[80], o2[80];
    int n;

    /* 0-operand instructions */
    if (lookup_op(s_ops_noarg, mnemonic, &op)) {
        asm_emit8(op);
        return 1;
    }

    n = split_two_ops(args, o1, sizeof(o1), o2, sizeof(o2));

    /* MOV dst, src */
    if (asm_stricmp(mnemonic, "mov") == 0) {
        int d, s;
        if (n != 2) { asm_error("MOV requires 2 operands"); return 0; }
        d = parse_reg8(o1);
        s = parse_reg8(o2);
        if (d < 0 || s < 0) { asm_error("Invalid register in MOV"); return 0; }
        if (d == 6 && s == 6) { asm_error("MOV M, M is illegal (encodes HLT)"); return 0; }
        asm_emit8((uint8_t)(0x40u | ((uint8_t)d << 3) | (uint8_t)s));
        return 1;
    }

    /* MVI dst, imm8 */
    if (asm_stricmp(mnemonic, "mvi") == 0) {
        int d;
        if (n != 2) { asm_error("MVI requires 2 operands"); return 0; }
        d = parse_reg8(o1);
        if (d < 0) { asm_error("Invalid register in MVI"); return 0; }
        asm_emit8((uint8_t)(0x06u | ((uint8_t)d << 3)));
        return emit_expr8(o2);
    }

    /* LXI rp, imm16 */
    if (asm_stricmp(mnemonic, "lxi") == 0) {
        int rp;
        if (n != 2) { asm_error("LXI requires 2 operands"); return 0; }
        rp = parse_rp(o1, 0);
        if (rp < 0) { asm_error("Invalid register pair in LXI (use B, D, H, SP)"); return 0; }
        asm_emit8((uint8_t)(0x01u | ((uint8_t)rp << 4)));
        return emit_expr16(o2);
    }

    /* INR / DCR r */
    if (asm_stricmp(mnemonic, "inr") == 0 || asm_stricmp(mnemonic, "dcr") == 0) {
        int r;
        uint8_t base = (asm_toupper(mnemonic[0]) == 'I') ? 0x04u : 0x05u;
        if (n != 1) { asm_error("INR/DCR requires 1 operand"); return 0; }
        r = parse_reg8(o1);
        if (r < 0) { asm_error("Invalid register in INR/DCR"); return 0; }
        asm_emit8((uint8_t)(base | ((uint8_t)r << 3)));
        return 1;
    }

    /* ALU r (ADD/ADC/SUB/SBB/ANA/XRA/ORA/CMP) */
    if (lookup_op(s_ops_alu_r, mnemonic, &op)) {
        int r;
        if (n != 1) { asm_error("ALU instruction requires 1 operand"); return 0; }
        r = parse_reg8(o1);
        if (r < 0) { asm_error("Invalid register operand"); return 0; }
        asm_emit8((uint8_t)(op | (uint8_t)r));
        return 1;
    }

    /* 8-bit immediate ops (ADI/ACI/SUI/SBI/ANI/XRI/ORI/CPI/IN/OUT) */
    if (lookup_op(s_ops_imm8, mnemonic, &op)) {
        if (n != 1) { asm_error("Instruction requires 1 immediate operand"); return 0; }
        asm_emit8(op);
        return emit_expr8(o1);
    }

    /* 16-bit address ops (JMP/Jcc/CALL/Ccc/LDA/STA/LHLD/SHLD) */
    if (lookup_op(s_ops_addr16, mnemonic, &op)) {
        if (n != 1) { asm_error("Instruction requires 1 address operand"); return 0; }
        asm_emit8(op);
        return emit_expr16(o1);
    }

    /* INX / DCX / DAD rp */
    if (asm_stricmp(mnemonic, "inx") == 0 ||
        asm_stricmp(mnemonic, "dcx") == 0 ||
        asm_stricmp(mnemonic, "dad") == 0) {
        int rp;
        uint8_t base = (asm_toupper(mnemonic[0]) == 'I') ? 0x03u :
                       (asm_toupper(mnemonic[1]) == 'C') ? 0x0Bu : 0x09u;
        if (n != 1) { asm_error("INX/DCX/DAD requires 1 operand"); return 0; }
        rp = parse_rp(o1, 0);
        if (rp < 0) { asm_error("Invalid register pair (use B, D, H, SP)"); return 0; }
        asm_emit8((uint8_t)(base | ((uint8_t)rp << 4)));
        return 1;
    }

    /* PUSH / POP rp (B, D, H, PSW) */
    if (asm_stricmp(mnemonic, "push") == 0 || asm_stricmp(mnemonic, "pop") == 0) {
        int rp;
        uint8_t base = (asm_toupper(mnemonic[1]) == 'U') ? 0xC5u : 0xC1u;
        if (n != 1) { asm_error("PUSH/POP requires 1 operand"); return 0; }
        rp = parse_rp(o1, 1);
        if (rp < 0) { asm_error("Invalid register pair in PUSH/POP (use B, D, H, PSW)"); return 0; }
        asm_emit8((uint8_t)(base | ((uint8_t)rp << 4)));
        return 1;
    }

    /* LDAX / STAX (B or D only) */
    if (asm_stricmp(mnemonic, "ldax") == 0 || asm_stricmp(mnemonic, "stax") == 0) {
        int rp;
        uint8_t base = (asm_toupper(mnemonic[0]) == 'L') ? 0x0Au : 0x02u;
        if (n != 1) { asm_error("LDAX/STAX requires 1 operand"); return 0; }
        rp = parse_rp(o1, 0);
        if (rp != 0 && rp != 1) { asm_error("LDAX/STAX only supports B or D"); return 0; }
        asm_emit8((uint8_t)(base | ((uint8_t)rp << 4)));
        return 1;
    }

    /* RST 0..7 */
    if (asm_stricmp(mnemonic, "rst") == 0) {
        const char *p = o1;
        asm_expr_t ex;
        if (n != 1 || !asm_parse_expr(&p, &ex) || ex.val < 0 || ex.val > 7) {
            asm_error("RST requires vector 0..7");
            return 0;
        }
        asm_emit8((uint8_t)(0xC7u | ((uint8_t)ex.val << 3)));
        return 1;
    }

    asm_error_s("Unknown 8080 instruction", mnemonic);
    return 0;
}
