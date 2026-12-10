/*
 * Copyright (C) 2026 Benoit Colson
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Portable ANSI C libc test suite (/SRC/C/LIBCTEST.C).
 * Uses ONLY standard <stdio.h>, <stdlib.h>, <string.h>, <ctype.h>, <stdint.h>, <stdbool.h>.
 *   cc /SRC/C/LIBCTEST.C -o /LT.BIN
 *   cc -mm /SRC/C/LIBCTEST.C -o /LT_MM.EXE
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <stdint.h>
#include <stdbool.h>

static int g_fail = 0;

static void check(bool cond, const char *name) {
    if (!cond) {
        printf("FAIL: %s\n", name);
        g_fail++;
    }
}

static int cmp_int(const void *a, const void *b) {
    int va = *(const int *)a;
    int vb = *(const int *)b;
    return (va < vb) ? -1 : ((va > vb) ? 1 : 0);
}

int main(int argc, char **argv) {
    char buf[64];
    char *p;
    int arr[6];
    int i;
    FILE *fp;

    printf("LIBCTEST: argc=%d", argc);
    for (i = 1; i < argc; i++) printf(" [%d]=%s", i, argv[i]);
    printf("\n");

    /* 1. argc/argv (stricmp handles CP/M 2.2 uppercase command tail too) */
    check(argc >= 3 && stricmp(argv[1], "foo") == 0 && stricmp(argv[2], "bar") == 0, "argc/argv");

    /* 2. printf / snprintf */
    snprintf(buf, sizeof(buf), "%d %u %04X %ld %-5s %%", -42, 65000u, 0x1A2Bu, 123456L, "hi");
    check(strcmp(buf, "-42 65000 1A2B 123456 hi    %") == 0, "snprintf");

    /* 3. ctype */
    check(isalpha('Z') && isdigit('7') && isxdigit('f') && isspace('\t'), "ctype_is");
    check(toupper('k') == 'K' && tolower('M') == 'm', "ctype_case");

    /* 4. string & mem */
    strcpy(buf, "hobby");
    strcat(buf, "OS");
    check(strcmp(buf, "hobbyOS") == 0 && stricmp(buf, "HOBBYos") == 0, "strcat/stricmp");
    check(strchr(buf, 'b') == buf + 2 && strrchr(buf, 'b') == buf + 3, "strchr/strrchr");
    check(strstr(buf, "byO") == buf + 3, "strstr");
    memmove(buf + 2, buf, 5);
    check(memcmp(buf, "hohobby", 7) == 0, "memmove/memcmp");

    /* 5. stdlib */
    check(atoi(" -123 ") == -123 && atol("100000") == 100000L, "atoi/atol");
    check(strtol("0x1F", &p, 0) == 31L && *p == '\0', "strtol");
    check(abs(-99) == 99 && labs(-70000L) == 70000L, "abs/labs");
    itoa(-255, buf, 10);
    check(strcmp(buf, "-255") == 0, "itoa");
    arr[0] = 42; arr[1] = -5; arr[2] = 17; arr[3] = 0; arr[4] = 99; arr[5] = 3;
    qsort(arr, 6, sizeof(int), cmp_int);
    check(arr[0] == -5 && arr[1] == 0 && arr[2] == 3 && arr[3] == 17 && arr[4] == 42 && arr[5] == 99, "qsort");

    /* 6. malloc / calloc / realloc / free */
    p = (char *)malloc(32);
    check(p != NULL, "malloc");
    if (p) {
        strcpy(p, "HelloHeap");
        p = (char *)realloc(p, 128);
        check(p != NULL && strcmp(p, "HelloHeap") == 0, "realloc");
        free(p);
    }
    p = (char *)calloc(16, 2);
    check(p != NULL && p[0] == 0 && p[31] == 0, "calloc");
    free(p);

    /* 7. Buffered FILE * I/O */
    fp = fopen("/LIBCTMP.TXT", "w");
    check(fp != NULL, "fopen_w");
    if (fp) {
        fprintf(fp, "Line1=%d\n", 123);
        fputs("Line2=OK\n", fp);
        fclose(fp);
    }
    fp = fopen("/LIBCTMP.TXT", "r");
    check(fp != NULL, "fopen_r");
    if (fp) {
        check(fgets(buf, sizeof(buf), fp) != NULL && strcmp(buf, "Line1=123\n") == 0, "fgets_1");
        check(ftell(fp) == 10L, "ftell");
        check(fgets(buf, sizeof(buf), fp) != NULL && strcmp(buf, "Line2=OK\n") == 0, "fgets_2");
        fseek(fp, 6L, SEEK_SET);
        check(fgetc(fp) == '1' && fgetc(fp) == '2' && fgetc(fp) == '3', "fseek/fgetc");
        fclose(fp);
    }
    check(remove("/LIBCTMP.TXT") == 0, "remove");

    if (g_fail == 0) {
        puts("LIBCTEST: ALL 7 LIBC SUITES PASSED!");
        return 0;
    }
    printf("LIBCTEST: %d FAILURE(S)\n", g_fail);
    return 1;
}
