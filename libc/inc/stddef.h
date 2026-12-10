/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * hobbyOS Minimal libc - <stddef.h>
 */

#ifndef _LIBC_STDDEF_H
#define _LIBC_STDDEF_H

#ifndef _HOBBYOS_SIZE_T
#define _HOBBYOS_SIZE_T
typedef unsigned int size_t;
#endif

typedef int ptrdiff_t;

#ifndef NULL
#define NULL 0
#endif

#define offsetof(type, member) ((size_t)&(((type *)0)->member))

#endif /* _LIBC_STDDEF_H */
