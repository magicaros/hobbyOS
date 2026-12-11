# Copyright (C) 2026 Benoit Colson
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Native hobbyOS Toolchain Self-Build Script (/SRC/TCHAIN/BUILD.SH)
# Builds AR.EXE, LD.EXE, ASM.EXE, ASM80.EXE, and CC.EXE (-mm) into /SRC/TCHAIN/OUT.

@echo off
cd /SRC/TCHAIN
mkdir OUT

echo === [1/5] Building AR.EXE ===
cc -v -S AR.C -o AR.ASM
asm -O0 -f obj AR.ASM -o AR.O
ld -v -f exe -s 8192 /LIB/CRT0.O AR.O /LIB/LIBOS.LIB /LIB/RT86.LIB -o OUT/AR.EXE
rm AR.ASM
rm AR.O

echo === [2/5] Building LD.EXE ===
cc -v -S LD.C -o LD.ASM
asm -O0 -f obj LD.ASM -o LD.O
ld -v -f exe -s 8192 /LIB/CRT0.O LD.O /LIB/LIBOS.LIB /LIB/RT86.LIB -o OUT/LD.EXE
rm LD.ASM
rm LD.O

echo === [3/5] Building ASM.EXE ===
cc -v -S ASM.C -o ASM.ASM
asm -O0 -f obj ASM.ASM -o ASM.O
rm ASM.ASM
cc -v -S ASM_EXPR.C -o ASM_EXPR.ASM
asm -O0 -f obj ASM_EXPR.ASM -o ASM_EXPR.O
rm ASM_EXPR.ASM
cc -v -S ASM_ENC.C -o ASM_ENC.ASM
asm -O0 -f obj ASM_ENC.ASM -o ASM_ENC.O
rm ASM_ENC.ASM
ld -v -f exe -s 8192 /LIB/CRT0.O ASM.O ASM_EXPR.O ASM_ENC.O /LIB/LIBOS.LIB /LIB/RT86.LIB -o OUT/ASM.EXE
rm ASM_ENC.O

echo === [4/5] Building ASM80.EXE ===
cc -v -S ASM80ENC.C -o ASM80ENC.ASM
asm -O0 -f obj ASM80ENC.ASM -o ASM80ENC.O
rm ASM80ENC.ASM
ld -v -f exe -s 8192 /LIB/CRT0.O ASM.O ASM_EXPR.O ASM80ENC.O /LIB/LIBOS.LIB /LIB/RT86.LIB -o OUT/ASM80.EXE
rm ASM.O
rm ASM_EXPR.O
rm ASM80ENC.O

echo === [5/5] Building CC.EXE (-mm) ===
cc -v -mm -S CC.C -o CC.ASM
asm -O0 -f obj CC.ASM -o CC.O
rm CC.ASM
cc -v -mm -S CC_LEX.C -o CCL.ASM
asm -O0 -f obj CCL.ASM -o CCL.O
rm CCL.ASM
cc -v -mm -S CC_PARSE.C -o CCP.ASM
asm -O0 -f obj CCP.ASM -o CCP.O
rm CCP.ASM
cc -v -mm -S CC_X86.C -o CCX.ASM
asm -O0 -f obj CCX.ASM -o CCX.O
rm CCX.ASM
cc -v -mm -S CC_8080.C -o CC8.ASM
asm -O0 -f obj CC8.ASM -o CC8.O
rm CC8.ASM
ld -v -f exe -s 8192 /LIB/CRT0_MM.O CC.O CCL.O CCP.O CCX.O CC8.O /LIB/LIBOS_MM.LIB /LIB/RT86_MM.LIB -o OUT/CC.EXE
rm CC.O
rm CCL.O
rm CCP.O
rm CCX.O
rm CC8.O

echo === Toolchain build complete in /SRC/TCHAIN/OUT ===
ls OUT
echo To install into /BIN:
echo   cp /SRC/TCHAIN/OUT/AR.EXE /BIN/AR.EXE
echo   cp /SRC/TCHAIN/OUT/LD.EXE /BIN/LD.EXE
echo   cp /SRC/TCHAIN/OUT/ASM.EXE /BIN/ASM.EXE
echo   cp /SRC/TCHAIN/OUT/ASM80.EXE /BIN/ASM80.EXE
echo   cp /SRC/TCHAIN/OUT/CC.EXE /BIN/CC.EXE
