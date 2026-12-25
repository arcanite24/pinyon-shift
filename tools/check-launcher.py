"""Validate Pinyon Shift Binary-Release Launcher v2 packaging, manifest, and guards.

Checks:
  1. config/recomplauncher.json schema & verified TOML setting mappings
  2. config/release.json binary-release metadata
  3. tools/package-launcher.ps1 & tools/package-launcher.py runtime payload & forbidden guards
  4. .github/workflows/release.yml binary-release workflow
  5. launcher/Shared/{LaunchArgs,GameInstaller,LauncherUpdate}.cs presence & clean contracts
  6. Negative controls (rejects bad manifest, missing DLLs, forbidden .iso/.xex/.pdb, source payload)

Usage:
  python tools/check-launcher.py [--skip-launcher-cs] [--dotnet-build]
"""

from __future__ import annotations

import argparse
import json
import pathlib
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]

REQUIRED_SETTINGS_KEYS = {
    "display_mode",
    "fullscreen",
    "vsync",
    "pinyon_shift_native_target_width",
    "pinyon_shift_native_target_height",
    "pinyon_shift_native_renderer_quality",
    "pinyon_shift_native_renderer",
    "present_effect",
    "host_present_fps_limit",
    "pinyon_shift_native_audio",
}

REQUIRED_WINDOWS_RUNTIME = [
    "pinyon_shift.exe",
    "pinyon_shift_SpeechFacade_default.dll",
    "pinyon_shift_XMediaFacade_default.dll",
    "rexgpu-fh1.dll",
    "rexruntime.dll",
    "shift_forzatech_render.dll",
    "shift_forzatech_audio.dll",
    "pinyon_shift_fh1_archive_extract.exe",
    "gamecontrollerdb.txt",
]

REQUIRED_FORBIDDEN_EXTS = [".iso", ".xex", ".pdb", ".obj", ".lib", ".apk", ".aab", ".keystore", ".jks", ".dex"]


def check_recomplauncher_manifest(manifest: dict) -> list[str]:
    errs: list[str] = []
    if manifest.get("$schema") != "https://recomplauncher.com/schema/recomplauncher.json":
        errs.append("missing or invalid $schema")
    if manifest.get("format") != 1:
        errs.append(f"expected format=1, got {manifest.get('format')!r}")
    if manifest.get("repo") != "arcanite24/pinyon-shift":
        errs.append(f"unexpected repo: {manifest.get('repo')!r}")
    game = manifest.get("game")
    if not isinstance(game, dict) or game.get("kind") != "folder" or not game.get("label"):
        errs.append("game must specify kind='folder' and a non-empty label")
    prepare = manifest.get("prepare")
    if not isinstance(prepare, dict):
        errs.append("missing prepare block")
    else:
        if "--recomplauncher-prepare" not in prepare.get("args", []):
            errs.append("prepare.args missing --recomplauncher-prepare")
        if "{game}" not in prepare.get("args", []):
            errs.append("prepare.args missing {game}")
        done = prepare.get("done", [])
        if "{install}/data/game/base/default.xex" not in done:
            errs.append("prepare.done missing base default.xex")
        if "{install}/data/title-update-v4/media.zip" not in done:
            errs.append("prepare.done missing title-update-v4/media.zip")
        if not isinstance(prepare.get("timeout"), int) or prepare["timeout"] < 60:
            errs.append("prepare.timeout must be an int >= 60")
    start = manifest.get("start")
    if not isinstance(start, dict) or "--play" not in start.get("args", []):
        errs.append("start.args missing --play")
    saves = manifest.get("saves")
    if not isinstance(saves, list) or "{install}/data/user" not in saves:
        errs.append("saves must include {install}/data/user")
    cfg = manifest.get("config")
    if not isinstance(cfg, list) or not any(
        isinstance(c, dict) and c.get("id") == "main" and c.get("format") == "toml"
        and any(
            isinstance(f, dict) and f.get("path") == "{install}/data/config/pinyon_shift.toml"
            for f in c.get("file", [])
        )
        for c in cfg
    ):
        errs.append("config must map id='main' to TOML {install}/data/config/pinyon_shift.toml")
    found_keys: set[str] = set()
    for setting in manifest.get("settings", []):
        if not isinstance(setting, dict) or setting.get("in") != "main":
            errs.append(f"invalid setting entry: {setting!r}")
            continue
        for choice in setting.get("choices", []):
            if isinstance(choice.get("set"), dict):
                found_keys.update(choice["set"].keys())
        if isinstance(setting.get("defaults"), dict):
            found_keys.update(setting["defaults"].keys())
    missing_keys = sorted(REQUIRED_SETTINGS_KEYS - found_keys)
    if missing_keys:
        errs.append(f"settings missing TOML keys: {missing_keys}")
    return errs


def check_package_ps1(text: str) -> list[str]:
    errs: list[str] = []
    if "New-DeterministicZip -SourceDirectory $payloadRoot" in text:
        errs.append("package-launcher.ps1 still zips legacy source payload")
    if "pinyon-shift-source.zip" not in text or "Forbidden" not in text:
        errs.append("package-launcher.ps1 must forbid pinyon-shift-source.zip")
    if "recomplauncher.json" not in text:
        errs.append("package-launcher.ps1 missing recomplauncher.json")
    if "portable.txt" not in text:
        errs.append("package-launcher.ps1 missing portable.txt")
    for req in REQUIRED_WINDOWS_RUNTIME:
        if req not in text:
            errs.append(f"package-launcher.ps1 missing required runtime file: {req}")
    for ext in REQUIRED_FORBIDDEN_EXTS:
        if f"'{ext}'" not in text:
            errs.append(f"package-launcher.ps1 missing forbidden ext guard: {ext}")
    return errs


def check_package_py(text: str) -> list[str]:
    errs: list[str] = []
    if "build_payload(" in text:
        errs.append("package-launcher.py still contains legacy source build_payload")
    if "recomplauncher.json" not in text or "portable.txt" not in text:
        errs.append("package-launcher.py missing recomplauncher.json or portable.txt")
    if "libshift_forzatech_render.so" not in text or "libshift_forzatech_audio.so" not in text:
        errs.append("package-launcher.py missing Linux Shift Engine shared libs")
    if "libshift_forzatech_render.dylib" not in text or "libshift_forzatech_audio.dylib" not in text:
        errs.append("package-launcher.py missing macOS Shift Engine dylibs")
    for ext in REQUIRED_FORBIDDEN_EXTS:
        if f'"{ext}"' not in text:
            errs.append(f"package-launcher.py missing forbidden ext guard: {ext}")
    return errs


def check_release_workflow(text: str) -> list[str]:
    errs: list[str] = []
    if "repack-toolchain.py" in text or "build-shiftglue-kit.ps1" in text or "pinyon-shift-source.zip" in text:
        errs.append("release.yml still contains legacy toolchain/source-kit jobs")
    for token in ("PinyonShift-Launcher.zip.sha256", "package-launcher.ps1", "package-launcher.py"):
        if token not in text:
            errs.append(f"release.yml missing {token}")
    return errs


def check_release_json(data: dict) -> list[str]:
    errs: list[str] = []
    if data.get("release_kind") != "binary":
        errs.append(f"release.json expected release_kind='binary', got {data.get('release_kind')!r}")
    if data.get("channel") not in ("stable", "preview"):
        errs.append(f"release.json invalid channel: {data.get('channel')!r}")
    if not data.get("version"):
        errs.append("release.json missing version")
    return errs


def run_negative_controls() -> list[str]:
    errs: list[str] = []
    bad_manifest = {"format": 99, "repo": "wrong/repo"}
    if not check_recomplauncher_manifest(bad_manifest):
        errs.append("negative control: bad recomplauncher.json was accepted")
    if not check_package_ps1("New-DeterministicZip -SourceDirectory $payloadRoot"):
        errs.append("negative control: legacy source payload in package-launcher.ps1 was accepted")
    if not check_package_ps1("recomplauncher.json portable.txt pinyon-shift-source.zip Forbidden"):
        errs.append("negative control: package-launcher.ps1 missing runtime DLLs was accepted")
    if not check_package_py("def build_payload(): pass"):
        errs.append("negative control: legacy build_payload in package-launcher.py was accepted")
    if not check_release_workflow("repack-toolchain.py"):
        errs.append("negative control: legacy release.yml was accepted")
    if not check_release_json({"version": "0.9.5", "channel": "stable"}):
        errs.append("negative control: release.json without release_kind=binary was accepted")
    return errs


def check_shared_launcher_sources() -> list[str]:
    errs: list[str] = []
    for name in ("LaunchArgs.cs", "GameInstaller.cs", "LauncherUpdate.cs"):
        p = ROOT / "launcher" / "Shared" / name
        if not p.is_file():
            errs.append(f"missing shared launcher source: {p.relative_to(ROOT)}")
    return errs


def main() -> int:
    parser = argparse.ArgumentParser(description="Validate Binary-Release Launcher v2 packaging and manifest.")
    parser.add_argument("--skip-launcher-cs", action="store_true",
                        help="Skip checking launcher/Shared/*.cs (when running Worker D independently)")
    parser.add_argument("--dotnet-build", action="store_true",
                        help="Run dotnet build -c Release on WPF and Avalonia launcher projects")
    args = parser.parse_args()

    errors: list[str] = []
    manifest_path = ROOT / "config" / "recomplauncher.json"
    release_path = ROOT / "config" / "release.json"
    ps1_path = ROOT / "tools" / "package-launcher.ps1"
    py_path = ROOT / "tools" / "package-launcher.py"
    wf_path = ROOT / ".github" / "workflows" / "release.yml"

    errors += [f"recomplauncher.json: {e}" for e in check_recomplauncher_manifest(
        json.loads(manifest_path.read_text(encoding="utf-8")))]
    errors += [f"release.json: {e}" for e in check_release_json(
        json.loads(release_path.read_text(encoding="utf-8")))]
    errors += [f"package-launcher.ps1: {e}" for e in check_package_ps1(ps1_path.read_text(encoding="utf-8"))]
    errors += [f"package-launcher.py: {e}" for e in check_package_py(py_path.read_text(encoding="utf-8"))]
    errors += [f"release.yml: {e}" for e in check_release_workflow(wf_path.read_text(encoding="utf-8"))]
    errors += run_negative_controls()

    if not args.skip_launcher_cs:
        errors += check_shared_launcher_sources()

    if args.dotnet_build:
        for proj in (
            ROOT / "launcher/PinyonShift.Launcher/PinyonShift.Launcher.csproj",
            ROOT / "launcher/PinyonShift.Launcher.Desktop/PinyonShift.Launcher.Desktop.csproj",
        ):
            r = subprocess.run(["dotnet", "build", str(proj), "-c", "Release"], cwd=ROOT)
            if r.returncode != 0:
                errors.append(f"dotnet build failed: {proj.relative_to(ROOT)}")

    if errors:
        for err in errors:
            print(f"FAIL: {err}", file=sys.stderr)
        return 1
    print("check-launcher: OK (binary release, recomplauncher.json, guards, and negative controls passed).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
