/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * hobbyOS Minimal libc - <stdint.h>
 */

#ifndef _LIBC_STDINT_H
#define _LIBC_STDINT_H

#ifndef _HOBBYOS_STDINT_TYPES
#define _HOBBYOS_STDINT_TYPES
typedef unsigned char  uint8_t;
typedef signed char    int8_t;
typedef unsigned int   uint16_t;
typedef int            int16_t;
typedef unsigned long  uint32_t;
typedef long           int32_t;
#endif

typedef int            intptr_t;
typedef unsigned int   uintptr_t;

#define INT8_MIN   (-128)
#define INT8_MAX   127
#define UINT8_MAX  255u
#define INT16_MIN  (-32767 - 1)
#define INT16_MAX  32767
#define UINT16_MAX 65535u
#define INT32_MAX  2147483647L
#define UINT32_MAX 4294967295UL

#endif /* _LIBC_STDINT_H */
