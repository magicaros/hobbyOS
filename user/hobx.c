/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * HOBX — hobbyOS 16-bit 80286 Protected-Mode Extender (/BIN/HOBX.EXE).
 * Runs Ring 3 16-bit NE (New Executable) binaries in 286 Protected Mode
 * with up to 16 MB of XMS-backed extended memory, hardware exception
 * trapping (#GP/#SS/#UD/#DE), transparent INT 0x21 / INT 0x33 reflection,
 * and INT 0x31 protected-mode memory & hardware services.
 */

#include "hobx.h"

/* Extended memory pool state (all sizes/offsets in 1 KB units, pure 16-bit math) */
static uint16_t s_xms_handle    = 0;
static uint16_t s_xms_base_kb   = 0;    /* Physical base in KB (e.g. 1088 = 0x110000) */
static uint16_t s_xms_pool_kb   = 0;    /* Allocated pool size in KB (max 15360) */
static uint16_t s_xms_used_kb   = 0;
static uint8_t  s_kb_bitmap[2048];      /* 1 bit per KB -> up to 16,384 KB */

typedef struct {
    uint8_t  used;      /* 0=free, 1=NE seg, 2=dyn alloc, 3=phys map */
    uint16_t kb_off;
    uint16_t kb_len;
} ldt_meta_t;

static ldt_meta_t s_ldt_meta[HOBX_MAX_LDT];

/* NE load state */
static uint16_t s_ne_sel[HOBX_MAX_NE_SEGS + 1];
static uint16_t s_ne_kboff[HOBX_MAX_NE_SEGS + 1];
static uint16_t s_ne_kblen[HOBX_MAX_NE_SEGS + 1];

static char     s_app_path[128];
static char     s_app_args[256];
static char     s_path_buf[128];
static uint8_t  s_cpu_type = 0;

/* --------------------------------------------------------------------------
 * Tiny freestanding string / formatting helpers (16-bit 8086 safe)
 * -------------------------------------------------------------------------- */
static uint16_t str_len(const char *s) {
    uint16_t n = 0;
    while (s[n]) n++;
    return n;
}

static void str_copy(char *dst, const char *src, uint16_t max_len) {
    uint16_t i = 0;
    if (max_len == 0) return;
    while (src[i] && i + 1 < max_len) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

static void mem_zero(void *p, uint16_t len) {
    uint8_t *b = (uint8_t *)p;
    while (len--) *b++ = 0;
}

static void print_hex16(uint16_t v) {
    static const char hex[] = "0123456789ABCDEF";
    char buf[5];
    buf[0] = hex[(v >> 12) & 0xF];
    buf[1] = hex[(v >> 8) & 0xF];
    buf[2] = hex[(v >> 4) & 0xF];
    buf[3] = hex[v & 0xF];
    buf[4] = '\0';
    os_puts(buf);
}

static void print_hex8(uint8_t v) {
    static const char hex[] = "0123456789ABCDEF";
    char buf[3];
    buf[0] = hex[(v >> 4) & 0xF];
    buf[1] = hex[v & 0xF];
    buf[2] = '\0';
    os_puts(buf);
}

static void print_u16(uint16_t v) {
    char buf[8];
    int i = 0;
    if (v == 0) {
        os_putc('0');
        return;
    }
    while (v > 0) {
        buf[i++] = (char)('0' + (v % 10));
        v /= 10;
    }
    while (i > 0) os_putc(buf[--i]);
}

/* --------------------------------------------------------------------------
 * 286 Descriptor Helpers
 * -------------------------------------------------------------------------- */
static void set_desc_phys(desc286_t *d, uint16_t base_lo, uint8_t base_hi,
                          uint16_t limit, uint8_t access) {
    d->limit    = limit;
    d->base_lo  = base_lo;
    d->base_hi  = base_hi;
    d->access   = access;
    d->reserved = 0;
}

/* Set descriptor from real-mode segment:offset (phys = (seg << 4) + off) */
static void set_desc_rm(desc286_t *d, uint16_t rm_seg, uint16_t rm_off,
                        uint16_t limit, uint8_t access) {
    uint16_t base_lo = (uint16_t)(rm_seg << 4);
    uint8_t  base_hi = (uint8_t)(rm_seg >> 12);
    uint16_t sum = (uint16_t)(base_lo + rm_off);
    if (sum < base_lo) base_hi++;
    set_desc_phys(d, sum, base_hi, limit, access);
}

/* Set descriptor from absolute KB address (phys = abs_kb * 1024) */
static void set_desc_kb(desc286_t *d, uint16_t abs_kb, uint16_t limit, uint8_t access) {
    uint16_t base_lo = (uint16_t)((abs_kb & 0x3F) << 10);
    uint8_t  base_hi = (uint8_t)(abs_kb >> 6);
    set_desc_phys(d, base_lo, base_hi, limit, access);
}

/* --------------------------------------------------------------------------
 * Extended Memory Bitmap Allocator (1 KB granularity, up to 16 MB)
 * -------------------------------------------------------------------------- */
static int kb_is_used(uint16_t kb) {
    return (s_kb_bitmap[kb >> 3] & (uint8_t)(1 << (kb & 7))) ? 1 : 0;
}

static void kb_mark(uint16_t start_kb, uint16_t count_kb, int used) {
    uint16_t i;
    for (i = 0; i < count_kb; i++) {
        uint16_t k = (uint16_t)(start_kb + i);
        uint8_t mask = (uint8_t)(1 << (k & 7));
        if (used) {
            s_kb_bitmap[k >> 3] |= mask;
        } else {
            s_kb_bitmap[k >> 3] &= (uint8_t)(~mask);
        }
    }
}

static int ext_alloc_kb(uint16_t need_kb, uint16_t *out_kb_off) {
    uint16_t run = 0;
    uint16_t start = 0;
    uint16_t k;

    if (need_kb == 0 || need_kb > s_xms_pool_kb) return -1;

    for (k = 0; k < s_xms_pool_kb; k++) {
        if (!kb_is_used(k)) {
            if (run == 0) start = k;
            run++;
            if (run >= need_kb) {
                kb_mark(start, need_kb, 1);
                s_xms_used_kb = (uint16_t)(s_xms_used_kb + need_kb);
                *out_kb_off = start;
                return 0;
            }
        } else {
            run = 0;
        }
    }
    return -1;
}

static void ext_free_kb(uint16_t start_kb, uint16_t count_kb) {
    if (count_kb == 0 || start_kb >= s_xms_pool_kb) return;
    kb_mark(start_kb, count_kb, 0);
    if (s_xms_used_kb >= count_kb) {
        s_xms_used_kb = (uint16_t)(s_xms_used_kb - count_kb);
    }
}

/* Allocate a Ring 3 LDT descriptor slot (returns selector with TI=1, RPL=3, or 0) */
static uint16_t ldt_alloc_slot(uint8_t kind, uint16_t kb_off, uint16_t kb_len,
                               uint16_t limit, uint8_t access) {
    uint16_t i;
    for (i = 1; i < HOBX_MAX_LDT; i++) {
        if (!s_ldt_meta[i].used) {
            s_ldt_meta[i].used   = kind;
            s_ldt_meta[i].kb_off = kb_off;
            s_ldt_meta[i].kb_len = kb_len;
            set_desc_kb(&hobx_ldt[i], (uint16_t)(s_xms_base_kb + kb_off), limit, access);
            return (uint16_t)((i << 3) | 7); /* TI=1 (bit 2) | RPL=3 (bits 0..1) */
        }
    }
    return 0;
}

static uint16_t ldt_alloc_phys_slot(uint16_t base_lo, uint8_t base_hi,
                                    uint16_t limit, uint8_t access) {
    uint16_t i;
    for (i = 1; i < HOBX_MAX_LDT; i++) {
        if (!s_ldt_meta[i].used) {
            s_ldt_meta[i].used   = 3;
            s_ldt_meta[i].kb_off = 0;
            s_ldt_meta[i].kb_len = 0;
            set_desc_phys(&hobx_ldt[i], base_lo, base_hi, limit, access);
            return (uint16_t)((i << 3) | 7);
        }
    }
    return 0;
}

static int ldt_free_slot(uint16_t sel) {
    uint16_t idx;
    if ((sel & 7) != 7) return -1;
    idx = (uint16_t)(sel >> 3);
    if (idx == 0 || idx >= HOBX_MAX_LDT) return -1;
    if (s_ldt_meta[idx].used < 2) return -1; /* Don't free static NE segments */

    if (s_ldt_meta[idx].used == 2) {
        ext_free_kb(s_ldt_meta[idx].kb_off, s_ldt_meta[idx].kb_len);
    }
    s_ldt_meta[idx].used   = 0;
    s_ldt_meta[idx].kb_off = 0;
    s_ldt_meta[idx].kb_len = 0;
    set_desc_phys(&hobx_ldt[idx], 0, 0, 0, 0);
    return 0;
}

/* --------------------------------------------------------------------------
 * XMS Read/Write Helpers (used in Real Mode while loading NE segments)
 * -------------------------------------------------------------------------- */
static uint32_t kb_to_bytes32(uint16_t kb) {
    /* 16-bit-safe multiply by 1024 without __U4LS */
    uint32_t v = (uint32_t)kb;
    int i;
    for (i = 0; i < 10; i++) v += v;
    return v;
}

static int xms_write_chunk(uint16_t kb_off, uint16_t seg_off, const void *src, uint16_t len) {
    os_xms_move_t req;
    uint16_t even_len = (uint16_t)((len + 1) & 0xFFFE);
    if (len == 0) return 0;
    req.length      = (uint32_t)even_len;
    req.src_handle  = 0;
    req.src_offset  = ((uint32_t)hobx_r0_ds_rm << 16) | (uint16_t)src;
    req.dest_handle = s_xms_handle;
    req.dest_offset = kb_to_bytes32(kb_off) + (uint32_t)seg_off;
    return hobx_xms_move(&req);
}

static int xms_read_chunk(uint16_t kb_off, uint16_t seg_off, void *dst, uint16_t len) {
    os_xms_move_t req;
    uint16_t even_len = (uint16_t)((len + 1) & 0xFFFE);
    if (len == 0) return 0;
    req.length      = (uint32_t)even_len;
    req.src_handle  = s_xms_handle;
    req.src_offset  = kb_to_bytes32(kb_off) + (uint32_t)seg_off;
    req.dest_handle = 0;
    req.dest_offset = ((uint32_t)hobx_r0_ds_rm << 16) | (uint16_t)dst;
    return hobx_xms_move(&req);
}

/* --------------------------------------------------------------------------
 * Path Resolution (CWD, /BIN/, with optional .EXE)
 * -------------------------------------------------------------------------- */
static int resolve_ne_path(const char *in, char *out, uint16_t max_len) {
    uint16_t i, has_slash = 0, has_dot = 0;

    if (os_file_size(in) > 0) {
        str_copy(out, in, max_len);
        return 0;
    }
    for (i = 0; in[i]; i++) {
        if (in[i] == '/' || in[i] == ':') has_slash = 1;
        if (in[i] == '.') has_dot = 1;
    }
    if (!has_dot) {
        str_copy(out, in, max_len);
        i = str_len(out);
        if (i + 4 < max_len) {
            str_copy(out + i, ".EXE", (uint16_t)(max_len - i));
            if (os_file_size(out) > 0) return 0;
        }
    }
    if (!has_slash) {
        str_copy(out, "/BIN/", max_len);
        i = str_len(out);
        str_copy(out + i, in, (uint16_t)(max_len - i));
        if (os_file_size(out) > 0) return 0;
        if (!has_dot) {
            i = str_len(out);
            if (i + 4 < max_len) {
                str_copy(out + i, ".EXE", (uint16_t)(max_len - i));
                if (os_file_size(out) > 0) return 0;
            }
        }
    }
    return -1;
}

/* --------------------------------------------------------------------------
 * 16-bit NE (New Executable) Loader (runs in Real Mode before entering PM)
 * -------------------------------------------------------------------------- */
static uint32_t shift_left_u32(uint16_t val, uint16_t shift) {
    uint32_t r = (uint32_t)val;
    while (shift--) r += r;
    return r;
}

static int load_ne_executable(const char *path,
                              uint16_t *out_cs, uint16_t *out_ip,
                              uint16_t *out_ss, uint16_t *out_sp,
                              uint16_t *out_ds) {
    mz_hdr64_t mz;
    ne_hdr_t   ne;
    ne_seg_t   segs[HOBX_MAX_NE_SEGS];
    uint16_t   align_shift;
    uint16_t   i;

    if (os_file_read_offset(path, &mz, sizeof(mz), 0) != (int32_t)sizeof(mz)) {
        os_puts("HOBX: Failed to read MZ header.\r\n");
        return -1;
    }
    if (mz.e_magic != 0x5A4D && mz.e_magic != 0x4D5A) {
        os_puts("HOBX: Not an MZ/NE executable.\r\n");
        return -1;
    }
    if (mz.e_lfanew < 0x40 || mz.e_lfanew > 0x100000UL) {
        os_puts("HOBX: Missing NE header offset.\r\n");
        return -1;
    }

    if (os_file_read_offset(path, &ne, sizeof(ne), mz.e_lfanew) != (int32_t)sizeof(ne)) {
        os_puts("HOBX: Failed to read NE header.\r\n");
        return -1;
    }
    if (ne.ne_magic != 0x454E) {
        os_puts("HOBX: Not a 16-bit NE executable.\r\n");
        return -1;
    }
    if (ne.ne_cseg == 0 || ne.ne_cseg > HOBX_MAX_NE_SEGS) {
        os_puts("HOBX: Invalid NE segment count.\r\n");
        return -1;
    }

    align_shift = ne.ne_align ? ne.ne_align : 9;

    /* Read segment table */
    {
        uint16_t tab_bytes = (uint16_t)(ne.ne_cseg * sizeof(ne_seg_t));
        uint32_t tab_off   = mz.e_lfanew + (uint32_t)ne.ne_segtab;
        if (os_file_read_offset(path, segs, tab_bytes, tab_off) != (int32_t)tab_bytes) {
            os_puts("HOBX: Failed to read NE segment table.\r\n");
            return -1;
        }
    }

    /* Pass 1: Allocate extended RAM & LDT descriptors for all NE segments */
    for (i = 0; i < ne.ne_cseg; i++) {
        uint16_t seg_idx = (uint16_t)(i + 1);
        uint32_t file_len = 0;
        uint32_t mem_len  = 0;
        uint16_t need_kb;
        uint16_t kb_off = 0;
        uint16_t limit;
        uint8_t  access;

        if (segs[i].sector != 0) {
            file_len = (segs[i].length == 0) ? 65536UL : (uint32_t)segs[i].length;
        }
        mem_len = (segs[i].minalloc == 0 && segs[i].sector != 0) ? 65536UL : (uint32_t)segs[i].minalloc;
        if (mem_len < file_len) mem_len = file_len;

        /* Auto-data / stack segment: include ne_stack + ne_heap */
        if (seg_idx == ne.ne_autodata || seg_idx == ne.ne_ss) {
            uint32_t extra = (uint32_t)ne.ne_stack + (uint32_t)ne.ne_heap;
            if (extra == 0) extra = 4096UL;
            if (mem_len + extra > 65536UL) {
                mem_len = 65536UL;
            } else {
                mem_len += extra;
            }
        }
        if (mem_len == 0) mem_len = 1024UL;

        /* Convert mem_len (1..65536) to KB (1..64) using pure 16-bit math */
        if (mem_len >= 65536UL) {
            need_kb = 64;
            limit   = 0xFFFF;
        } else {
            uint16_t m16 = (uint16_t)mem_len;
            need_kb = (uint16_t)((m16 + 1023U) >> 10);
            if (need_kb == 0) need_kb = 1;
            limit   = (uint16_t)(m16 - 1);
        }

        if (ext_alloc_kb(need_kb, &kb_off) != 0) {
            os_puts("HOBX: Out of extended memory loading NE segments.\r\n");
            return -1;
        }

        access = (segs[i].flags & 0x0001) ? DESC_R3_DATA : DESC_R3_CODE;
        s_ne_sel[seg_idx]   = ldt_alloc_slot(1, kb_off, need_kb, limit, access);
        s_ne_kboff[seg_idx] = kb_off;
        s_ne_kblen[seg_idx] = need_kb;

        if (s_ne_sel[seg_idx] == 0) {
            os_puts("HOBX: Out of LDT descriptors.\r\n");
            return -1;
        }

        /* Zero entire allocated segment in XMS first (handles BSS cleanly) */
        {
            uint16_t done_kb = 0;
            mem_zero(hobx_bounce, HOBX_BOUNCE_SIZE);
            while (done_kb < need_kb) {
                uint16_t chunk_kb = (uint16_t)(need_kb - done_kb);
                if (chunk_kb > 4) chunk_kb = 4;
                if (xms_write_chunk((uint16_t)(kb_off + done_kb), 0,
                                    hobx_bounce, (uint16_t)(chunk_kb << 10)) != 0) {
                    os_puts("HOBX: XMS zero failed.\r\n");
                    return -1;
                }
                done_kb = (uint16_t)(done_kb + chunk_kb);
            }
        }

        /* Load file data into XMS */
        if (file_len > 0) {
            uint32_t fpos = shift_left_u32(segs[i].sector, align_shift);
            uint32_t rem  = file_len;
            uint16_t dst_off = 0;
            uint16_t dst_kb  = kb_off;

            while (rem > 0) {
                uint16_t chunk = (rem > HOBX_BOUNCE_SIZE) ? HOBX_BOUNCE_SIZE : (uint16_t)rem;
                int32_t rd = os_file_read_offset(path, hobx_bounce, chunk, fpos);
                if (rd != (int32_t)chunk) {
                    os_puts("HOBX: Failed to read NE segment data.\r\n");
                    return -1;
                }
                if (xms_write_chunk(dst_kb, dst_off, hobx_bounce, chunk) != 0) {
                    os_puts("HOBX: XMS segment copy failed.\r\n");
                    return -1;
                }
                fpos += (uint32_t)chunk;
                rem  -= (uint32_t)chunk;
                if (chunk == HOBX_BOUNCE_SIZE) {
                    dst_kb = (uint16_t)(dst_kb + 4);
                } else {
                    dst_off = (uint16_t)(dst_off + chunk);
                }
            }
        }
    }

    /* Pass 2: Apply NE per-segment relocations */
    for (i = 0; i < ne.ne_cseg; i++) {
        uint16_t seg_idx = (uint16_t)(i + 1);
        uint32_t file_len;
        uint32_t rel_pos;
        uint16_t rel_count = 0;
        uint16_t r;

        if (!(segs[i].flags & 0x0100) || segs[i].sector == 0) continue;

        file_len = (segs[i].length == 0) ? 65536UL : (uint32_t)segs[i].length;
        rel_pos  = shift_left_u32(segs[i].sector, align_shift) + file_len;

        if (os_file_read_offset(path, &rel_count, 2, rel_pos) != 2) {
            os_puts("HOBX: Failed to read relocation count.\r\n");
            return -1;
        }
        rel_pos += 2;

        for (r = 0; r < rel_count; r++) {
            ne_reloc_t rel;
            uint8_t src_type, rtype, additive;
            uint16_t target_sel, target_off, cur_off;

            if (os_file_read_offset(path, &rel, sizeof(rel), rel_pos) != (int32_t)sizeof(rel)) {
                os_puts("HOBX: Failed to read relocation entry.\r\n");
                return -1;
            }
            rel_pos += sizeof(rel);

            src_type = (uint8_t)(rel.src_type & 0x0F);
            rtype    = (uint8_t)(rel.flags & 0x03);
            additive = (uint8_t)(rel.flags & 0x04);

            if (rtype != 0) {
                /* External/OSFIXUP imports not used by freestanding hobbyOS NE apps */
                continue;
            }
            if (rel.target_seg == 0 || rel.target_seg > ne.ne_cseg) {
                continue;
            }

            target_sel = s_ne_sel[rel.target_seg];
            target_off = rel.target_off;
            cur_off    = rel.offset;

            for (;;) {
                uint16_t next_off = 0xFFFF;
                uint16_t tmp[2];

                if (src_type == 2) {
                    /* 16-bit SELECTOR */
                    xms_read_chunk(s_ne_kboff[seg_idx], cur_off, &tmp[0], 2);
                    next_off = tmp[0];
                    tmp[0] = additive ? (uint16_t)(tmp[0] + target_sel) : target_sel;
                    xms_write_chunk(s_ne_kboff[seg_idx], cur_off, &tmp[0], 2);
                } else if (src_type == 3) {
                    /* 32-bit FAR POINTER (offset:selector) */
                    xms_read_chunk(s_ne_kboff[seg_idx], cur_off, tmp, 4);
                    next_off = tmp[0];
                    if (additive) {
                        tmp[0] = (uint16_t)(tmp[0] + target_off);
                        tmp[1] = target_sel;
                    } else {
                        tmp[0] = target_off;
                        tmp[1] = target_sel;
                    }
                    xms_write_chunk(s_ne_kboff[seg_idx], cur_off, tmp, 4);
                } else if (src_type == 5) {
                    /* 16-bit OFFSET */
                    xms_read_chunk(s_ne_kboff[seg_idx], cur_off, &tmp[0], 2);
                    next_off = tmp[0];
                    tmp[0] = additive ? (uint16_t)(tmp[0] + target_off) : target_off;
                    xms_write_chunk(s_ne_kboff[seg_idx], cur_off, &tmp[0], 2);
                } else {
                    break;
                }

                if (additive || next_off == 0xFFFF) break;
                cur_off = next_off;
            }
        }
    }

    if (ne.ne_cs == 0 || ne.ne_cs > ne.ne_cseg) {
        os_puts("HOBX: Invalid NE entry CS.\r\n");
        return -1;
    }

    *out_cs = s_ne_sel[ne.ne_cs];
    *out_ip = ne.ne_ip;

    if (ne.ne_autodata >= 1 && ne.ne_autodata <= ne.ne_cseg) {
        *out_ds = s_ne_sel[ne.ne_autodata];
    } else if (ne.ne_ss >= 1 && ne.ne_ss <= ne.ne_cseg) {
        *out_ds = s_ne_sel[ne.ne_ss];
    } else {
        *out_ds = *out_cs;
    }

    if (ne.ne_ss >= 1 && ne.ne_ss <= ne.ne_cseg) {
        *out_ss = s_ne_sel[ne.ne_ss];
        if (ne.ne_sp != 0) {
            *out_sp = ne.ne_sp;
        } else {
            /* Top of SS segment (even-aligned) */
            uint16_t lim = hobx_ldt[*out_ss >> 3].limit;
            *out_sp = (uint16_t)((lim + 1U) & 0xFFFE);
            if (*out_sp == 0) *out_sp = 0xFFFE;
        }
    } else {
        *out_ss = *out_ds;
        *out_sp = (uint16_t)((hobx_ldt[*out_ss >> 3].limit + 1U) & 0xFFFE);
        if (*out_sp == 0) *out_sp = 0xFFFE;
    }

    return 0;
}

/* --------------------------------------------------------------------------
 * GDT / IDT / TSS Initialization
 * -------------------------------------------------------------------------- */
static void setup_tables(void) {
    uint16_t gdt_lo, idt_lo;
    uint8_t  gdt_hi, idt_hi;

    mem_zero(hobx_gdt, sizeof(hobx_gdt));
    mem_zero(&hobx_tss, sizeof(hobx_tss));

    /* GDT[0]: Null */
    /* GDT[1] 0x08: Ring 0 Extender Code (_TEXT) */
    set_desc_rm(&hobx_gdt[1], hobx_r0_cs_rm, 0, 0xFFFF, DESC_R0_CODE);
    /* GDT[2] 0x10: Ring 0 Extender Data (DGROUP) */
    set_desc_rm(&hobx_gdt[2], hobx_r0_ds_rm, 0, 0xFFFF, DESC_R0_DATA);
    /* GDT[3] 0x18: 286 TSS (44 bytes) */
    set_desc_rm(&hobx_gdt[3], hobx_r0_ds_rm, (uint16_t)&hobx_tss,
                (uint16_t)(sizeof(hobx_tss) - 1), DESC_TSS_AVAIL);
    /* GDT[4] 0x20: App LDT */
    set_desc_rm(&hobx_gdt[4], hobx_r0_ds_rm, (uint16_t)hobx_ldt,
                (uint16_t)(sizeof(hobx_ldt) - 1), DESC_LDT);
    /* GDT[5] 0x28: BDA 0x00400 (Ring 0) */
    set_desc_phys(&hobx_gdt[5], 0x0400, 0x00, 0x00FF, DESC_R0_DATA);
    /* GDT[6] 0x33: BDA 0x00400 (Ring 3) */
    set_desc_phys(&hobx_gdt[6], 0x0400, 0x00, 0x00FF, DESC_R3_DATA);
    /* GDT[7] 0x3B: CGA VRAM 0xB8000 (Ring 3, 32 KB) */
    set_desc_phys(&hobx_gdt[7], 0x8000, 0x0B, 0x7FFF, DESC_R3_DATA);
    /* GDT[8] 0x43: VGA VRAM 0xA0000 (Ring 3, 64 KB) */
    set_desc_phys(&hobx_gdt[8], 0x0000, 0x0A, 0xFFFF, DESC_R3_DATA);

    /* GDTR */
    gdt_lo = (uint16_t)((hobx_r0_ds_rm << 4) + (uint16_t)hobx_gdt);
    gdt_hi = (uint8_t)(hobx_r0_ds_rm >> 12);
    if (gdt_lo < (uint16_t)(hobx_r0_ds_rm << 4)) gdt_hi++;
    hobx_gdtr.limit    = (uint16_t)(sizeof(hobx_gdt) - 1);
    hobx_gdtr.base_lo  = gdt_lo;
    hobx_gdtr.base_hi  = gdt_hi;
    hobx_gdtr.reserved = 0;

    /* IDTR */
    hobx_init_idt_gates();
    idt_lo = (uint16_t)((hobx_r0_ds_rm << 4) + (uint16_t)hobx_idt);
    idt_hi = (uint8_t)(hobx_r0_ds_rm >> 12);
    if (idt_lo < (uint16_t)(hobx_r0_ds_rm << 4)) idt_hi++;
    hobx_idtr.limit    = (uint16_t)(sizeof(hobx_idt) - 1);
    hobx_idtr.base_lo  = idt_lo;
    hobx_idtr.base_hi  = idt_hi;
    hobx_idtr.reserved = 0;
}

/* --------------------------------------------------------------------------
 * Ring 0 Protected-Mode Interrupt Dispatchers (called from hobx_pm.asm)
 * -------------------------------------------------------------------------- */
void hobx_int21_dispatch(pm_regs_t *regs) {
    uint8_t ah = (uint8_t)(regs->ax >> 8);
    rm_regs_t rm;

    mem_zero(&rm, sizeof(rm));
    rm.ax = regs->ax;
    rm.bx = regs->bx;
    rm.cx = regs->cx;
    rm.dx = regs->dx;
    rm.si = regs->si;
    rm.di = regs->di;
    rm.ds = hobx_r0_ds_rm;
    rm.es = hobx_r0_ds_rm;

    switch (ah) {
    case SYS_EXIT:
        hobx_exit_reason = HOBX_EXIT_NORMAL;
        hobx_exit_code   = (uint8_t)(regs->ax & 0xFF);
        hobx_leave_pm();
        return;

    case SYS_PUTS:
        /* DS:BX = null-terminated string */
        if (hobx_copy_str_from_sel((char *)hobx_bounce, HOBX_BOUNCE_SIZE,
                                   regs->ds, regs->bx) < 0) {
            regs->ax = 0xFFFF;
            return;
        }
        rm.bx = (uint16_t)hobx_bounce;
        hobx_rm_int(0x21, &rm);
        regs->ax = rm.ax;
        return;

    case SYS_FILE_SIZE:
    case SYS_FILE_DELETE:
    case SYS_MKDIR:
    case SYS_RMDIR:
    case SYS_CHDIR:
        /* DS:BX = path */
        if (hobx_copy_str_from_sel(s_path_buf, sizeof(s_path_buf),
                                   regs->ds, regs->bx) < 0) {
            regs->ax = 0xFFFF;
            regs->dx = 0xFFFF;
            return;
        }
        rm.bx = (uint16_t)s_path_buf;
        hobx_rm_int(0x21, &rm);
        regs->ax = rm.ax;
        regs->dx = rm.dx;
        return;

    case SYS_GETCWD:
        /* ES:DI = dst buf, CX = max_len */
        if (rm.cx > HOBX_BOUNCE_SIZE) rm.cx = HOBX_BOUNCE_SIZE;
        rm.di = (uint16_t)hobx_bounce;
        hobx_rm_int(0x21, &rm);
        if (rm.ax == 0) {
            uint16_t n = (uint16_t)(str_len((char *)hobx_bounce) + 1);
            if (hobx_copy_to_sel(regs->es, regs->di, hobx_bounce, n) != 0) {
                regs->ax = 0xFFFF;
                return;
            }
        }
        regs->ax = rm.ax;
        return;

    case SYS_FILE_READ: {
        /* DS:BX = filename, ES:DI = buf, CX = max_len */
        uint16_t max_len = regs->cx;
        uint16_t total   = 0;

        if (hobx_copy_str_from_sel(s_path_buf, sizeof(s_path_buf),
                                   regs->ds, regs->bx) < 0) {
            regs->ax = 0xFFFF;
            return;
        }
        while (total < max_len) {
            uint16_t chunk = (uint16_t)(max_len - total);
            if (chunk > HOBX_BOUNCE_SIZE) chunk = HOBX_BOUNCE_SIZE;

            rm.ax = (uint16_t)(SYS_FILE_READ_OFFSET << 8);
            rm.ds = hobx_r0_ds_rm;
            rm.bx = (uint16_t)s_path_buf;
            rm.es = hobx_r0_ds_rm;
            rm.di = (uint16_t)hobx_bounce;
            rm.cx = chunk;
            rm.dx = 0;
            rm.si = total;
            hobx_rm_int(0x21, &rm);
            if (rm.ax == 0xFFFF) {
                regs->ax = (total > 0) ? total : 0xFFFF;
                return;
            }
            if (rm.ax == 0) break;
            if (hobx_copy_to_sel(regs->es, (uint16_t)(regs->di + total),
                                 hobx_bounce, rm.ax) != 0) {
                regs->ax = 0xFFFF;
                return;
            }
            total = (uint16_t)(total + rm.ax);
            if (rm.ax < chunk) break;
        }
        regs->ax = total;
        return;
    }

    case SYS_FILE_WRITE: {
        /* DS:BX = filename, ES:DI = buf, CX = len */
        uint16_t len   = regs->cx;
        uint16_t total = 0;

        if (hobx_copy_str_from_sel(s_path_buf, sizeof(s_path_buf),
                                   regs->ds, regs->bx) < 0) {
            regs->ax = 0xFFFF;
            return;
        }
        {
            uint16_t first = (len > HOBX_BOUNCE_SIZE) ? HOBX_BOUNCE_SIZE : len;
            if (first > 0 && hobx_copy_from_sel(hobx_bounce, regs->es, regs->di, first) != 0) {
                regs->ax = 0xFFFF;
                return;
            }
            rm.ax = (uint16_t)(SYS_FILE_WRITE << 8);
            rm.ds = hobx_r0_ds_rm;
            rm.bx = (uint16_t)s_path_buf;
            rm.es = hobx_r0_ds_rm;
            rm.di = (uint16_t)hobx_bounce;
            rm.cx = first;
            hobx_rm_int(0x21, &rm);
            if ((int16_t)rm.ax < 0) {
                regs->ax = rm.ax;
                return;
            }
            total = first;
        }
        while (total < len) {
            uint16_t chunk = (uint16_t)(len - total);
            if (chunk > HOBX_BOUNCE_SIZE) chunk = HOBX_BOUNCE_SIZE;
            if (hobx_copy_from_sel(hobx_bounce, regs->es,
                                   (uint16_t)(regs->di + total), chunk) != 0) {
                regs->ax = 0xFFFF;
                return;
            }
            rm.ax = (uint16_t)(SYS_FILE_WRITE_OFFSET << 8);
            rm.ds = hobx_r0_ds_rm;
            rm.bx = (uint16_t)s_path_buf;
            rm.es = hobx_r0_ds_rm;
            rm.di = (uint16_t)hobx_bounce;
            rm.cx = chunk;
            rm.dx = 0;
            rm.si = total;
            hobx_rm_int(0x21, &rm);
            if ((int16_t)rm.ax < 0) {
                regs->ax = rm.ax;
                return;
            }
            total = (uint16_t)(total + chunk);
        }
        regs->ax = 0;
        return;
    }

    case SYS_FILE_READ_OFFSET: {
        /* DS:BX = filename, ES:DI = buf, CX = len, DX:SI = 32-bit offset */
        uint16_t max_len = regs->cx;
        uint16_t total   = 0;
        uint32_t cur_off = ((uint32_t)regs->dx << 16) | (uint32_t)regs->si;

        if (hobx_copy_str_from_sel(s_path_buf, sizeof(s_path_buf),
                                   regs->ds, regs->bx) < 0) {
            regs->ax = 0xFFFF;
            return;
        }
        while (total < max_len) {
            uint16_t chunk = (uint16_t)(max_len - total);
            if (chunk > HOBX_BOUNCE_SIZE) chunk = HOBX_BOUNCE_SIZE;
            rm.ax = (uint16_t)(SYS_FILE_READ_OFFSET << 8);
            rm.ds = hobx_r0_ds_rm;
            rm.bx = (uint16_t)s_path_buf;
            rm.es = hobx_r0_ds_rm;
            rm.di = (uint16_t)hobx_bounce;
            rm.cx = chunk;
            rm.dx = (uint16_t)(cur_off >> 16);
            rm.si = (uint16_t)(cur_off & 0xFFFF);
            hobx_rm_int(0x21, &rm);
            if (rm.ax == 0xFFFF) {
                regs->ax = (total > 0) ? total : 0xFFFF;
                return;
            }
            if (rm.ax == 0) break;
            if (hobx_copy_to_sel(regs->es, (uint16_t)(regs->di + total),
                                 hobx_bounce, rm.ax) != 0) {
                regs->ax = 0xFFFF;
                return;
            }
            total = (uint16_t)(total + rm.ax);
            cur_off += (uint32_t)rm.ax;
            if (rm.ax < chunk) break;
        }
        regs->ax = total;
        return;
    }

    case SYS_DIR_ENTRY:
        /* DS:BX = path (or 0 for CWD), CX = index, ES:DI = os_dir_entry_t */
        if (regs->bx != 0) {
            if (hobx_copy_str_from_sel(s_path_buf, sizeof(s_path_buf),
                                       regs->ds, regs->bx) < 0) {
                regs->ax = 0xFFFF;
                return;
            }
            rm.bx = (uint16_t)s_path_buf;
        } else {
            rm.bx = 0;
        }
        rm.di = (uint16_t)hobx_bounce;
        hobx_rm_int(0x21, &rm);
        if (rm.ax == 0) {
            if (hobx_copy_to_sel(regs->es, regs->di, hobx_bounce, sizeof(os_dir_entry_t)) != 0) {
                regs->ax = 0xFFFF;
                return;
            }
        }
        regs->ax = rm.ax;
        return;

    default:
        /* Register-only syscalls (PUTC, GETC, KBHIT, CLS, CURSOR, CPU/VIDEO, GFX, SOUND) */
        hobx_rm_int(0x21, &rm);
        regs->ax = rm.ax;
        regs->bx = rm.bx;
        regs->cx = rm.cx;
        regs->dx = rm.dx;
        return;
    }
}

void hobx_int31_dispatch(pm_regs_t *regs) {
    uint16_t fn = regs->ax;

    switch (fn) {
    case 0x0000: /* Get HOBX Info */
        regs->ax = 0x0100; /* Version 1.00 */
        regs->bx = (uint16_t)s_cpu_type;
        regs->cx = s_xms_pool_kb;
        regs->dx = (uint16_t)(s_xms_pool_kb - s_xms_used_kb);
        regs->flags &= ~0x0001; /* CF=0 */
        return;

    case 0x0001: { /* Get App Command-Line Args: ES:DI = buf, CX = max_len */
        uint16_t max_len = regs->cx;
        uint16_t n = (uint16_t)(str_len(s_app_args) + 1);
        if (max_len == 0) {
            regs->ax = 0;
            regs->flags |= 0x0001;
            return;
        }
        if (n > max_len) n = max_len;
        if (hobx_copy_to_sel(regs->es, regs->di, s_app_args, (uint16_t)(n - 1)) != 0) {
            regs->ax = 0xFFFF;
            regs->flags |= 0x0001;
            return;
        }
        {
            uint8_t nul = 0;
            hobx_copy_to_sel(regs->es, (uint16_t)(regs->di + n - 1), &nul, 1);
        }
        regs->ax = (uint16_t)(n - 1);
        regs->flags &= ~0x0001;
        return;
    }

    case 0x0100: { /* Alloc Extended Memory Segment: BX = bytes (0 => 64 KB) */
        uint16_t req_bytes = regs->bx;
        uint16_t need_kb;
        uint16_t limit;
        uint16_t kb_off = 0;
        uint16_t sel;

        if (req_bytes == 0) {
            need_kb = 64;
            limit   = 0xFFFF;
        } else {
            need_kb = (uint16_t)((req_bytes + 1023U) >> 10);
            if (need_kb == 0) need_kb = 1;
            limit   = (uint16_t)(req_bytes - 1);
        }

        if (ext_alloc_kb(need_kb, &kb_off) != 0) {
            regs->ax = 0;
            regs->flags |= 0x0001;
            return;
        }
        sel = ldt_alloc_slot(2, kb_off, need_kb, limit, DESC_R3_DATA);
        if (sel == 0) {
            ext_free_kb(kb_off, need_kb);
            regs->ax = 0;
            regs->flags |= 0x0001;
            return;
        }
        regs->ax = sel;
        regs->flags &= ~0x0001;
        return;
    }

    case 0x0101: /* Free Extended Memory Segment: BX = selector */
        if (ldt_free_slot(regs->bx) == 0) {
            /* Clear caller's saved DS/ES if they still hold the freed selector */
            if (regs->es == regs->bx) regs->es = 0;
            if (regs->ds == regs->bx) regs->ds = 0;
            regs->ax = 0;
            regs->flags &= ~0x0001;
        } else {
            regs->ax = 0xFFFF;
            regs->flags |= 0x0001;
        }
        return;

    case 0x0102: { /* Get Segment Info: BX = selector -> DX:AX = phys base, CX = limit */
        uint16_t idx;
        if ((regs->bx & 7) != 7) {
            regs->flags |= 0x0001;
            return;
        }
        idx = (uint16_t)(regs->bx >> 3);
        if (idx == 0 || idx >= HOBX_MAX_LDT || !s_ldt_meta[idx].used) {
            regs->flags |= 0x0001;
            return;
        }
        regs->ax = hobx_ldt[idx].base_lo;
        regs->dx = (uint16_t)hobx_ldt[idx].base_hi;
        regs->cx = hobx_ldt[idx].limit;
        regs->flags &= ~0x0001;
        return;
    }

    case 0x0200: /* Get Hardware Selector: BL = 0:BDA, 1:CGA, 2:VGA */
        switch (regs->bx & 0xFF) {
        case 0: regs->ax = GDT_BDA_R3_SEL; regs->flags &= ~0x0001; return;
        case 1: regs->ax = GDT_CGA_R3_SEL; regs->flags &= ~0x0001; return;
        case 2: regs->ax = GDT_VGA_R3_SEL; regs->flags &= ~0x0001; return;
        default: regs->ax = 0; regs->flags |= 0x0001; return;
        }

    case 0x0201: { /* Map Physical Memory: DL:CX = 24-bit phys addr, BX = limit */
        uint16_t sel = ldt_alloc_phys_slot(regs->cx, (uint8_t)(regs->dx & 0xFF),
                                           regs->bx, DESC_R3_DATA);
        if (sel == 0) {
            regs->ax = 0;
            regs->flags |= 0x0001;
        } else {
            regs->ax = sel;
            regs->flags &= ~0x0001;
        }
        return;
    }

    default:
        regs->ax = 0xFFFF;
        regs->flags |= 0x0001;
        return;
    }
}

void hobx_int33_dispatch(pm_regs_t *regs) {
    rm_regs_t rm;
    mem_zero(&rm, sizeof(rm));
    rm.ax = regs->ax;
    rm.bx = regs->bx;
    rm.cx = regs->cx;
    rm.dx = regs->dx;
    hobx_rm_int(0x33, &rm);
    regs->ax = rm.ax;
    regs->bx = rm.bx;
    regs->cx = rm.cx;
    regs->dx = rm.dx;
}

/* --------------------------------------------------------------------------
 * Protected-Mode Fault Reporter (runs in Real Mode after hobx_leave_pm)
 * -------------------------------------------------------------------------- */
static const char *exc_name(uint8_t vec) {
    switch (vec) {
    case 0x00: return "Divide Error (#DE)";
    case 0x01: return "Debug (#DB)";
    case 0x03: return "Breakpoint (#BP)";
    case 0x04: return "Overflow (#OF)";
    case 0x05: return "Bound Range (#BR)";
    case 0x06: return "Invalid Opcode (#UD)";
    case 0x07: return "Device Not Available (#NM)";
    case 0x08: return "Double Fault (#DF)";
    case 0x0A: return "Invalid TSS (#TS)";
    case 0x0B: return "Segment Not Present (#NP)";
    case 0x0C: return "Stack-Segment Fault (#SS)";
    case 0x0D: return "General Protection Fault (#GP)";
    case 0x10: return "x87 FPU Error (#MF)";
    default:   return "CPU Exception";
    }
}

static void report_fault(void) {
    /* Restore text mode if app crashed in graphics mode */
    if (os_gfx_get_mode() != 0x03 && os_gfx_get_mode() != 0x07) {
        os_gfx_set_mode(0x03);
    }

    os_puts("\r\n*** HOBX Protected-Mode Exception ***\r\n");
    os_puts("Fault: ");
    os_puts(exc_name((uint8_t)hobx_fault_regs.vec));
    os_puts(" (INT 0x");
    print_hex8((uint8_t)hobx_fault_regs.vec);
    os_puts(", err=0x");
    print_hex16(hobx_fault_regs.err_code);
    os_puts(")\r\n");

    os_puts("CS:IP=");
    print_hex16(hobx_fault_regs.cs);
    os_putc(':');
    print_hex16(hobx_fault_regs.ip);
    os_puts("  SS:SP=");
    print_hex16(hobx_fault_regs.ss3);
    os_putc(':');
    print_hex16(hobx_fault_regs.sp3);
    os_puts("  FL=");
    print_hex16(hobx_fault_regs.flags);
    os_puts("\r\n");

    os_puts("AX="); print_hex16(hobx_fault_regs.ax);
    os_puts(" BX="); print_hex16(hobx_fault_regs.bx);
    os_puts(" CX="); print_hex16(hobx_fault_regs.cx);
    os_puts(" DX="); print_hex16(hobx_fault_regs.dx);
    os_puts("\r\n");

    os_puts("SI="); print_hex16(hobx_fault_regs.si);
    os_puts(" DI="); print_hex16(hobx_fault_regs.di);
    os_puts(" BP="); print_hex16(hobx_fault_regs.bp);
    os_puts(" DS="); print_hex16(hobx_fault_regs.ds);
    os_puts(" ES="); print_hex16(hobx_fault_regs.es);
    os_puts("\r\n");
}

/* --------------------------------------------------------------------------
 * Entry Point
 * -------------------------------------------------------------------------- */
int app_main(void) {
    uint16_t i = 0, j = 0;
    uint16_t total_free_kb = 0, largest_kb = 0;
    uint32_t phys_addr = 0;
    uint16_t cs3 = 0, ip3 = 0, ss3 = 0, sp3 = 0, ds3 = 0;

    s_cpu_type = os_cpu_type();
    if (s_cpu_type < CPU_TYPE_80286) {
        os_puts("This program requires an 80286 or higher CPU.\r\n");
        return 1;
    }
    hobx_is_386 = (s_cpu_type >= CPU_TYPE_80386) ? 1 : 0;

    /* Parse args: <prog.exe> [app args...] */
    {
        const char *raw_args = os_get_args();
        if (!raw_args) raw_args = "";
        while (raw_args[i] == ' ' || raw_args[i] == '\t') i++;
        if (raw_args[i] == '\0') {
            os_puts("HOBX v1.0 - hobbyOS 16-bit 286 Protected-Mode Extender\r\n");
            os_puts("Usage: hobx <program.exe> [args...]\r\n");
            return 0;
        }

        j = 0;
        while (raw_args[i] && raw_args[i] != ' ' && raw_args[i] != '\t' && j < 126) {
            s_path_buf[j++] = raw_args[i++];
        }
        s_path_buf[j] = '\0';

        /* Optional /286 flag forces the 286 CMOS+KBC real-mode exit path (for testing) */
        if ((s_path_buf[0] == '/' || s_path_buf[0] == '-') &&
            s_path_buf[1] == '2' && s_path_buf[2] == '8' && s_path_buf[3] == '6' &&
            s_path_buf[4] == '\0') {
            hobx_is_386 = 0;
            while (raw_args[i] == ' ' || raw_args[i] == '\t') i++;
            j = 0;
            while (raw_args[i] && raw_args[i] != ' ' && raw_args[i] != '\t' && j < 126) {
                s_path_buf[j++] = raw_args[i++];
            }
            s_path_buf[j] = '\0';
            if (s_path_buf[0] == '\0') {
                os_puts("Usage: hobx [/286] <program.exe> [args...]\r\n");
                return 0;
            }
        }

        while (raw_args[i] == ' ' || raw_args[i] == '\t') i++;
        str_copy(s_app_args, raw_args + i, sizeof(s_app_args));
    }

    if (resolve_ne_path(s_path_buf, s_app_path, sizeof(s_app_path)) != 0) {
        os_puts("HOBX: Cannot find executable: ");
        os_puts(s_path_buf);
        os_puts("\r\n");
        return 1;
    }

    /* Detect and claim extended memory via hobbyOS XMS 2.0 */
    if (!hobx_xms_detect()) {
        os_puts("HOBX: XMS driver not detected (no extended memory).\r\n");
        return 1;
    }
    largest_kb = hobx_xms_query_largest(&total_free_kb);
    if (largest_kb < 64) {
        os_puts("HOBX: Insufficient extended memory (need >= 64 KB, have ");
        print_u16(largest_kb);
        os_puts(" KB).\r\n");
        return 1;
    }
    /* Cap to 15360 KB (15 MB) so 24-bit 286 physical addresses stay < 16 MB */
    if (largest_kb > 15360) largest_kb = 15360;

    s_xms_handle = hobx_xms_alloc(largest_kb);
    if (s_xms_handle == 0) {
        os_puts("HOBX: XMS allocation failed.\r\n");
        return 1;
    }
    if (hobx_xms_lock(s_xms_handle, &phys_addr) != 0) {
        hobx_xms_free(s_xms_handle);
        os_puts("HOBX: XMS lock failed.\r\n");
        return 1;
    }

    /* Convert 24-bit 1KB-aligned phys_addr to KB without 32-bit shift helper */
    {
        uint16_t lo = (uint16_t)(phys_addr & 0xFFFF);
        uint16_t hi = (uint16_t)(phys_addr >> 16);
        s_xms_base_kb = (uint16_t)((hi << 6) | (lo >> 10));
    }
    s_xms_pool_kb = largest_kb;
    s_xms_used_kb = 0;
    mem_zero(s_kb_bitmap, sizeof(s_kb_bitmap));
    mem_zero(s_ldt_meta, sizeof(s_ldt_meta));
    mem_zero(hobx_ldt, sizeof(hobx_ldt));

    /* Load 16-bit NE executable into extended memory & LDT */
    if (load_ne_executable(s_app_path, &cs3, &ip3, &ss3, &sp3, &ds3) != 0) {
        hobx_xms_unlock(s_xms_handle);
        hobx_xms_free(s_xms_handle);
        return 1;
    }

    /* Setup GDT, IDT, TSS, re-enable A20 (INT 15h/87h disables A20 on many 286 BIOSes), and launch Ring 3! */
    setup_tables();
    hobx_xms_enable_a20();
    hobx_exit_reason = HOBX_EXIT_NONE;
    hobx_exit_code   = 0;

    hobx_run_ring3(cs3, ip3, ss3, sp3, ds3);

    /* Back in Real Mode */
    hobx_xms_unlock(s_xms_handle);
    hobx_xms_free(s_xms_handle);

    if (hobx_exit_reason == HOBX_EXIT_FAULT) {
        report_fault();
    }

    return (int)hobx_exit_code;
}
