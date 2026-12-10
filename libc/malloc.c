/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * hobbyOS Minimal libc - Near-heap free-list allocator (target-independent).
 */

#include "inc/stdlib.h"
#include "inc/string.h"
#include "inc/sys_hal.h"

typedef struct heap_blk {
    uint16_t         size; /* payload bytes (even-aligned) */
    uint16_t         used; /* 1 = allocated, 0 = free */
    struct heap_blk *next;
} heap_blk_t;

static heap_blk_t *s_heap_head = NULL;

static void heap_init(void) {
    uint16_t lo = 0, hi = 0;
    if (s_heap_head) return;
    __sys_heap_bounds(&lo, &hi);
    lo = (uint16_t)((lo + 1u) & 0xFFFEu);
    hi = (uint16_t)(hi & 0xFFFEu);
    if (hi <= lo || (uint16_t)(hi - lo) <= (uint16_t)sizeof(heap_blk_t) + 8u) {
        return;
    }
    s_heap_head = (heap_blk_t *)lo;
    s_heap_head->size = (uint16_t)(hi - lo - (uint16_t)sizeof(heap_blk_t));
    s_heap_head->used = 0;
    s_heap_head->next = NULL;
}

void *malloc(size_t size) {
    heap_blk_t *cur;
    uint16_t need;

    if (size == 0) size = 2;
    need = (uint16_t)((size + 1u) & 0xFFFEu);
    if (!s_heap_head) heap_init();
    if (!s_heap_head) return NULL;

    cur = s_heap_head;
    while (cur) {
        if (!cur->used && cur->size >= need) {
            if (cur->size >= (uint16_t)(need + (uint16_t)sizeof(heap_blk_t) + 4u)) {
                heap_blk_t *nb = (heap_blk_t *)((char *)(cur + 1) + need);
                nb->size  = (uint16_t)(cur->size - need - (uint16_t)sizeof(heap_blk_t));
                nb->used  = 0;
                nb->next  = cur->next;
                cur->size = need;
                cur->next = nb;
            }
            cur->used = 1;
            return (void *)(cur + 1);
        }
        cur = cur->next;
    }
    return NULL;
}

void free(void *ptr) {
    heap_blk_t *blk;
    heap_blk_t *cur;

    if (!ptr || !s_heap_head) return;
    blk = ((heap_blk_t *)ptr) - 1;
    blk->used = 0;

    /* Coalesce adjacent free blocks */
    cur = s_heap_head;
    while (cur && cur->next) {
        if (!cur->used && !cur->next->used &&
            (char *)(cur + 1) + cur->size == (char *)cur->next) {
            cur->size = (uint16_t)(cur->size + (uint16_t)sizeof(heap_blk_t) + cur->next->size);
            cur->next = cur->next->next;
        } else {
            cur = cur->next;
        }
    }
}

void *calloc(size_t nmemb, size_t size) {
    size_t total = nmemb * size;
    void *p = malloc(total);
    if (p) memset(p, 0, total);
    return p;
}

void *realloc(void *ptr, size_t size) {
    heap_blk_t *blk;
    void *np;
    size_t copy_sz;

    if (!ptr) return malloc(size);
    if (size == 0) { free(ptr); return NULL; }
    blk = ((heap_blk_t *)ptr) - 1;
    if (blk->size >= size) return ptr;

    np = malloc(size);
    if (!np) return NULL;
    copy_sz = (blk->size < size) ? blk->size : size;
    memcpy(np, ptr, copy_sz);
    free(ptr);
    return np;
}
