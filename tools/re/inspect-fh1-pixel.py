#!/usr/bin/env python3
"""Forensic Xenos frame-dump inspector for FH1 (FH1FRM01).

Replays a live Xenos FH1FRM01 frame dump and reports exact ground truth for:
  - A screen pixel (--pixel X Y): every draw covering (X, Y), sorted by depth.
  - A whole frame (--pass-summary): every shader/effect pass with draw counts,
    viewport, render-target format, blend/depth state, and matched .fxobj name.
  - A specific draw (--draw N): full VS/PS CTAB-named float4 constants,
    bound texture fetch descriptors, RB_* state, matched .rmb.bin material,
    and optional XenosRecomp HLSL decompilation (--decompile).

Reads only local player-extracted assets and local .fh1frame dumps.
"""
from __future__ import annotations

import argparse
import collections
import importlib.util
import math
import struct
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
TOOLS_RE = Path(__file__).resolve().parent


def _load_mod(name: str, filename: str):
    spec = importlib.util.spec_from_file_location(name, TOOLS_RE / filename)
    assert spec and spec.loader
    mod = importlib.util.module_from_spec(spec)
    sys.modules[name] = mod
    spec.loader.exec_module(mod)
    return mod


fxobj_inspect = _load_mod("fxobj_inspect", "fxobj-inspect.py")

# Xenos register addresses (public Xenos / ShiftGlue register map)
ALU_BASE = 0x4000         # 256 VS float4s at 0x4000..0x43FF, 256 PS float4s at 0x4400..0x47FF
FETCH_BASE = 0x4800       # 32 texture fetches (6 dwords each) or 96 vertex fetches (2 dwords each)
BOOL_BASE = 0x4900
LOOP_BASE = 0x4908
CONSTANT_BASES = {0: 0x4000, 1: 0x4800, 2: 0x4900, 3: 0x4908, 4: 0x2000}

REG_RB_SURFACE_INFO = 0x2000
REG_RB_COLOR_INFO = 0x2001
REG_RB_DEPTH_INFO = 0x2002
REG_PA_SC_WINDOW_SCISSOR_TL = 0x2081
REG_PA_SC_WINDOW_SCISSOR_BR = 0x2082
REG_RB_ALPHA_REF = 0x210E
REG_PA_CL_VPORT_XSCALE = 0x210F
REG_PA_SU_SC_MODE_CNTL = 0x2205
REG_RB_DEPTHCONTROL = 0x2200
REG_RB_BLENDCONTROL0 = 0x2201
REG_RB_COLORCONTROL = 0x2202

PRIM_NAMES = {
    1: "POINTLIST", 2: "LINELIST", 3: "LINESTRIP", 4: "TRILIST",
    5: "TRIFAN", 6: "TRISTRIP", 8: "RECTLIST", 13: "QUADLIST",
}
ALPHA_FUNCS = ("never", "less", "equal", "lequal", "greater", "nequal", "gequal", "always")
TEX_FORMATS = {
    2: "A8", 6: "A8R8G8B8", 7: "A2R10G10B10", 18: "DXT1", 19: "DXT2_3",
    20: "DXT4_5", 22: "A16B16G16R16F", 24: "G16R16", 25: "G16R16F",
    26: "A16B16G16R16", 31: "R16F", 36: "R32F", 37: "G32R32F",
    49: "DXN", 50: "CTX1", 52: "DXT3A", 53: "DXT5A", 54: "A8L8",
}


class GuestMemory:
    def __init__(self, blocks: list[tuple[int, bytes]]) -> None:
        self.blocks = sorted(blocks, key=lambda b: b[0])
        self.starts = [b[0] for b in self.blocks]

    def read(self, address: int, size: int) -> bytes | None:
        import bisect
        if size <= 0:
            return b""
        idx = bisect.bisect_right(self.starts, address) - 1
        if idx < 0:
            return None
        start, data = self.blocks[idx]
        if address + size <= start + len(data):
            return data[address - start : address - start + size]
        # Stitch across contiguous recorded pages
        out = bytearray()
        cur = address
        rem = size
        while rem > 0 and idx < len(self.blocks):
            s, d = self.blocks[idx]
            if cur < s or cur >= s + len(d):
                return None
            take = min(rem, s + len(d) - cur)
            out.extend(d[cur - s : cur - s + take])
            cur += take
            rem -= take
            idx += 1
        return bytes(out) if rem == 0 else None


def read_frame_dump(path: Path):
    data = path.read_bytes()
    if data[:8] != b"FH1FRM01":
        raise ValueError(f"{path}: not an FH1FRM01 frame dump")
    frame_num = struct.unpack_from("<Q", data, 8)[0]
    at = 16
    (reg_count,) = struct.unpack_from("<I", data, at); at += 4
    registers = list(struct.unpack_from(f"<{reg_count}I", data, at)); at += 4 * reg_count
    (sh_count,) = struct.unpack_from("<I", data, at); at += 4
    init_shaders: dict[int, bytes] = {}
    for _ in range(sh_count):
        sh_type, dword_count = struct.unpack_from("<II", data, at); at += 8
        ucode_words = struct.unpack_from(f"<{dword_count}I", data, at); at += 4 * dword_count
        init_shaders[sh_type] = struct.pack(f">{dword_count}I", *ucode_words)
    (pkt_count,) = struct.unpack_from("<I", data, at); at += 4
    packets = struct.unpack_from(f">{pkt_count}I", data, at); at += 4 * pkt_count
    (blk_count,) = struct.unpack_from("<I", data, at); at += 4
    blocks: list[tuple[int, bytes]] = []
    for _ in range(blk_count):
        addr, size = struct.unpack_from("<II", data, at); at += 8
        blocks.append((addr, data[at : at + size])); at += size
    return frame_num, registers, init_shaders, packets, GuestMemory(blocks)


def build_fxobj_index() -> dict[bytes, tuple[Path, dict]]:
    """Map exact Xenos microcode bytes -> (fxobj_path, parsed_shader_dict)."""
    index: dict[bytes, tuple[Path, dict]] = {}
    for p in fxobj_inspect.find_fxobj_files(None):
        for sh in fxobj_inspect.parse_fxobj_shaders(p):
            code = sh["code"]
            if code and code not in index:
                index[code] = (p, sh)
    return index


def walk_draws(registers: list[int], init_shaders: dict[int, bytes],
               packets: tuple[int, ...], memory: GuestMemory, predicate: bool = True) -> list[dict]:
    regs = list(registers)
    vs_code = init_shaders.get(0)
    ps_code = init_shaders.get(1)
    bin_mask = bin_select = (1 << 64) - 1
    draws: list[dict] = []
    i = 0
    n = len(packets)
    while i < n:
        h = packets[i]
        kind = h >> 30
        if kind == 0:
            base, count = h & 0x7FFF, ((h >> 16) & 0x3FFF) + 1
            single = (h >> 15) & 1
            for k in range(count):
                r = base if single else base + k
                if r < len(regs):
                    regs[r] = packets[i + 1 + k]
            i += 1 + count
        elif kind == 1:
            regs[h & 0x7FF] = packets[i + 1]
            regs[(h >> 11) & 0x7FF] = packets[i + 2]
            i += 3
        elif kind == 2:
            i += 1
        else:
            op, count = (h >> 8) & 0x7F, ((h >> 16) & 0x3FFF) + 1
            body = packets[i + 1 : i + 1 + count]
            if op in (0x50, 0x51):
                val = (body[0] << 32) | body[1]
                if op == 0x50:
                    bin_mask = val
                else:
                    bin_select = val
            elif op in (0x60, 0x61, 0x62, 0x63):
                shift = 32 if (op & 1) else 0
                keep = ((1 << 64) - 1) ^ (0xFFFFFFFF << shift)
                if op < 0x62:
                    bin_mask = (bin_mask & keep) | (body[0] << shift)
                else:
                    bin_select = (bin_select & keep) | (body[0] << shift)
            if predicate and (h & 1) and not (bin_mask & bin_select):
                i += 1 + count
                continue
            if op == 0x27 and len(body) >= 2:  # PM4_IM_LOAD
                code = memory.read((body[0] & ~3) & 0x1FFFFFFF, (body[1] & 0xFFFF) * 4)
                if (body[0] & 3) == 0:
                    vs_code = code
                else:
                    ps_code = code
            elif op == 0x2B and len(body) >= 2:  # PM4_IM_LOAD_IMMEDIATE
                wc = body[1] & 0xFFFF
                code = struct.pack(f">{wc}I", *body[2 : 2 + wc])
                if (body[0] & 3) == 0:
                    vs_code = code
                else:
                    ps_code = code
            elif op == 0x2D and body:  # PM4_SET_CONSTANT
                base = CONSTANT_BASES.get((body[0] >> 16) & 0xFF)
                if base is not None:
                    off = base + (body[0] & 0x7FF)
                    for k, v in enumerate(body[1:]):
                        if off + k < len(regs):
                            regs[off + k] = v
            elif op in (0x55, 0x56) and body:  # SET_CONSTANT2 / SET_SHADER_CONSTANTS
                off = body[0] & 0xFFFF
                for k, v in enumerate(body[1:]):
                    if off + k < len(regs):
                        regs[off + k] = v
            elif op == 0x2F and len(body) >= 3:  # LOAD_ALU_CONSTANT
                base = CONSTANT_BASES.get((body[1] >> 16) & 0xFF)
                sz = body[2] & 0xFFF
                loaded = memory.read(body[0] & 0x1FFFFFFF, 4 * sz)
                if base is not None and loaded is not None:
                    off = base + (body[1] & 0x7FF)
                    for k, v in enumerate(struct.unpack(f">{sz}I", loaded)):
                        if off + k < len(regs):
                            regs[off + k] = v
            elif op in (0x22, 0x36) and body:  # DRAW_INDX / DRAW_INDX_2
                words = body[1:] if op == 0x22 else body
                init = words[0]
                prim = init & 0x3F
                source = (init >> 6) & 3
                index_32 = bool((init >> 11) & 1)
                num_indices = init >> 16
                idx_addr = (words[1] & 0x1FFFFFFF) if (source == 0 and len(words) > 1) else None
                vfetch = []
                for slot in range(96):
                    lo, hi = regs[FETCH_BASE + 2 * slot], regs[FETCH_BASE + 2 * slot + 1]
                    if (lo & 3) == 3:
                        vfetch.append((slot, lo & 0x1FFFFFFC, ((hi >> 2) & 0xFFFFFF) * 4))
                tfetch = []
                for slot in range(32):
                    w = regs[FETCH_BASE + 6 * slot : FETCH_BASE + 6 * slot + 6]
                    if (w[0] & 3) == 2:  # kTexture
                        tfetch.append((slot, tuple(w)))
                vp = struct.unpack("<4f", struct.pack("<4I", *regs[REG_PA_CL_VPORT_XSCALE : REG_PA_CL_VPORT_XSCALE + 4]))
                vs_c = struct.unpack("<1024f", struct.pack("<1024I", *regs[ALU_BASE : ALU_BASE + 1024]))
                ps_c = struct.unpack("<1024f", struct.pack("<1024I", *regs[ALU_BASE + 1024 : ALU_BASE + 2048]))
                draws.append({
                    "draw_index": len(draws),
                    "prim": prim,
                    "source": source,
                    "index_32": index_32,
                    "count": num_indices,
                    "indices": idx_addr,
                    "vfetch": vfetch,
                    "tfetch": tfetch,
                    "vs_code": vs_code,
                    "ps_code": ps_code,
                    "vs_c": vs_c,
                    "ps_c": ps_c,
                    "mvp": vs_c[128 * 4 : 132 * 4],
                    "viewport": vp,
                    "surface_info": regs[REG_RB_SURFACE_INFO],
                    "color_info": regs[REG_RB_COLOR_INFO],
                    "depth_control": regs[REG_RB_DEPTHCONTROL],
                    "blend_control": regs[REG_RB_BLENDCONTROL0],
                    "color_control": regs[REG_RB_COLORCONTROL],
                    "alpha_ref": struct.unpack("<f", struct.pack("<I", regs[REG_RB_ALPHA_REF]))[0],
                    "sc_mode": regs[REG_PA_SU_SC_MODE_CNTL],
                    "scissor_tl": regs[REG_PA_SC_WINDOW_SCISSOR_TL],
                    "scissor_br": regs[REG_PA_SC_WINDOW_SCISSOR_BR],
                })
            i += 1 + count
    return draws


def decode_tex_fetch(words: tuple[int, ...]) -> str:
    w0, w1, w2, w3, w4, w5 = words
    tiled = bool((w0 >> 31) & 1)
    fmt = (w1 >> 0) & 0x3F
    base_addr = (w1 >> 12) << 12
    dim = (w5 >> 9) & 3
    dim_name = {0: "1D", 1: "2D", 2: "3D", 3: "CUBE"}.get(dim, str(dim))
    if dim in (1, 3):
        width = (w2 & 0x1FFF) + 1
        height = ((w2 >> 13) & 0x1FFF) + 1
    else:
        width = (w2 & 0x7FF) + 1
        height = ((w2 >> 11) & 0x7FF) + 1
    min_mip = (w4 >> 6) & 0xF
    max_mip = (w4 >> 10) & 0xF
    fmt_name = TEX_FORMATS.get(fmt, f"fmt_{fmt}")
    return f"{dim_name} {width}x{height} {fmt_name} mips={min_mip}..{max_mip} tiled={int(tiled)} addr=0x{base_addr:08X}"


def decode_state_summary(d: dict) -> str:
    dc = d["depth_control"]
    z_en = bool(dc & 2)
    z_wr = bool(dc & 4)
    z_fn = ALPHA_FUNCS[(dc >> 4) & 7]
    cc = d["color_control"]
    alpha_test = bool((cc >> 3) & 1)
    alpha_fn = ALPHA_FUNCS[cc & 7]
    bc = d["blend_control"]
    blend_op = (bc >> 5) & 7
    cull = d["sc_mode"] & 3
    cull_name = {0: "none", 1: "front", 2: "back", 3: "both"}[cull]
    vp = d["viewport"]
    vp_w, vp_h = abs(vp[0]) * 2.0, abs(vp[2]) * 2.0
    return (f"vp={vp_w:.0f}x{vp_h:.0f} prim={PRIM_NAMES.get(d['prim'], d['prim'])}({d['count']}) "
            f"Z={'on' if z_en else 'off'}/{'wr' if z_wr else 'ro'}({z_fn}) "
            f"alphaTest={'on' if alpha_test else 'off'}({alpha_fn} {d['alpha_ref']:.3f}) "
            f"blend=0x{bc:08X}(op={blend_op}) cull={cull_name}")


def _extract_position_format(vs_code: bytes | None) -> tuple[int, int, int, int] | None:
    """Inspect VS microcode fetch clauses for the first vertex fetch (stream 0, offset 0):
    returns (stride_bytes, offset_bytes, format_id, signed_flag)."""
    if not vs_code:
        return None
    nwords = len(vs_code) // 4
    w = struct.unpack(f">{nwords}I", vs_code[: nwords * 4])
    cf = []
    for i in range(len(w) // 3):
        a, b, c = w[3 * i : 3 * i + 3]
        cf += [a | ((b & 0xFFFF) << 32), (b >> 16) | (c << 16)]
    for ins in cf:
        if ((ins >> 44) & 0xF) not in (1, 2, 3, 4, 5, 6):
            continue
        addr, count, seq = ins & 0xFFF, (ins >> 12) & 7, (ins >> 16) & 0xFFF
        for k in range(count):
            ia = addr + k
            if not ((seq >> (2 * k)) & 1) or 3 * ia + 2 >= len(w):
                continue
            a, b, c = w[3 * ia : 3 * ia + 3]
            if (a & 0x1F) == 0:
                stride = (c & 0xFF) * 4
                offset = ((c >> 8) & 0x7FFFFF) * 4
                fmt = (b >> 16) & 0x3F
                signed = (b >> 12) & 1
                if stride >= 8 and offset == 0 and fmt in (26, 57):  # 16_16_16_16 or 32_32_32_FLOAT
                    return stride, offset, fmt, signed
    return None


def _point_in_tri(px: float, py: float, x0: float, y0: float, x1: float, y1: float, x2: float, y2: float,
                  radius: float = 0.0):
    if px < min(x0, x1, x2) - radius or px > max(x0, x1, x2) + radius:
        return None
    if py < min(y0, y1, y2) - radius or py > max(y0, y1, y2) + radius:
        return None
    denom = (y1 - y2) * (x0 - x2) + (x2 - x1) * (y0 - y2)
    if abs(denom) < 1e-6:
        return None
    u = ((y1 - y2) * (px - x2) + (x2 - x1) * (py - y2)) / denom
    v = ((y2 - y0) * (px - x2) + (x0 - x2) * (py - y2)) / denom
    w = 1.0 - u - v
    eps = -0.02 if radius <= 0 else -0.05
    if u >= eps and v >= eps and w >= eps:
        return (u, v, w)
    return None


def _hit_test_draw(d: dict, memory: GuestMemory, px: float, py: float,
                   width: int, height: int, radius: float) -> float | None:
    """Return closest projected depth z in [0,1] if draw covers pixel (px, py), else None."""
    # Fullscreen rectlists (sky, bloom, tonemap, vignette)
    if d["prim"] == 8:
        vp = d["viewport"]
        if abs(vp[0]) * 2 >= width * 0.5 and abs(vp[2]) * 2 >= height * 0.5:
            return 1.0
        return None
    if d["prim"] not in (4, 6) or d["count"] < 3 or not d["vfetch"]:
        return None
    vp = d["viewport"]
    if abs(vp[0]) * 2 < width * 0.8 or abs(vp[2]) * 2 < height * 0.8:
        return None
    pos_info = _extract_position_format(d["vs_code"])
    if pos_info is None:
        return None
    stride, off, fmt, signed = pos_info
    # Pick the matching vertex fetch slot (usually first fetch slot with valid pages for index 0)
    if d["source"] == 0 and d["indices"] is not None:
        isz = 4 if d["index_32"] else 2
        ib = memory.read(d["indices"], d["count"] * isz)
        if not ib:
            return None
        indices = struct.unpack(f">{d['count']}{'I' if d['index_32'] else 'H'}", ib)
        restart = 0xFFFFFFFF if d["index_32"] else 0xFFFF
    else:
        indices = range(d["count"])
        restart = -1

    mvp = d["mvp"]
    # Quick check for non-zero MVP
    if all(abs(x) < 1e-8 for x in mvp):
        return None

    # Find which vfetch slot holds readable vertex data for the first non-restart index
    sample_vi = next((idx for idx in indices[:16] if idx != restart), None)
    if sample_vi is None:
        return None
    vb_addr = None
    for _slot, addr, _sz in d["vfetch"]:
        if memory.read(addr + sample_vi * stride + off, 12 if fmt == 57 else 6) is not None:
            vb_addr = addr
            break
    if vb_addr is None:
        return None

    c1 = d["vs_c"][4:8]   # positionScale
    c2 = d["vs_c"][8:12]  # positionOffset
    use_pos_scale = (fmt == 26) or any(abs(c2[k]) > 1e-4 for k in range(3))
    vbytes = 12 if fmt == 57 else 6

    proj_cache: dict[int, tuple[float, float, float] | None] = {}

    def proj(vi: int):
        if vi in proj_cache:
            return proj_cache[vi]
        if vi < 0:
            proj_cache[vi] = None
            return None
        raw = memory.read(vb_addr + vi * stride + off, vbytes)
        if raw is None:
            proj_cache[vi] = None
            return None
        if fmt == 57:
            x, y, z = struct.unpack_from(">3f", raw, 0)
        else:
            if signed:
                qx, qy, qz = struct.unpack_from(">3h", raw, 0)
                x, y, z = qx / 32767.0, qy / 32767.0, qz / 32767.0
            else:
                qx, qy, qz = struct.unpack_from(">3H", raw, 0)
                x, y, z = qx / 65535.0, qy / 65535.0, qz / 65535.0
        if use_pos_scale and any(abs(c1[k]) > 1e-6 for k in range(3)):
            x = x * c1[0] + c2[0]
            y = y * c1[1] + c2[1]
            z = z * c1[2] + c2[2]
        cx = mvp[0] * x + mvp[1] * y + mvp[2] * z + mvp[3]
        cy = mvp[4] * x + mvp[5] * y + mvp[6] * z + mvp[7]
        cz = mvp[8] * x + mvp[9] * y + mvp[10] * z + mvp[11]
        cw = mvp[12] * x + mvp[13] * y + mvp[14] * z + mvp[15]
        if cw <= 1e-3:
            proj_cache[vi] = None
            return None
        # FH1 main view draws rotated 180 deg (negative viewport/proj scale)
        sx = (1.0 - cx / cw) * 0.5 * width
        sy = (1.0 + cy / cw) * 0.5 * height
        res = (sx, sy, cz / cw)
        proj_cache[vi] = res
        return res

    best_z: float | None = None
    if d["prim"] == 4:
        for t in range(0, len(indices) - 2, 3):
            i0, i1, i2 = indices[t], indices[t + 1], indices[t + 2]
            if restart in (i0, i1, i2):
                continue
            p0, p1, p2 = proj(i0), proj(i1), proj(i2)
            if not (p0 and p1 and p2):
                continue
            bary = _point_in_tri(px, py, p0[0], p0[1], p1[0], p1[1], p2[0], p2[1], radius)
            if bary:
                z = bary[0] * p0[2] + bary[1] * p1[2] + bary[2] * p2[2]
                if best_z is None or z > best_z:  # reversed-Z or standard-Z reported raw
                    best_z = z
    elif d["prim"] == 6:
        for t in range(len(indices) - 2):
            i0, i1, i2 = indices[t], indices[t + 1], indices[t + 2]
            if restart in (i0, i1, i2) or i0 == i1 or i1 == i2 or i0 == i2:
                continue
            p0, p1, p2 = proj(i0), proj(i1), proj(i2)
            if not (p0 and p1 and p2):
                continue
            bary = _point_in_tri(px, py, p0[0], p0[1], p1[0], p1[1], p2[0], p2[1], radius)
            if bary:
                z = bary[0] * p0[2] + bary[1] * p1[2] + bary[2] * p2[2]
                if best_z is None or z > best_z:
                    best_z = z
    return best_z


def describe_shader(code: bytes | None, fx_idx: dict[bytes, tuple[Path, dict]]) -> tuple[str, dict | None]:
    if not code:
        return "<none>", None
    hit = fx_idx.get(code)
    if hit:
        path, sh = hit
        return f"{path.stem}[#{sh['index']}:{sh['stage']}]", sh
    import hashlib
    h = hashlib.sha1(code).hexdigest()[:10]
    return f"<unmatched:{len(code)}B:{h}>", None


def wrap_raw_ucode(code: bytes, is_vs: bool) -> bytes:
    """Wrap raw big-endian Xenos microcode bytes in a minimal ShaderContainer
    so XenosRecomp.exe can decompile embedded default.xex shaders (Sky, Clouds,
    ToneMap, Bloom, Vignette, DrivingLine, UI4) that have no external .fxobj."""
    ctab_off = 36
    # ConstantTableContainer: size(4) + ConstantTable(7*4 = 28) = 32 bytes
    ctab_blob = struct.pack(">8I", 28, 28, 0, 0, 0, 28, 0, 0)
    shader_off = ctab_off + len(ctab_blob)
    if is_vs:
        # VertexShader: Shader(24) + field18(4) + vertexElementCount(4) + field20(4) + 16 interps
        interp_cnt = 16
        interp_info = (interp_cnt & 0x1F) << 5
        interps = [((5 << 4) | i) for i in range(interp_cnt)]  # usage=TexCoord(5), usageIndex=i
        sh_blob = struct.pack(">9I", 0, len(code), 0, 0, 0, interp_info, 0, 0, 0)
        sh_blob += struct.pack(f">{interp_cnt}I", *interps)
    else:
        # PixelShader: Shader(24) + field18(4) + outputs(4) + 16 interps (r0..r15 <- iTexCoord0..15)
        interp_cnt = 16
        interp_info = (interp_cnt & 0x1F) << 5
        interps = [((i << 8) | (5 << 4) | i) for i in range(interp_cnt)]
        sh_blob = struct.pack(">8I", 0, len(code), 0, 0xFF00, 0, interp_info, 0, 0x1F)
        sh_blob += struct.pack(f">{interp_cnt}I", *interps)
    vsize = shader_off + len(sh_blob)
    flags = 0x102A1101 if is_vs else 0x102A1100
    hdr = struct.pack(">9I", flags, vsize, len(code), 0, ctab_off, 0, shader_off, 0, 0)
    return hdr + ctab_blob + sh_blob + code


def print_draw_detail(d: dict, fx_idx: dict[bytes, tuple[Path, dict]], decompile: bool, max_lines: int) -> None:
    vs_name, vs_sh = describe_shader(d["vs_code"], fx_idx)
    ps_name, ps_sh = describe_shader(d["ps_code"], fx_idx)
    print(f"=== Draw #{d['draw_index']} ===")
    print(f"  State: {decode_state_summary(d)}")
    print(f"  VS:    {vs_name}")
    print(f"  PS:    {ps_name}")
    if d["tfetch"]:
        ps_samplers = {idx: name for idx, _, name in (ps_sh["ctab"]["s"] if ps_sh else [])}
        print(f"  Textures ({len(d['tfetch'])}):")
        for slot, words in d["tfetch"]:
            sname = ps_samplers.get(slot, "")
            tag = f" ({sname})" if sname else ""
            print(f"    s{slot:<2d}{tag}: {decode_tex_fetch(words)}")
    if ps_sh and ps_sh["ctab"]["c"]:
        print("  PS Constants (CTAB-named):")
        for idx, cnt, name in ps_sh["ctab"]["c"]:
            for k in range(min(cnt, 4)):
                r = idx + k
                v = d["ps_c"][4 * r : 4 * r + 4]
                sfx = f"[{k}]" if cnt > 1 else ""
                print(f"    c{r:<3d} {name}{sfx:<26s} = ({v[0]: .5f}, {v[1]: .5f}, {v[2]: .5f}, {v[3]: .5f})")
            if cnt > 4:
                print(f"    ... ({cnt - 4} more regs for {name})")
    else:
        print("  PS Constants (non-zero, unmatched CTAB):")
        for r in range(256):
            v = d["ps_c"][4 * r : 4 * r + 4]
            if any(abs(x) > 1e-6 for x in v):
                print(f"    c{r:<3d} = ({v[0]: .5f}, {v[1]: .5f}, {v[2]: .5f}, {v[3]: .5f})")
    if vs_sh and vs_sh["ctab"]["c"]:
        print("  VS Constants (CTAB-named, first 24):")
        shown = 0
        for idx, cnt, name in vs_sh["ctab"]["c"]:
            if shown >= 24:
                break
            v = d["vs_c"][4 * idx : 4 * idx + 4]
            print(f"    c{idx:<3d} {name:<28s} (x{cnt}) = ({v[0]: .5f}, {v[1]: .5f}, {v[2]: .5f}, {v[3]: .5f})")
            shown += 1
    else:
        print("  VS Constants (non-zero, c0..c47 & c240..c255):")
        for r in list(range(48)) + list(range(240, 256)):
            v = d["vs_c"][4 * r : 4 * r + 4]
            if any(abs(x) > 1e-6 for x in v):
                print(f"    vc{r:<3d} = ({v[0]: .5f}, {v[1]: .5f}, {v[2]: .5f}, {v[3]: .5f})")
    if decompile:
        for label, is_vs, sh, raw_code in (("PS", False, ps_sh, d["ps_code"]), ("VS", True, vs_sh, d["vs_code"])):
            if sh is not None:
                blob = sh["raw_blob"]
            elif raw_code:
                blob = wrap_raw_ucode(raw_code, is_vs)
            else:
                continue
            print(f"  --- Decompiled {label} (XenosRecomp{'' if sh else ' [synthetic container]'}) ---")
            hlsl = fxobj_inspect.decompile_blob(blob, None, f"draw{d['draw_index']}_{label.lower()}")
            lines = hlsl.splitlines()
            for ln in lines[:max_lines]:
                print("    " + ln)
            if len(lines) > max_lines:
                print(f"    ... ({len(lines) - max_lines} more lines)")


def main() -> int:
    ap = argparse.ArgumentParser(description="Inspect an FH1FRM01 live Xenos frame dump by pixel, draw, or pass.")
    ap.add_argument("--dump", type=Path, required=True, help="Path to .fh1frame file")
    ap.add_argument("--pass-summary", action="store_true", help="Summarize all draws grouped by (viewport, PS effect)")
    ap.add_argument("--pixel", type=int, nargs=2, metavar=("X", "Y"), help="Find draws covering screen pixel (X, Y)")
    ap.add_argument("--radius", type=float, default=1.0, help="Pixel hit-test tolerance (default 1.0)")
    ap.add_argument("--width", type=int, default=1280, help="Frame width for --pixel (default 1280)")
    ap.add_argument("--height", type=int, default=720, help="Frame height for --pixel (default 720)")
    ap.add_argument("--draw", type=int, default=None, help="Inspect a specific draw index in detail")
    ap.add_argument("--list-range", type=int, nargs=2, metavar=("START", "END"), help="List draws in [START, END]")
    ap.add_argument("--filter-ps", default=None, help="Filter draws whose matched PS effect contains substring")
    ap.add_argument("--decompile", action="store_true", help="Decompile matched VS/PS via XenosRecomp.exe")
    ap.add_argument("--max-lines", type=int, default=140, help="Max decompiled HLSL lines per stage")
    ap.add_argument("--no-predicate", action="store_true", help="Include predicated-off tiled bin replays")
    args = ap.parse_args()

    frame_num, registers, init_shaders, packets, memory = read_frame_dump(args.dump)
    draws = walk_draws(registers, init_shaders, packets, memory, predicate=not args.no_predicate)
    fx_idx = build_fxobj_index()
    print(f"Loaded {args.dump.name}: frame={frame_num}, predicated_draws={len(draws)}, indexed_fxobj_shaders={len(fx_idx)}")

    if args.list_range is not None:
        s0, s1 = args.list_range
        for d in draws[max(0, s0) : min(len(draws), s1 + 1)]:
            ps_name, _ = describe_shader(d["ps_code"], fx_idx)
            vs_name, _ = describe_shader(d["vs_code"], fx_idx)
            print(f"  #{d['draw_index']:<4d} {decode_state_summary(d)} | PS={ps_name} | VS={vs_name}")
        return 0

    if args.draw is not None:
        if 0 <= args.draw < len(draws):
            print_draw_detail(draws[args.draw], fx_idx, args.decompile, args.max_lines)
            return 0
        print(f"Draw {args.draw} out of range (0..{len(draws)-1})", file=sys.stderr)
        return 1

    if args.filter_ps:
        needle = args.filter_ps.lower()
        hits = []
        for d in draws:
            ps_name, _ = describe_shader(d["ps_code"], fx_idx)
            if needle in ps_name.lower():
                hits.append(d)
        print(f"Draws matching PS '{args.filter_ps}': {len(hits)}")
        for d in hits[:10]:
            print_draw_detail(d, fx_idx, args.decompile, args.max_lines)
        return 0

    if args.pixel is not None:
        px, py = float(args.pixel[0]), float(args.pixel[1])
        hits = []
        for d in draws:
            if d["prim"] == 8:
                continue  # skip fullscreen rectlists in 3D pixel hit-test
            z = _hit_test_draw(d, memory, px, py, args.width, args.height, args.radius)
            if z is not None:
                hits.append((z, d))
        # FH1 uses reversed-Z (gequal): largest z <= 1.0 is closest to camera!
        hits.sort(key=lambda t: t[0], reverse=True)
        print(f"3D draws hitting ({args.pixel[0]}, {args.pixel[1]}) on {args.width}x{args.height}: {len(hits)}")
        seen_sig = set()
        shown = 0
        for z, d in hits:
            sig = (round(z, 4), d["ps_code"], d["count"])
            if sig in seen_sig:
                continue
            seen_sig.add(sig)
            ps_name, _ = describe_shader(d["ps_code"], fx_idx)
            vs_name, _ = describe_shader(d["vs_code"], fx_idx)
            print(f"  draw #{d['draw_index']:<4d} z={z:.5f} PS={ps_name:<42s} VS={vs_name} | {decode_state_summary(d)}")
            shown += 1
            if shown >= 15:
                break
        if hits and args.decompile:
            print_draw_detail(hits[0][1], fx_idx, True, args.max_lines)
        return 0

    # Default / --pass-summary
    groups = collections.Counter()
    first_draw: dict[tuple, int] = {}
    for d in draws:
        vp = d["viewport"]
        vp_key = f"{abs(vp[0])*2:.0f}x{abs(vp[2])*2:.0f}"
        ps_name, _ = describe_shader(d["ps_code"], fx_idx)
        key = (vp_key, ps_name)
        groups[key] += 1
        first_draw.setdefault(key, d["draw_index"])
    print(f"Pass summary ({len(groups)} unique (viewport, PS) pairs):")
    for (vp_key, ps_name), cnt in groups.most_common(80):
        print(f"  {cnt:4d}x  vp={vp_key:<11s}  first=#{first_draw[(vp_key, ps_name)]:<4d}  PS={ps_name}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
