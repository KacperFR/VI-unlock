#!/usr/bin/env python3
"""Fetch the GPL-3.0 PS5 FSR 3.1 / LSFG 4 core binary, verify SHA256, apply VI-unlock HUD/branding
restyle patches, and emit src/gen_fsr3_blobs.h.

Credit: PS5 FSR 3.1 core engine and LSFG 4 graph pack runner from ps5-fgng
(GPL-3.0-or-later). The core carries nothing of Lossless Scaling: LSFG 4 runs only from
a pack file the user makes from their own copy.
"""
import hashlib
import os
import struct
import sys
import urllib.request

CORE_URL = "https://github.com/Swordpdf/ps5-fgng/releases/download/v1.0.0/ps5-fg-ng-1.0.0-lsfg4.elf"
CORE_SHA256 = "14d3dd14358d66d9eb28c3e7163890781738f6af61247ebde5f914cb271929a0"

NG_CORE_MAGIC = 0x3145524F43474E35
PLACEHOLDERS = {
    "ng_stub_bin":      0x5A5A474E31465A5A,
    "ng_regstub_bin":   0x5A5A474E3247525A,
    "ng_applystub_bin": 0x5A5A474E3341505A,
    "ng_padstub_bin":   0x5A5A474E3344505A,
}
WANT_SYMS = (
    ("ng_core_img",      "VIU_FSR3_CORE_IMG"),
    ("ng_stub_bin",      "VIU_FSR3_STUB_BIN"),
    ("ng_regstub_bin",   "VIU_FSR3_REGSTUB_BIN"),
    ("ng_applystub_bin", "VIU_FSR3_APPLYSTUB_BIN"),
    ("ng_padstub_bin",   "VIU_FSR3_PADSTUB_BIN"),
)

# Byte-verified VI-unlock HUD/branding restyle patches on ng_core_img:
# - Rebrand startup banner title from "PS5 FGNG" -> "VIUNLOCK"
# - Skip the upstream startup intro logo completely (jz -> jmp+nop)
# - Reposition optional FPS HUD cleanly to top-right corner (Y=48, X=1480<<scale)
# - Clean color-coded FPS readout: white native | cyan "+gen" | emerald ">out"
# - Read the LSFG 4 pack from VI-unlock's own folder
# - Make LSFG 4 a generator of its own (below)
CORE_FONT_OFFSET = 0x68e10

# core/show.c gen_pick. Upstream runs the pack in MOTION's place whenever its file is there
# (generator 0 = LSFG 4 or MOTION, 1 = FSR 3.1). Here: 0 = MOTION, 1 = FSR 3.1, 2 = LSFG 4,
# with MOTION still taking over when the pack cannot run. Same 75 bytes, same registers out:
# r13d = wanted generator (1 MOTION, 2 FSR 3.1, 3 pack), bl = "MOTION is the fallback".
#     mov  r13d, [generator]      ; mov [rbp-0x3c], edx
#     cmp  r13d, 2                ; je  pack
#     call pack_unchosen          ; dec r13d ; jne tail          (0: MOTION)
#     call fsr3_fallback          ; cmp eax, 1 ; setae bl ; adc r13d, 1 ; jmp end
#   pack:
#     mov  rdi, rbx               ; call pack_watch ; call pack_fallback
#     neg  eax                    ; sbb r13d, r13d
#   tail:
#     lea  r13d, [r13 + r13 + 3]  ; call fsr3_unchosen ; mov bl, 1 ; nop ; nop
#   end:
GEN_PICK_OLD = bytes.fromhex(
    "833d6c950800018955c4751ce866910100e841b2000031db85c00f95c341bd02"
    "0000004129ddeb23e8eab100004889dfe892920100e8ad91010031c985c00f94"
    "c1448d2c4d01000000b301"
)
GEN_PICK_NEW = bytes.fromhex(
    "448b2d6c9508008955c44183fd02741be86291010041ffcd7523e838b2000083"
    "f8010f93c34183d501eb204889dfe894920100e8af910100f7d84519ed478d6c"
    "2d03e8d0b10000b3019090"
)

CORE_PATCHES = (
    (0x06cd9, GEN_PICK_OLD,                     GEN_PICK_NEW),
    (0x23574, b"/data/ps5-fg-ng/lsfg4.ngp\x00", b"/data/vi-unlock/lsfg4.ngp\x00"),
    (0x1ab77, b"PS5 FGNG",                      b"VIUNLOCK"),
    (0x1ae9f, bytes.fromhex("0f8417020000"),    bytes.fromhex("e91802000090")),
    (0x1a7b3, struct.pack("<I", 215),           struct.pack("<I", 48)),
    (0x1a7c6, struct.pack("<I", 64),            struct.pack("<I", 1480)),
    (0x1a87a, bytes.fromhex("41b802000000"),    bytes.fromhex("41b803000000")),
    (0x1a8a1, bytes.fromhex("41b901000000"),    bytes.fromhex("41b903000000")),
    (0x1a8bc, bytes.fromhex("41b802000000"),    bytes.fromhex("41b804000000")),
    (0x1a8dc, bytes.fromhex("41b901000000"),    bytes.fromhex("41b904000000")),
    (0x237b4, b"R \x00",                        b"  \x00"),
    (0x23618, b"G \x00",                        b"+ \x00"),
    (0x23751, b"T \x00",                        b"~ \x00"),
    (0x1a318, bytes.fromhex("f2f4faff"),        bytes.fromhex("ffffffff")),
    (0x1a32a, bytes.fromhex("b0b6ccff"),        bytes.fromhex("8eb4d8ff")),
    (0x1a33c, bytes.fromhex("6edcffff"),        bytes.fromhex("38e8f5ff")),
    (0x1a34e, bytes.fromhex("ffc460ff"),        bytes.fromhex("34e699ff")),
    (0x1a372, bytes.fromhex("ff78e6ff"),        bytes.fromhex("38e8f5ff")),
    (0x1a445, bytes.fromhex("ff78e600"),        bytes.fromhex("38e8f500")),
    (0x1a4a3, bytes.fromhex("ffc46000"),        bytes.fromhex("34e69900")),
)


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def load_elf(cache_path: str) -> bytes:
    if os.path.isfile(cache_path):
        with open(cache_path, "rb") as f:
            data = f.read()
        if sha256_bytes(data) == CORE_SHA256:
            return data
        print(f"Cached {cache_path} SHA256 mismatch; re-downloading...", file=sys.stderr)
    os.makedirs(os.path.dirname(os.path.abspath(cache_path)), exist_ok=True)
    print(f"Downloading FSR 3.1 / LSFG 4 core...", file=sys.stderr)
    req = urllib.request.Request(CORE_URL, headers={"User-Agent": "VI-unlock-Build"})
    with urllib.request.urlopen(req, timeout=60) as resp:
        data = resp.read()
    got = sha256_bytes(data)
    if got != CORE_SHA256:
        raise RuntimeError(f"SHA256 mismatch: got {got}, want {CORE_SHA256}")
    tmp = cache_path + ".tmp"
    with open(tmp, "wb") as f:
        f.write(data)
    os.replace(tmp, cache_path)
    return data


def apply_vi_restyle(core: bytes) -> bytes:
    buf = bytearray(core)
    for off, want, repl in CORE_PATCHES:
        assert len(want) == len(repl), f"Patch length mismatch at 0x{off:x}"
        got = bytes(buf[off : off + len(want)])
        if got != want:
            raise RuntimeError(f"Core patch mismatch at 0x{off:x}: got {got.hex()}, want {want.hex()}")
        buf[off : off + len(repl)] = repl

    # Replace 20x32 2bpp HUD font atlas (glyphs 0..90: ASCII space..z) with clean modern sans-serif
    # while keeping vector arrows/bullets/degree at glyphs 91..95 crisp.
    font_path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "vi_font.bin")
    with open(font_path, "rb") as ff:
        font_data = ff.read()
    if len(font_data) != 96 * 160:
        raise RuntimeError(f"Invalid vi_font.bin size: {len(font_data)}")
    buf[CORE_FONT_OFFSET : CORE_FONT_OFFSET + 91 * 160] = font_data[: 91 * 160]
    return bytes(buf)


def extract_symbols(elf: bytes) -> dict:
    if elf[:4] != b"\x7fELF" or elf[4] != 2 or elf[5] != 1:
        raise RuntimeError("Not a 64-bit little-endian ELF")
    e_shoff = struct.unpack_from("<Q", elf, 40)[0]
    e_shentsize, e_shnum, _e_shstrndx = struct.unpack_from("<HHH", elf, 58)
    secs = [
        struct.unpack_from("<IIQQQQIIQQ", elf, e_shoff + i * e_shentsize)
        for i in range(e_shnum)
    ]

    def cstr(offset: int) -> str:
        end = elf.index(0, offset)
        return elf[offset:end].decode("utf-8", "replace")

    want_names = {orig for orig, _ in WANT_SYMS}
    out = {}
    for s in secs:
        if s[1] != 2:  # SHT_SYMTAB
            continue
        str_off = secs[s[6]][4]
        for j in range(0, s[5], s[9]):
            st_name, _info, _other, st_shndx, st_value, st_size = struct.unpack_from(
                "<IBBHQQ", elf, s[4] + j
            )
            name = cstr(str_off + st_name)
            if name in want_names and st_size > 0:
                sec = secs[st_shndx]
                foff = sec[4] + (st_value - sec[3])
                out[name] = elf[foff : foff + st_size]
    missing = [orig for orig, _ in WANT_SYMS if orig not in out]
    if missing:
        raise RuntimeError(f"Missing expected FSR 3.1 core symbols: {missing}")

    core = apply_vi_restyle(out["ng_core_img"])
    magic, entry_off, img_bytes, mem_bytes = struct.unpack_from("<QQQQ", core, 0)
    if magic != NG_CORE_MAGIC or img_bytes != len(core) or entry_off >= img_bytes or mem_bytes < img_bytes:
        raise RuntimeError(
            f"Invalid core header: magic=0x{magic:016x} img={img_bytes}/{len(core)} mem={mem_bytes}"
        )
    out["ng_core_img"] = core

    for name, ph in PLACEHOLDERS.items():
        ph_b = struct.pack("<Q", ph)
        cnt = out[name].count(ph_b)
        if cnt != 1:
            raise RuntimeError(f"Stub {name} expected 1 placeholder 0x{ph:016x}, found {cnt}")
    return out


def emit_header(blobs: dict, out_path: str) -> None:
    tmp = out_path + ".tmp"
    with open(tmp, "w", encoding="utf-8", newline="\n") as f:
        f.write("/* Auto-generated FSR 3.1 core blobs for VI-unlock (GPL-3.0-or-later).\n")
        f.write(" * Credit: PS5 FSR 3.1 core engine from ps5-fgng. */\n")
        f.write("#ifndef VIU_GEN_FSR3_BLOBS_H\n")
        f.write("#define VIU_GEN_FSR3_BLOBS_H\n\n")
        f.write("#include <stdint.h>\n\n")
        for orig, sym in WANT_SYMS:
            data = blobs[orig]
            f.write(f"static const uint8_t {sym}[] = {{\n")
            for i in range(0, len(data), 16):
                chunk = data[i : i + 16]
                f.write("    " + ",".join(f"0x{b:02x}" for b in chunk) + ",\n")
            f.write("};\n")
            f.write(f"static const uint32_t {sym}_LEN = {len(data)}u;\n\n")
        f.write("#endif /* VIU_GEN_FSR3_BLOBS_H */\n")
    os.replace(tmp, out_path)


def main() -> int:
    out_path = sys.argv[1] if len(sys.argv) > 1 else "gen_fsr3_blobs.h"
    cache_path = sys.argv[2] if len(sys.argv) > 2 else os.environ.get(
        "VIU_FSR3_CACHE", os.path.join(os.path.dirname(os.path.abspath(out_path)), ".cache", "fsr3-core.elf")
    )
    elf = load_elf(cache_path)
    blobs = extract_symbols(elf)
    emit_header(blobs, out_path)
    summary = ", ".join(f"{sym}={len(blobs[orig])}B" for orig, sym in WANT_SYMS)
    print(f"Generated {out_path} ({summary})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
