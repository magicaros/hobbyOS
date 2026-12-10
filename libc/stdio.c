/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * hobbyOS Minimal libc - Buffered <stdio.h> streams (target-independent, uses sys_hal.h).
 */

#include "inc/stdio.h"
#include "inc/string.h"
#include "inc/sys_hal.h"

#define FILE_MAX_OPEN 8
#define FILE_FL_USED  0x01
#define FILE_FL_READ  0x02
#define FILE_FL_WRITE 0x04
#define FILE_FL_STD   0x08
#define FILE_FL_EOF   0x10
#define FILE_FL_ERR   0x20
#define FILE_FL_DIRTY 0x40

struct _libc_file {
    int      fd;
    uint8_t  flags;
    uint16_t bpos;
    uint16_t blen;
    uint8_t  buf[BUFSIZ];
};

static struct _libc_file s_std[3];

FILE *__libc_std_stream(int idx) {
    if (idx < 0 || idx > 2) return NULL;
    return &s_std[idx];
}

static int is_std_stream(FILE *fp) {
    return (fp == &s_std[0] || fp == &s_std[1] || fp == &s_std[2]);
}

static struct _libc_file s_files[FILE_MAX_OPEN];

int fflush(FILE *fp) {
    if (!fp || is_std_stream(fp)) return 0;
    if ((fp->flags & FILE_FL_DIRTY) && fp->bpos > 0) {
        int wr = __sys_write(fp->fd, fp->buf, fp->bpos);
        if (wr < 0 || (uint16_t)wr != fp->bpos) {
            fp->flags |= FILE_FL_ERR;
            return EOF;
        }
        fp->bpos = 0;
        fp->flags &= (uint8_t)(~FILE_FL_DIRTY);
    }
    return 0;
}

FILE *fopen(const char *path, const char *mode) {
    int flags = 0;
    int fd, i;
    uint8_t fflags = FILE_FL_USED;

    if (!path || !mode || !*mode) return NULL;
    if (mode[0] == 'r') {
        flags = SYS_O_RDONLY;
        fflags |= FILE_FL_READ;
        if (mode[1] == '+' || (mode[1] == 'b' && mode[2] == '+')) {
            flags = SYS_O_RDWR;
            fflags |= FILE_FL_WRITE;
        }
    } else if (mode[0] == 'w') {
        flags = SYS_O_WRONLY | SYS_O_CREAT | SYS_O_TRUNC;
        fflags |= FILE_FL_WRITE;
        if (mode[1] == '+' || (mode[1] == 'b' && mode[2] == '+')) {
            flags = SYS_O_RDWR | SYS_O_CREAT | SYS_O_TRUNC;
            fflags |= FILE_FL_READ;
        }
    } else if (mode[0] == 'a') {
        flags = SYS_O_WRONLY | SYS_O_CREAT | SYS_O_APPEND;
        fflags |= FILE_FL_WRITE;
        if (mode[1] == '+' || (mode[1] == 'b' && mode[2] == '+')) {
            flags = SYS_O_RDWR | SYS_O_CREAT | SYS_O_APPEND;
            fflags |= FILE_FL_READ;
        }
    } else {
        return NULL;
    }

    for (i = 0; i < FILE_MAX_OPEN; i++) {
        if (!(s_files[i].flags & FILE_FL_USED)) break;
    }
    if (i >= FILE_MAX_OPEN) return NULL;

    fd = __sys_open(path, flags);
    if (fd < 0) return NULL;

    s_files[i].fd    = fd;
    s_files[i].flags = fflags;
    s_files[i].bpos  = 0;
    s_files[i].blen  = 0;
    return &s_files[i];
}

int fclose(FILE *fp) {
    int rc;
    if (!fp || is_std_stream(fp)) return 0;
    rc = fflush(fp);
    __sys_close(fp->fd);
    fp->flags = 0;
    return rc;
}

int fputc(int c, FILE *fp) {
    if (!fp) return EOF;
    if (is_std_stream(fp)) {
        __sys_putc(c);
        return (unsigned char)c;
    }
    if (!(fp->flags & FILE_FL_WRITE)) return EOF;
    if (fp->blen > 0) {
        /* Switch from read buffer: seek back unread bytes */
        if (fp->bpos < fp->blen) {
            __sys_seek(fp->fd, -(int32_t)(fp->blen - fp->bpos), SEEK_CUR);
        }
        fp->bpos = 0;
        fp->blen = 0;
    }
    fp->buf[fp->bpos++] = (uint8_t)c;
    fp->flags |= FILE_FL_DIRTY;
    if (fp->bpos >= BUFSIZ) {
        if (fflush(fp) == EOF) return EOF;
    }
    return (unsigned char)c;
}

int fgetc(FILE *fp) {
    if (!fp) return EOF;
    if (is_std_stream(fp)) return __sys_getc();
    if (!(fp->flags & FILE_FL_READ)) return EOF;
    if (fp->flags & FILE_FL_DIRTY) fflush(fp);
    if (fp->bpos >= fp->blen) {
        int rd = __sys_read(fp->fd, fp->buf, BUFSIZ);
        if (rd <= 0) {
            fp->flags |= (rd < 0) ? FILE_FL_ERR : FILE_FL_EOF;
            return EOF;
        }
        fp->bpos = 0;
        fp->blen = (uint16_t)rd;
    }
    return (int)fp->buf[fp->bpos++];
}

size_t fread(void *ptr, size_t size, size_t nmemb, FILE *fp) {
    unsigned char *dst = (unsigned char *)ptr;
    size_t total = size * nmemb;
    size_t got = 0;

    if (!fp || total == 0) return 0;
    while (got < total) {
        int ch = fgetc(fp);
        if (ch == EOF) break;
        dst[got++] = (unsigned char)ch;
    }
    return got / size;
}

size_t fwrite(const void *ptr, size_t size, size_t nmemb, FILE *fp) {
    const unsigned char *src = (const unsigned char *)ptr;
    size_t total = size * nmemb;
    size_t put = 0;

    if (!fp || total == 0) return 0;
    while (put < total) {
        if (fputc(src[put], fp) == EOF) break;
        put++;
    }
    return put / size;
}

int fputs(const char *s, FILE *fp) {
    while (*s) {
        if (fputc((unsigned char)*s++, fp) == EOF) return EOF;
    }
    return 0;
}

char *fgets(char *s, int size, FILE *fp) {
    int i = 0;
    if (!s || size <= 0 || !fp) return NULL;
    while (i + 1 < size) {
        int ch = fgetc(fp);
        if (ch == EOF) {
            if (i == 0) return NULL;
            break;
        }
        s[i++] = (char)ch;
        if (ch == '\n') break;
    }
    s[i] = '\0';
    return s;
}

int fseek(FILE *fp, long offset, int whence) {
    int32_t res;
    if (!fp || is_std_stream(fp)) return -1;
    if (fp->flags & FILE_FL_DIRTY) {
        if (fflush(fp) == EOF) return -1;
    }
    if (whence == SEEK_CUR && fp->bpos < fp->blen) {
        offset -= (long)(fp->blen - fp->bpos);
    }
    fp->bpos = 0;
    fp->blen = 0;
    res = __sys_seek(fp->fd, (int32_t)offset, whence);
    if (res < 0L) return -1;
    fp->flags &= (uint8_t)(~FILE_FL_EOF);
    return 0;
}

long ftell(FILE *fp) {
    int32_t pos;
    if (!fp || is_std_stream(fp)) return -1L;
    pos = __sys_seek(fp->fd, 0L, SEEK_CUR);
    if (pos < 0L) return -1L;
    if (fp->flags & FILE_FL_DIRTY) pos += (int32_t)fp->bpos;
    else if (fp->bpos < fp->blen)  pos -= (int32_t)(fp->blen - fp->bpos);
    return (long)pos;
}

void rewind(FILE *fp) {
    if (fp) {
        fseek(fp, 0L, SEEK_SET);
        fp->flags &= (uint8_t)(~(FILE_FL_EOF | FILE_FL_ERR));
    }
}

int feof(FILE *fp)     { return fp ? ((fp->flags & FILE_FL_EOF) != 0) : 0; }
int ferror(FILE *fp)   { return fp ? ((fp->flags & FILE_FL_ERR) != 0) : 0; }
void clearerr(FILE *fp){ if (fp) fp->flags &= (uint8_t)(~(FILE_FL_EOF | FILE_FL_ERR)); }

int remove(const char *path) { return __sys_remove(path); }
int rename(const char *oldpath, const char *newpath) { return __sys_rename(oldpath, newpath); }
