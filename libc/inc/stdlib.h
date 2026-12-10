/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * hobbyOS Minimal libc - <stdlib.h>
 */

#ifndef _LIBC_STDLIB_H
#define _LIBC_STDLIB_H

#include "stddef.h"

#define EXIT_SUCCESS 0
#define EXIT_FAILURE 1
#define RAND_MAX     32767

void *malloc(size_t size);
void *calloc(size_t nmemb, size_t size);
void *realloc(void *ptr, size_t size);
void  free(void *ptr);

int   atoi(const char *s);
long  atol(const char *s);
long  strtol(const char *nptr, char **endptr, int base);
char *itoa(int value, char *str, int base);

int   abs(int n);
long  labs(long n);

int   rand(void);
void  srand(unsigned int seed);

void  qsort(void *base, size_t nmemb, size_t size, int (*compar)(const void *, const void *));
void  exit(int status);

#endif /* _LIBC_STDLIB_H */
