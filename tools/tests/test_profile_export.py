import hashlib
import hmac
import importlib.util
import os
import struct
import sys
import tempfile
import unittest
from pathlib import Path

MODULE_PATH = Path(__file__).parents[1] / "re" / "profile-export.py"
SPEC = importlib.util.spec_from_file_location("profile_export", MODULE_PATH)
MODULE = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = MODULE
SPEC.loader.exec_module(MODULE)

# Synthetic stand-ins: no key material from the executable.
TABLE = bytes((7 * i + 3) & 0xFF for i in range(MODULE.TABLE_LENGTH))
XUID = bytes.fromhex("0123456789ABCDEF")


def aes_block_decrypt(key: bytes, block: bytes) -> bytes:
    return bytes(MODULE._decrypt_block(MODULE._expand(key), block))


def secure_file(plain: bytes, scheme, cmss: bool = True) -> bytes:
    """Build a secure file around `plain` by choosing the cipher text first."""
    mac_window, mac_shift, aes_window, aes_shift = scheme
    size = len(plain)
    padded = (size + 15) & ~15
    iv = b"\xbb" * 16
    words = struct.unpack(">4I", iv)
    header = struct.pack(">I", size ^ words[0] ^ words[1] ^ words[2] ^ words[3]) + iv
    key = MODULE.derive(TABLE, aes_window, aes_shift, 16, XUID)
    # The tool only decrypts, so pick random cipher text and record what it
    # decrypts to (the FIPS-197 test checks the cipher itself).
    cipher = os.urandom(padded)
    decrypted = MODULE.aes_cbc_decrypt(key, iv, cipher)
    mac_key = MODULE.derive(TABLE, mac_window, mac_shift, 32, XUID)
    digest = hmac.new(mac_key, header + cipher, hashlib.sha256).digest()
    payload = digest + header + cipher
    blob = b"cmss" + struct.pack(">I", len(payload)) + payload + bytes(64) if cmss else payload
    return blob, decrypted[:size]


class ProfileExportTests(unittest.TestCase):
    def test_aes_matches_the_fips_197_vector(self):
        key = bytes(range(16))
        cipher = bytes.fromhex("69c4e0d86a7b0430d8cdb78070b4c55a")
        self.assertEqual(aes_block_decrypt(key, cipher).hex(), "00112233445566778899aabbccddeeff")

    def test_derivation_rule(self):
        key = MODULE.derive(TABLE, 32, 2, 16, XUID)
        self.assertEqual(key[0], ((TABLE[32] ^ XUID[6]) + 0) & 0xFF)
        self.assertEqual(key[5], ((TABLE[37] ^ XUID[3]) + 10) & 0xFF)

    def test_header_words_give_size_and_padding(self):
        blob, _ = secure_file(b"x" * 23779, (0, 4, 32, 2))
        _digest, _header, size, cipher = MODULE.split(blob)
        self.assertEqual((size, len(cipher)), (23779, 23792))

    def test_profile_rows_are_tried_until_the_digest_matches(self):
        for row in (0, 2):
            scheme = (32 * row, 4, 32, 2)
            blob, expected = secure_file(b"profile body", scheme)
            plain, used = MODULE.open_secure(blob, TABLE, XUID, MODULE.SCHEMES["ForzaProfile"])
            self.assertEqual((plain, used), (expected, scheme))

    def test_wrong_xuid_is_refused(self):
        blob, _ = secure_file(b"profile body", (0, 4, 32, 2))
        with self.assertRaises(MODULE.ExportError):
            MODULE.open_secure(blob, TABLE, bytes(8), MODULE.SCHEMES["ForzaProfile"])

    def test_bare_secure_file_without_cmss(self):
        blob, expected = secure_file(b"livery", (48, 1, 80, 5), cmss=False)
        plain, _ = MODULE.open_secure(blob, TABLE, XUID, MODULE.SCHEMES["PlayerDatabase"])
        self.assertEqual(plain, expected)

    def test_tail_blocks_skip_records_by_size(self):
        def record(name, cls, version, payload):
            return (struct.pack(">I", len(name)) + name + struct.pack(">I", len(cls)) + cls
                    + struct.pack(">II", version, len(payload)) + payload)
        tail = (struct.pack(">II", 2, 2) + record(b"Unknown", b"CNewState", 9, b"\x01" * 7)
                + record(b"Colorado", b"CHorizonLocationState", 2, struct.pack(">I", 0))
                + struct.pack(">II", 2, 1) + record(b"User", b"Rally::CRallyDriverState", 2, b"\x00" * 4))
        blocks = MODULE.tail_blocks(tail)
        self.assertEqual([len(b) for b in blocks], [2, 1])
        # A save-trace snapshot keeps the cipher padding after the blocks.
        self.assertEqual([len(b) for b in MODULE.tail_blocks(tail + b"\xbb" * 13)], [2, 1])
        self.assertEqual(blocks[0][1][0], "Colorado")

    def test_export_output_must_be_untracked(self):
        self.assertTrue(MODULE.inside_repo(MODULE.REPO / "docs"))
        self.assertFalse(MODULE.inside_repo(MODULE.REPO / ".local" / "x"))
        with tempfile.TemporaryDirectory() as temp:
            self.assertFalse(MODULE.inside_repo(Path(temp)))


if __name__ == "__main__":
    unittest.main()
