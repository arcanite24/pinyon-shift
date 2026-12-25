#!/usr/bin/env python3
"""Inspect FH1 retail .fxobj shaders: constant tables, samplers, decls, and XenosRecomp output.

Reads only the player's locally extracted .fxobj files under:
  - .local/re/world/all/shaders/track/*.fxobj
  - .local/game/base/media/shaders/**/*.fxobj
  - .local/game/base/media/shaders/*.fxobj

Examples:
  python tools/re/fxobj-inspect.py --effect H_VBLND_DECAL_OPAC_NORM --stage ps --decompile
  python tools/re/fxobj-inspect.py --glob "*Sky*" --list
  python tools/re/fxobj-inspect.py --file .local/game/base/media/shaders/PostProcessing/HDRBloom.fxobj --decompile
"""
from __future__ import annotations

import argparse
import fnmatch
import os
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
DEFAULT_SEARCH_DIRS = [
    REPO / ".local" / "re" / "world" / "all" / "shaders" / "track",
    REPO / ".local" / "game" / "base" / "media" / "shaders",
]
XENOS_RECOMP = REPO / ".local" / "tools" / "XenosRecomp" / "build" / "XenosRecomp" / "XenosRecomp.exe"
SHADER_COMMON = REPO / ".local" / "tools" / "XenosRecomp" / "XenosRecomp" / "shader_common.h"

REG_SET_NAMES = {0: "b", 1: "i", 2: "c", 3: "s"}
USAGE_NAMES = {
    0: "POSITION", 1: "BLENDWEIGHT", 2: "BLENDINDICES", 3: "NORMAL", 4: "PSIZE",
    5: "TEXCOORD", 6: "TANGENT", 7: "BINORMAL", 8: "TESSFACTOR", 9: "POSITIONT",
    10: "COLOR", 11: "FOG", 12: "DEPTH", 13: "SAMPLE",
}


def find_fxobj_files(pattern: str | None = None) -> list[Path]:
    found: list[Path] = []
    seen: set[str] = set()
    for root in DEFAULT_SEARCH_DIRS:
        if not root.exists():
            continue
        for p in root.rglob("*.fxobj"):
            key = str(p.resolve()).lower()
            if key in seen:
                continue
            seen.add(key)
            if pattern is None or fnmatch.fnmatch(p.stem.lower(), pattern.lower()) or fnmatch.fnmatch(p.name.lower(), pattern.lower()):
                found.append(p)
    found.sort(key=lambda x: x.name.lower())
    return found


def parse_ctab(data: bytes, ctab_base: int) -> dict[str, list[tuple[int, int, str]]]:
    """Parse Xenos D3DX constant table (big-endian) at ctab_base (after 'CTAB' fourcc)."""
    out: dict[str, list[tuple[int, int, str]]] = {"b": [], "i": [], "c": [], "s": []}
    try:
        size, _creator, _ver, count, info_off = struct.unpack_from(">5I", data, ctab_base)
        if count > 512 or ctab_base + info_off + 20 * count > len(data):
            return out
        for i in range(count):
            name_off, reg_set, reg_idx, reg_cnt = struct.unpack_from(">IHHH", data, ctab_base + info_off + 20 * i)
            end = data.index(b"\0", ctab_base + name_off)
            name = data[ctab_base + name_off : end].decode("latin-1", errors="replace")
            bucket = REG_SET_NAMES.get(reg_set)
            if bucket is not None:
                out[bucket].append((reg_idx, reg_cnt, name))
        for k in out:
            out[k].sort(key=lambda t: t[0])
    except (struct.error, ValueError):
        pass
    return out


def parse_fxobj_shaders(path: Path) -> list[dict]:
    data = path.read_bytes()
    out: list[dict] = []
    at = 0
    end_len = len(data)
    while at + 36 <= end_len:
        flags = struct.unpack_from(">I", data, at)[0]
        if (flags & 0xFFFFFF00) != 0x102A1100:
            at += 4
            continue
        fl, vsz, psz, _unk0, cto, _unk1, so, f1c, f20 = struct.unpack_from(">9I", data, at)
        total = vsz + psz
        if not (36 <= total <= end_len - at and f1c == 0 and f20 == 0 and so + 24 <= vsz):
            at += 4
            continue
        stage = "vs" if (fl & 1) else "ps"
        po, ss = struct.unpack_from(">2I", data, at + so)
        if not (ss and ss % 12 == 0 and po <= psz and ss <= psz - po):
            at += 4
            continue
        code_start = at + vsz + po
        code = data[code_start : code_start + ss]
        raw_blob = data[at : at + total]
        elements = []
        if stage == "vs" and at + so + 36 <= at + total:
            v = struct.unpack_from(">9I", data, at + so)
            n_words = v[6] + v[7]
            if at + so + 36 + 4 * n_words <= at + total:
                words = struct.unpack_from(f">{n_words}I", data, at + so + 36)
                for x in words[v[6] :]:
                    elements.append((x & 0xFFF, USAGE_NAMES.get((x >> 12) & 0xF, str((x >> 12) & 0xF)), (x >> 16) & 0xF))
        ctab = parse_ctab(data, at + cto + 4) if (cto > 0 and at + cto + 24 <= at + total) else {"b": [], "i": [], "c": [], "s": []}
        out.append({
            "index": len(out),
            "offset": at,
            "stage": stage,
            "size": total,
            "code_bytes": len(code),
            "raw_blob": raw_blob,
            "code": code,
            "elements": elements,
            "ctab": ctab,
        })
        at += total
    return out


def decompile_blob(raw_blob: bytes, out_dir: Path | None, stem: str, compact: bool = True) -> str:
    if not XENOS_RECOMP.exists() or not SHADER_COMMON.exists():
        return f"[XenosRecomp unavailable at {XENOS_RECOMP}]"
    with tempfile.TemporaryDirectory(prefix="fxobj_recomp_") as tmp:
        tmp_p = Path(tmp)
        in_bin = tmp_p / f"{stem}.xenos"
        out_cpp = (out_dir / f"{stem}.hlsl") if out_dir else (tmp_p / f"{stem}.hlsl")
        in_bin.write_bytes(raw_blob)
        res = subprocess.run(
            [str(XENOS_RECOMP), str(in_bin), str(out_cpp), str(SHADER_COMMON)],
            capture_output=True, text=True, check=False,
        )
        if res.returncode != 0 or not out_cpp.exists():
            return f"[XenosRecomp exit={res.returncode}: {(res.stderr or res.stdout).strip()}]"
        text = out_cpp.read_text(encoding="utf-8", errors="replace")
        # Strip prepended shader_common.h boilerplate so only the decompiled shader prints
        marker = "#endif // SHADER_COMMON_H_INCLUDED"
        idx = text.find(marker)
        if idx >= 0:
            text = text[idx + len(marker):].lstrip("\r\n")
        else:
            for anchor in ("\ncbuffer ", "\nstruct ", "\nvoid main", "\nfloat4 main", "\n["):
                aidx = text.find(anchor)
                if aidx > 2000:
                    text = text[aidx + 1:]
                    break
        if compact:
            import re
            skip_re = re.compile(
                r"(^\s*#define\s+.*(Texture(2D|3D|Cube)|Sampler)DescriptorIndex|"
                r"^\s*uint\s+.*(Texture(2D|3D|Cube)|Sampler)DescriptorIndex|"
                r"^\s*(in|out)\s+float4\s+[io]TexCoord\d+\s*:|"
                r"^\s*oTexCoord\d+\s*=\s*0\.0;|"
                r"^\s*float4\s+r\d+\s*=\s*0\.0;)"
            )
            text = "\n".join(ln for ln in text.splitlines() if not skip_re.search(ln))
        return text


def main() -> int:
    ap = argparse.ArgumentParser(description="Inspect FH1 retail .fxobj shaders and decompile with XenosRecomp.")
    ap.add_argument("--effect", help="Exact or stem effect name (e.g. H_VBLND_DECAL_OPAC_NORM, Sky)")
    ap.add_argument("--glob", help="Glob pattern over .fxobj stems (e.g. '*VBLND*')")
    ap.add_argument("--file", type=Path, help="Explicit .fxobj file path")
    ap.add_argument("--list", action="store_true", help="List matching .fxobj files only")
    ap.add_argument("--stage", choices=["all", "vs", "ps"], default="all", help="Filter shader stage")
    ap.add_argument("--index", type=int, default=None, help="Inspect only one container index")
    ap.add_argument("--decompile", action="store_true", help="Decompile matched containers via XenosRecomp.exe")
    ap.add_argument("--out-dir", type=Path, default=None, help="Optional directory to write decompiled outputs")
    ap.add_argument("--max-lines", type=int, default=160, help="Max lines of decompiled shader printed per container")
    args = ap.parse_args()

    if args.file:
        files = [args.file]
    elif args.effect:
        files = find_fxobj_files(args.effect)
        if not files:
            files = find_fxobj_files(f"*{args.effect}*")
    else:
        files = find_fxobj_files(args.glob)

    if not files:
        print("No matching .fxobj files found.", file=sys.stderr)
        return 1

    if args.list:
        for f in files:
            print(f)
        return 0

    if args.out_dir:
        args.out_dir.mkdir(parents=True, exist_ok=True)

    for f in files:
        shaders = parse_fxobj_shaders(f)
        print(f"=== {f} ({len(shaders)} shader containers) ===")
        for sh in shaders:
            if args.stage != "all" and sh["stage"] != args.stage:
                continue
            if args.index is not None and sh["index"] != args.index:
                continue
            ctab = sh["ctab"]
            print(f"  [{sh['index']}] {sh['stage'].upper()} off=0x{sh['offset']:X} blob={sh['size']}B code={sh['code_bytes']}B")
            if sh["elements"]:
                els = ", ".join(f"{u}{idx}@0x{a:X}" for a, u, idx in sh["elements"])
                print(f"      vdecl: {els}")
            if ctab["s"]:
                sams = ", ".join(f"s{ri}={nm}" for ri, _rc, nm in ctab["s"])
                print(f"      samplers: {sams}")
            if ctab["c"]:
                consts = ", ".join(f"c{ri}" + (f"..c{ri+rc-1}" if rc > 1 else "") + f"={nm}" for ri, rc, nm in ctab["c"])
                print(f"      float4: {consts}")
            if ctab["b"] or ctab["i"]:
                bi = ", ".join([f"b{ri}={nm}" for ri, _rc, nm in ctab["b"]] + [f"i{ri}={nm}" for ri, _rc, nm in ctab["i"]])
                print(f"      bool/int: {bi}")
            if args.decompile:
                stem = f"{f.stem}_{sh['index']:02d}_{sh['stage']}"
                txt = decompile_blob(sh["raw_blob"], args.out_dir, stem)
                lines = txt.splitlines()
                for ln in lines[: args.max_lines]:
                    print("      | " + ln)
                if len(lines) > args.max_lines:
                    print(f"      | ... ({len(lines) - args.max_lines} more lines; pass --out-dir or --max-lines)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
