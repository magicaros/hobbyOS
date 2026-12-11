/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * /BIN/SPEED.BIN - Landmark / Norton SI style system benchmark for hobbyOS.
 * Measures CPU integer speed, 8087 FPU speed, Conventional & EMS memory
 * throughput, Video RAM write speed, and non-destructive sequential disk read.
 *
 * Usage:
 *   speed      Full-screen 80x25 TUI with CP437 comparison bar graph
 *   speed /t   Compact text-mode report (serial / headless friendly)
 */

#include "hobbyos.h"

/* Assembly kernels in user/speed_asm.asm */
extern uint16_t speed_get_tick(void);
extern void speed_cpu_step(void);
extern void speed_fpu_step(void);
extern void speed_mem_copy(uint16_t dst_seg, uint16_t src_seg, uint16_t words);
extern void speed_vram_fill(uint16_t seg, uint16_t off, uint16_t words, uint16_t fill_word);

/* Measurement window in 18.2065 Hz BIOS ticks (9 ticks ~= 0.4943 s) */
#define WINDOW_TICKS 9

/*
 * Baseline calibration constants (calls/sec * 10 on IBM PC/XT 4.7727 MHz).
 * Calibrated against cycle-accurate 86Box Intel 8088 + 8087 @ 8.00 MHz
 * (where 8.00 / 4.7727 = 1.6762x).
 */
#define CPU_XT477_CALLS_X10  1147UL
#define FPU_XT477_CALLS_X10  1315UL

/* CP437 box-drawing and bar characters */
#define CH_TL    0xDA  /* ┌ */
#define CH_TR    0xBF  /* ┐ */
#define CH_BL    0xC0  /* └ */
#define CH_BR    0xD9  /* ┘ */
#define CH_H     0xC4  /* ─ */
#define CH_V     0xB3  /* │ */
#define CH_LT    0xC3  /* ├ */
#define CH_RT    0xB4  /* ┤ */
#define CH_FULL  0xDB  /* █ */
#define CH_HALF  0xDD  /* ▌ */
#define CH_SHADE 0xB0  /* ░ */

/* Color attributes */
#define COL_BANNER  0x1F
#define COL_BORDER  0x0B
#define COL_TITLE   0x0E
#define COL_LABEL   0x07
#define COL_VALUE   0x0F
#define COL_DIM     0x08
#define COL_RUN     0x0E
#define COL_BAR_REF 0x03
#define COL_BAR_ME  0x0A
#define COL_ME_TXT  0x0E
#define COL_FOOTER  0x70

typedef struct {
    uint16_t cpu_type;
    uint16_t video_type;
    uint8_t  has_fpu;
    uint16_t base_kb;
    uint16_t free_kb;
    uint16_t ems_total_kb;
    uint16_t ems_free_kb;
    uint16_t xms_total_kb;

    /* Raw calibration & measured results */
    uint32_t cpu_calls_x10;
    uint32_t cpu_xt_x10;      /* tenths of XT 4.77 MHz (10 = 1.0x) */
    uint32_t cpu_mhz_x10;     /* tenths of equivalent 8088 MHz */

    uint32_t fpu_calls_x10;
    uint32_t fpu_xt_x10;      /* tenths of XT 8087 4.77 MHz */
    uint32_t fpu_kflops_x10;  /* tenths of KFLOPS */

    uint32_t ram_kbps;
    uint8_t  ems_tested;
    uint32_t ems_kbps;
    uint32_t vram_kbps;
    uint8_t  disk_ok;
    uint32_t disk_kbps;
} bench_results_t;

typedef struct {
    const char *label;
    uint32_t    xt_x10;
    uint8_t     is_me;
} bar_entry_t;

/* ------------------------------------------------------------------ */
/* Freestanding 32-bit helpers (strictly 16-bit Watcom ops, no __U4*) */
/* ------------------------------------------------------------------ */

static uint32_t u32_mul16(uint32_t a, uint16_t b) {
    uint32_t res = 0;
    while (b) {
        if (b & 1) {
            res += a;
        }
        a += a;
        b >>= 1;
    }
    return res;
}

static uint32_t u32_divmod32(uint32_t n, uint32_t d, uint32_t *out_r) {
    uint32_t q = 0;
    uint32_t r = 0;
    int i;
    if (d == 0) {
        if (out_r) *out_r = 0;
        return 0;
    }
    for (i = 31; i >= 0; i--) {
        r += r;
        if (n & 0x80000000UL) {
            r |= 1UL;
        }
        n += n;
        q += q;
        if (r >= d) {
            r -= d;
            q |= 1UL;
        }
    }
    if (out_r) *out_r = r;
    return q;
}

static uint32_t u32_div32(uint32_t n, uint32_t d) {
    return u32_divmod32(n, d, (uint32_t *)0);
}

static uint32_t u32_div16(uint32_t n, uint16_t d) {
    return u32_divmod32(n, (uint32_t)d, (uint32_t *)0);
}

/* Overflow-safe rounded (val * mul) / div using quotient + remainder split */
static uint32_t u32_muldiv_round(uint32_t val, uint16_t mul, uint32_t div) {
    uint32_t q, r;
    if (div == 0) return 0;
    while (div > 0x0000FFFFUL && (val > 0x0000FFFFUL)) {
        val >>= 1;
        div >>= 1;
    }
    q = u32_divmod32(val, div, &r);
    return u32_mul16(q, mul) + u32_div32(u32_mul16(r, mul) + (div >> 1), div);
}

static uint16_t u32_mod10(uint32_t n, uint32_t *out_q) {
    uint32_t q = u32_div16(n, 10);
    uint32_t q10 = u32_mul16(q, 10);
    *out_q = q;
    return (uint16_t)(n - q10);
}

static uint16_t slen(const char *s) {
    uint16_t n = 0;
    while (s[n]) n++;
    return n;
}

static void fmt_u32(char *buf, uint32_t val) {
    char tmp[12];
    int i = 0, j = 0;
    if (val == 0) {
        buf[0] = '0';
        buf[1] = '\0';
        return;
    }
    while (val > 0) {
        uint32_t q;
        uint16_t rem = u32_mod10(val, &q);
        tmp[i++] = (char)('0' + rem);
        val = q;
    }
    while (i > 0) {
        buf[j++] = tmp[--i];
    }
    buf[j] = '\0';
}

static void fmt_fixed1(char *buf, uint32_t tenths) {
    uint32_t whole;
    uint16_t frac = u32_mod10(tenths, &whole);
    uint16_t len;
    fmt_u32(buf, whole);
    len = slen(buf);
    buf[len]     = '.';
    buf[len + 1] = (char)('0' + frac);
    buf[len + 2] = '\0';
}

static void append_str(char *dst, const char *src) {
    uint16_t i = slen(dst);
    uint16_t j = 0;
    while (src[j]) {
        dst[i++] = src[j++];
    }
    dst[i] = '\0';
}

static void append_pad_right(char *dst, const char *src, uint16_t width) {
    uint16_t l = slen(src);
    uint16_t i = slen(dst);
    while (l < width) {
        dst[i++] = ' ';
        l++;
    }
    dst[i] = '\0';
    append_str(dst, src);
}

/* ------------------------------------------------------------------ */
/* Hardware info helpers                                              */
/* ------------------------------------------------------------------ */

static uint16_t get_bios_base_kb(void) {
    uint16_t __far *bda_mem = (uint16_t __far *)MK_FP(0x0040, 0x0013);
    return *bda_mem;
}

static const char *short_video_name(uint16_t vtype) {
    switch (vtype) {
    case VIDEO_TYPE_MDA: return "IBM MDA";
    case VIDEO_TYPE_CGA: return "IBM CGA";
    case VIDEO_TYPE_EGA: return "IBM EGA";
    case VIDEO_TYPE_VGA: return "IBM VGA";
    default:             return "Unknown";
    }
}

/* Wait for next BIOS 18.2 Hz tick boundary and return new tick */
static uint16_t wait_tick_edge(void) {
    uint16_t t0 = speed_get_tick();
    uint16_t t1;
    do {
        t1 = speed_get_tick();
    } while (t1 == t0);
    return t1;
}

/* Convert iters over `elapsed` ticks to calls/sec * 10 (18.2065 Hz) */
static uint32_t iters_to_calls_x10(uint32_t iters, uint16_t elapsed) {
    if (elapsed == 0) elapsed = 1;
    return u32_muldiv_round(iters, 1821, (uint32_t)(elapsed * 10));
}

/* ------------------------------------------------------------------ */
/* TUI Drawing Primitives (snow-free via os_console_write_cell)       */
/* ------------------------------------------------------------------ */

static void put_cell(uint8_t row, uint8_t col, uint8_t ch, uint8_t attr) {
    os_console_write_cell(row, col, ((uint16_t)attr << 8) | ch);
}

static void put_str_at(uint8_t row, uint8_t col, const char *s, uint8_t attr) {
    while (*s && col < 80) {
        put_cell(row, col++, (uint8_t)*s++, attr);
    }
}

static void fill_row(uint8_t row, uint8_t col_start, uint8_t col_end, uint8_t ch, uint8_t attr) {
    uint8_t c;
    for (c = col_start; c <= col_end; c++) {
        put_cell(row, c, ch, attr);
    }
}

static void draw_hline(uint8_t row, uint8_t left_ch, uint8_t right_ch, const char *title) {
    put_cell(row, 0, left_ch, COL_BORDER);
    fill_row(row, 1, 78, CH_H, COL_BORDER);
    put_cell(row, 79, right_ch, COL_BORDER);
    if (title && title[0]) {
        put_str_at(row, 2, " ", COL_TITLE);
        put_str_at(row, 3, title, COL_TITLE);
        put_str_at(row, (uint8_t)(3 + slen(title)), " ", COL_TITLE);
    }
}

static void draw_frame(const bench_results_t *r) {
    uint8_t row;
    char line[80];
    char num[16];

    os_cls(0x07);

    /* Row 0: Header banner */
    fill_row(0, 0, 79, ' ', COL_BANNER);
    put_str_at(0, 2, "hobbyOS System Speed Test v1.0", COL_BANNER);
    put_str_at(0, 51, "Landmark / SI Benchmark", COL_BANNER);

    /* Main box borders (rows 1..19) */
    draw_hline(1, CH_TL, CH_TR, "System Configuration");
    for (row = 2; row <= 18; row++) {
        put_cell(row, 0, CH_V, COL_BORDER);
        put_cell(row, 79, CH_V, COL_BORDER);
    }
    draw_hline(4, CH_LT, CH_RT, "Benchmark Results");
    draw_hline(11, CH_LT, CH_RT, "CPU Speed Comparison (IBM PC/XT 8088 4.77 MHz = 1.0x)");
    draw_hline(19, CH_BL, CH_BR, 0);

    /* System Configuration details (rows 2 & 3) */
    put_str_at(2, 2, "CPU:", COL_LABEL);
    put_str_at(2, 7, os_cpu_name(r->cpu_type), COL_VALUE);

    put_str_at(2, 26, "FPU:", COL_LABEL);
    put_str_at(2, 31, r->has_fpu ? "Intel 8087" : "None", COL_VALUE);

    put_str_at(2, 48, "Video:", COL_LABEL);
    put_str_at(2, 55, short_video_name(r->video_type), COL_VALUE);

    put_str_at(3, 2, "RAM:", COL_LABEL);
    line[0] = '\0';
    fmt_u32(num, r->base_kb);
    append_str(line, num);
    append_str(line, " KB (");
    fmt_u32(num, r->free_kb);
    append_str(line, num);
    append_str(line, " KB free)");
    put_str_at(3, 7, line, COL_VALUE);

    put_str_at(3, 35, "EMS:", COL_LABEL);
    if (r->ems_total_kb > 0) {
        line[0] = '\0';
        fmt_u32(num, r->ems_total_kb);
        append_str(line, num);
        append_str(line, " KB");
        put_str_at(3, 40, line, COL_VALUE);
    } else {
        put_str_at(3, 40, "None", COL_DIM);
    }

    put_str_at(3, 55, "XMS:", COL_LABEL);
    if (r->xms_total_kb > 0) {
        line[0] = '\0';
        fmt_u32(num, r->xms_total_kb);
        append_str(line, num);
        append_str(line, " KB");
        put_str_at(3, 60, line, COL_VALUE);
    } else {
        put_str_at(3, 60, "None", COL_DIM);
    }

    /* Benchmark labels (rows 5..10) */
    put_str_at(5,  2, "CPU Integer Speed  :", COL_LABEL);
    put_str_at(6,  2, "8087 FPU Math      :", COL_LABEL);
    put_str_at(7,  2, "Conventional RAM   :", COL_LABEL);
    put_str_at(8,  2, "Expanded Mem (EMS) :", COL_LABEL);
    put_str_at(9,  2, "Video RAM (Write)  :", COL_LABEL);
    put_str_at(10, 2, "Disk Read (SYS:)   :", COL_LABEL);

    /* Footer (row 24) */
    fill_row(24, 0, 79, ' ', COL_FOOTER);
    put_str_at(24, 2, "[R] Re-run Benchmarks    [Q / ESC] Exit to Shell", COL_FOOTER);
}

static void tui_set_row_status(uint8_t row, const char *text, uint8_t attr) {
    fill_row(row, 23, 78, ' ', COL_LABEL);
    put_str_at(row, 23, text, attr);
}

static void tui_set_status_msg(const char *msg, uint8_t attr) {
    fill_row(21, 0, 79, ' ', COL_LABEL);
    put_str_at(21, 2, msg, attr);
}

static void tui_show_cpu(const bench_results_t *r) {
    char buf[56];
    char num[16];
    buf[0] = '\0';
    fmt_fixed1(num, r->cpu_xt_x10);
    append_pad_right(buf, num, 6);
    append_str(buf, "x XT   (~");
    fmt_fixed1(num, r->cpu_mhz_x10);
    append_str(buf, num);
    append_str(buf, " MHz 8088 equivalent)");
    tui_set_row_status(5, buf, COL_VALUE);
}

static void tui_show_fpu(const bench_results_t *r) {
    char buf[56];
    char num[16];
    if (!r->has_fpu) {
        tui_set_row_status(6, "  Not Present (N/A)", COL_DIM);
        return;
    }
    buf[0] = '\0';
    fmt_fixed1(num, r->fpu_xt_x10);
    append_pad_right(buf, num, 6);
    append_str(buf, "x XT   (");
    fmt_fixed1(num, r->fpu_kflops_x10);
    append_str(buf, num);
    append_str(buf, " KFLOPS)");
    tui_set_row_status(6, buf, COL_VALUE);
}

static void tui_show_kbps(uint8_t row, uint8_t ok, uint32_t kbps, const char *na_msg) {
    char buf[56];
    char num[16];
    if (!ok) {
        tui_set_row_status(row, na_msg, COL_DIM);
        return;
    }
    buf[0] = '\0';
    fmt_u32(num, kbps);
    append_pad_right(buf, num, 7);
    append_str(buf, " KB/s");
    tui_set_row_status(row, buf, COL_VALUE);
}

static void build_bar_entries(const bench_results_t *r, bar_entry_t *entries, uint32_t *out_scale_x10) {
    uint32_t max_val;
    int i;

    if (r->cpu_xt_x10 <= 120UL) {
        /* XT / V20 / AT-286 scale */
        entries[0].label = "IBM PC/XT  8088  4.77MHz"; entries[0].xt_x10 = 10;  entries[0].is_me = 0;
        entries[1].label = "Book8088   8088  8.00MHz"; entries[1].xt_x10 = 17;  entries[1].is_me = 0;
        entries[2].label = "Book8088   V20   8.00MHz"; entries[2].xt_x10 = 28;  entries[2].is_me = 0;
        entries[3].label = "IBM PC/AT  286   8.00MHz"; entries[3].xt_x10 = 55;  entries[3].is_me = 0;
        entries[4].label = "286 Turbo  286  12.00MHz"; entries[4].xt_x10 = 85;  entries[4].is_me = 0;
    } else {
        /* 386 / 486 / Pentium scale */
        entries[0].label = "IBM PC/XT  8088  4.77MHz"; entries[0].xt_x10 = 10;   entries[0].is_me = 0;
        entries[1].label = "IBM PC/AT  286   8.00MHz"; entries[1].xt_x10 = 55;   entries[1].is_me = 0;
        entries[2].label = "386DX-25   386  25.00MHz"; entries[2].xt_x10 = 240;  entries[2].is_me = 0;
        entries[3].label = "486DX-33   486  33.00MHz"; entries[3].xt_x10 = 600;  entries[3].is_me = 0;
        entries[4].label = "Pentium    586  60.00MHz"; entries[4].xt_x10 = 1200; entries[4].is_me = 0;
    }
    entries[5].label = ">> THIS COMPUTER <<     ";
    entries[5].xt_x10 = r->cpu_xt_x10;
    entries[5].is_me = 1;

    max_val = 0;
    for (i = 0; i < 6; i++) {
        if (entries[i].xt_x10 > max_val) {
            max_val = entries[i].xt_x10;
        }
    }
    if (max_val < 20UL) max_val = 20UL;
    /* Round up slightly for clean axis headroom */
    if (max_val <= 100UL) {
        max_val = 100UL;
    } else if (max_val <= 1200UL) {
        max_val = 1200UL;
    } else {
        /* Add ~10% headroom */
        max_val += u32_div16(max_val, 10);
    }
    *out_scale_x10 = max_val;
}

static void tui_draw_bars(const bench_results_t *r) {
    bar_entry_t entries[6];
    uint32_t scale_x10;
    int i;
    char num[16];
    char lbl[16];
    const uint8_t bar_col = 28;
    const uint8_t bar_width = 41; /* cols 28..68 */

    build_bar_entries(r, entries, &scale_x10);

    for (i = 0; i < 6; i++) {
        uint8_t row = (uint8_t)(12 + i);
        uint8_t txt_attr = entries[i].is_me ? COL_ME_TXT : COL_LABEL;
        uint8_t bar_attr = entries[i].is_me ? COL_BAR_ME : COL_BAR_REF;
        uint32_t half_cells;
        uint8_t full_cells, has_half, c;

        fill_row(row, 1, 78, ' ', COL_LABEL);
        put_str_at(row, 2, entries[i].label, txt_attr);
        put_cell(row, 27, CH_V, COL_BORDER);

        /* Compute bar length in half-cells (0 .. bar_width*2) */
        half_cells = u32_muldiv_round(entries[i].xt_x10, (uint16_t)(bar_width * 2), scale_x10);
        if (entries[i].xt_x10 > 0 && half_cells == 0) half_cells = 1;
        if (half_cells > (uint32_t)(bar_width * 2)) half_cells = (uint32_t)(bar_width * 2);

        full_cells = (uint8_t)(half_cells >> 1);
        has_half   = (uint8_t)(half_cells & 1);

        for (c = 0; c < bar_width; c++) {
            if (c < full_cells) {
                put_cell(row, (uint8_t)(bar_col + c), CH_FULL, bar_attr);
            } else if (c == full_cells && has_half) {
                put_cell(row, (uint8_t)(bar_col + c), CH_HALF, bar_attr);
            } else {
                put_cell(row, (uint8_t)(bar_col + c), CH_SHADE, COL_DIM);
            }
        }

        /* Numeric rating at right (cols 70..78) */
        fmt_fixed1(num, entries[i].xt_x10);
        lbl[0] = '\0';
        append_pad_right(lbl, num, 6);
        append_str(lbl, "x");
        put_str_at(row, 71, lbl, entries[i].is_me ? COL_ME_TXT : COL_VALUE);
    }

    /* Row 18: Scale axis */
    fill_row(18, 1, 78, ' ', COL_DIM);
    put_str_at(18, 27, "0x", COL_DIM);
    fmt_fixed1(num, u32_div16(scale_x10, 2));
    lbl[0] = '\0';
    append_str(lbl, num);
    append_str(lbl, "x");
    put_str_at(18, (uint8_t)(bar_col + (bar_width >> 1) - 2), lbl, COL_DIM);
    fmt_fixed1(num, scale_x10);
    lbl[0] = '\0';
    append_str(lbl, num);
    append_str(lbl, "x");
    put_str_at(18, (uint8_t)(bar_col + bar_width - slen(lbl)), lbl, COL_DIM);
}

/* ------------------------------------------------------------------ */
/* Benchmark Runner                                                   */
/* ------------------------------------------------------------------ */

static void collect_hw_info(bench_results_t *r) {
    uint16_t ems_pages, ems_free;
    r->cpu_type     = os_cpu_type();
    r->video_type   = os_video_type();
    r->has_fpu      = (uint8_t)(os_fpu_present() ? 1 : 0);
    r->base_kb      = get_bios_base_kb();
    r->free_kb      = os_mem_avail() >> 6;
    ems_pages       = os_ems_total();
    ems_free        = os_ems_avail();
    r->ems_total_kb = ems_pages << 4;
    r->ems_free_kb  = ems_free << 4;
    r->xms_total_kb = os_xms_total();
}

static void run_benchmarks(bench_results_t *r, uint8_t tui_mode) {
    uint16_t t_start, t_now, elapsed;
    uint32_t iters;
    uint16_t seg_a, seg_b;
    int ems_page;

    /* 1. CPU Integer Benchmark */
    if (tui_mode) {
        tui_set_row_status(5, "Measuring CPU integer throughput...", COL_RUN);
        tui_set_status_msg("Running [1/6] CPU integer benchmark...", COL_RUN);
    }
    iters = 0;
    t_start = wait_tick_edge();
    do {
        speed_cpu_step();
        iters++;
        t_now = speed_get_tick();
        elapsed = (uint16_t)(t_now - t_start);
    } while (elapsed < WINDOW_TICKS);

    r->cpu_calls_x10 = iters_to_calls_x10(iters, elapsed);
    r->cpu_xt_x10    = u32_muldiv_round(r->cpu_calls_x10, 10, CPU_XT477_CALLS_X10);
    if (r->cpu_xt_x10 == 0) r->cpu_xt_x10 = 1;
    r->cpu_mhz_x10   = u32_muldiv_round(r->cpu_calls_x10, 477, CPU_XT477_CALLS_X10 * 10UL);
    if (tui_mode) tui_show_cpu(r);

    /* 2. 8087 FPU Benchmark */
    if (r->has_fpu) {
        if (tui_mode) {
            tui_set_row_status(6, "Measuring 8087 FPU math throughput...", COL_RUN);
            tui_set_status_msg("Running [2/6] 8087 FPU benchmark...", COL_RUN);
        }
        iters = 0;
        t_start = wait_tick_edge();
        do {
            speed_fpu_step();
            iters++;
            t_now = speed_get_tick();
            elapsed = (uint16_t)(t_now - t_start);
        } while (elapsed < WINDOW_TICKS);

        r->fpu_calls_x10  = iters_to_calls_x10(iters, elapsed);
        r->fpu_xt_x10     = u32_muldiv_round(r->fpu_calls_x10, 10, FPU_XT477_CALLS_X10);
        if (r->fpu_xt_x10 == 0) r->fpu_xt_x10 = 1;
        /* 128 FLOPs/call -> kflops_x10 = calls_x10 * 128 / 1000 */
        r->fpu_kflops_x10 = u32_muldiv_round(r->fpu_calls_x10, 128, 1000UL);
    } else {
        r->fpu_calls_x10  = 0;
        r->fpu_xt_x10     = 0;
        r->fpu_kflops_x10 = 0;
    }
    if (tui_mode) tui_show_fpu(r);

    /* Allocate two 16 KB conventional buffers for RAM / EMS / VRAM / Disk tests */
    seg_a = os_mem_alloc(1024);
    seg_b = os_mem_alloc(1024);

    /* 3. Conventional RAM Throughput */
    if (seg_a && seg_b) {
        if (tui_mode) {
            tui_set_row_status(7, "Measuring Conventional RAM copy...", COL_RUN);
            tui_set_status_msg("Running [3/6] Conventional RAM benchmark...", COL_RUN);
        }
        iters = 0;
        t_start = wait_tick_edge();
        do {
            speed_mem_copy(seg_b, seg_a, 8192);
            iters++;
            t_now = speed_get_tick();
            elapsed = (uint16_t)(t_now - t_start);
        } while (elapsed < WINDOW_TICKS);
        /* 16 KB/iter * 18.2065 Hz = 291.304 */
        r->ram_kbps = u32_muldiv_round(iters, 2913, (uint32_t)(elapsed * 10));
    } else {
        r->ram_kbps = 0;
    }
    if (tui_mode) tui_show_kbps(7, (uint8_t)(seg_a && seg_b), r->ram_kbps, "  Alloc Failed");

    /* 4. EMS Throughput */
    r->ems_tested = 0;
    r->ems_kbps   = 0;
    if (seg_a && os_ems_avail() >= 1) {
        ems_page = os_ems_alloc();
        if (ems_page >= 0) {
            uint16_t frame_seg = os_ems_map(0, (uint16_t)ems_page);
            if (frame_seg != 0) {
                if (tui_mode) {
                    tui_set_row_status(8, "Measuring Lo-tech EMS throughput...", COL_RUN);
                    tui_set_status_msg("Running [4/6] Expanded Memory (EMS) benchmark...", COL_RUN);
                }
                iters = 0;
                t_start = wait_tick_edge();
                do {
                    speed_mem_copy(frame_seg, seg_a, 8192);
                    iters++;
                    t_now = speed_get_tick();
                    elapsed = (uint16_t)(t_now - t_start);
                } while (elapsed < WINDOW_TICKS);
                r->ems_tested = 1;
                r->ems_kbps   = u32_muldiv_round(iters, 2913, (uint32_t)(elapsed * 10));
            }
            os_ems_free((uint16_t)ems_page);
        }
    }
    if (tui_mode) tui_show_kbps(8, r->ems_tested, r->ems_kbps, "  Not Present (N/A)");

    /* 5. Video RAM (VRAM) Write Throughput */
    if (tui_mode) {
        tui_set_row_status(9, "Measuring Video RAM write speed...", COL_RUN);
        tui_set_status_msg("Running [5/6] Video RAM write benchmark...", COL_RUN);
    }
    if (r->video_type == VIDEO_TYPE_MDA) {
        /* MDA has a single 4 KB page at 0xB000: save, test, restore */
        if (seg_a) speed_mem_copy(seg_a, 0xB000, 2000);
        iters = 0;
        t_start = wait_tick_edge();
        do {
            speed_vram_fill(0xB000, 0x0000, 2000, 0x0720);
            iters++;
            t_now = speed_get_tick();
            elapsed = (uint16_t)(t_now - t_start);
        } while (elapsed < WINDOW_TICKS);
        if (seg_a) speed_mem_copy(0xB000, seg_a, 2000);
    } else {
        /* CGA/EGA/VGA: write off-screen Text Page 1 (0xB800:0x1000) */
        iters = 0;
        t_start = wait_tick_edge();
        do {
            speed_vram_fill(0xB800, 0x1000, 2000, 0x0720);
            iters++;
            t_now = speed_get_tick();
            elapsed = (uint16_t)(t_now - t_start);
        } while (elapsed < WINDOW_TICKS);
    }
    /* 4000 bytes/iter = 3.90625 KB * 18.2065 Hz = 71.119 */
    r->vram_kbps = u32_muldiv_round(iters, 711, (uint32_t)(elapsed * 10));
    if (tui_mode) tui_show_kbps(9, 1, r->vram_kbps, "");

    /* 6. Non-Destructive Disk Sequential Read (SYS:) */
    r->disk_ok   = 0;
    r->disk_kbps = 0;
    if (seg_a) {
        uint16_t lba = 0;
        if (tui_mode) {
            tui_set_row_status(10, "Measuring SYS: sequential read...", COL_RUN);
            tui_set_status_msg("Running [6/6] Disk sequential read benchmark...", COL_RUN);
        }
        iters = 0;
        t_start = wait_tick_edge();
        do {
            if (os_vol_read_sector("SYS:", (uint32_t)lba, MK_FP(seg_a, 0)) != 0) {
                break;
            }
            iters++;
            lba = (uint16_t)((lba + 1) & 63);
            t_now = speed_get_tick();
            elapsed = (uint16_t)(t_now - t_start);
        } while (elapsed < WINDOW_TICKS);

        if (iters > 0) {
            r->disk_ok = 1;
            /* 0.5 KB/sector * 18.2065 Hz = 9.103 */
            r->disk_kbps = u32_muldiv_round(iters, 91, (uint32_t)(elapsed * 10));
            if (r->disk_kbps == 0) r->disk_kbps = 1;
        }
    }
    if (tui_mode) tui_show_kbps(10, r->disk_ok, r->disk_kbps, "  Read Error");

    if (seg_b) os_mem_free(seg_b);
    if (seg_a) os_mem_free(seg_a);

    if (tui_mode) {
        tui_draw_bars(r);
        tui_set_status_msg("Benchmark complete. Press [R] to re-run or [Q/ESC] to exit.", COL_BAR_ME);
    }
}

/* ------------------------------------------------------------------ */
/* Text / Headless CLI Output (/t)                                    */
/* ------------------------------------------------------------------ */

static void print_text_report(const bench_results_t *r) {
    bar_entry_t entries[6];
    uint32_t scale_x10;
    char line[96];
    char num[16];
    int i;

    os_puts("hobbyOS System Speed Test v1.0 (Landmark / SI Style)\n");
    os_puts("====================================================\n");

    line[0] = '\0';
    append_str(line, "CPU   : ");
    append_str(line, os_cpu_name(r->cpu_type));
    append_str(line, " | FPU: ");
    append_str(line, r->has_fpu ? "Intel 8087" : "None");
    append_str(line, " | Video: ");
    append_str(line, short_video_name(r->video_type));
    append_str(line, "\n");
    os_puts(line);

    line[0] = '\0';
    append_str(line, "Memory: ");
    fmt_u32(num, r->base_kb); append_str(line, num);
    append_str(line, " KB Base (");
    fmt_u32(num, r->free_kb); append_str(line, num);
    append_str(line, " KB Free)");
    if (r->ems_total_kb) {
        append_str(line, " | EMS: ");
        fmt_u32(num, r->ems_total_kb); append_str(line, num);
        append_str(line, " KB");
    }
    if (r->xms_total_kb) {
        append_str(line, " | XMS: ");
        fmt_u32(num, r->xms_total_kb); append_str(line, num);
        append_str(line, " KB");
    }
    append_str(line, "\n\n");
    os_puts(line);

    /* CPU */
    line[0] = '\0';
    append_str(line, "CPU Integer Speed  : ");
    fmt_fixed1(num, r->cpu_xt_x10); append_pad_right(line, num, 6);
    append_str(line, "x XT (~");
    fmt_fixed1(num, r->cpu_mhz_x10); append_str(line, num);
    append_str(line, " MHz 8088 eq.)\n");
    os_puts(line);

    /* FPU */
    line[0] = '\0';
    append_str(line, "8087 FPU Math      : ");
    if (r->has_fpu) {
        fmt_fixed1(num, r->fpu_xt_x10); append_pad_right(line, num, 6);
        append_str(line, "x XT (");
        fmt_fixed1(num, r->fpu_kflops_x10); append_str(line, num);
        append_str(line, " KFLOPS)\n");
    } else {
        append_str(line, "Not Present (N/A)\n");
    }
    os_puts(line);

    /* RAM */
    line[0] = '\0';
    append_str(line, "Conventional RAM   : ");
    fmt_u32(num, r->ram_kbps); append_pad_right(line, num, 6);
    append_str(line, " KB/s\n");
    os_puts(line);

    /* EMS */
    line[0] = '\0';
    append_str(line, "Expanded Mem (EMS) : ");
    if (r->ems_tested) {
        fmt_u32(num, r->ems_kbps); append_pad_right(line, num, 6);
        append_str(line, " KB/s\n");
    } else {
        append_str(line, "Not Present (N/A)\n");
    }
    os_puts(line);

    /* VRAM */
    line[0] = '\0';
    append_str(line, "Video RAM (Write)  : ");
    fmt_u32(num, r->vram_kbps); append_pad_right(line, num, 6);
    append_str(line, " KB/s\n");
    os_puts(line);

    /* Disk */
    line[0] = '\0';
    append_str(line, "Disk Read (SYS:)   : ");
    if (r->disk_ok) {
        fmt_u32(num, r->disk_kbps); append_pad_right(line, num, 6);
        append_str(line, " KB/s\n");
    } else {
        append_str(line, "Read Error\n");
    }
    os_puts(line);

    /* ASCII comparison bar graph */
    os_puts("\nCPU Speed Comparison (IBM PC/XT 8088 4.77 MHz = 1.0x):\n");
    build_bar_entries(r, entries, &scale_x10);
    for (i = 0; i < 6; i++) {
        uint32_t bar_len = u32_muldiv_round(entries[i].xt_x10, 32, scale_x10);
        uint8_t c;
        if (entries[i].xt_x10 > 0 && bar_len == 0) bar_len = 1;
        if (bar_len > 32) bar_len = 32;

        line[0] = '\0';
        append_str(line, entries[i].label);
        append_str(line, " |");
        for (c = 0; c < 32; c++) {
            append_str(line, (c < (uint8_t)bar_len) ? (entries[i].is_me ? "#" : "=") : ".");
        }
        append_str(line, "| ");
        fmt_fixed1(num, entries[i].xt_x10);
        append_pad_right(line, num, 6);
        append_str(line, "x\n");
        os_puts(line);
    }
}

/* ------------------------------------------------------------------ */
/* Argument Parsing & Entry Point                                     */
/* ------------------------------------------------------------------ */

static int parse_args(const char *args, uint8_t *text_mode) {
    const char *p = args;
    *text_mode = 0;
    if (!p) return 0;
    while (*p) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        if (p[0] == '/' || p[0] == '-') {
            char c = p[1];
            if (c == 't' || c == 'T') {
                *text_mode = 1;
            } else if (c == '?' || c == 'h' || c == 'H') {
                return 1;
            }
        }
        while (*p && *p != ' ' && *p != '\t') p++;
    }
    return 0;
}

void app_main(void) {
    bench_results_t res;
    uint8_t text_mode = 0;

    if (parse_args(os_get_args(), &text_mode)) {
        os_puts("hobbyOS System Speed Test (SPEED.BIN)\n");
        os_puts("Usage: speed [/t] [/?]\n");
        os_puts("  /t   Text-only report (serial / headless friendly)\n");
        os_puts("  /?   Show this help\n");
        os_exit(0);
    }

    collect_hw_info(&res);

    if (text_mode) {
        run_benchmarks(&res, 0);
        print_text_report(&res);
        os_exit(0);
    }

    os_set_cursor_visible(0);
    draw_frame(&res);
    run_benchmarks(&res, 1);

    for (;;) {
        uint16_t k = os_getc();
        uint8_t ch = (uint8_t)(k & 0xFF);
        if (ch == 'q' || ch == 'Q' || ch == 27 || ch == 3) {
            break;
        }
        if (ch == 'r' || ch == 'R') {
            collect_hw_info(&res);
            draw_frame(&res);
            run_benchmarks(&res, 1);
        }
    }

    os_cls(0x07);
    os_set_cursor(0, 0);
    os_set_cursor_visible(1);
    os_exit(0);
}
