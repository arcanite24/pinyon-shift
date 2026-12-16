#!/usr/bin/env python3
"""Serve the local Zword workspace to MCP clients (stdio or loopback HTTP).

Mirrors `tools/re/ghidra-mcp.py` as a second RE backend so agents can query
and compare Zword alongside Ghidra on the same FH1 executable. Nothing here
is committed except this launcher; binaries live under `.local/re/tools/zword`
and the private store lives under `%USERPROFILE%/PinyonZword/fh1`.

Setup, once:
  * build `zword` + `zword-mcp` into `.local/re/tools/zword/`;
  * build the workspace: `python -I tools/re/zword-workspace.py`;
  * register alongside Ghidra:
      claude mcp add zword -s local -- python tools/re/zword-mcp.py
"""
from __future__ import annotations

import argparse
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
RE = ROOT / ".local" / "re"
TOOLS = RE / "tools"


def default_store() -> str:
    if os.name == "nt":
        return os.path.expandvars("%USERPROFILE%/PinyonZword/fh1")
    return str(RE / "zword-store")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--store", default=default_store(), help="Private Zword store path")
    parser.add_argument("--import-root", default=str(RE / "zword"), help="Allowed import root for ELF images")
    parser.add_argument("--transport", choices=["stdio", "http"], default="stdio")
    parser.add_argument("--listen", default="127.0.0.1:8765", help="Loopback address for --transport http")
    parser.add_argument("--tools", default="core", help="Tool catalog (core or all)")
    parser.add_argument("--jobs", type=int, default=0, help="Worker pool size (0 = default)")
    args = parser.parse_args()

    exe = TOOLS / "zword" / ("zword-mcp.exe" if os.name == "nt" else "zword-mcp")
    if not exe.is_file():
        sys.exit(f"zword-mcp: binary not found: {exe}")

    import_root = Path(args.import_root)
    import_root.mkdir(parents=True, exist_ok=True)

    cmd = [
        str(exe),
        "--store",
        args.store,
        "--import-root",
        str(import_root),
        "--tools",
        args.tools,
    ]
    if args.transport == "http":
        cmd.extend(["--listen", args.listen])
    if args.jobs > 0:
        cmd.extend(["--jobs", str(args.jobs)])

    sys.exit(subprocess.call(cmd))


if __name__ == "__main__":
    main()
