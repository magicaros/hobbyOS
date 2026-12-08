#!/usr/bin/env python3
# Copyright (C) 2026 Benoit Colson
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Host HLIB v1 Static Library Archiver & Source Splitter for hobbyOS.
# Produces byte-identical HLIB v1 (.LIB) archives to native /BIN/AR.EXE.

import os
import re
import struct
import subprocess
import sys

HOBO_MAGIC = b"HOBO"
HOBO_VERSION = 1
HOBO_HDR_FMT = "<4sHHHHHHHH3H"
HOBO_HDR_SIZE = struct.calcsize(HOBO_HDR_FMT)  # 26 bytes
HOBO_SYM_FMT = "<HHBBH"
HOBO_SYM_SIZE = struct.calcsize(HOBO_SYM_FMT)  # 8 bytes
HOBO_REL_SIZE = 8

HOBO_SYM_GLOBAL = 0x01
HOBO_SYM_EXTERN = 0x02

HLIB_MAGIC = b"HLIB"
HLIB_VERSION = 1
HLIB_NAME_LEN = 16
HLIB_HDR_FMT = "<4sHHHHIIHH"
HLIB_HDR_SIZE = struct.calcsize(HLIB_HDR_FMT)  # 24 bytes
HLIB_MEM_FMT = f"<{HLIB_NAME_LEN}sII"
HLIB_SYM_FMT = "<HH"


def extract_hobo_globals(blob: bytes, path: str):
    if len(blob) < HOBO_HDR_SIZE:
        raise ValueError(f"{path}: truncated HOBO header")
    fields = struct.unpack_from(HOBO_HDR_FMT, blob, 0)
    magic, ver, _flags, text_sz, data_sz, _bss_sz, sym_cnt, rel_cnt, str_sz = fields[:9]
    if magic != HOBO_MAGIC or ver != HOBO_VERSION:
        raise ValueError(f"{path}: not a valid HOBO v1 object")

    sym_off = HOBO_HDR_SIZE + text_sz + data_sz
    rel_off = sym_off + sym_cnt * HOBO_SYM_SIZE
    str_off = rel_off + rel_cnt * HOBO_REL_SIZE
    strtab = blob[str_off:str_off + str_sz]

    globals_out = []
    for i in range(sym_cnt):
        name_off, _val, _sec, sflags, _res = struct.unpack_from(
            HOBO_SYM_FMT, blob, sym_off + i * HOBO_SYM_SIZE
        )
        if (sflags & HOBO_SYM_GLOBAL) and not (sflags & HOBO_SYM_EXTERN):
            end = strtab.find(b"\x00", name_off)
            if end < 0:
                end = len(strtab)
            name = strtab[name_off:end].decode("ascii")
            globals_out.append(name)
    return globals_out


def pack_hlib(out_path: str, obj_paths):
    members = []
    sym_entries = []
    strtab = bytearray()

    cur_off = HLIB_HDR_SIZE
    blobs = []

    for m_idx, path in enumerate(obj_paths):
        with open(path, "rb") as f:
            blob = f.read()
        syms = extract_hobo_globals(blob, path)
        bname = os.path.basename(path).upper().encode("ascii")[: HLIB_NAME_LEN - 1]
        bname_padded = bname.ljust(HLIB_NAME_LEN, b"\x00")
        members.append((bname_padded, cur_off, len(blob)))
        blobs.append(blob)
        cur_off += len(blob)

        for sym in syms:
            name_off = len(strtab)
            strtab.extend(sym.encode("ascii"))
            strtab.append(0)
            sym_entries.append((name_off, m_idx))

    dir_off = cur_off
    sym_off = dir_off + len(members) * struct.calcsize(HLIB_MEM_FMT)

    hdr = struct.pack(
        HLIB_HDR_FMT,
        HLIB_MAGIC,
        HLIB_VERSION,
        0,
        len(members),
        len(sym_entries),
        dir_off,
        sym_off,
        len(strtab),
        0,
    )

    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    with open(out_path, "wb") as f:
        f.write(hdr)
        for blob in blobs:
            f.write(blob)
        for bname_padded, off, sz in members:
            f.write(struct.pack(HLIB_MEM_FMT, bname_padded, off, sz))
        for name_off, m_idx in sym_entries:
            f.write(struct.pack(HLIB_SYM_FMT, name_off, m_idx))
        f.write(strtab)


def list_hlib(lib_path: str):
    with open(lib_path, "rb") as f:
        data = f.read()
    magic, ver, _flags, m_cnt, s_cnt, dir_off, sym_off, str_sz, _res = struct.unpack_from(
        HLIB_HDR_FMT, data, 0
    )
    if magic != HLIB_MAGIC or ver != HLIB_VERSION:
        raise ValueError(f"{lib_path}: not a valid HLIB v1 archive")

    members = []
    msize = struct.calcsize(HLIB_MEM_FMT)
    for i in range(m_cnt):
        name_b, off, sz = struct.unpack_from(HLIB_MEM_FMT, data, dir_off + i * msize)
        name = name_b.split(b"\x00", 1)[0].decode("ascii")
        members.append((name, off, sz))

    str_base = sym_off + s_cnt * struct.calcsize(HLIB_SYM_FMT)
    strtab = data[str_base:str_base + str_sz]
    mem_syms = [[] for _ in range(m_cnt)]
    for i in range(s_cnt):
        noff, midx = struct.unpack_from(HLIB_SYM_FMT, data, sym_off + i * 4)
        end = strtab.find(b"\x00", noff)
        sname = strtab[noff:end].decode("ascii")
        mem_syms[midx].append(sname)

    print(f"{lib_path}: {m_cnt} members, {s_cnt} symbols")
    for i, (name, off, sz) in enumerate(members):
        print(f"  {name:16s} {sz:5d} B  {' '.join(mem_syms[i])}")


def transform_mm_lines(body):
    """Transform small-model cdecl assembly member into medium-model (far call/retf, [bp+N+2])."""
    out = []
    in_local_helper = False
    bp_re = re.compile(r"\[bp\s*\+\s*(\d+)\]")
    call_re = re.compile(r"^(\s*call\s+)(_[A-Za-z0-9_]+)(.*)$")
    ret_re = re.compile(r"^(\s*)ret(\s*(?:;.*)?)$")

    for line in body:
        stripped = line.strip()
        if stripped.startswith(".neg_"):
            in_local_helper = True
        elif re.match(r"^[A-Za-z_][A-Za-z0-9_]*:", stripped):
            in_local_helper = False

        if not in_local_helper:
            line = bp_re.sub(lambda m: f"[bp + {int(m.group(1)) + 2}]", line)
            m_call = call_re.match(line)
            if m_call:
                line = f"{m_call.group(1)}far {m_call.group(2)}{m_call.group(3)}\n"
            else:
                m_ret = ret_re.match(line)
                if m_ret:
                    line = f"{m_ret.group(1)}retf{m_ret.group(2)}\n"
        out.append(line)
    return out


def build_split_lib(asm_host: str, src_asm: str, work_dir: str, out_lib: str, medium_model: bool = False):
    """Split a marked .asm file on '; === MEMBER: <name> ===' into per-member .o files and pack into .lib."""
    os.makedirs(work_dir, exist_ok=True)
    with open(src_asm, "r", encoding="utf-8") as f:
        lines = f.readlines()

    marker_re = re.compile(r"^\s*;\s*===\s*MEMBER:\s*([A-Za-z0-9_]+)\s*===\s*$")
    chunks = []
    cur_name = None
    cur_lines = []

    for line in lines:
        m = marker_re.match(line)
        if m:
            if cur_name is not None:
                chunks.append((cur_name, cur_lines))
            cur_name = m.group(1)
            cur_lines = []
        elif cur_name is not None:
            cur_lines.append(line)

    if cur_name is not None:
        chunks.append((cur_name, cur_lines))

    if not chunks:
        raise ValueError(f"{src_asm}: no '; === MEMBER: <name> ===' markers found")

    obj_paths = []
    for name, body in chunks:
        if medium_model:
            body = transform_mm_lines(body)
        asm_path = os.path.join(work_dir, f"{name}.asm")
        obj_path = os.path.join(work_dir, f"{name}.o")
        with open(asm_path, "w", encoding="utf-8") as f:
            f.write("[BITS 16]\nCPU 8086\n")
            f.writelines(body)
        res = subprocess.run(
            [asm_host, "-O0", "-f", "obj", asm_path, "-o", obj_path],
            capture_output=True,
            text=True,
        )
        if res.returncode != 0:
            sys.stderr.write(f"Assembly failed for member {name} ({asm_path}):\n")
            sys.stderr.write(res.stdout)
            sys.stderr.write(res.stderr)
            sys.exit(res.returncode)
        obj_paths.append(obj_path)

    pack_hlib(out_lib, obj_paths)


def main():
    if len(sys.argv) < 3:
        sys.stderr.write(
            "Usage:\n"
            "  hlib.py pack <out.lib> <in1.o> [in2.o ...]\n"
            "  hlib.py list <in.lib>\n"
            "  hlib.py build-lib <asm_host> <src.asm> <work_dir> <out.lib>\n"
            "  hlib.py build-lib-mm <asm_host> <src.asm> <work_dir> <out.lib>\n"
        )
        sys.exit(1)

    cmd = sys.argv[1]
    if cmd == "pack":
        pack_hlib(sys.argv[2], sys.argv[3:])
    elif cmd == "list":
        list_hlib(sys.argv[2])
    elif cmd == "build-lib" or cmd == "build-lib-mm":
        if len(sys.argv) != 6:
            sys.stderr.write(f"Usage: hlib.py {cmd} <asm_host> <src.asm> <work_dir> <out.lib>\n")
            sys.exit(1)
        build_split_lib(sys.argv[2], sys.argv[3], sys.argv[4], sys.argv[5], medium_model=(cmd == "build-lib-mm"))
    else:
        sys.stderr.write(f"Unknown command: {cmd}\n")
        sys.exit(1)


if __name__ == "__main__":
    main()
