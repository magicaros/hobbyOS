/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * hobbyOS Minimal libc - <stdio.h>
 */

#ifndef _LIBC_STDIO_H
#define _LIBC_STDIO_H

#include "stddef.h"
#include "stdarg.h"

#define EOF       (-1)
#define SEEK_SET  0
#define SEEK_CUR  1
#define SEEK_END  2
#define BUFSIZ    512

typedef struct _libc_file FILE;

FILE  *__libc_std_stream(int idx);
#define stdin  (__libc_std_stream(0))
#define stdout (__libc_std_stream(1))
#define stderr (__libc_std_stream(2))

int    putchar(int c);
int    getchar(void);
int    puts(const char *s);

int    printf(const char *fmt, ...);
int    vprintf(const char *fmt, va_list ap);
int    sprintf(char *buf, const char *fmt, ...);
int    vsprintf(char *buf, const char *fmt, va_list ap);
int    snprintf(char *buf, size_t n, const char *fmt, ...);
int    vsnprintf(char *buf, size_t n, const char *fmt, va_list ap);
int    fprintf(FILE *fp, const char *fmt, ...);
int    vfprintf(FILE *fp, const char *fmt, va_list ap);

FILE  *fopen(const char *path, const char *mode);
int    fclose(FILE *fp);
int    fflush(FILE *fp);
size_t fread(void *ptr, size_t size, size_t nmemb, FILE *fp);
size_t fwrite(const void *ptr, size_t size, size_t nmemb, FILE *fp);
int    fgetc(FILE *fp);
int    fputc(int c, FILE *fp);
int    fputs(const char *s, FILE *fp);
char  *fgets(char *s, int size, FILE *fp);
int    fseek(FILE *fp, long offset, int whence);
long   ftell(FILE *fp);
void   rewind(FILE *fp);
int    feof(FILE *fp);
int    ferror(FILE *fp);
void   clearerr(FILE *fp);

int    remove(const char *path);
int    rename(const char *oldpath, const char *newpath);

#endif /* _LIBC_STDIO_H */
