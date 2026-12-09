/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * hobbyOS Native 8086 Debugger (DEBUG.BIN) - Intel 8086 Unassembler.
 */

#include "debug.h"

static const char * const s_reg8[8]  = { "al","cl","dl","bl","ah","ch","dh","bh" };
static const char * const s_reg16[8] = { "ax","cx","dx","bx","sp","bp","si","di" };
static const char * const s_sreg[4]  = { "es","cs","ss","ds" };
static const char * const s_rm16[8]  = { "bx+si","bx+di","bp+si","bp+di","si","di","bp","bx" };
static const char * const s_alu[8]   = { "add","or","adc","sbb","and","sub","xor","cmp" };
static const char * const s_shift[8] = { "rol","ror","rcl","rcr","shl","shr","sal","sar" };
static const char * const s_jcc[16]  = {
    "jo","jno","jb","jae","je","jne","jbe","ja",
    "js","jns","jp","jnp","jl","jge","jle","jg"
};
static const char * const s_grp3[8]  = { "test","test","not","neg","mul","imul","div","idiv" };

typedef struct {
    char    *buf;
    uint16_t pos;
    uint16_t max_len;
} dbuf_t;

static void d_putc(dbuf_t *b, char c) {
    if (b->pos + 1u < b->max_len) {
        b->buf[b->pos++] = c;
        b->buf[b->pos] = '\0';
    }
}

static void d_puts(dbuf_t *b, const char *s) {
    while (*s) d_putc(b, *s++);
}

static void d_hex_nib(dbuf_t *b, uint8_t n) {
    n &= 0x0Fu;
    d_putc(b, (char)(n < 10 ? ('0' + n) : ('A' + n - 10)));
}

static void d_hex8(dbuf_t *b, uint8_t v) {
    d_hex_nib(b, (uint8_t)(v >> 4));
    d_hex_nib(b, v);
}

static void d_hex16(dbuf_t *b, uint16_t v) {
    d_hex8(b, (uint8_t)(v >> 8));
    d_hex8(b, (uint8_t)(v & 0xFFu));
}

static uint8_t peek8(uint16_t seg, uint16_t off) {
    return *((const volatile uint8_t __far *)MK_FP(seg, off));
}

static uint16_t peek16(uint16_t seg, uint16_t off) {
    uint16_t lo = peek8(seg, off);
    uint16_t hi = peek8(seg, (uint16_t)(off + 1u));
    return (uint16_t)(lo | (hi << 8));
}

static void fmt_rm(dbuf_t *b, uint16_t seg, uint16_t *poff,
                   uint8_t modrm, int is_word, const char *seg_pfx, int show_size) {
    uint8_t mod = (uint8_t)((modrm >> 6) & 3u);
    uint8_t rm  = (uint8_t)(modrm & 7u);

    if (mod == 3u) {
        d_puts(b, is_word ? s_reg16[rm] : s_reg8[rm]);
        return;
    }
    if (show_size == 1) d_puts(b, is_word ? "word [" : "byte [");
    else if (show_size == 2) d_puts(b, "far [");
    else d_putc(b, '[');

    if (seg_pfx) {
        d_puts(b, seg_pfx);
        d_putc(b, ':');
    }

    if (mod == 0u && rm == 6u) {
        uint16_t d16 = peek16(seg, *poff);
        *poff = (uint16_t)(*poff + 2u);
        d_hex16(b, d16);
    } else {
        d_puts(b, s_rm16[rm]);
        if (mod == 1u) {
            int8_t d8 = (int8_t)peek8(seg, (*poff)++);
            if (d8 < 0) {
                d_putc(b, '-');
                d_hex8(b, (uint8_t)(-d8));
            } else if (d8 > 0) {
                d_putc(b, '+');
                d_hex8(b, (uint8_t)d8);
            }
        } else if (mod == 2u) {
            uint16_t d16 = peek16(seg, *poff);
            *poff = (uint16_t)(*poff + 2u);
            d_putc(b, '+');
            d_hex16(b, d16);
        }
    }
    d_putc(b, ']');
}

static void fmt_modrm_pair(dbuf_t *b, uint16_t seg, uint16_t *poff,
                           uint8_t modrm, int is_word, int reg_is_dst, const char *seg_pfx) {
    uint8_t reg = (uint8_t)((modrm >> 3) & 7u);
    if (reg_is_dst) {
        d_puts(b, is_word ? s_reg16[reg] : s_reg8[reg]);
        d_puts(b, ", ");
        fmt_rm(b, seg, poff, modrm, is_word, seg_pfx, 0);
    } else {
        fmt_rm(b, seg, poff, modrm, is_word, seg_pfx, 0);
        d_puts(b, ", ");
        d_puts(b, is_word ? s_reg16[reg] : s_reg8[reg]);
    }
}

static void fmt_rel8(dbuf_t *b, uint16_t seg, uint16_t *poff) {
    int8_t d = (int8_t)peek8(seg, (*poff)++);
    uint16_t tgt = (uint16_t)(*poff + (int16_t)d);
    d_hex16(b, tgt);
}

static void fmt_rel16(dbuf_t *b, uint16_t seg, uint16_t *poff) {
    uint16_t d = peek16(seg, *poff);
    *poff = (uint16_t)(*poff + 2u);
    d_hex16(b, (uint16_t)(*poff + d));
}

uint16_t dbg_disasm(uint16_t seg, uint16_t off, char *out, uint16_t max_len) {
    dbuf_t b;
    uint16_t start = off;
    const char *seg_pfx = 0;
    uint8_t op, modrm, reg;
    int rep_pfx = 0; /* 1=repnz, 2=repz */
    int pfx_cnt = 0;

    b.buf = out;
    b.pos = 0;
    b.max_len = max_len;
    if (max_len > 0) out[0] = '\0';

    /* Decode prefixes (max 4 to avoid runaway) */
    while (pfx_cnt < 4) {
        op = peek8(seg, off);
        if (op == 0x26)      { seg_pfx = "es"; off++; pfx_cnt++; }
        else if (op == 0x2E) { seg_pfx = "cs"; off++; pfx_cnt++; }
        else if (op == 0x36) { seg_pfx = "ss"; off++; pfx_cnt++; }
        else if (op == 0x3E) { seg_pfx = "ds"; off++; pfx_cnt++; }
        else if (op == 0xF0) { d_puts(&b, "lock "); off++; pfx_cnt++; }
        else if (op == 0xF2) { rep_pfx = 1; off++; pfx_cnt++; }
        else if (op == 0xF3) { rep_pfx = 2; off++; pfx_cnt++; }
        else break;
    }

    if (rep_pfx == 1) d_puts(&b, "repne ");
    else if (rep_pfx == 2) d_puts(&b, "rep ");

    op = peek8(seg, off++);

    /* 00..3F: ALU ops + segment push/pop + DAA/DAS/AAA/AAS */
    if (op < 0x40u) {
        uint8_t grp = (uint8_t)((op >> 3) & 7u);
        uint8_t sub = (uint8_t)(op & 7u);
        if (sub <= 3u) {
            modrm = peek8(seg, off++);
            d_puts(&b, s_alu[grp]); d_putc(&b, ' ');
            fmt_modrm_pair(&b, seg, &off, modrm, (sub & 1u) != 0, (sub & 2u) != 0, seg_pfx);
            return (uint16_t)(off - start);
        }
        if (sub == 4u) {
            d_puts(&b, s_alu[grp]); d_puts(&b, " al, ");
            d_hex8(&b, peek8(seg, off++));
            return (uint16_t)(off - start);
        }
        if (sub == 5u) {
            uint16_t imm = peek16(seg, off); off = (uint16_t)(off + 2u);
            d_puts(&b, s_alu[grp]); d_puts(&b, " ax, ");
            d_hex16(&b, imm);
            return (uint16_t)(off - start);
        }
        if (op == 0x06) { d_puts(&b, "push es"); return (uint16_t)(off - start); }
        if (op == 0x07) { d_puts(&b, "pop es");  return (uint16_t)(off - start); }
        if (op == 0x0E) { d_puts(&b, "push cs"); return (uint16_t)(off - start); }
        if (op == 0x16) { d_puts(&b, "push ss"); return (uint16_t)(off - start); }
        if (op == 0x17) { d_puts(&b, "pop ss");  return (uint16_t)(off - start); }
        if (op == 0x1E) { d_puts(&b, "push ds"); return (uint16_t)(off - start); }
        if (op == 0x1F) { d_puts(&b, "pop ds");  return (uint16_t)(off - start); }
        if (op == 0x27) { d_puts(&b, "daa");     return (uint16_t)(off - start); }
        if (op == 0x2F) { d_puts(&b, "das");     return (uint16_t)(off - start); }
        if (op == 0x37) { d_puts(&b, "aaa");     return (uint16_t)(off - start); }
        if (op == 0x3F) { d_puts(&b, "aas");     return (uint16_t)(off - start); }
    }

    /* 40..5F: INC/DEC/PUSH/POP reg16 */
    if (op >= 0x40u && op <= 0x47u) { d_puts(&b, "inc ");  d_puts(&b, s_reg16[op & 7u]); return (uint16_t)(off - start); }
    if (op >= 0x48u && op <= 0x4Fu) { d_puts(&b, "dec ");  d_puts(&b, s_reg16[op & 7u]); return (uint16_t)(off - start); }
    if (op >= 0x50u && op <= 0x57u) { d_puts(&b, "push "); d_puts(&b, s_reg16[op & 7u]); return (uint16_t)(off - start); }
    if (op >= 0x58u && op <= 0x5Fu) { d_puts(&b, "pop ");  d_puts(&b, s_reg16[op & 7u]); return (uint16_t)(off - start); }

    /* 70..7F: Jcc rel8 */
    if (op >= 0x70u && op <= 0x7Fu) {
        d_puts(&b, s_jcc[op & 0x0Fu]); d_putc(&b, ' ');
        fmt_rel8(&b, seg, &off);
        return (uint16_t)(off - start);
    }

    /* 80..83: ALU r/m, imm */
    if (op >= 0x80u && op <= 0x83u) {
        int is_word = (op & 1u) != 0;
        modrm = peek8(seg, off++);
        reg = (uint8_t)((modrm >> 3) & 7u);
        d_puts(&b, s_alu[reg]); d_putc(&b, ' ');
        fmt_rm(&b, seg, &off, modrm, is_word, seg_pfx, 1);
        d_puts(&b, ", ");
        if (op == 0x81u) {
            uint16_t imm = peek16(seg, off); off = (uint16_t)(off + 2u);
            d_hex16(&b, imm);
        } else if (op == 0x83u) {
            int8_t s8 = (int8_t)peek8(seg, off++);
            if (s8 < 0) { d_putc(&b, '-'); d_hex8(&b, (uint8_t)(-s8)); }
            else        { d_hex8(&b, (uint8_t)s8); }
        } else {
            d_hex8(&b, peek8(seg, off++));
        }
        return (uint16_t)(off - start);
    }

    /* 84..8F: TEST, XCHG, MOV, LEA, POP r/m16 */
    if (op == 0x84u || op == 0x85u) {
        modrm = peek8(seg, off++);
        d_puts(&b, "test ");
        fmt_modrm_pair(&b, seg, &off, modrm, op == 0x85u, 0, seg_pfx);
        return (uint16_t)(off - start);
    }
    if (op == 0x86u || op == 0x87u) {
        modrm = peek8(seg, off++);
        d_puts(&b, "xchg ");
        fmt_modrm_pair(&b, seg, &off, modrm, op == 0x87u, 1, seg_pfx);
        return (uint16_t)(off - start);
    }
    if (op >= 0x88u && op <= 0x8Bu) {
        modrm = peek8(seg, off++);
        d_puts(&b, "mov ");
        fmt_modrm_pair(&b, seg, &off, modrm, (op & 1u) != 0, (op & 2u) != 0, seg_pfx);
        return (uint16_t)(off - start);
    }
    if (op == 0x8Cu) {
        modrm = peek8(seg, off++);
        reg = (uint8_t)((modrm >> 3) & 3u);
        d_puts(&b, "mov ");
        fmt_rm(&b, seg, &off, modrm, 1, seg_pfx, 0);
        d_puts(&b, ", "); d_puts(&b, s_sreg[reg]);
        return (uint16_t)(off - start);
    }
    if (op == 0x8Du) {
        modrm = peek8(seg, off++);
        reg = (uint8_t)((modrm >> 3) & 7u);
        d_puts(&b, "lea "); d_puts(&b, s_reg16[reg]); d_puts(&b, ", ");
        fmt_rm(&b, seg, &off, modrm, 1, seg_pfx, 0);
        return (uint16_t)(off - start);
    }
    if (op == 0x8Eu) {
        modrm = peek8(seg, off++);
        reg = (uint8_t)((modrm >> 3) & 3u);
        d_puts(&b, "mov "); d_puts(&b, s_sreg[reg]); d_puts(&b, ", ");
        fmt_rm(&b, seg, &off, modrm, 1, seg_pfx, 0);
        return (uint16_t)(off - start);
    }
    if (op == 0x8Fu) {
        modrm = peek8(seg, off++);
        d_puts(&b, "pop ");
        fmt_rm(&b, seg, &off, modrm, 1, seg_pfx, 1);
        return (uint16_t)(off - start);
    }

    /* 90..9F: NOP, XCHG ax,reg16, CBW, CWD, CALL far, WAIT, PUSHF/POPF, SAHF/LAHF */
    if (op == 0x90u) { d_puts(&b, "nop"); return (uint16_t)(off - start); }
    if (op >= 0x91u && op <= 0x97u) { d_puts(&b, "xchg ax, "); d_puts(&b, s_reg16[op & 7u]); return (uint16_t)(off - start); }
    if (op == 0x98u) { d_puts(&b, "cbw");   return (uint16_t)(off - start); }
    if (op == 0x99u) { d_puts(&b, "cwd");   return (uint16_t)(off - start); }
    if (op == 0x9Au) {
        uint16_t ip = peek16(seg, off);
        uint16_t cs = peek16(seg, (uint16_t)(off + 2u));
        off = (uint16_t)(off + 4u);
        d_puts(&b, "call "); d_hex16(&b, cs); d_putc(&b, ':'); d_hex16(&b, ip);
        return (uint16_t)(off - start);
    }
    if (op == 0x9Bu) { d_puts(&b, "wait");  return (uint16_t)(off - start); }
    if (op == 0x9Cu) { d_puts(&b, "pushf"); return (uint16_t)(off - start); }
    if (op == 0x9Du) { d_puts(&b, "popf");  return (uint16_t)(off - start); }
    if (op == 0x9Eu) { d_puts(&b, "sahf");  return (uint16_t)(off - start); }
    if (op == 0x9Fu) { d_puts(&b, "lahf");  return (uint16_t)(off - start); }

    /* A0..AF: MOV moffs, string ops, TEST al/ax, imm */
    if (op >= 0xA0u && op <= 0xA3u) {
        uint16_t addr = peek16(seg, off); off = (uint16_t)(off + 2u);
        d_puts(&b, "mov ");
        if (op <= 0xA1u) {
            d_puts(&b, op == 0xA0u ? "al, [" : "ax, [");
            if (seg_pfx) { d_puts(&b, seg_pfx); d_putc(&b, ':'); }
            d_hex16(&b, addr); d_putc(&b, ']');
        } else {
            d_putc(&b, '[');
            if (seg_pfx) { d_puts(&b, seg_pfx); d_putc(&b, ':'); }
            d_hex16(&b, addr);
            d_puts(&b, op == 0xA2u ? "], al" : "], ax");
        }
        return (uint16_t)(off - start);
    }
    if (op == 0xA4u) { d_puts(&b, "movsb"); return (uint16_t)(off - start); }
    if (op == 0xA5u) { d_puts(&b, "movsw"); return (uint16_t)(off - start); }
    if (op == 0xA6u) { d_puts(&b, "cmpsb"); return (uint16_t)(off - start); }
    if (op == 0xA7u) { d_puts(&b, "cmpsw"); return (uint16_t)(off - start); }
    if (op == 0xA8u) { d_puts(&b, "test al, "); d_hex8(&b, peek8(seg, off++)); return (uint16_t)(off - start); }
    if (op == 0xA9u) { uint16_t imm = peek16(seg, off); off = (uint16_t)(off + 2u); d_puts(&b, "test ax, "); d_hex16(&b, imm); return (uint16_t)(off - start); }
    if (op == 0xAAu) { d_puts(&b, "stosb"); return (uint16_t)(off - start); }
    if (op == 0xABu) { d_puts(&b, "stosw"); return (uint16_t)(off - start); }
    if (op == 0xACu) { d_puts(&b, "lodsb"); return (uint16_t)(off - start); }
    if (op == 0xADu) { d_puts(&b, "lodsw"); return (uint16_t)(off - start); }
    if (op == 0xAEu) { d_puts(&b, "scasb"); return (uint16_t)(off - start); }
    if (op == 0xAFu) { d_puts(&b, "scasw"); return (uint16_t)(off - start); }

    /* B0..BF: MOV reg, imm */
    if (op >= 0xB0u && op <= 0xB7u) {
        d_puts(&b, "mov "); d_puts(&b, s_reg8[op & 7u]); d_puts(&b, ", ");
        d_hex8(&b, peek8(seg, off++));
        return (uint16_t)(off - start);
    }
    if (op >= 0xB8u && op <= 0xBFu) {
        uint16_t imm = peek16(seg, off); off = (uint16_t)(off + 2u);
        d_puts(&b, "mov "); d_puts(&b, s_reg16[op & 7u]); d_puts(&b, ", ");
        d_hex16(&b, imm);
        return (uint16_t)(off - start);
    }

    /* C2..CF: RET, LES, LDS, MOV r/m, imm, RETF, INT, INTO, IRET */
    if (op == 0xC2u) { uint16_t imm = peek16(seg, off); off = (uint16_t)(off + 2u); d_puts(&b, "ret "); d_hex16(&b, imm); return (uint16_t)(off - start); }
    if (op == 0xC3u) { d_puts(&b, "ret"); return (uint16_t)(off - start); }
    if (op == 0xC4u || op == 0xC5u) {
        modrm = peek8(seg, off++);
        reg = (uint8_t)((modrm >> 3) & 7u);
        d_puts(&b, op == 0xC4u ? "les " : "lds ");
        d_puts(&b, s_reg16[reg]); d_puts(&b, ", ");
        fmt_rm(&b, seg, &off, modrm, 1, seg_pfx, 0);
        return (uint16_t)(off - start);
    }
    if (op == 0xC6u || op == 0xC7u) {
        int is_word = (op == 0xC7u);
        modrm = peek8(seg, off++);
        d_puts(&b, "mov ");
        fmt_rm(&b, seg, &off, modrm, is_word, seg_pfx, 1);
        d_puts(&b, ", ");
        if (is_word) { uint16_t imm = peek16(seg, off); off = (uint16_t)(off + 2u); d_hex16(&b, imm); }
        else         { d_hex8(&b, peek8(seg, off++)); }
        return (uint16_t)(off - start);
    }
    if (op == 0xCAu) { uint16_t imm = peek16(seg, off); off = (uint16_t)(off + 2u); d_puts(&b, "retf "); d_hex16(&b, imm); return (uint16_t)(off - start); }
    if (op == 0xCBu) { d_puts(&b, "retf"); return (uint16_t)(off - start); }
    if (op == 0xCCu) { d_puts(&b, "int 3"); return (uint16_t)(off - start); }
    if (op == 0xCDu) { d_puts(&b, "int "); d_hex8(&b, peek8(seg, off++)); return (uint16_t)(off - start); }
    if (op == 0xCEu) { d_puts(&b, "into"); return (uint16_t)(off - start); }
    if (op == 0xCFu) { d_puts(&b, "iret"); return (uint16_t)(off - start); }

    /* D0..D3: Shifts/rotates */
    if (op >= 0xD0u && op <= 0xD3u) {
        int is_word = (op & 1u) != 0;
        modrm = peek8(seg, off++);
        reg = (uint8_t)((modrm >> 3) & 7u);
        d_puts(&b, s_shift[reg]); d_putc(&b, ' ');
        fmt_rm(&b, seg, &off, modrm, is_word, seg_pfx, 1);
        d_puts(&b, (op & 2u) ? ", cl" : ", 1");
        return (uint16_t)(off - start);
    }
    if (op == 0xD4u) { off++; d_puts(&b, "aam"); return (uint16_t)(off - start); }
    if (op == 0xD5u) { off++; d_puts(&b, "aad"); return (uint16_t)(off - start); }
    if (op == 0xD7u) { d_puts(&b, "xlat"); return (uint16_t)(off - start); }

    /* E0..EF: LOOP, JCXZ, IN/OUT, CALL/JMP */
    if (op == 0xE0u) { d_puts(&b, "loopne "); fmt_rel8(&b, seg, &off); return (uint16_t)(off - start); }
    if (op == 0xE1u) { d_puts(&b, "loope ");  fmt_rel8(&b, seg, &off); return (uint16_t)(off - start); }
    if (op == 0xE2u) { d_puts(&b, "loop ");   fmt_rel8(&b, seg, &off); return (uint16_t)(off - start); }
    if (op == 0xE3u) { d_puts(&b, "jcxz ");   fmt_rel8(&b, seg, &off); return (uint16_t)(off - start); }
    if (op == 0xE4u) { d_puts(&b, "in al, "); d_hex8(&b, peek8(seg, off++)); return (uint16_t)(off - start); }
    if (op == 0xE5u) { d_puts(&b, "in ax, "); d_hex8(&b, peek8(seg, off++)); return (uint16_t)(off - start); }
    if (op == 0xE6u) { d_puts(&b, "out "); d_hex8(&b, peek8(seg, off++)); d_puts(&b, ", al"); return (uint16_t)(off - start); }
    if (op == 0xE7u) { d_puts(&b, "out "); d_hex8(&b, peek8(seg, off++)); d_puts(&b, ", ax"); return (uint16_t)(off - start); }
    if (op == 0xE8u) { d_puts(&b, "call "); fmt_rel16(&b, seg, &off); return (uint16_t)(off - start); }
    if (op == 0xE9u) { d_puts(&b, "jmp ");  fmt_rel16(&b, seg, &off); return (uint16_t)(off - start); }
    if (op == 0xEAu) {
        uint16_t ip = peek16(seg, off);
        uint16_t cs = peek16(seg, (uint16_t)(off + 2u));
        off = (uint16_t)(off + 4u);
        d_puts(&b, "jmp "); d_hex16(&b, cs); d_putc(&b, ':'); d_hex16(&b, ip);
        return (uint16_t)(off - start);
    }
    if (op == 0xEBu) { d_puts(&b, "jmp "); fmt_rel8(&b, seg, &off); return (uint16_t)(off - start); }
    if (op == 0xECu) { d_puts(&b, "in al, dx");  return (uint16_t)(off - start); }
    if (op == 0xEDu) { d_puts(&b, "in ax, dx");  return (uint16_t)(off - start); }
    if (op == 0xEEu) { d_puts(&b, "out dx, al"); return (uint16_t)(off - start); }
    if (op == 0xEFu) { d_puts(&b, "out dx, ax"); return (uint16_t)(off - start); }

    /* F4..FF: HLT, CMC, Group 3, Flags, Group 4/5 */
    if (op == 0xF4u) { d_puts(&b, "hlt"); return (uint16_t)(off - start); }
    if (op == 0xF5u) { d_puts(&b, "cmc"); return (uint16_t)(off - start); }
    if (op == 0xF6u || op == 0xF7u) {
        int is_word = (op == 0xF7u);
        modrm = peek8(seg, off++);
        reg = (uint8_t)((modrm >> 3) & 7u);
        d_puts(&b, s_grp3[reg]); d_putc(&b, ' ');
        fmt_rm(&b, seg, &off, modrm, is_word, seg_pfx, 1);
        if (reg <= 1u) {
            d_puts(&b, ", ");
            if (is_word) { uint16_t imm = peek16(seg, off); off = (uint16_t)(off + 2u); d_hex16(&b, imm); }
            else         { d_hex8(&b, peek8(seg, off++)); }
        }
        return (uint16_t)(off - start);
    }
    if (op == 0xF8u) { d_puts(&b, "clc"); return (uint16_t)(off - start); }
    if (op == 0xF9u) { d_puts(&b, "stc"); return (uint16_t)(off - start); }
    if (op == 0xFAu) { d_puts(&b, "cli"); return (uint16_t)(off - start); }
    if (op == 0xFBu) { d_puts(&b, "sti"); return (uint16_t)(off - start); }
    if (op == 0xFCu) { d_puts(&b, "cld"); return (uint16_t)(off - start); }
    if (op == 0xFDu) { d_puts(&b, "std"); return (uint16_t)(off - start); }
    if (op == 0xFEu) {
        modrm = peek8(seg, off++);
        reg = (uint8_t)((modrm >> 3) & 7u);
        if (reg <= 1u) {
            d_puts(&b, reg == 0 ? "inc " : "dec ");
            fmt_rm(&b, seg, &off, modrm, 0, seg_pfx, 1);
            return (uint16_t)(off - start);
        }
    }
    if (op == 0xFFu) {
        modrm = peek8(seg, off++);
        reg = (uint8_t)((modrm >> 3) & 7u);
        if (reg == 0u)      { d_puts(&b, "inc ");  fmt_rm(&b, seg, &off, modrm, 1, seg_pfx, 1); return (uint16_t)(off - start); }
        else if (reg == 1u) { d_puts(&b, "dec ");  fmt_rm(&b, seg, &off, modrm, 1, seg_pfx, 1); return (uint16_t)(off - start); }
        else if (reg == 2u) { d_puts(&b, "call "); fmt_rm(&b, seg, &off, modrm, 1, seg_pfx, 0); return (uint16_t)(off - start); }
        else if (reg == 3u) { d_puts(&b, "call "); fmt_rm(&b, seg, &off, modrm, 1, seg_pfx, 2); return (uint16_t)(off - start); }
        else if (reg == 4u) { d_puts(&b, "jmp ");  fmt_rm(&b, seg, &off, modrm, 1, seg_pfx, 0); return (uint16_t)(off - start); }
        else if (reg == 5u) { d_puts(&b, "jmp ");  fmt_rm(&b, seg, &off, modrm, 1, seg_pfx, 2); return (uint16_t)(off - start); }
        else if (reg == 6u) { d_puts(&b, "push "); fmt_rm(&b, seg, &off, modrm, 1, seg_pfx, 1); return (uint16_t)(off - start); }
    }

    /* Fallback: db xx */
    d_puts(&b, "db ");
    d_hex8(&b, op);
    return (uint16_t)(off - start);
}

/* Returns 1 if instruction at seg:off should be stepped over by 'p' (CALL, INT, LOOP, REP*) */
int dbg_is_step_over(uint16_t seg, uint16_t off, uint16_t *out_next_off) {
    char tmp[48];
    uint16_t len = dbg_disasm(seg, off, tmp, sizeof(tmp));
    uint8_t op = peek8(seg, off);
    int is_over = 0;

    if (op == 0xF2u || op == 0xF3u) {
        is_over = 1; /* REP / REPNE */
    } else if (op == 0xE8u || op == 0x9Au || op == 0xCDu || op == 0xCCu || op == 0xCEu ||
               op == 0xE0u || op == 0xE1u || op == 0xE2u) {
        is_over = 1; /* CALL near/far, INT, LOOP* */
    } else if (op == 0xFFu) {
        uint8_t reg = (uint8_t)((peek8(seg, (uint16_t)(off + 1u)) >> 3) & 7u);
        if (reg == 2u || reg == 3u) is_over = 1; /* CALL r/m16 or CALL far */
    }
    if (is_over && out_next_off) {
        *out_next_off = (uint16_t)(off + len);
    }
    return is_over;
}
