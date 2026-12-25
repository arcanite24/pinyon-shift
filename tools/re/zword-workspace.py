#!/usr/bin/env python3
"""Build a local Zword workspace alongside Ghidra from the player's own dump.

Mirrors `tools/re/ghidra-workspace.py`: wraps the unpacked Xbox 360 PowerPC
PE image (`base.bin` or TU4 `default.bin`) into a PowerPC64 big-endian ELF
with ShiftGlue's function starts, recorded names (`tools/re/kb.py symbols`),
and RTTI vtables (`classes.json`), then imports it into a private Zword store
under `%USERPROFILE%/PinyonZword/fh1` (never committed).

Usage:
  python -I tools/re/zword-workspace.py
  python -I tools/re/zword-workspace.py --tu4
  python -I tools/re/zword-workspace.py --elf-only
"""
from __future__ import annotations

import argparse
import json
import os
import re
import struct
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
RE = ROOT / ".local" / "re"
TOOLS = RE / "tools"

# ELF64 big-endian EM_PPC64 constants (ELFv2 direct code addresses)
ZWORD_MAX_SYMBOLS = 240_000
ZWORD_MAX_TABLE_BYTES = 7 * 1024 * 1024
ZWORD_MAX_NAME_BYTES = 240


def _align_up(val: int, align: int) -> int:
    return (val + align - 1) & ~(align - 1)


def _write_ppc64_elf(
    pe_path: Path,
    elf_path: Path,
    func_symbols: dict[int, str],
    data_symbols: dict[int, str],
) -> dict[str, int]:
    raw = pe_path.read_bytes()
    if len(raw) < 0x40 or raw[:2] != b"MZ":
        raise ValueError(f"{pe_path}: not a PE image (missing MZ header)")
    e_lfanew = struct.unpack_from("<I", raw, 0x3C)[0]
    sig, _machine, nsec = struct.unpack_from("<4sHH", raw, e_lfanew)
    if sig != b"PE\x00\x00":
        raise ValueError(f"{pe_path}: missing PE signature")
    opt_sz, _ = struct.unpack_from("<HH", raw, e_lfanew + 20)
    opt_off = e_lfanew + 24
    ep_rva = struct.unpack_from("<I", raw, opt_off + 16)[0]
    img_base = struct.unpack_from("<I", raw, opt_off + 28)[0]

    secs = []
    sec_off = opt_off + opt_sz
    for idx in range(nsec):
        off = sec_off + idx * 40
        name_b, vsz, va, rsz, rptr, _, _, _, _, schars = struct.unpack_from("<8sIIIIIIHHI", raw, off)
        name = name_b.rstrip(b"\x00").decode("ascii", errors="replace") or f".sec{idx}"
        payload = raw[rptr : min(len(raw), rptr + rsz)] if rptr < len(raw) and rsz > 0 else b""
        vsize = max(vsz, len(payload))
        if vsize == 0 and not payload:
            continue
        secs.append(
            {
                "name": name,
                "vaddr": img_base + va,
                "vsize": vsize,
                "r": bool(schars & 0x40000000),
                "w": bool(schars & 0x80000000),
                "x": bool(schars & 0x20000000),
                "data": payload,
            }
        )
    secs.sort(key=lambda s: s["vaddr"])
    for idx in range(1, len(secs)):
        prev = secs[idx - 1]
        cur = secs[idx]
        if cur["vaddr"] < prev["vaddr"] + prev["vsize"]:
            clipped = max(len(prev["data"]), cur["vaddr"] - prev["vaddr"])
            prev["vsize"] = clipped
            prev["data"] = prev["data"][: min(len(prev["data"]), clipped)]

    ehdr_sz, phdr_sz, shdr_sz = 64, 56, 64
    phoff = ehdr_sz
    cursor = _align_up(phoff + len(secs) * phdr_sz, 0x1000)
    chunks: list[tuple[int, bytes]] = []
    sec_foffs: list[int] = []
    for s in secs:
        foff = _align_up(cursor, 0x100)
        sec_foffs.append(foff)
        chunks.append((foff, s["data"]))
        cursor = foff + len(s["data"])

    exec_ranges = [
        (s["vaddr"], s["vaddr"] + s["vsize"], i)
        for i, s in enumerate(secs, start=1)
        if s["x"]
    ]
    data_ranges = [
        (s["vaddr"], s["vaddr"] + s["vsize"], i)
        for i, s in enumerate(secs, start=1)
        if not s["x"]
    ]

    def find_shndx(addr: int, ranges: list[tuple[int, int, int]]) -> int | None:
        for lo, hi, idx in ranges:
            if lo <= addr < hi:
                return idx
        return None

    strtab = bytearray(b"\x00")
    str_offs: dict[str, int] = {}

    def intern(name: str) -> int | None:
        clean = " ".join(name.split()).strip()[:ZWORD_MAX_NAME_BYTES]
        if not clean:
            return None
        if clean in str_offs:
            return str_offs[clean]
        enc = clean.encode("utf-8", errors="replace") + b"\x00"
        if len(strtab) + len(enc) > ZWORD_MAX_TABLE_BYTES:
            return None
        off = len(strtab)
        strtab.extend(enc)
        str_offs[clean] = off
        return off

    sym_rows = [struct.pack(">IBBHQQ", 0, 0, 0, 0, 0, 0)]
    seen: set[int] = set()
    f_cnt = d_cnt = 0
    for addr, name in sorted(func_symbols.items()):
        if len(sym_rows) >= ZWORD_MAX_SYMBOLS or len(sym_rows) * 24 >= ZWORD_MAX_TABLE_BYTES:
            break
        if addr in seen:
            continue
        shndx = find_shndx(addr, exec_ranges)
        if shndx is None:
            continue
        noff = intern(name)
        if noff is None:
            continue
        sym_rows.append(struct.pack(">IBBHQQ", noff, (1 << 4) | 2, 0, shndx, addr, 0))
        seen.add(addr)
        f_cnt += 1
    for addr, name in sorted(data_symbols.items()):
        if len(sym_rows) >= ZWORD_MAX_SYMBOLS or len(sym_rows) * 24 >= ZWORD_MAX_TABLE_BYTES:
            break
        if addr in seen:
            continue
        shndx = find_shndx(addr, data_ranges) or find_shndx(addr, exec_ranges)
        if shndx is None:
            continue
        noff = intern(name)
        if noff is None:
            continue
        sym_rows.append(struct.pack(">IBBHQQ", noff, (1 << 4) | 1, 0, shndx, addr, 0))
        seen.add(addr)
        d_cnt += 1

    symtab_b = b"".join(sym_rows)
    strtab_b = bytes(strtab)

    shstrtab = bytearray(b"\x00")
    sec_noffs = []
    for s in secs:
        sec_noffs.append(len(shstrtab))
        shstrtab.extend(s["name"].encode("ascii", errors="replace") + b"\x00")
    shstr_n = len(shstrtab)
    shstrtab.extend(b".shstrtab\x00")
    str_n = len(shstrtab)
    shstrtab.extend(b".strtab\x00")
    sym_n = len(shstrtab)
    shstrtab.extend(b".symtab\x00")
    shstrtab_b = bytes(shstrtab)

    shstr_off = _align_up(cursor, 8)
    chunks.append((shstr_off, shstrtab_b))
    cursor = shstr_off + len(shstrtab_b)
    str_off = _align_up(cursor, 8)
    chunks.append((str_off, strtab_b))
    cursor = str_off + len(strtab_b)
    sym_off = _align_up(cursor, 8)
    chunks.append((sym_off, symtab_b))
    cursor = sym_off + len(symtab_b)
    shoff = _align_up(cursor, 8)

    shstr_idx = 1 + len(secs)
    str_idx = shstr_idx + 1
    sym_idx = str_idx + 1
    nshdrs = sym_idx + 1

    ehdr = struct.pack(">4sBBBBB7x", b"\x7fELF", 2, 2, 1, 0, 0) + struct.pack(
        ">HHIQQQIHHHHHH",
        2, 21, 1, img_base + ep_rva, phoff, shoff, 2,
        ehdr_sz, phdr_sz, len(secs), shdr_sz, nshdrs, shstr_idx,
    )
    phdrs = bytearray()
    for s, foff in zip(secs, sec_foffs):
        pf = (4 if s["r"] else 0) | (2 if s["w"] else 0) | (1 if s["x"] else 0) or 4
        phdrs.extend(struct.pack(">IIQQQQQQ", 1, pf, foff, s["vaddr"], s["vaddr"], len(s["data"]), s["vsize"], 0x100))

    shdrs = bytearray(struct.pack(">IIQQQQIIQQ", 0, 0, 0, 0, 0, 0, 0, 0, 0, 0))
    for s, noff, foff in zip(secs, sec_noffs, sec_foffs):
        sf = 2 | (1 if s["w"] else 0) | (4 if s["x"] else 0)
        shdrs.extend(struct.pack(">IIQQQQIIQQ", noff, 1, sf, s["vaddr"], foff, len(s["data"]) or s["vsize"], 0, 0, 0x100, 0))
    shdrs.extend(struct.pack(">IIQQQQIIQQ", shstr_n, 3, 0, 0, shstr_off, len(shstrtab_b), 0, 0, 1, 0))
    shdrs.extend(struct.pack(">IIQQQQIIQQ", str_n, 3, 0, 0, str_off, len(strtab_b), 0, 0, 1, 0))
    shdrs.extend(struct.pack(">IIQQQQIIQQ", sym_n, 2, 0, 0, sym_off, len(symtab_b), str_idx, 1, 8, 24))

    total = shoff + len(shdrs)
    elf_path.parent.mkdir(parents=True, exist_ok=True)
    tmp = elf_path.with_suffix(".elf.tmp")
    with tmp.open("wb") as f:
        f.truncate(total)
        f.seek(0)
        f.write(ehdr)
        f.seek(phoff)
        f.write(phdrs)
        for off, blob in chunks:
            if blob:
                f.seek(off)
                f.write(blob)
        f.seek(shoff)
        f.write(shdrs)
    tmp.replace(elf_path)
    return {"sections": len(secs), "func_symbols": f_cnt, "data_symbols": d_cnt, "elf_bytes": total}


def generated_dir(explicit: str | None, tu4: bool) -> Path | None:
    if explicit:
        return Path(explicit)
    names = ("generated-v4", "generated-v4-probe", "generated-tu4") if tu4 else ("generated", "generated-nl")
    for name in names:
        d = ROOT / ".local" / name / "default"
        if (d / "pinyon_shift_init.cpp").is_file():
            return d
    return None


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--tu4", action="store_true", help="Build workspace for TU4 default.bin instead of base.bin")
    parser.add_argument("--pe", help="Override unpacked Xbox 360 PE path")
    parser.add_argument("--generated", help="Override generated directory containing pinyon_shift_init.cpp")
    parser.add_argument(
        "--store",
        default=os.path.expandvars("%USERPROFILE%/PinyonZword/fh1") if os.name == "nt" else str(RE / "zword-store"),
        help="Zword store path (owner-private directory; default %%USERPROFILE%%/PinyonZword/fh1)",
    )
    parser.add_argument("--elf-only", action="store_true", help="Write ELF and exit without importing into Zword")
    parser.add_argument("--no-strings", action="store_true", help="Skip zword strings-build")
    args = parser.parse_args()

    pe_path = Path(
        args.pe
        or (ROOT / ".local" / "game" / "tu4-inspect" / ("default.bin" if args.tu4 else "base.bin"))
    )
    if not pe_path.is_file():
        sys.exit(f"zword-workspace: unpacked PE not found: {pe_path}")

    funcs: dict[int, str] = {}
    datas: dict[int, str] = {}
    gen = generated_dir(args.generated, args.tu4)
    if gen is not None:
        init = (gen / "pinyon_shift_init.cpp").read_text(encoding="utf-8", errors="replace")
        for addr_hex, name in re.findall(r"\{ 0x([0-9A-Fa-f]{8}), (\w+) \}", init):
            funcs[int(addr_hex, 16)] = name
        classes = gen / "classes.json"
        if classes.is_file():
            for entry in json.loads(classes.read_text(encoding="utf-8")):
                vt, cls = entry.get("vtable"), entry.get("class")
                if vt and cls and re.fullmatch(r"[0-9A-Fa-f]{8}", str(vt)):
                    datas[int(str(vt), 16)] = f"vtable_{cls}"

    # Apply knowledge-base names (translated via function-map.json for TU4).
    b2t: dict[int, int] = {}
    if args.tu4:
        fmap_path = ROOT / ".local" / "game" / "tu4-inspect" / "function-map.json"
        if fmap_path.is_file():
            for k, v in json.loads(fmap_path.read_text(encoding="utf-8")).items():
                ks = k.lower().removeprefix("0x")
                vs = v.lower().removeprefix("0x")
                if re.fullmatch(r"[0-9a-f]{8}", ks) and re.fullmatch(r"[0-9a-f]{8}", vs):
                    b2t[int(ks, 16)] = int(vs, 16)

    kb = json.loads(
        subprocess.check_output(
            [sys.executable, "-I", str(ROOT / "tools" / "re" / "kb.py"), "symbols"],
            text=True,
            encoding="utf-8",
        )
    )
    for sub, name in kb.get("names", {}).items():
        m = re.fullmatch(r"sub_([0-9A-Fa-f]{8})", sub)
        if not m:
            continue
        baddr = int(m.group(1), 16)
        addr = b2t.get(baddr) if args.tu4 else baddr
        if addr is not None:
            funcs[addr] = " ".join(str(name).split())

    label = "tu4" if args.tu4 else "base"
    out_dir = RE / "zword"
    elf_path = out_dir / f"fh1_{label}.elf"
    t0 = time.perf_counter()
    stats = _write_ppc64_elf(pe_path, elf_path, funcs, datas)
    print(f"elf: {elf_path} ({time.perf_counter() - t0:.2f}s) {stats}")
    if args.elf_only:
        return 0

    zword_exe = TOOLS / "zword" / ("zword.exe" if os.name == "nt" else "zword")
    if not zword_exe.is_file():
        sys.exit(f"zword-workspace: missing {zword_exe}")

    t1 = time.perf_counter()
    imp = json.loads(
        subprocess.check_output(
            [str(zword_exe), "import", str(elf_path), "--store", args.store],
            text=True,
            encoding="utf-8",
        )
    )
    binary_id = imp.get("binary_id") or imp.get("id")
    print(f"imported: binary_id={binary_id} arch={imp.get('architecture')} ({time.perf_counter() - t1:.2f}s)")

    strings_info = {}
    if not args.no_strings and binary_id:
        t2 = time.perf_counter()
        sres = json.loads(
            subprocess.check_output(
                [str(zword_exe), "strings-build", binary_id, "--store", args.store],
                text=True,
                encoding="utf-8",
            )
        )
        strings_info = {
            "strings_index_id": sres.get("index_id"),
            "strings_count": sres.get("string_count"),
        }
        print(f"strings: count={sres.get('string_count')} ({time.perf_counter() - t2:.2f}s)")

    manifest_path = out_dir / "manifest.json"
    manifest = json.loads(manifest_path.read_text(encoding="utf-8")) if manifest_path.is_file() else {}
    manifest.setdefault("programs", {})[label] = {
        "source_pe": str(pe_path),
        "elf_path": str(elf_path),
        "binary_id": binary_id,
        "store_dir": args.store,
        "elf_stats": stats,
        **strings_info,
    }
    manifest["store_dir"] = args.store
    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    print(f"manifest: {manifest_path}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
