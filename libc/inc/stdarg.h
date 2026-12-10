/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * hobbyOS Minimal libc - <stdarg.h>
 * Portable cdecl stack varargs for 16-bit 8086 and 8080 targets.
 */

#ifndef _LIBC_STDARG_H
#define _LIBC_STDARG_H

typedef char *va_list;

#define _VA_ALIGN(t) ((sizeof(t) + 1u) & ~1u)
#define va_start(ap, last) ((ap) = (char *)(&(last)) + _VA_ALIGN(last))
#define va_arg(ap, type)   (*(type *)(((ap) += _VA_ALIGN(type)) - _VA_ALIGN(type)))
#define va_end(ap)         ((ap) = (char *)0)

#endif /* _LIBC_STDARG_H */
