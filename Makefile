# Copyright (C) 2026 Benoit Colson
# SPDX-License-Identifier: GPL-3.0-or-later

WATCOM := /opt/watcom
PATH   := $(WATCOM)/binl64:$(PATH)

86BOX  := /usr/local/bin/86Box
IMG    := book8088/disk.img
CFLAGS := -0 -fpi87 -ms -s -os -zl -ecc -zq -Iinclude -Ibuild
CFLAGS_MM := -0 -fpi87 -mm -s -os -zl -ecc -zq -zm -Iinclude -Ibuild
CFLAGS_NE := -2 -mm -s -os -zl -ecc -zq -Iinclude -Ibuild
DEBUG ?= 0
ifeq ($(DEBUG),1)
CFLAGS_MM += -dGEOS_SELF_TEST
endif

KERNEL_OBJS := build/entry.obj build/console.obj build/gfx.obj build/kbd.obj build/mouse.obj build/sound.obj build/mem.obj build/ems.obj build/xms.obj build/fat16.obj build/syscall.obj build/main.obj
USER_BINS   := build/hello.bin build/mem.bin build/keyb.bin build/edit.bin build/shell.bin build/forth.bin build/format.bin build/fdisk.bin build/chkdsk.bin build/gfxdemo.bin build/ramdisk.bin build/har.bin build/sam.bin build/mouse.bin build/play.bin build/volume.bin build/more.bin build/tree.bin build/vidsync.bin build/view.bin build/zcode.bin build/fm.bin build/cpm.bin build/basic.exe build/asm.exe build/asm80.exe build/ar.exe build/ld.exe build/cc.exe build/debug.bin build/tetris.bin build/pacman.bin build/speed.bin build/lolc.bin build/geos.exe build/desktop.geo build/geopaint.geo build/geowrite.geo build/geocalc.geo build/geochart.geo build/geoicon.geo build/notepad.da build/calc.da build/sysinfo.da build/music.da build/hobx.exe build/pmtest.exe
GEOS_FONTS  := build/bsw.fnt build/roma.fnt build/mono.fnt build/title.fnt
KEYMAPS     := build/us.map build/fr.map build/be.map

all: $(IMG)

build/boot.bin: boot/boot.asm
	mkdir -p build
	nasm -f bin $< -o $@

build/bootcode.h: build/boot.bin
	python3 -c "b = open('$<', 'rb').read(); open('$@', 'w').write('/* Auto-generated default boot sector */\nstatic const unsigned char default_boot_sector[512] = {\n' + ', '.join(f'0x{x:02x}' for x in b) + '\n};\n')"

build/mbr.bin: boot/mbr.asm
	mkdir -p build
	nasm -f bin $< -o $@

build/mbrcode.h: build/mbr.bin
	python3 -c "b = open('$<', 'rb').read(); open('$@', 'w').write('/* Auto-generated default MBR code */\nstatic const unsigned char default_mbr_code[446] = {\n' + ', '.join(f'0x{x:02x}' for x in b[:446]) + '\n};\n')"

build/entry.obj: kernel/entry.asm
	mkdir -p build
	nasm -f obj $< -o $@

build/fat16.obj: kernel/fat16.c include/hobbyos.h kernel/kernel.h build/bootcode.h build/mbrcode.h
	mkdir -p build
	wcc $(CFLAGS) $< -fo=$@

build/%.obj: kernel/%.c include/hobbyos.h kernel/kernel.h
	mkdir -p build
	wcc $(CFLAGS) $< -fo=$@

build/kernel.bin: $(KERNEL_OBJS)
	wlink format raw bin name $@ op map=build/kernel.map file { $(KERNEL_OBJS) } order clname CODE clname CONST clname DATA clname BSS

build/crt0.obj: user/crt0.asm
	mkdir -p build
	nasm -f obj $< -o $@

build/crt0_mz.obj: user/crt0_mz.asm
	mkdir -p build
	nasm -f obj $< -o $@

build/crt0_ne.obj: user/crt0_ne.asm
	mkdir -p build
	nasm -f obj $< -o $@

build/hobx_pm.obj: user/hobx_pm.asm
	mkdir -p build
	nasm -f obj $< -o $@

build/hobx.uobj: user/hobx.c include/hobbyos.h user/hobx.h
	mkdir -p build
	wcc $(CFLAGS) $< -fo=$@

build/hobx.exe: build/hobx_pm.obj build/hobx.uobj
	wlink format dos name $@ option start=_ustart file { build/hobx_pm.obj build/hobx.uobj }

build/pmtest_stub.exe: user/hobx_stub.asm
	mkdir -p build
	nasm -f bin -DAPP_NAME='"PMTEST.EXE"' $< -o $@

build/%.neobj: user/%.c include/hobbyos.h include/hobx.h
	mkdir -p build
	wcc $(CFLAGS_NE) $< -fo=$@

build/pmtest.exe: build/crt0_ne.obj build/pmtest.neobj build/pmtest_stub.exe
	wlink format os2 name $@ option start=_nestart option stack=4096 option stub=build/pmtest_stub.exe file { build/crt0_ne.obj build/pmtest.neobj }

build/%.uobj: user/%.c include/hobbyos.h
	mkdir -p build
	wcc $(CFLAGS) $< -fo=$@

build/%.uobj_mm: user/%.c include/hobbyos.h
	mkdir -p build
	wcc $(CFLAGS_MM) $< -fo=$@

build/asm.uobj_mm build/asm_expr.uobj_mm build/asm_enc.uobj_mm build/asm80_enc.uobj_mm build/ar.uobj_mm build/ld.uobj_mm: user/asm.h
build/cc.uobj_mm build/cc_lex.uobj_mm build/cc_parse.uobj_mm build/cc_x86.uobj_mm build/cc_8080.uobj_mm: user/cc.h
build/geos_int60.obj: user/geos_int60.asm
	mkdir -p build
	nasm -f obj $< -o $@

build/geos_kernal.uobj_mm: user/geos_kernal.c include/hobbyos.h user/geos.h user/geos_api.h
	mkdir -p build
	wcc $(CFLAGS_MM) $< -fo=$@

build/geos_gfx.uobj_mm build/geos_vlir.uobj_mm build/geos_ui.uobj_mm build/geos_da.uobj_mm: user/geos.h

build/geos.exe: build/crt0_mz.obj build/geos_int60.obj build/geos_kernal.uobj_mm build/geos_gfx.uobj_mm build/geos_vlir.uobj_mm build/geos_ui.uobj_mm build/geos_da.uobj_mm
	wlink format dos name $@ option start=_ustart file { build/crt0_mz.obj build/geos_int60.obj build/geos_kernal.uobj_mm build/geos_gfx.uobj_mm build/geos_vlir.uobj_mm build/geos_ui.uobj_mm build/geos_da.uobj_mm }

build/crt0_geo.obj: user/crt0_geo.asm
	mkdir -p build
	nasm -f obj $< -o $@

build/geos_desktop.uobj_mm: user/geos_desktop.c include/hobbyos.h user/geos.h user/geos_api.h
	mkdir -p build
	wcc $(CFLAGS_MM) $< -fo=$@

build/desktop.geo: build/crt0_geo.obj build/geos_desktop.uobj_mm
	wlink format dos name $@ option start=_ustart file { build/crt0_geo.obj build/geos_desktop.uobj_mm }

build/geopaint.uobj_mm: user/geopaint.c include/hobbyos.h user/geos.h user/geos_api.h
	mkdir -p build
	wcc $(CFLAGS_MM) $< -fo=$@

build/geopaint.geo: build/crt0_geo.obj build/geopaint.uobj_mm
	wlink format dos name $@ option start=_ustart file { build/crt0_geo.obj build/geopaint.uobj_mm }

build/geowrite.uobj_mm: user/geowrite.c include/hobbyos.h user/geos.h user/geos_api.h
	mkdir -p build
	wcc $(CFLAGS_MM) $< -fo=$@

build/geowrite.geo: build/crt0_geo.obj build/geowrite.uobj_mm
	wlink format dos name $@ option start=_ustart file { build/crt0_geo.obj build/geowrite.uobj_mm }

build/geocalc.uobj_mm: user/geocalc.c include/hobbyos.h user/geos.h user/geos_api.h
	mkdir -p build
	wcc $(CFLAGS_MM) $< -fo=$@

build/geocalc.geo: build/crt0_geo.obj build/geocalc.uobj_mm
	wlink format dos name $@ option start=_ustart file { build/crt0_geo.obj build/geocalc.uobj_mm }

build/geochart.uobj_mm: user/geochart.c include/hobbyos.h user/geos.h user/geos_api.h
	mkdir -p build
	wcc $(CFLAGS_MM) $< -fo=$@

build/geochart.geo: build/crt0_geo.obj build/geochart.uobj_mm
	wlink format dos name $@ option start=_ustart file { build/crt0_geo.obj build/geochart.uobj_mm }

build/geoicon.uobj_mm: user/geoicon.c include/hobbyos.h user/geos.h user/geos_api.h
	mkdir -p build
	wcc $(CFLAGS_MM) $< -fo=$@

build/geoicon.geo: build/crt0_geo.obj build/geoicon.uobj_mm
	wlink format dos name $@ option start=_ustart file { build/crt0_geo.obj build/geoicon.uobj_mm }

build/da_notepad.uobj_mm: user/da_notepad.c include/hobbyos.h user/geos.h user/geos_api.h
	mkdir -p build
	wcc $(CFLAGS_MM) $< -fo=$@

build/notepad.da: build/crt0_geo.obj build/da_notepad.uobj_mm
	wlink format dos name $@ option start=_ustart file { build/crt0_geo.obj build/da_notepad.uobj_mm }

build/da_calc.uobj_mm: user/da_calc.c include/hobbyos.h user/geos.h user/geos_api.h
	mkdir -p build
	wcc $(CFLAGS_MM) $< -fo=$@

build/calc.da: build/crt0_geo.obj build/da_calc.uobj_mm
	wlink format dos name $@ option start=_ustart file { build/crt0_geo.obj build/da_calc.uobj_mm }

build/da_sysinfo.uobj_mm: user/da_sysinfo.c include/hobbyos.h user/geos.h user/geos_api.h
	mkdir -p build
	wcc $(CFLAGS_MM) $< -fo=$@

build/sysinfo.da: build/crt0_geo.obj build/da_sysinfo.uobj_mm
	wlink format dos name $@ option start=_ustart file { build/crt0_geo.obj build/da_sysinfo.uobj_mm }

build/da_music.uobj_mm: user/da_music.c include/hobbyos.h user/geos.h user/geos_api.h
	mkdir -p build
	wcc $(CFLAGS_MM) $< -fo=$@

build/music.da: build/crt0_geo.obj build/da_music.uobj_mm
	wlink format dos name $@ option start=_ustart file { build/crt0_geo.obj build/da_music.uobj_mm }

$(GEOS_FONTS): tools/gen_geos_fonts.py
	python3 tools/gen_geos_fonts.py build

build/asm.exe: build/crt0_mz.obj build/asm.uobj_mm build/asm_expr.uobj_mm build/asm_enc.uobj_mm
	wlink format dos name $@ option start=_ustart file { build/crt0_mz.obj build/asm.uobj_mm build/asm_expr.uobj_mm build/asm_enc.uobj_mm }

build/asm80.exe: build/crt0_mz.obj build/asm.uobj_mm build/asm_expr.uobj_mm build/asm80_enc.uobj_mm
	wlink format dos name $@ option start=_ustart file { build/crt0_mz.obj build/asm.uobj_mm build/asm_expr.uobj_mm build/asm80_enc.uobj_mm }

build/cc.exe: build/crt0_mz.obj build/cc.uobj_mm build/cc_lex.uobj_mm build/cc_parse.uobj_mm build/cc_x86.uobj_mm build/cc_8080.uobj_mm
	wlink format dos name $@ option start=_ustart file { build/crt0_mz.obj build/cc.uobj_mm build/cc_lex.uobj_mm build/cc_parse.uobj_mm build/cc_x86.uobj_mm build/cc_8080.uobj_mm }

build/asm_host: user/asm.h user/asm.c user/asm_expr.c user/asm_enc.c tools/asm_host_shim/hobbyos.h tools/asm_host_shim/host_main.c
	mkdir -p build
	gcc -O2 -Itools/asm_host_shim -Iuser user/asm.c user/asm_expr.c user/asm_enc.c tools/asm_host_shim/host_main.c -o $@

build/asm80_host: user/asm.h user/asm.c user/asm_expr.c user/asm80_enc.c tools/asm_host_shim/hobbyos.h tools/asm_host_shim/host_main.c
	mkdir -p build
	gcc -O2 -Itools/asm_host_shim -Iuser user/asm.c user/asm_expr.c user/asm80_enc.c tools/asm_host_shim/host_main.c -o $@

build/cc_host: user/cc.h user/cc.c user/cc_lex.c user/cc_parse.c user/cc_x86.c user/cc_8080.c tools/asm_host_shim/hobbyos.h tools/asm_host_shim/host_main.c
	mkdir -p build
	gcc -O2 -Itools/asm_host_shim -Iuser -DHOBBYOS_HOST_SHIM user/cc.c user/cc_lex.c user/cc_parse.c user/cc_x86.c user/cc_8080.c tools/asm_host_shim/host_main.c -o $@

build/lib_crt0.o: lib/crt0.asm build/asm_host
	./build/asm_host -f obj $< -o $@

build/lib_crt0_mm.o: lib/crt0_mm.asm build/asm_host
	./build/asm_host -f obj $< -o $@

build/lib_crt0_cpm.o: lib/crt0_cpm.asm build/asm80_host
	./build/asm80_host -f obj $< -o $@

build/rt80.lib: lib/rt80.asm build/asm80_host tools/hlib.py
	python3 tools/hlib.py build-lib ./build/asm80_host $< build/rt80_objs $@

build/libos.lib: lib/libos.asm build/asm_host tools/hlib.py
	python3 tools/hlib.py build-lib ./build/asm_host $< build/libos_objs $@

build/libos_mm.lib: lib/libos.asm build/asm_host tools/hlib.py
	python3 tools/hlib.py build-lib-mm ./build/asm_host $< build/libos_mm_objs $@

build/rt86.lib: lib/rt86.asm build/asm_host tools/hlib.py
	python3 tools/hlib.py build-lib ./build/asm_host $< build/rt86_objs $@

build/rt86_mm.lib: lib/rt86.asm build/asm_host tools/hlib.py
	python3 tools/hlib.py build-lib-mm ./build/asm_host $< build/rt86_mm_objs $@

LIBC_MODS   := ctype string stdlib malloc con_io printf fprintf stdio sys_con sys_heap sys_file
LIBC80_MODS := ctype str_base string stdlib malloc con_io printf fprintf stdio cpm_con cpm_heap cpm_file
LIBC_SRCS   := $(addprefix libc/,$(addsuffix .c,$(LIBC_MODS)))
LIBC80_SRCS := $(addprefix libc/,$(addsuffix .c,$(LIBC80_MODS)))
LIBC_HDRS   := $(wildcard libc/inc/*.h) lib/hobbyos.h

build/libc.lib: $(LIBC_SRCS) $(LIBC_HDRS) build/cc_host build/asm_host tools/hlib.py
	mkdir -p build/libc_objs
	@for m in $(LIBC_MODS); do \
		./build/cc_host -S -I libc/inc libc/$$m.c -o build/libc_objs/$$m.asm || exit 1; \
		./build/asm_host -O -f obj build/libc_objs/$$m.asm -o build/libc_objs/$$m.o || exit 1; \
	done
	python3 tools/hlib.py pack $@ $(addprefix build/libc_objs/,$(addsuffix .o,$(LIBC_MODS)))

build/libc_mm.lib: $(LIBC_SRCS) $(LIBC_HDRS) build/cc_host build/asm_host tools/hlib.py
	mkdir -p build/libc_mm_objs
	@for m in $(LIBC_MODS); do \
		./build/cc_host -mm -S -I libc/inc libc/$$m.c -o build/libc_mm_objs/$$m.asm || exit 1; \
		./build/asm_host -O -f obj build/libc_mm_objs/$$m.asm -o build/libc_mm_objs/$$m.o || exit 1; \
	done
	python3 tools/hlib.py pack $@ $(addprefix build/libc_mm_objs/,$(addsuffix .o,$(LIBC_MODS)))

build/libc80.lib: $(LIBC80_SRCS) $(LIBC_HDRS) build/cc_host build/asm80_host tools/hlib.py
	mkdir -p build/libc80_objs
	@for m in $(LIBC80_MODS); do \
		./build/cc_host -m80 -S -I libc/inc libc/$$m.c -o build/libc80_objs/$$m.asm || exit 1; \
		./build/asm80_host -f obj build/libc80_objs/$$m.asm -o build/libc80_objs/$$m.o || exit 1; \
	done
	python3 tools/hlib.py pack $@ $(addprefix build/libc80_objs/,$(addsuffix .o,$(LIBC80_MODS)))

build/%.exe: build/crt0_mz.obj build/%.uobj_mm
	wlink format dos name $@ option start=_ustart file { build/crt0_mz.obj build/$*.uobj_mm }

build/cpm_v20.obj: user/cpm_v20.asm
	mkdir -p build
	nasm -f obj $< -o $@

build/cpm.bin: build/crt0.obj build/cpm.uobj build/cpm_v20.obj
	wlink format raw bin name $@ file { build/crt0.obj build/cpm.uobj build/cpm_v20.obj } order clname CODE clname CONST clname DATA clname BSS clname END

build/debug_stub.obj: user/debug_stub.asm
	mkdir -p build
	nasm -f obj $< -o $@

build/debug.bin: build/crt0.obj build/debug.uobj build/debug_dis.uobj build/debug_stub.obj
	wlink format raw bin name $@ file { build/crt0.obj build/debug.uobj build/debug_dis.uobj build/debug_stub.obj } order clname CODE clname CONST clname DATA clname BSS clname END

build/speed_asm.obj: user/speed_asm.asm
	mkdir -p build
	nasm -f obj $< -o $@

build/speed.bin: build/crt0.obj build/speed.uobj build/speed_asm.obj
	wlink format raw bin name $@ file { build/crt0.obj build/speed.uobj build/speed_asm.obj } order clname CODE clname CONST clname DATA clname BSS clname END

build/test80.com: tools/gen_test80.py
	mkdir -p build
	python3 tools/gen_test80.py $@

build/%.bin: build/crt0.obj build/%.uobj
	wlink format raw bin name $@ file { build/crt0.obj build/$*.uobj } order clname CODE clname CONST clname DATA clname BSS clname END

build/forth.bin: user/forth.asm
	mkdir -p build
	nasm -f bin $< -o $@

$(KEYMAPS): tools/mkkeymap.py
	python3 tools/mkkeymap.py build

build/sam.mdl: tools/train_sam.py
	mkdir -p build
	python3 tools/train_sam.py $@

MUSIC_FILES := build/ode.imf build/wonderin.imf build/keen.imf build/chime.wav build/tetris.imf build/pacman.imf

build/pacman.imf: tools/gen_pacman_imf.py
	mkdir -p build
	python3 tools/gen_pacman_imf.py $@

build/tetris.imf: tools/gen_tetris_imf.py
	mkdir -p build
	python3 tools/gen_tetris_imf.py $@

build/ode.imf: tools/gen_imf.py
	mkdir -p build
	python3 tools/gen_imf.py $@

build/wonderin.imf: music/wonderin.imf
	mkdir -p build
	cp $< $@

build/keen.imf: music/keen.imf
	mkdir -p build
	cp $< $@

build/chime.wav: tools/gen_wav.py
	mkdir -p build
	python3 tools/gen_wav.py $@

build/sample.cga: tools/gen_cga.py
	mkdir -p build
	python3 tools/gen_cga.py $@

build/sample.pcx: tools/gen_pcx.py
	mkdir -p build
	python3 tools/gen_pcx.py $@

build/sample.vga: tools/gen_vga.py
	mkdir -p build
	python3 tools/gen_vga.py $@

$(IMG): build/boot.bin build/kernel.bin $(USER_BINS) $(KEYMAPS) $(GEOS_FONTS) build/sam.mdl $(MUSIC_FILES) build/sample.cga build/sample.pcx build/sample.vga games/zork1.z3 boot.sh tools/fat16.py build/test80.com $(wildcard basic/*.bas) $(wildcard asm/*) user/forth.asm build/lib_crt0.o build/lib_crt0_mm.o build/lib_crt0_cpm.o build/libos.lib build/libos_mm.lib build/rt86.lib build/rt86_mm.lib build/rt80.lib build/libc.lib build/libc_mm.lib build/libc80.lib $(LIBC_HDRS) user/asm.h $(wildcard c/*.c) $(wildcard lol/*.lol) user/volume.c user/keyb.c user/ar.c user/ld.c user/asm.c user/asm_expr.c user/asm_enc.c user/asm80_enc.c user/cc.h user/cc.c user/cc_lex.c user/cc_parse.c user/cc_x86.c user/cc_8080.c user/tchain_build.sh
	dd if=/dev/zero of=$@ bs=512 count=20808 status=none
	/usr/sbin/mkfs.fat -a -F 16 -s 4 -R 1 -f 2 -r 512 -g 4/17 -M 0xF8 -D 0x80 -n "HOBBYOS" $@ >/dev/null
	python3 tools/fat16.py $@ build/boot.bin \
		build/kernel.bin:KERNEL.BIN \
		build/shell.bin:/BIN/SHELL.BIN \
		build/mem.bin:/BIN/MEM.BIN \
		build/keyb.bin:/BIN/KEYB.BIN \
		build/edit.bin:/BIN/EDIT.BIN \
		build/hello.bin:/BIN/HELLO.BIN \
		build/forth.bin:/BIN/FORTH.BIN \
		build/format.bin:/BIN/FORMAT.BIN \
		build/fdisk.bin:/BIN/FDISK.BIN \
		build/chkdsk.bin:/BIN/CHKDSK.BIN \
		build/gfxdemo.bin:/BIN/GFXDEMO.BIN \
		build/ramdisk.bin:/BIN/RAMDISK.BIN \
		build/har.bin:/BIN/HAR.BIN \
		build/sam.bin:/BIN/SAM.BIN \
		build/mouse.bin:/BIN/MOUSE.BIN \
		build/play.bin:/BIN/PLAY.BIN \
		build/volume.bin:/BIN/VOLUME.BIN \
		build/more.bin:/BIN/MORE.BIN \
		build/tree.bin:/BIN/TREE.BIN \
		build/vidsync.bin:/BIN/VIDSYNC.BIN \
		build/view.bin:/BIN/VIEW.BIN \
		build/zcode.bin:/BIN/ZCODE.BIN \
		build/fm.bin:/BIN/FM.BIN \
		build/cpm.bin:/BIN/CPM.BIN \
		build/basic.exe:/BIN/BASIC.EXE \
		build/asm.exe:/BIN/ASM.EXE \
		build/asm80.exe:/BIN/ASM80.EXE \
		build/ar.exe:/BIN/AR.EXE \
		build/ld.exe:/BIN/LD.EXE \
		build/cc.exe:/BIN/CC.EXE \
		build/debug.bin:/BIN/DEBUG.BIN \
		lib/hobbyos.h:/INC/HOBBYOS.H \
		user/asm.h:/INC/ASM.H \
		libc/inc/stddef.h:/INC/STDDEF.H \
		libc/inc/stdint.h:/INC/STDINT.H \
		libc/inc/stdbool.h:/INC/STDBOOL.H \
		libc/inc/stdarg.h:/INC/STDARG.H \
		libc/inc/ctype.h:/INC/CTYPE.H \
		libc/inc/string.h:/INC/STRING.H \
		libc/inc/stdlib.h:/INC/STDLIB.H \
		libc/inc/stdio.h:/INC/STDIO.H \
		build/lib_crt0.o:/LIB/CRT0.O \
		build/lib_crt0_mm.o:/LIB/CRT0_MM.O \
		build/lib_crt0_cpm.o:/LIB/CRT0_CPM.O \
		build/libc.lib:/LIB/LIBC.LIB \
		build/libc_mm.lib:/LIB/LIBC_MM.LIB \
		build/libc80.lib:/LIB/LIBC80.LIB \
		build/libos.lib:/LIB/LIBOS.LIB \
		build/libos_mm.lib:/LIB/LIBOS_MM.LIB \
		build/rt86.lib:/LIB/RT86.LIB \
		build/rt86_mm.lib:/LIB/RT86_MM.LIB \
		build/rt80.lib:/LIB/RT80.LIB \
		c/hello.c:/SRC/C/HELLO.C \
		c/ctest.c:/SRC/C/CTEST.C \
		c/p2lib.c:/SRC/C/P2LIB.C \
		c/p2main.c:/SRC/C/P2MAIN.C \
		c/p2btest.c:/SRC/C/P2BTEST.C \
		c/fartest.c:/SRC/C/FARTEST.C \
		c/libctest.c:/SRC/C/LIBCTEST.C \
		c/pi.c:/SRC/C/PI.C\
		user/keyb.c:/SRC/C/KEYB.C \
		user/volume.c:/SRC/C/VOLUME.C \
		asm/defs.inc:/SRC/ASM/DEFS.INC \
		asm/hello.asm:/SRC/ASM/HELLO.ASM \
		asm/hello80.asm:/SRC/ASM/HELLO80.ASM \
		asm/objtest.asm:/SRC/ASM/OBJTEST.ASM \
		asm/linklib.asm:/SRC/ASM/LINKLIB.ASM \
		asm/linkmain.asm:/SRC/ASM/LINKMAIN.ASM \
		asm/exetest.asm:/SRC/ASM/EXETEST.ASM \
		user/forth.asm:/SRC/ASM/FORTH.ASM \
		user/ar.c:/SRC/TCHAIN/AR.C \
		user/ld.c:/SRC/TCHAIN/LD.C \
		user/asm.h:/SRC/TCHAIN/ASM.H \
		user/asm.c:/SRC/TCHAIN/ASM.C \
		user/asm_expr.c:/SRC/TCHAIN/ASM_EXPR.C \
		user/asm_enc.c:/SRC/TCHAIN/ASM_ENC.C \
		user/asm80_enc.c:/SRC/TCHAIN/ASM80ENC.C \
		user/cc.h:/SRC/TCHAIN/CC.H \
		user/cc.c:/SRC/TCHAIN/CC.C \
		user/cc_lex.c:/SRC/TCHAIN/CC_LEX.C \
		user/cc_parse.c:/SRC/TCHAIN/CC_PARSE.C \
		user/cc_x86.c:/SRC/TCHAIN/CC_X86.C \
		user/cc_8080.c:/SRC/TCHAIN/CC_8080.C \
		user/tchain_build.sh:/SRC/TCHAIN/BUILD.SH \
		build/tetris.bin:/BIN/TETRIS.BIN \
		build/pacman.bin:/BIN/PACMAN.BIN \
		build/speed.bin:/BIN/SPEED.BIN \
		build/lolc.bin:/BIN/LOLC.BIN \
		build/geos.exe:/BIN/GEOS.EXE \
		build/hobx.exe:/BIN/HOBX.EXE \
		build/pmtest.exe:/BIN/PMTEST.EXE \
		build/desktop.geo:/GEOS/DESKTOP.GEO \
		build/geopaint.geo:/GEOS/APPS/GEOPAINT.GEO \
		build/geowrite.geo:/GEOS/APPS/GEOWRITE.GEO \
		build/geocalc.geo:/GEOS/APPS/GEOCALC.GEO \
		build/geochart.geo:/GEOS/APPS/GEOCHART.GEO \
		build/geoicon.geo:/GEOS/APPS/GEOICON.GEO \
		build/notepad.da:/GEOS/DA/NOTEPAD.DA \
		build/calc.da:/GEOS/DA/CALC.DA \
		build/sysinfo.da:/GEOS/DA/SYSINFO.DA \
		build/music.da:/GEOS/DA/MUSIC.DA \
		build/bsw.fnt:/GEOS/FONTS/BSW.FNT \
		build/roma.fnt:/GEOS/FONTS/ROMA.FNT \
		build/mono.fnt:/GEOS/FONTS/MONO.FNT \
		build/title.fnt:/GEOS/FONTS/TITLE.FNT \
		lol/hello.lol:/SRC/LOL/HELLO.LOL \
		lol/fizzbuzz.lol:/SRC/LOL/FIZZBUZZ.LOL \
		lol/fib.lol:/SRC/LOL/FIB.LOL \
		basic/math.bas:/BASIC/MATH.BAS \
		basic/sys.bas:/BASIC/SYS.BAS \
		basic/test1.bas:/BASIC/TEST1.BAS \
		basic/test2.bas:/BASIC/TEST2.BAS \
		basic/test3.bas:/BASIC/TEST3.BAS \
		basic/str.bas:/BASIC/STR.BAS \
		basic/err.bas:/BASIC/ERR.BAS \
		basic/event.bas:/BASIC/EVENT.BAS \
		basic/random.bas:/BASIC/RANDOM.BAS \
		basic/final.bas:/BASIC/FINAL.BAS \
		basic/phase13.bas:/BASIC/PHASE13.BAS \
		basic/phase14.bas:/BASIC/PHASE14.BAS \
		basic/phase15.bas:/BASIC/PHASE15.BAS \
		basic/phase16.bas:/BASIC/PHASE16.BAS \
		basic/joytest.bas:/BASIC/JOYTEST.BAS \
		build/test80.com:/BIN/TEST80.COM \
		games/zork1.z3:/GAMES/ZORK1.Z3 \
		build/sample.cga:/PICS/SAMPLE.CGA \
		build/sample.pcx:/PICS/SAMPLE.PCX \
		build/sample.vga:/PICS/SAMPLE.VGA \
		build/sam.mdl:/MODELS/SAM.MDL \
		build/ode.imf:/MUSIC/ODE.IMF \
		build/wonderin.imf:/MUSIC/WONDERIN.IMF \
		build/keen.imf:/MUSIC/KEEN.IMF \
		build/chime.wav:/MUSIC/CHIME.WAV \
		build/tetris.imf:/MUSIC/TETRIS.IMF \
		build/pacman.imf:/MUSIC/PACMAN.IMF \
		build/boot.bin:/BIN/BOOT.BIN \
		boot.sh:/BOOT.SH \
		build/us.map:/KEYMAPS/US.MAP \
		build/fr.map:/KEYMAPS/FR.MAP \
		build/be.map:/KEYMAPS/BE.MAP

clean:
	rm -rf build

run: $(IMG)
	$(86BOX) -P book8088 &
	sleep 1
	gdb -batch -ex "target remote :12345" -ex "c"

agent-test: $(IMG)
	timeout 90s env QT_QPA_PLATFORM=offscreen $(86BOX) -P book8088 > build/run.log 2>&1 & \
	PID=$$!; \
	trap "kill $$PID 2>/dev/null || true" EXIT; \
	while ! nc -z 127.0.0.1 12345; do sleep 0.1; done; \
	gdb -batch -ex "set architecture i8086" -ex "target remote :12345" -ex "c"; \
	sleep 40; \
	kill $$PID 2>/dev/null || true; \
	cat build/run.log
