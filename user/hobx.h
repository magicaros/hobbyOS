/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Internal definitions for HOBX (hobbyOS 16-bit 286 Protected-Mode Extender).
 */

#ifndef HOBX_INTERNAL_H
#define HOBX_INTERNAL_H

#include "hobbyos.h"

/* GDT Selectors (Ring 0 = RPL 0, Ring 3 = RPL 3) */
#define GDT_NULL_SEL      0x00
#define GDT_R0_CS_SEL     0x08  /* Ring 0 extender _TEXT */
#define GDT_R0_DS_SEL     0x10  /* Ring 0 extender DGROUP */
#define GDT_TSS_SEL       0x18  /* 286 TSS (44 bytes) */
#define GDT_LDT_SEL       0x20  /* App LDT */
#define GDT_BDA_R0_SEL    0x28  /* BDA 0x00400 (Ring 0 R/W) */
#define GDT_BDA_R3_SEL    0x33  /* BDA 0x00400 (Ring 3 R/W, idx 6 | RPL 3) */
#define GDT_CGA_R3_SEL    0x3B  /* CGA 0xB8000 (Ring 3 R/W, idx 7 | RPL 3) */
#define GDT_VGA_R3_SEL    0x43  /* VGA 0xA0000 (Ring 3 R/W, idx 8 | RPL 3) */
#define GDT_COUNT         9

/* LDT capacity (up to 128 selectors = up to 8 MB in 64 KB chunks; expandable) */
#define HOBX_MAX_LDT      256
#define HOBX_IDT_COUNT    96    /* Vectors 0x00..0x5F */

/* 286 Descriptor Access Bytes */
#define DESC_R0_CODE      0x9A  /* P=1, DPL=0, S=1, Code R/X */
#define DESC_R0_DATA      0x92  /* P=1, DPL=0, S=1, Data R/W */
#define DESC_R3_CODE      0xFA  /* P=1, DPL=3, S=1, Code R/X */
#define DESC_R3_DATA      0xF2  /* P=1, DPL=3, S=1, Data R/W */
#define DESC_TSS_AVAIL    0x81  /* P=1, DPL=0, S=0, Available 286 TSS */
#define DESC_LDT          0x82  /* P=1, DPL=0, S=0, LDT */
#define DESC_INT286_R0    0x86  /* P=1, DPL=0, S=0, 286 Interrupt Gate */
#define DESC_INT286_R3    0xE6  /* P=1, DPL=3, S=0, 286 Interrupt Gate */

/* Exit reasons from Protected Mode back to hobx.c */
#define HOBX_EXIT_NONE    0
#define HOBX_EXIT_NORMAL  1     /* App called INT 0x21 AH=0x00 (SYS_EXIT) */
#define HOBX_EXIT_FAULT   2     /* CPU exception (#GP, #SS, #UD, #DE, etc.) */

/* Conventional RAM bounce buffer size for syscall marshaling */
#define HOBX_BOUNCE_SIZE  4096

/* Maximum NE segments supported */
#define HOBX_MAX_NE_SEGS  64

#pragma pack(push, 1)

/* 8-byte 80286 Segment / System Descriptor */
typedef struct {
    uint16_t limit;
    uint16_t base_lo;
    uint8_t  base_hi;
    uint8_t  access;
    uint16_t reserved;          /* Must be 0 on 286 (and keeps 386+ 16-bit) */
} desc286_t;

/* 8-byte 80286 Interrupt / Trap Gate Descriptor */
typedef struct {
    uint16_t offset;
    uint16_t selector;
    uint8_t  word_count;        /* 0 for interrupt gates */
    uint8_t  access;
    uint16_t reserved;
} gate286_t;

/* 6-byte GDTR / IDTR pseudo-descriptor */
typedef struct {
    uint16_t limit;
    uint16_t base_lo;
    uint8_t  base_hi;
    uint8_t  reserved;
} dtr286_t;

/* 44-byte 80286 Task State Segment (TSS) */
typedef struct {
    uint16_t back_link;
    uint16_t sp0;
    uint16_t ss0;
    uint16_t sp1;
    uint16_t ss1;
    uint16_t sp2;
    uint16_t ss2;
    uint16_t ip;
    uint16_t flags;
    uint16_t ax, cx, dx, bx;
    uint16_t sp, bp, si, di;
    uint16_t es, cs, ss, ds;
    uint16_t ldt;
} tss286_t;

/* Register frame pushed by Ring 0 INT 0x21 / 0x31 / 0x33 & exception stubs */
typedef struct {
    uint16_t es;
    uint16_t ds;
    uint16_t di;
    uint16_t si;
    uint16_t bp;
    uint16_t bx;
    uint16_t dx;
    uint16_t cx;
    uint16_t ax;
    uint16_t vec;
    uint16_t err_code;
    uint16_t ip;
    uint16_t cs;
    uint16_t flags;
    uint16_t sp3;               /* Valid when (cs & 3) == 3 */
    uint16_t ss3;               /* Valid when (cs & 3) == 3 */
} pm_regs_t;

/* Register block for real-mode interrupt reflection */
typedef struct {
    uint16_t ax;
    uint16_t bx;
    uint16_t cx;
    uint16_t dx;
    uint16_t si;
    uint16_t di;
    uint16_t bp;
    uint16_t ds;
    uint16_t es;
    uint16_t flags;
} rm_regs_t;

/* Standard MS-DOS MZ header prefix (first 64 bytes) */
typedef struct {
    uint16_t e_magic;           /* 0x5A4D ('MZ') */
    uint16_t e_cblp;
    uint16_t e_cp;
    uint16_t e_crlc;
    uint16_t e_cparhdr;
    uint16_t e_minalloc;
    uint16_t e_maxalloc;
    uint16_t e_ss;
    uint16_t e_sp;
    uint16_t e_csum;
    uint16_t e_ip;
    uint16_t e_cs;
    uint16_t e_lfarlc;
    uint16_t e_ovno;
    uint16_t e_res[4];
    uint16_t e_oemid;
    uint16_t e_oeminfo;
    uint16_t e_res2[10];
    uint32_t e_lfanew;          /* File offset to NE header */
} mz_hdr64_t;

/* Standard 16-bit NE (New Executable) Header (64 bytes) */
typedef struct {
    uint16_t ne_magic;          /* 0x454E ('NE') */
    uint8_t  ne_ver;
    uint8_t  ne_rev;
    uint16_t ne_enttab;
    uint16_t ne_cbenttab;
    uint32_t ne_crc;
    uint16_t ne_flags;
    uint16_t ne_autodata;       /* 1-based DGROUP segment index */
    uint16_t ne_heap;
    uint16_t ne_stack;
    uint16_t ne_ip;
    uint16_t ne_cs;             /* 1-based entry CS segment index */
    uint16_t ne_sp;
    uint16_t ne_ss;             /* 1-based entry SS segment index */
    uint16_t ne_cseg;           /* Number of segments */
    uint16_t ne_cmod;
    uint16_t ne_cbnrestab;
    uint16_t ne_segtab;         /* Offset to segment table (from NE hdr) */
    uint16_t ne_rsrctab;
    uint16_t ne_restab;
    uint16_t ne_modtab;
    uint16_t ne_imptab;
    uint32_t ne_nrestab;
    uint16_t ne_cmovent;
    uint16_t ne_align;          /* Sector alignment shift count */
    uint16_t ne_cres;
    uint8_t  ne_exetyp;
    uint8_t  ne_flagsothers;
    uint16_t ne_pretthunks;
    uint16_t ne_psegrefbytes;
    uint16_t ne_swaparea;
    uint16_t ne_expver;
} ne_hdr_t;

typedef struct {
    uint16_t sector;            /* File offset = (uint32_t)sector << ne_align */
    uint16_t length;            /* File bytes (0 = 65536 if sector != 0) */
    uint16_t flags;             /* bit 0: DATA, bit 8: HAS_RELOCS */
    uint16_t minalloc;          /* Memory bytes (0 = 65536 if needed) */
} ne_seg_t;

typedef struct {
    uint8_t  src_type;          /* low 4 bits: 0=LOBYTE, 2=SEG, 3=FAR, 5=OFF */
    uint8_t  flags;             /* bits 0..1: 0=INTERNALREF; bit 2: ADDITIVE */
    uint16_t offset;
    uint8_t  target_seg;        /* 1-based target segment */
    uint8_t  reserved;
    uint16_t target_off;
} ne_reloc_t;

#pragma pack(pop)

/* Shared globals defined in hobx_pm.asm */
extern desc286_t  hobx_gdt[GDT_COUNT];
extern desc286_t  hobx_ldt[HOBX_MAX_LDT];
extern gate286_t  hobx_idt[HOBX_IDT_COUNT];
extern tss286_t   hobx_tss;
extern dtr286_t   hobx_gdtr;
extern dtr286_t   hobx_idtr;
extern uint8_t    hobx_bounce[HOBX_BOUNCE_SIZE];

extern uint8_t    hobx_is_386;
extern uint8_t    hobx_exit_reason;
extern uint8_t    hobx_exit_code;
extern pm_regs_t  hobx_fault_regs;
extern uint16_t   hobx_r0_cs_rm;
extern uint16_t   hobx_r0_ds_rm;

/* Assembly routines in hobx_pm.asm */
extern int        hobx_xms_detect(void);
extern uint16_t   hobx_xms_query_largest(uint16_t *total_free_kb);
extern uint16_t   hobx_xms_alloc(uint16_t size_kb);
extern int        hobx_xms_lock(uint16_t handle, uint32_t *phys_addr);
extern int        hobx_xms_unlock(uint16_t handle);
extern int        hobx_xms_free(uint16_t handle);
extern int        hobx_xms_move(const os_xms_move_t *req);
extern int        hobx_xms_enable_a20(void);

extern void       hobx_init_idt_gates(void);
extern void       hobx_run_ring3(uint16_t cs3, uint16_t ip3,
                                 uint16_t ss3, uint16_t sp3,
                                 uint16_t ds3);
extern void       hobx_leave_pm(void);
extern void       hobx_rm_int(uint8_t int_no, rm_regs_t *regs);

extern int        hobx_copy_from_sel(void *dst_near, uint16_t src_sel,
                                     uint16_t src_off, uint16_t len);
extern int        hobx_copy_to_sel(uint16_t dst_sel, uint16_t dst_off,
                                   const void *src_near, uint16_t len);
extern int        hobx_copy_str_from_sel(char *dst_near, uint16_t max_len,
                                         uint16_t src_sel, uint16_t src_off);

/* C dispatchers called by hobx_pm.asm in Ring 0 Protected Mode */
extern void       hobx_int21_dispatch(pm_regs_t *regs);
extern void       hobx_int31_dispatch(pm_regs_t *regs);
extern void       hobx_int33_dispatch(pm_regs_t *regs);

#endif /* HOBX_INTERNAL_H */
