#!/usr/bin/env python3
"""Packages the binary-release Linux and macOS launchers + compiled runtime.

  python tools/package-launcher.py --platform linux-x64 --runtime-dir build/linux
  python tools/package-launcher.py --platform osx-arm64 --runtime-dir build/macos
  python tools/package-launcher.py --platform osx-x64   --runtime-dir build/macos-x64

Bundles the Avalonia launcher (launcher/PinyonShift.Launcher.Desktop), the
compiled Pinyon Shift runtime executables & shared libraries under bin/,
verification catalogs under config/, recomplauncher.json at the archive root,
and portable.txt so all user data stays under {install}/data/.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import shutil
import subprocess
import sys
import tarfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
ARTIFACTS = ROOT / ".artifacts" / "launcher-desktop"
PROJECT = ROOT / "launcher" / "PinyonShift.Launcher.Desktop" / "PinyonShift.Launcher.Desktop.csproj"
FIXED_TIME = (2026, 7, 23, 0, 0, 0)  # 1784764800, matches package-launcher.ps1

# Retail bytes, debug symbols, link libs, and mobile signing artifacts are always forbidden.
FORBIDDEN_EXTS = {
    ".iso", ".xex", ".pdb", ".obj", ".lib", ".dxil", ".pnsp",
    ".apk", ".aab", ".idsig", ".keystore", ".jks", ".dex",
}
FORBIDDEN_NAMES = {"pinyon-shift-source.zip"}

CONFIG_FILES = [
    "config/release.json",
    "config/supported-dumps.json",
    "config/supported-extracted-ms-2505.json",
    "config/supported-title-updates.json",
    "config/supported-dlc.json",
    "config/fh1-aot-pipelines.json",
]

MAC_RUNTIMES = {
    "osx-arm64": ("macos-arm64", "arm64", "13.3"),
    "osx-x64": ("macos-x86_64", "x86_64", "13.3"),
}

INFO_PLIST = """<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleName</key><string>Pinyon Shift</string>
  <key>CFBundleDisplayName</key><string>Pinyon Shift</string>
  <key>CFBundleIdentifier</key><string>studio.deimos.pinyonshift.launcher</string>
  <key>CFBundleVersion</key><string>{version}</string>
  <key>CFBundleShortVersionString</key><string>{version}</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleExecutable</key><string>PinyonShiftLauncher</string>
  <key>CFBundleIconFile</key><string>PinyonShift.icns</string>
  <key>LSMinimumSystemVersion</key><string>{minimum}</string>
  <key>LSArchitecturePriority</key><array><string>{architecture}</string></array>
  <key>NSHighResolutionCapable</key><true/>
</dict>
</plist>
"""


def required_runtime_names(platform_id: str) -> list[str]:
    if platform_id == "linux-x64":
        return [
            "pinyon_shift",
            "pinyon_shift_fh1_archive_extract",
            "libshift_forzatech_render.so",
            "libshift_forzatech_audio.so",
            "gamecontrollerdb.txt",
        ]
    return [
        "pinyon_shift",
        "pinyon_shift_fh1_archive_extract",
        "libshift_forzatech_render.dylib",
        "libshift_forzatech_audio.dylib",
        "gamecontrollerdb.txt",
    ]


def git(*arguments: str) -> str:
    return subprocess.run(
        ["git", "-C", str(ROOT)] + list(arguments),
        capture_output=True, text=True, check=True,
    ).stdout.strip()


def validate_stage(stage_root: Path) -> None:
    for item in stage_root.rglob("*"):
        if not item.is_file():
            continue
        if item.name in FORBIDDEN_NAMES:
            raise SystemExit(f"forbidden archive entered binary package: {item}")
        if item.suffix.lower() in FORBIDDEN_EXTS:
            raise SystemExit(f"forbidden file entered binary package: {item}")
    for bad_dir in ("data", ".local"):
        if (stage_root / bad_dir).exists():
            raise SystemExit(f"forbidden user directory entered binary package: {bad_dir}")


def stage_common_files(stage_root: Path, runtime_dir: Path, platform_id: str, version: str) -> None:
    bin_out = stage_root / "bin"
    bin_out.mkdir(parents=True, exist_ok=True)
    for name in required_runtime_names(platform_id):
        src = runtime_dir / name
        if not src.is_file():
            raise SystemExit(f"required runtime file is missing: {src}")
        shutil.copy2(src, bin_out / name)
        if name in ("pinyon_shift", "pinyon_shift_fh1_archive_extract"):
            (bin_out / name).chmod(0o755)
    # Copy any companion shared libraries (.so / .so.* / .dylib) and upscalers.
    for item in sorted(runtime_dir.iterdir()):
        if not item.is_file():
            continue
        lname = item.name.lower()
        if lname.endswith(".dylib") or ".so" in lname:
            dst = bin_out / item.name
            if not dst.exists():
                shutil.copy2(item, dst)
    upscalers = runtime_dir / "upscalers"
    if upscalers.is_dir():
        shutil.copytree(upscalers, bin_out / "upscalers", dirs_exist_ok=True)

    for rel in CONFIG_FILES:
        src = ROOT / rel
        if not src.is_file():
            raise SystemExit(f"required config file is missing: {rel}")
        dst = stage_root / rel
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(src, dst)

    manifest = ROOT / "config" / "recomplauncher.json"
    if not manifest.is_file():
        raise SystemExit("required manifest missing: config/recomplauncher.json")
    shutil.copy2(manifest, stage_root / "recomplauncher.json")
    (stage_root / "portable.txt").write_text("", encoding="utf-8")

    provenance = {
        "schema_version": 2,
        "release_kind": "binary",
        "repository": "https://github.com/arcanite24/pinyon-shift",
        "version": version,
        "commit": git("rev-parse", "HEAD"),
        "dirty": bool(git("status", "--porcelain")),
    }
    (stage_root / "config" / "release-provenance.json").write_text(
        json.dumps(provenance, indent=2) + "\n", encoding="utf-8"
    )


def write_sha256_sidecar(archive_path: Path) -> str:
    digest = hashlib.sha256(archive_path.read_bytes()).hexdigest()
    archive_path.with_name(archive_path.name + ".sha256").write_text(
        f"{digest}  {archive_path.name}\n", encoding="utf-8"
    )
    return digest


def publish(runtime: str, version: str, output: Path) -> None:
    file_version = version.split("-", 1)[0] + ".0"
    subprocess.run(
        [
            "dotnet", "publish", str(PROJECT), "-c", "Release", "-r", runtime,
            "--self-contained", "true", "-o", str(output),
            f"-p:BaseOutputPath={ARTIFACTS / 'build'}/",
            f"-p:Version={version}", f"-p:FileVersion={file_version}",
        ],
        check=True,
    )


def package_linux(version: str, runtime_dir: Path, published: Path | None = None) -> Path:
    if published is None:
        published = ARTIFACTS / "publish-linux-x64"
        publish("linux-x64", version, published)
    stage = ARTIFACTS / "stage-linux-x64"
    if stage.exists():
        shutil.rmtree(stage)
    stage.mkdir(parents=True)
    for item in published.iterdir():
        if item.is_file() and item.suffix.lower() not in FORBIDDEN_EXTS:
            shutil.copy2(item, stage / item.name)
    launcher_bin = stage / "PinyonShiftLauncher"
    if launcher_bin.exists():
        launcher_bin.chmod(0o755)
    stage_common_files(stage, runtime_dir, "linux-x64", version)
    validate_stage(stage)

    release = ROOT / ".artifacts" / "PinyonShift-Launcher-linux-x86_64.tar.gz"
    release.parent.mkdir(parents=True, exist_ok=True)
    with tarfile.open(release, "w:gz") as archive:
        for path in sorted(p for p in stage.rglob("*") if p.is_file()):
            rel = path.relative_to(stage).as_posix()
            info = archive.gettarinfo(str(path), arcname=f"PinyonShift/{rel}")
            is_exec = rel in ("PinyonShiftLauncher", "bin/pinyon_shift", "bin/pinyon_shift_fh1_archive_extract")
            info.mode = 0o755 if is_exec else 0o644
            info.uid = info.gid = 0
            info.uname = info.gname = ""
            info.mtime = 1784764800
            with path.open("rb") as stream:
                archive.addfile(info, stream)
    write_sha256_sidecar(release)
    return release


def make_icns(path: Path) -> None:
    icon = ROOT / "config" / "steam" / "icon.png"
    iconset = path.with_suffix(".iconset")
    iconset.mkdir(exist_ok=True)
    for size in (16, 32, 128, 256):
        for scale in (1, 2):
            name = f"icon_{size}x{size}{'@2x' if scale == 2 else ''}.png"
            subprocess.run(
                ["sips", "-z", str(size * scale), str(size * scale), str(icon), "--out", str(iconset / name)],
                check=True, capture_output=True,
            )
    subprocess.run(["iconutil", "-c", "icns", str(iconset), "-o", str(path)], check=True)
    shutil.rmtree(iconset)


def package_mac(version: str, runtime_dir: Path, published: Path | None = None, runtime: str = "osx-arm64") -> Path:
    if sys.platform != "darwin":
        raise SystemExit("package the macOS launcher on a Mac: the app must be signed there")
    suffix, architecture, minimum = MAC_RUNTIMES[runtime]
    if published is None:
        published = ARTIFACTS / f"publish-{runtime}"
        publish(runtime, version, published)
    stage = ARTIFACTS / f"stage-{runtime}"
    if stage.exists():
        shutil.rmtree(stage)
    bundle = stage / "Pinyon Shift.app"
    (bundle / "Contents" / "MacOS").mkdir(parents=True)
    (bundle / "Contents" / "Resources").mkdir()
    for item in published.iterdir():
        if item.is_file() and item.suffix.lower() not in FORBIDDEN_EXTS:
            shutil.copy2(item, bundle / "Contents" / "MacOS" / item.name)
    (bundle / "Contents/MacOS/PinyonShiftLauncher").chmod(0o755)
    stage_common_files(bundle / "Contents" / "Resources", runtime_dir, runtime, version)
    # Keep recomplauncher.json and portable.txt at archive root for Easy Setup tools.
    shutil.copy2(ROOT / "config" / "recomplauncher.json", stage / "recomplauncher.json")
    (stage / "portable.txt").write_text("", encoding="utf-8")
    (bundle / "Contents" / "Info.plist").write_text(
        INFO_PLIST.format(version=version.split("-", 1)[0], architecture=architecture, minimum=minimum),
        encoding="utf-8",
    )
    make_icns(bundle / "Contents" / "Resources" / "PinyonShift.icns")
    validate_stage(stage)
    subprocess.run(["codesign", "--force", "--deep", "--sign", "-", str(bundle)], check=True)
    release = ROOT / ".artifacts" / f"PinyonShift-Launcher-{suffix}.zip"
    if release.exists():
        release.unlink()
    subprocess.run(["ditto", "-c", "-k", "--keepParent", str(bundle), str(release)], check=True)
    write_sha256_sidecar(release)
    return release


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--platform", choices=("linux-x64", *MAC_RUNTIMES), required=True)
    parser.add_argument("--runtime-dir", type=Path, required=True,
                        help="directory containing compiled pinyon_shift runtime binaries and shared libs")
    parser.add_argument("--published", type=Path,
                        help="an existing dotnet publish folder for the platform")
    args = parser.parse_args()
    version = json.loads((ROOT / "config" / "release.json").read_text(encoding="utf-8"))["version"]
    runtime_dir = args.runtime_dir.resolve()
    if not runtime_dir.is_dir():
        raise SystemExit(f"runtime directory not found: {runtime_dir}")
    release = (
        package_linux(version, runtime_dir, args.published)
        if args.platform == "linux-x64"
        else package_mac(version, runtime_dir, args.published, args.platform)
    )
    print(release)
    return 0


if __name__ == "__main__":
    sys.exit(main())
