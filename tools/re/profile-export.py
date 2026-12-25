#!/usr/bin/env python3
"""Decrypt a copy of a Forza Horizon profile directory into plaintext files.

The title's secure save files (ForzaProfile, PlayerDatabase) are an
HMAC-SHA256 digest, a 20-byte header and an AES-128-CBC body. Both keys are
derived from the profile owner's XUID and a run of bytes in the executable
(site/findings/saves.toml, "secure file envelope"; docs/formats/PROFILE.md).
This tool reads that run from the player's own decoded executable image (a
basefile such as `.local/game/tu4-inspect/base.bin` for the base disc or
`default.bin` for v4), so no key material lives in the repository.

    profile-export.py export PROFILE_DIR --image IMAGE --xuid XUID --out DIR
    profile-export.py summary DIR [--content CONTENT_DIR]

`export` reads PROFILE_DIR (a copy, never the AppData save) and writes
`ForzaProfile.body`, `PlayerDatabase.sqlite` and `export.json` to DIR, which
must be outside the repository's tracked tree. `summary` prints the counts
the M6 import gate compares (FORMAT-PROFILE tests).
"""
from __future__ import annotations

import argparse
import hashlib
import hmac
import importlib.util
import json
import sqlite3
import struct
import sys
import zlib
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
IMAGE_BASE = 0x82000000
# Where the derivation bytes start in each build's image (findings: saves).
TABLE_ADDRESSES = {"base": 0x8200D614, "v4": 0x820139E4}
TABLE_LENGTH = 96
# (HMAC window, HMAC shift, AES window, AES shift) per file; the profile's HMAC
# window moves with the save version (row 0 on base saves, row 2 on v4 saves).
SCHEMES = {
    "ForzaProfile": [(0, 4, 32, 2), (64, 4, 32, 2), (32, 4, 32, 2)],
    "PlayerDatabase": [(48, 1, 80, 5)],
}

# --- AES-128 (decryption only), so the tool needs no third-party package ---

_SBOX = [0] * 256
_INV = [0] * 256


def _init_sbox() -> None:
    p = q = 1
    while True:
        p = p ^ ((p << 1) & 0xFF) ^ (0x1B if p & 0x80 else 0)
        q ^= q << 1
        q ^= q << 2
        q ^= q << 4
        q &= 0xFF
        if q & 0x80:
            q ^= 0x09
        x = q ^ (((q << 1) | (q >> 7)) & 0xFF) ^ (((q << 2) | (q >> 6)) & 0xFF) \
            ^ (((q << 3) | (q >> 5)) & 0xFF) ^ (((q << 4) | (q >> 4)) & 0xFF) ^ 0x63
        _SBOX[p] = x
        _INV[x] = p
        if p == 1:
            break
    _SBOX[0] = 0x63
    _INV[0x63] = 0


_init_sbox()


def _xt(a: int) -> int:
    return ((a << 1) ^ 0x1B) & 0xFF if a & 0x80 else a << 1


def _mul(a: int, b: int) -> int:
    r = 0
    while b:
        if b & 1:
            r ^= a
        a = _xt(a)
        b >>= 1
    return r


def _expand(key: bytes) -> list[list[int]]:
    words = [list(key[i:i + 4]) for i in range(0, 16, 4)]
    rcon = 1
    for i in range(4, 44):
        t = list(words[i - 1])
        if i % 4 == 0:
            t = [_SBOX[b] for b in t[1:] + t[:1]]
            t[0] ^= rcon
            rcon = _xt(rcon)
        words.append([a ^ b for a, b in zip(words[i - 4], t)])
    return [sum(words[r * 4:r * 4 + 4], []) for r in range(11)]


def _decrypt_block(rounds: list[list[int]], block: bytes) -> bytes:
    s = [a ^ b for a, b in zip(block, rounds[10])]
    for r in range(9, -1, -1):
        s = [s[((c - row) % 4) * 4 + row] for c in range(4) for row in range(4)]
        s = [_INV[b] for b in s]
        s = [a ^ b for a, b in zip(s, rounds[r])]
        if r:
            out = []
            for c in range(4):
                a0, a1, a2, a3 = s[c * 4:c * 4 + 4]
                out += [_mul(a0, 14) ^ _mul(a1, 11) ^ _mul(a2, 13) ^ _mul(a3, 9),
                        _mul(a0, 9) ^ _mul(a1, 14) ^ _mul(a2, 11) ^ _mul(a3, 13),
                        _mul(a0, 13) ^ _mul(a1, 9) ^ _mul(a2, 14) ^ _mul(a3, 11),
                        _mul(a0, 11) ^ _mul(a1, 13) ^ _mul(a2, 9) ^ _mul(a3, 14)]
            s = out
    return bytes(s)


def aes_cbc_decrypt(key: bytes, iv: bytes, data: bytes) -> bytes:
    try:
        from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
    except ImportError:
        rounds = _expand(key)
        out = bytearray()
        prev = iv
        for i in range(0, len(data), 16):
            block = data[i:i + 16]
            out += bytes(a ^ b for a, b in zip(_decrypt_block(rounds, block), prev))
            prev = block
        return bytes(out)
    decryptor = Cipher(algorithms.AES(key), modes.CBC(iv)).decryptor()
    return decryptor.update(data) + decryptor.finalize()


# --- the save envelope ---


class ExportError(ValueError):
    pass


def derive(table: bytes, window: int, shift: int, length: int, xuid: bytes) -> bytes:
    """key[i] = (table[window + i] xor xuid[(i - shift) mod 8]) + 2i, mod 256."""
    return bytes(((table[window + i] ^ xuid[(i - shift) & 7]) + 2 * i) & 0xFF for i in range(length))


def split(blob: bytes) -> tuple[bytes, bytes, int, bytes]:
    """digest, header, plaintext size and cipher text of a secure file."""
    if blob[:4] == b"cmss":
        (length,) = struct.unpack_from(">I", blob, 4)
        blob = blob[8:8 + length]
    if len(blob) < 52:
        raise ExportError("too short for a secure file")
    digest, header = blob[:32], blob[32:52]
    words = struct.unpack(">5I", header)
    size = words[0] ^ words[1] ^ words[2] ^ words[3] ^ words[4]
    padded = (size + 15) & ~15
    if 52 + padded > len(blob):
        raise ExportError("declared size runs past the file")
    return digest, header, size, blob[52:52 + padded]


def open_secure(blob: bytes, table: bytes, xuid: bytes, schemes) -> tuple[bytes, tuple]:
    digest, header, size, cipher = split(blob)
    for scheme in schemes:
        mac_window, mac_shift, aes_window, aes_shift = scheme
        mac_key = derive(table, mac_window, mac_shift, 32, xuid)
        if hmac.compare_digest(hmac.new(mac_key, header + cipher, hashlib.sha256).digest(), digest):
            key = derive(table, aes_window, aes_shift, 16, xuid)
            return aes_cbc_decrypt(key, header[4:20], cipher)[:size], scheme
    raise ExportError("no key row verifies the digest (wrong image, XUID or file)")


def read_table(image: Path) -> list[tuple[str, bytes]]:
    data = image.read_bytes()
    found = []
    for build, address in TABLE_ADDRESSES.items():
        offset = address - IMAGE_BASE
        if 0 <= offset and offset + TABLE_LENGTH <= len(data):
            found.append((build, data[offset:offset + TABLE_LENGTH]))
    if not found:
        raise ExportError("the image is too small to be a decoded executable")
    return found


def inside_repo(path: Path) -> bool:
    path = path.resolve()
    try:
        relative = path.relative_to(REPO)
    except ValueError:
        return False
    return not relative.parts or relative.parts[0] != ".local"


def export(profile_dir: Path, image: Path, xuid_text: str, out: Path) -> dict:
    if inside_repo(out):
        raise ExportError("--out must be outside the tracked tree (use .local or a scratch folder)")
    xuid = bytes.fromhex(xuid_text)
    if len(xuid) != 8:
        raise ExportError("the XUID is 16 hex digits (the user folder's name)")
    tables = read_table(image)
    out.mkdir(parents=True, exist_ok=True)
    result = {}
    for name, schemes in SCHEMES.items():
        blob = (profile_dir / name).read_bytes()
        last = None
        for build, table in tables:
            try:
                plain, scheme = open_secure(blob, table, xuid, schemes)
                break
            except ExportError as error:
                last = error
        else:
            raise ExportError(f"{name}: {last}")
        entry = {"image": build, "mac_window": scheme[0], "size": len(plain)}
        if name == "PlayerDatabase":
            full, packed, again = struct.unpack_from(">3I", plain, 0)
            if full != again:
                raise ExportError("PlayerDatabase: size words disagree")
            plain = zlib.decompress(plain[12:12 + packed], -15)
            if len(plain) != full:
                raise ExportError("PlayerDatabase: inflated size differs")
            (out / "PlayerDatabase.sqlite").write_bytes(plain)
            entry["sqlite_size"] = len(plain)
        else:
            (out / "ForzaProfile.body").write_bytes(plain)
        result[name] = entry
    flags = profile_dir / "VersionFlags"
    if flags.is_file():
        raw = flags.read_bytes()
        (length,) = struct.unpack_from(">I", raw, 4)
        result["VersionFlags"] = struct.unpack_from(">I", raw, 8)[0] if length >= 4 else 0
    (out / "export.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    return result


# --- counts for the import gate ---


def _load(name: str, path: Path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


def tail_blocks(tail: bytes) -> list[list[tuple[str, str, int, bytes]]]:
    # The blocks run to the plaintext's end; a save-trace snapshot keeps the
    # 0xBB padding after them, so stop there too.
    blocks, at = [], 0
    while at + 8 <= len(tail) and tail[at:at + 4] != bytes([0xBB]) * 4:
        _version, count = struct.unpack_from(">II", tail, at)
        at += 8
        records = []
        for _ in range(count):
            (n,) = struct.unpack_from(">I", tail, at)
            name = tail[at + 4:at + 4 + n].decode("ascii")
            at += 4 + n
            (m,) = struct.unpack_from(">I", tail, at)
            cls = tail[at + 4:at + 4 + m].decode("ascii")
            at += 4 + m
            version, size = struct.unpack_from(">II", tail, at)
            at += 8
            records.append((name, cls, version, tail[at:at + size]))
            at += size
        blocks.append(records)
    return blocks


def children(payload: bytes) -> list[tuple[str, str, int, bytes]]:
    return tail_blocks(b"\x00\x00\x00\x00" + payload)[0]


def summary(directory: Path, content: Path | None) -> dict:
    profile = _load("fh1_profile_export", REPO / "tools" / "fh1-profile.py")
    decoded = profile.decode((directory / "ForzaProfile.body").read_bytes())
    main = {f.name: f.value for f in profile.find(decoded, "Main").children}
    blocks = tail_blocks(decoded.tail)
    result = {"main_fields": len(main), "tail_blocks": [len(b) for b in blocks]}
    flags = directory / "export.json"
    if flags.is_file():
        exported = json.loads(flags.read_text(encoding="utf-8"))
        result["version_flags"] = exported.get("VersionFlags", 0)
        result["profile_mac_window"] = exported["ForzaProfile"]["mac_window"]
    for name, cls, _version, payload in blocks[0]:
        if name == "Colorado":
            kids = children(payload)
            signs = [k for k in kids if k[1] == "CFlyerState"]
            barns = [k for k in kids if k[1] == "CBarnFindState"]
            result["signs"] = len(signs)
            result["signs_found"] = sum(k[3][1] for k in signs)
            result["barns"] = len(barns)
            result["barns_found"] = sum(1 for k in barns if struct.unpack_from(">I", k[3], 11)[0] == 2)
        if cls == "CCarChallengeState":
            # Layout a guess (FORMAT-PROFILE 1000 Club): cars, then per car its
            # id, a challenge count and challenges of key, flag A, flag B and a
            # length-prefixed blob.
            (cars,) = struct.unpack_from(">I", payload, 0)
            at, challenges, done = 4, 0, 0
            for _ in range(cars):
                _car, n = struct.unpack_from(">II", payload, at)
                at += 8
                for _ in range(n):
                    _key, flag_a, _flag_b, length = struct.unpack_from(">IBBI", payload, at)
                    at += 10 + length
                    challenges += 1
                    done += flag_a
            result["car_challenge_cars"] = cars
            result["car_challenges"] = challenges
            result["car_challenges_flag_a"] = done
    result["upgrade_discount"] = main.get("UpgradeDiscount")
    result["wristband_level"] = main.get("WristbandLevel")
    result["rally_fields"] = "RallyXP" in main
    if "NumRallies" in main:
        result["num_rallies"] = main["NumRallies"]
        result["num_rally_stages"] = main["NumRallyStages"]
    db = sqlite3.connect(f"file:{directory / 'PlayerDatabase.sqlite'}?mode=ro", uri=True)
    count = lambda sql: db.execute(sql).fetchone()[0]
    result["garage"] = count("SELECT COUNT(*) FROM Career_Garage")
    result["garage_models"] = count("SELECT COUNT(DISTINCT CarId) FROM Career_Garage")
    result["purchased_parts"] = count("SELECT COUNT(*) FROM Career_PurchasedParts")
    result["event_results"] = count("SELECT COUNT(*) FROM Career_EventResults")
    result["events_won"] = count("SELECT COUNT(*) FROM Career_EventResults WHERE Place = 1")
    result["race_results"] = count("SELECT COUNT(*) FROM Career_RaceResults")
    result["event_unlocks"] = count("SELECT COUNT(*) FROM CareerEventUnlocks")
    result["hub_unlocks"] = count("SELECT COUNT(*) FROM CareerHubUnlocks")
    result["cars_with_parts"] = count("SELECT COUNT(DISTINCT GarageId) FROM Career_PurchasedParts")
    result["last_used_garage_id_is_max"] = count("SELECT MAX(LastUsedGarageId) FROM LastUsedGarageId") == count(
        "SELECT MAX(Id) FROM Career_Garage")
    result["selected_car_owned"] = bool(count(
        f"SELECT COUNT(*) FROM Career_Garage WHERE Id = {int(main.get('CareerCar', 0))}"))
    db.close()
    if content:
        folder, headers = content / "00000002", content / "Headers" / "00000002"
        packages = [p for p in folder.iterdir() if p.is_dir()] if folder.is_dir() else []
        result["content_packages"] = len(packages)
        result["content_packages_with_header"] = sum(1 for p in packages if (headers / f"{p.name}.header").is_file())
        disabled = content / "Disabled" / "00000002"
        result["content_packages_disabled"] = len(list(disabled.iterdir())) if disabled.is_dir() else 0
    return result


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    commands = parser.add_subparsers(dest="command", required=True)
    ex = commands.add_parser("export")
    ex.add_argument("profile_dir", type=Path)
    ex.add_argument("--image", type=Path, required=True)
    ex.add_argument("--xuid", required=True)
    ex.add_argument("--out", type=Path, required=True)
    su = commands.add_parser("summary")
    su.add_argument("directory", type=Path)
    su.add_argument("--content", type=Path, help="the user tree's 0000000000000000/4D5309C9 folder")
    args = parser.parse_args(argv)
    try:
        if args.command == "export":
            print(json.dumps(export(args.profile_dir, args.image, args.xuid, args.out), indent=2))
        else:
            print(json.dumps(summary(args.directory, args.content), indent=2))
    except (OSError, ValueError, KeyError, sqlite3.Error) as error:
        print(f"error: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
