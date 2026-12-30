#!/usr/bin/env python3
"""Compile freestanding in-game GFx menu blob (menu_entry.S + menu_core.c)
and emit src/gen_menu_blob.h.
"""
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path


def find_tool(names):
    for n in names:
        p = shutil.which(n)
        if p:
            return p
        win = Path(r"C:\Program Files\LLVM\bin") / f"{n}.exe"
        if win.is_file():
            return str(win)
    raise RuntimeError(f"Missing LLVM tool (tried {names})")


def run(cmd):
    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if r.returncode != 0:
        sys.stderr.write(r.stdout + r.stderr)
        raise RuntimeError(f"Command failed ({r.returncode}): {' '.join(cmd)}")
    return r.stdout


def main() -> int:
    root = Path(__file__).resolve().parent.parent
    src_dir = root / "src"
    game_dir = src_dir / "game"
    out_path = Path(sys.argv[1]) if len(sys.argv) > 1 else (src_dir / "gen_menu_blob.h")

    clang = find_tool(["clang-18", "clang"])
    lld = find_tool(["ld.lld-18", "ld.lld"])
    objcopy = find_tool(["llvm-objcopy-18", "llvm-objcopy"])
    nm = find_tool(["llvm-nm-18", "llvm-nm"])

    with tempfile.TemporaryDirectory() as td:
        tdir = Path(td)
        entry_o = tdir / "menu_entry.o"
        core_o = tdir / "menu_core.o"
        elf = tdir / "menu_core.elf"
        raw = tdir / "menu_core.bin"

        cflags = [
            "--target=x86_64-unknown-none-elf",
            "-ffreestanding",
            "-fno-builtin",
            "-fno-stack-protector",
            "-fno-jump-tables",
            "-fPIE",
            "-fvisibility=hidden",
            "-Os",
            "-Wall",
            "-Wextra",
            "-Werror",
            f"-I{game_dir}",
        ]
        run([clang, *cflags, "-c", str(game_dir / "menu_entry.S"), "-o", str(entry_o)])
        run([clang, *cflags, "-c", str(game_dir / "menu_core.c"), "-o", str(core_o)])
        run([
            lld, "-pie", "--pack-dyn-relocs=relr",
            "-T", str(game_dir / "menu_core.ld"),
            str(entry_o), str(core_o), "-o", str(elf),
        ])
        run([objcopy, "-O", "binary", str(elf), str(raw)])

        undef = [l.strip() for l in run([nm, "-u", str(elf)]).splitlines() if l.strip()]
        if undef:
            raise RuntimeError(f"Undefined symbols in menu_core.elf: {undef}")

        syms = {}
        for line in run([nm, "-n", str(elf)]).splitlines():
            m = re.match(r"^([0-9a-fA-F]+)\s+\S\s+(\S+)$", line.strip())
            if m:
                syms[m.group(2)] = int(m.group(1), 16)

        for req in (
            "viu_menu_pad_trampoline",
            "viu_menu_render_trampoline",
            "viu_gtab_text_lookup",
            "viu_gtab_tab_list",
            "viu_gtab_tab_rows",
            "viu_menu_hdr",
            "viu_code_end",
            "viu_relr_start",
            "viu_relr_end",
            "viu_image_end",
        ):
            if req not in syms:
                raise RuntimeError(f"Missing symbol {req} in menu_core.elf")

        img = raw.read_bytes()
        code_bytes = (syms["viu_code_end"] + 0x3fff) & ~0x3fff
        total_bytes = (syms["viu_image_end"] + 0x3fff) & ~0x3fff
        relr_off = syms["viu_relr_start"]
        relr_cnt = (syms["viu_relr_end"] - relr_off) // 8

        tmp = out_path.with_suffix(".tmp")
        with tmp.open("w", encoding="utf-8", newline="\n") as f:
            f.write("/* Auto-generated in-game GFx menu blob for VI-unlock. */\n")
            f.write("#ifndef VIU_GEN_MENU_BLOB_H\n")
            f.write("#define VIU_GEN_MENU_BLOB_H\n\n")
            f.write("#include <stdint.h>\n\n")
            f.write(f"#define VIU_MENU_CODE_BYTES  {code_bytes}u\n")
            f.write(f"#define VIU_MENU_TOTAL_BYTES {total_bytes}u\n")
            f.write(f"#define VIU_MENU_RELR_OFF    {relr_off}u\n")
            f.write(f"#define VIU_MENU_RELR_CNT    {relr_cnt}u\n")
            f.write(f"#define VIU_MENU_OFF_PAD       {syms['viu_menu_pad_trampoline']}u\n")
            f.write(f"#define VIU_MENU_OFF_RENDER    {syms['viu_menu_render_trampoline']}u\n")
            f.write(f"#define VIU_MENU_OFF_GT_TEXT   {syms['viu_gtab_text_lookup']}u\n")
            f.write(f"#define VIU_MENU_OFF_GT_TABS   {syms['viu_gtab_tab_list']}u\n")
            f.write(f"#define VIU_MENU_OFF_GT_ROWS   {syms['viu_gtab_tab_rows']}u\n")
            f.write(f"#define VIU_MENU_OFF_HDR       {syms['viu_menu_hdr']}u\n\n")
            f.write("static const uint8_t VIU_MENU_IMG[] = {\n")
            for i in range(0, len(img), 16):
                chunk = img[i : i + 16]
                f.write("    " + ",".join(f"0x{b:02x}" for b in chunk) + ",\n")
            f.write("};\n")
            f.write(f"static const uint32_t VIU_MENU_IMG_LEN = {len(img)}u;\n\n")
            f.write("#endif /* VIU_GEN_MENU_BLOB_H */\n")
        os.replace(tmp, out_path)
        print(f"Generated {out_path} (img={len(img)}B code={code_bytes}B total={total_bytes}B relr={relr_cnt})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
