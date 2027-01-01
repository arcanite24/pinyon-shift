#!/usr/bin/env python3
"""Pinyon Shift for Android, driven from the player's PC (AP-6.1).

The package holds the game translated from the player's own disc, so, like
pinyon_shift.exe, it is built on their PC and installed on their own device;
the device never compiles and nothing is uploaded anywhere. The extracted
game files travel from the PC to the device over adb.

  pinyon.py android doctor [--install [--accept-licenses]]
                                         check (or install) the SDK, NDK, JDK
  pinyon.py android build                cross-compile and package the APK
  pinyon.py android package              package already built libraries
  pinyon.py android install              adb install -r the package
  pinyon.py android push-data            copy the extracted game to the device
  pinyon.py android run [--null-gpu] [--route FILE [--seed DIR] --wait] [-- args]
  pinyon.py android pull-logs            copy the state's logs and crashes back
  pinyon.py android stop                 stop the game on the device

Every command takes --serial for adb when more than one device is connected.
Pinned versions live in config/android-toolchain.json.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import platform
import re
import shutil
import subprocess
import sys
import time
import zipfile
from datetime import datetime, timezone
from pathlib import Path

import apk_sign

ROOT = Path(__file__).resolve().parents[1]
WINDOWS = os.name == "nt"
CONFIG = json.loads((ROOT / "config" / "android-toolchain.json").read_text(encoding="utf-8"))
PACKAGE = CONFIG["package"]
ACTIVITY = CONFIG["activity"]
WORK = ROOT / ".local" / "android"
# Where tools/build-android.ps1 unpacks the pinned command-line tools and JDK
# when the PC has no Android SDK or JDK of its own.
LOCAL_SDK = ROOT / CONFIG["bootstrap"]["android_sdk_path"]
LOCAL_JDK = ROOT / CONFIG["bootstrap"]["jdk"]["install_path"]
DEVICE_FILES = f"/sdcard/Android/data/{PACKAGE}/files"
AOT_PIPELINES = "4D5309C9.fbo.aot.xpso"
# The libraries the package carries besides the C++ runtime, in load order.
NATIVE_LIBRARIES = (
    "librexruntime.so",
    "librexgpu-fh1.so",
    "libpinyon_shift_SpeechFacade_default.so",
    "libpinyon_shift_XMediaFacade_default.so",
    "libmain.so",
)
# libadrenotools' hooks, which the app does not load: the custom GPU driver
# loader (Mesa Turnip) finds them in the native library folder.
ADRENOTOOLS_HOOKS = (
    "libhook_impl.so",
    "libmain_hook.so",
    "libfile_redirect_hook.so",
    "libgsl_alloc_hook.so",
)
# AMD's FidelityFX library for FSR 2 and 3, built from source by ShiftGlue's
# thirdparty/fidelityfx-vk (UP-2.1); the game loads it by name when present.
FIDELITYFX_LIBRARY = "libamd_fidelityfx_vk.so"
# Shift Engine native ForzaTech renderer & audio libraries, loaded via dlopen
# from the APK's native library folder when packaged.
FORZATECH_LIBRARIES = (
    "libshift_forzatech_render.so",
    "libshift_forzatech_audio.so",
)
# TP-5 (docs/TIME_TO_PLAY_BACKLOG.md): the release's prebuilt APK shell, a
# ShiftGlue kit for Android plus the app's Java code and resources. With it
# the PC compiles only libmain.so and the facades, and needs neither the JDK
# nor the SDK's build tools and platform.
SHELL = WORK / "shell"
# As the SDK compiles inside the game's Android build (android-base preset,
# cmake/PinyonShiftRexGlue.cmake).
SHELL_FLAGS = "-march=armv8.2-a -DREXGLUE_ENABLE_PERF_COUNTERS -DREX_PHYSICAL_HEAP_4K_PAGES=1"
SHELL_LDFLAGS = "-Wl,-z,max-page-size=16384 -Wl,-Bsymbolic-functions"
# The runtime libraries the shell carries; libmain.so and the facades are
# built on the PC.
SHELL_LIBRARIES = ("librexruntime.so", "librexgpu-fh1.so")


class AndroidError(RuntimeError):
    pass


def _exe(name: str) -> str:
    return name + (".exe" if WINDOWS else "")


def _script(name: str) -> str:
    return name + (".bat" if WINDOWS else "")


def sdk_root() -> Path:
    candidates = [os.environ.get("ANDROID_HOME"), os.environ.get("ANDROID_SDK_ROOT")]
    if WINDOWS and os.environ.get("LOCALAPPDATA"):
        candidates.append(str(Path(os.environ["LOCALAPPDATA"]) / "Android" / "Sdk"))
    home = Path.home()
    candidates += [str(home / "Library" / "Android" / "sdk"), str(home / "Android" / "Sdk"),
                   str(LOCAL_SDK)]
    for candidate in candidates:
        if candidate and (Path(candidate) / "platform-tools").is_dir():
            return Path(candidate)
    # An SDK with only the command-line tools yet, which doctor --install
    # completes.
    for candidate in candidates:
        if candidate and (Path(candidate) / "cmdline-tools" / "latest" / "bin").is_dir():
            return Path(candidate)
    # None yet: doctor --install puts the NDK and platform-tools here (TP-5),
    # or build-android.ps1 the command-line tools.
    return LOCAL_SDK


def jdk_major(javac: Path | str) -> int | None:
    """The major version a javac reports ("javac 17.0.2", or "javac 1.8.0_411"
    for Java 8), or None when it cannot be run."""
    try:
        completed = subprocess.run([str(javac), "-version"], capture_output=True, text=True,
                                   timeout=60)
    except (OSError, subprocess.SubprocessError):
        return None
    match = re.search(r"javac\s+(?:1\.)?(\d+)", completed.stdout + completed.stderr)
    return int(match.group(1)) if match else None


def _usable_jdk(home: Path) -> bool:
    """A JDK folder with javac and keytool of at least the pinned major
    version. sdkmanager refuses Java older than 17 (#811), and the Oracle
    "javapath" shim on PATH has javac but no keytool (#868)."""
    return ((home / "bin" / _exe("javac")).is_file() and (home / "bin" / _exe("keytool")).is_file()
            and (jdk_major(home / "bin" / _exe("javac")) or 0) >= CONFIG["jdk_major"])


def java_home() -> Path | None:
    """JAVA_HOME when it is a usable JDK, else the JDK tools/build-android.ps1
    unpacked. A JAVA_HOME that points at an old or partial JDK is skipped
    rather than used to fail later."""
    if os.environ.get("JAVA_HOME") and _usable_jdk(Path(os.environ["JAVA_HOME"])):
        return Path(os.environ["JAVA_HOME"])
    if _usable_jdk(LOCAL_JDK):
        return LOCAL_JDK
    return None


def rexsdk_dir() -> Path:
    """The ShiftGlue SDK the game builds against: the submodule in a
    checkout, the pinned clone in .local/rexglue in a launcher install
    (tools/prepare-rexglue.ps1), or PINYON_REXSDK_DIR."""
    if os.environ.get("PINYON_REXSDK_DIR"):
        return Path(os.environ["PINYON_REXSDK_DIR"])
    submodule = ROOT / "thirdparty" / "shiftglue-sdk"
    if (submodule / "CMakeLists.txt").is_file():
        return submodule
    return ROOT / ".local" / "rexglue"


def _pinned_tool(name: str) -> Path | None:
    """CMake or Ninja from the PC build's pinned toolchain
    (config/release-toolchain.json, provisioned with the PC build; the
    "posix" entries on Linux and macOS, which keep them off PATH)."""
    try:
        config = json.loads((ROOT / "config" / "release-toolchain.json").read_text(encoding="utf-8"))
        if WINDOWS:
            entry = config[name]
        else:
            host = "linux-x86_64"
            if platform.system() == "Darwin":
                host = "macos-x86_64" if platform.machine().lower() in ("x86_64", "amd64") else "macos-arm64"
            entry = config["posix"][host][name]
    except (OSError, KeyError, json.JSONDecodeError):
        return None
    path = ROOT / entry["install_path"] / entry["executable"]
    return path if path.is_file() else None


class Tools:
    def __init__(self) -> None:
        self.sdk = sdk_root()
        pins = CONFIG["android_sdk"]
        self.ndk = self.sdk / "ndk" / pins["ndk"]
        self.build_tools = self.sdk / "build-tools" / pins["build_tools"]
        self.android_jar = self.sdk / "platforms" / pins["platform"] / "android.jar"
        self.adb = self.sdk / "platform-tools" / _exe("adb")
        self.aapt2 = self.build_tools / _exe("aapt2")
        self.d8 = self.build_tools / _script("d8")
        # The pinned command-line tools when build-android.ps1 unpacked them:
        # newer ones replace sdkmanager with a shim that split "ndk;<version>"
        # into two unknown packages (#567).
        pinned = LOCAL_SDK / "cmdline-tools" / "latest" / "bin" / _script("sdkmanager")
        self.sdkmanager = pinned if pinned.is_file() else \
            self.sdk / "cmdline-tools" / "latest" / "bin" / _script("sdkmanager")
        self.java_home = java_home()
        java_bin = self.java_home / "bin" if self.java_home else None
        self.javac = self._find(java_bin, "javac")
        self.keytool = self._find(java_bin, "keytool")
        if not java_bin and self.javac and (jdk_major(self.javac) or 0) < CONFIG["jdk_major"]:
            # Only an old JDK on PATH (Java 8 from the Oracle installer, say).
            self.javac = self.keytool = None
        host = "windows-x86_64" if WINDOWS else f"{platform.system().lower()}-x86_64"
        self.llvm_bin = self.ndk / "toolchains" / "llvm" / "prebuilt" / host / "bin"
        self.strip = self.llvm_bin / _exe("llvm-strip")
        self.libcxx = (self.ndk / "toolchains" / "llvm" / "prebuilt" / host / "sysroot" / "usr"
                       / "lib" / "aarch64-linux-android" / "libc++_shared.so")
        local_cmake = _pinned_tool("cmake")
        self.cmake = local_cmake or (Path(shutil.which("cmake")) if shutil.which("cmake") else None)
        self.ninja = _pinned_tool("ninja") or self._ninja()

    @staticmethod
    def _find(directory: Path | None, name: str) -> Path | None:
        if directory and (directory / _exe(name)).is_file():
            return directory / _exe(name)
        found = shutil.which(name)
        return Path(found) if found else None

    @staticmethod
    def _ninja() -> Path | None:
        found = shutil.which("ninja")
        if found:
            return Path(found)
        if WINDOWS:
            vswhere = (Path(os.environ.get("ProgramFiles(x86)", "")) / "Microsoft Visual Studio"
                       / "Installer" / "vswhere.exe")
            if vswhere.is_file():
                vs = subprocess.run([str(vswhere), "-products", "*", "-latest", "-property",
                                     "installationPath"], capture_output=True, text=True)
                ninja = (Path(vs.stdout.strip()) / "Common7" / "IDE" / "CommonExtensions"
                         / "Microsoft" / "CMake" / "Ninja" / "ninja.exe")
                if ninja.is_file():
                    return ninja
        return None

    def missing(self, shell: bool = False) -> list[str]:
        """What a build still needs; with the prebuilt shell only the NDK,
        CMake and Ninja (TP-5)."""
        required = {
            "NDK " + CONFIG["android_sdk"]["ndk"]: self.ndk / "build" / "cmake"
            / "android.toolchain.cmake",
            "CMake": self.cmake,
            "Ninja": self.ninja,
        }
        if not shell:
            required.update({
                "build-tools " + CONFIG["android_sdk"]["build_tools"]: self.aapt2,
                CONFIG["android_sdk"]["platform"]: self.android_jar,
                "platform-tools (adb)": self.adb,
                "JDK " + str(CONFIG["jdk_major"]) + " or newer (javac)": self.javac,
            })
        return [name for name, path in required.items() if not path or not Path(path).exists()]


def run(command: list, **kwargs) -> subprocess.CompletedProcess:
    completed = subprocess.run([str(part) for part in command], **kwargs)
    if completed.returncode:
        raise AndroidError(f"{Path(str(command[0])).name} failed ({completed.returncode})")
    return completed


def pinned_git() -> Path | None:
    """The MinGit the PC build provisions (config/release-toolchain.json)."""
    try:
        entry = json.loads((ROOT / "config" / "release-toolchain.json").read_text(
            encoding="utf-8"))["git"]
    except (OSError, KeyError, json.JSONDecodeError):
        return None
    path = ROOT / entry["install_path"] / entry["executable"]
    return path if path.is_file() else None


def with_git(environment: dict) -> dict:
    """The environment with a Git on PATH. CMake's FetchContent clones the
    FidelityFX SDK with git and stops with "could not find git" on a player's
    PC that has none (#810); the launcher's pinned MinGit serves."""
    if shutil.which("git", path=environment.get("PATH")):
        return environment
    git = pinned_git()
    if not git:
        return environment
    return dict(environment, PATH=str(git.parent) + os.pathsep + environment.get("PATH", ""))


TRANSIENT_ATTEMPTS = 3


def sdkmanager_install(tools: Tools, args: argparse.Namespace, environment: dict,
                       sleep=time.sleep) -> None:
    """Install the pinned SDK packages. The packages come from dl.google.com,
    and players on some networks lose the connection part way (changing
    network or using a VPN fixed it, #811 #868), so a failed attempt is
    retried after a pause; the packages already installed are kept. A failure
    that waiting cannot fix (Java too old, a license not accepted) stops at
    once."""
    packages = CONFIG["android_sdk"]["packages"]
    command = [str(tools.sdkmanager), f"--sdk_root={tools.sdk}", "--install", *packages]
    # The player accepted the Android SDK license (the launcher shows it
    # before the build); otherwise sdkmanager asks here.
    answers = "y\n" * 16 if args.accept_licenses else None
    for attempt in range(1, TRANSIENT_ATTEMPTS + 1):
        process = subprocess.Popen(command, stdin=subprocess.PIPE if answers else None,
                                   stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                   text=True, errors="replace", env=environment)
        if answers:
            try:
                process.stdin.write(answers)
                process.stdin.close()
            except OSError:
                pass
        output = []
        for line in process.stdout:
            print(line, end="", flush=True)
            output.append(line)
        code = process.wait()
        if code == 0:
            return
        text = "".join(output)
        if "Java version" in text and "required" in text:
            raise AndroidError("sdkmanager needs Java 17 or newer, and found an older one on PATH "
                               "(JAVA_HOME is " + str(environment.get("JAVA_HOME", "not set")) + ")")
        if "licenses have not been accepted" in text.lower() or "accept the license" in text.lower():
            raise AndroidError("the Android SDK license was not accepted: run "
                               "pinyon.py android doctor --install --accept-licenses")
        if attempt == TRANSIENT_ATTEMPTS:
            raise AndroidError(
                f"sdkmanager failed ({code}) installing {', '.join(packages)} after "
                f"{attempt} attempts. It downloads from dl.google.com; if the lines above show a "
                "connection, timeout, certificate or host error, try another network or a VPN, "
                "and check that an antivirus, proxy or firewall is not blocking Java")
        delay = 10 * attempt
        print(f"sdkmanager failed ({code}); retrying in {delay} seconds "
              f"(attempt {attempt + 1} of {TRANSIENT_ATTEMPTS}).", flush=True)
        sleep(delay)


def adb(tools: Tools, args: argparse.Namespace, *command: str, **kwargs):
    prefix = [tools.adb] + (["-s", args.serial] if args.serial else [])
    return run(prefix + list(command), **kwargs)


def share_with_app(tools: Tools, args: argparse.Namespace, *remote: str) -> None:
    """What adb pushes into the app's folder belongs to the shell user, and
    the app cannot even list it on the Android 15 emulator (16 lets it).
    The shell may open its own files to everyone: the app's folder itself is
    closed to other apps, so this reaches the app alone."""
    for path in remote:
        adb(tools, args, "shell", f"find '{path}' -user shell -exec chmod a+rwX {{}} +")


def preset(args: argparse.Namespace) -> str:
    """The CMake preset: TU4 (v4) is unified into android-arm64-<config>."""
    return f"android-arm64-{args.configuration.lower()}"


def shift_engine_dir() -> Path | None:
    """Locate the sibling shift-engine checkout providing Native ForzaTech."""
    env = os.environ.get("PINYON_SHIFT_FORZATECH_RENDER_SOURCE_DIR")
    candidates = [Path(env)] if env else []
    candidates.append(ROOT.parent / "shift-engine")
    for candidate in candidates:
        if (candidate / "libs" / "forzatech_render" / "include" / "shift"
                / "forzatech_render_api.h").is_file():
            return candidate.resolve()
    return None


def build_directory(args: argparse.Namespace) -> Path:
    return ROOT / "out" / "build" / preset(args)


def release_version() -> tuple[str, int]:
    release = json.loads((ROOT / "config" / "release.json").read_text(encoding="utf-8"))
    name = str(release["version"])
    major, minor, patch = (int(part) for part in name.split("-")[0].split(".")[:3])
    return name, major * 10000 + minor * 100 + patch


# doctor's exit status when the missing packages can be installed without
# Java (the shell is ready and this host has direct downloads): the JDK and
# the command-line tools are then skipped (build-android.ps1).
NO_JAVA_NEEDED = 3


def direct_downloads() -> dict | None:
    """The pinned NDK and platform-tools archives for this host (TP-5), which
    sdkmanager would fetch from the same place."""
    host = "windows" if WINDOWS else ("linux" if platform.system() == "Linux" else None)
    direct = CONFIG.get("direct", {})
    if host and all(host in direct.get(name, {}) for name in ("ndk", "platform_tools")):
        return {name: direct[name][host] for name in ("ndk", "platform_tools")}
    return None


def install_direct(tools: Tools, args: argparse.Namespace) -> None:
    if not args.accept_licenses:
        raise AndroidError("the Android SDK license was not accepted: run "
                           "pinyon.py android doctor --install --accept-licenses")
    import pinyon_setup
    progress = pinyon_setup.Progress(False)
    downloads = direct_downloads()
    targets = {"ndk": tools.sdk / "ndk" / CONFIG["android_sdk"]["ndk"],
               "platform_tools": tools.sdk / "platform-tools"}
    for name, entry in downloads.items():
        have = (tools.ndk / "build" / "cmake" / "android.toolchain.cmake") if name == "ndk" \
            else tools.adb
        if have.is_file():
            continue
        print(f"Downloading {entry['url']} ({entry['bytes'] // 1_000_000} MB)", flush=True)
        archive = pinyon_setup.download(entry, progress, name)
        pinyon_setup.unpack(archive, targets[name])
        archive.unlink()


def doctor(args: argparse.Namespace) -> int:
    tools = Tools()
    # The shell holds no Android SDK files (the C++ runtime comes from the
    # NDK), so it is fetched before any license is accepted.
    shell = install_shell()
    missing = tools.missing(shell=shell is not None)
    if shell and direct_downloads() and missing and not args.install:
        print("missing: " + ", ".join(missing) + " (no Java needed)", file=sys.stderr)
        return NO_JAVA_NEEDED
    if missing and args.install:
        if shell and direct_downloads():
            install_direct(tools, args)
        else:
            if not tools.sdkmanager.is_file():
                raise AndroidError("the SDK's command-line tools are needed to install packages")
            environment = dict(os.environ)
            if tools.java_home:
                environment["JAVA_HOME"] = str(tools.java_home)
            sdkmanager_install(tools, args, environment)
        missing = Tools().missing(shell=shell is not None)
    for line in (f"sdk: {tools.sdk}", f"ndk: {tools.ndk}", f"shell: {shell}",
                 f"build-tools: {tools.build_tools}", f"javac: {tools.javac}",
                 f"cmake: {tools.cmake}", f"ninja: {tools.ninja}"):
        print(line)
    if missing:
        print("missing: " + ", ".join(missing), file=sys.stderr)
        return 1
    print("ready")
    return 0


def shell_ready() -> Path | None:
    """The unpacked shell when it was built from the pinned ShiftGlue and
    this release's version (its manifest carries the version)."""
    if os.environ.get("PINYON_SHIFT_SOURCE_SDK") == "1":
        return None
    try:
        kit = json.loads((SHELL / "kit.json").read_text(encoding="utf-8"))
        pinned = json.loads((ROOT / "config" / "release-toolchain.json").read_text(
            encoding="utf-8"))["rexglue"]["revision"]
    except (OSError, ValueError, KeyError):
        return None
    if kit.get("platform") != "android-arm64" or kit.get("shiftglue_revision") != pinned \
            or kit.get("ndk") != CONFIG["android_sdk"]["ndk"] \
            or kit.get("version") != list(release_version()):
        return None
    return SHELL


def install_shell() -> Path | None:
    """The release's shell (tools/apply-prebuilt-pins.py pins it), unpacked
    into .local/android/shell; None builds everything from source."""
    if shell_ready():
        return SHELL
    try:
        config = json.loads((ROOT / "config" / "release-toolchain.json").read_text(
            encoding="utf-8"))
        entry = config.get("android_shell", {}).get("android-arm64")
        if not entry or entry.get("revision") != config["rexglue"]["revision"]:
            return None
        import pinyon_setup
        archive = pinyon_setup.download(entry, pinyon_setup.Progress(False), "the Android shell")
        pinyon_setup.unpack(archive, SHELL)
        archive.unlink()
    except Exception as error:  # noqa: BLE001 - any failure falls back to source
        print(f"warning: the prebuilt Android shell could not be installed ({error}); "
              "building everything from source")
        return None
    return shell_ready()


def host_generator() -> Path | None:
    """The generator the PC build uses: the host kit's or the source tree's."""
    suffix = ".exe" if WINDOWS else ""
    kit = ROOT / ".local" / "shiftglue-kit" / "bin" / f"rexglue{suffix}"
    if kit.is_file():
        return kit
    host = "win" if WINDOWS else ("mac" if platform.system() == "Darwin" else "linux")
    arch = "amd64" if platform.machine().lower() in ("amd64", "x86_64") else "arm64"
    source = rexsdk_dir() / "out" / f"{host}-{arch}" / "Release" / f"rexglue{suffix}"
    return source if source.is_file() else None


def _cached(directory: Path, name: str) -> str | None:
    try:
        for line in (directory / "CMakeCache.txt").read_text(encoding="utf-8").splitlines():
            if line.startswith(name + ":"):
                return line.split("=", 1)[1]
    except OSError:
        pass
    return None


def build(args: argparse.Namespace) -> int:
    tools = Tools()
    shell = None if getattr(args, "debuggable", False) else install_shell()
    missing = tools.missing(shell=shell is not None)
    if missing:
        raise AndroidError("missing " + ", ".join(missing) + " (pinyon.py android doctor --install)")
    generated_candidates = ([ROOT / ".local" / "generated-v4", ROOT / ".local" / "generated"]
                            if args.title_update_v4 else [ROOT / ".local" / "generated"])
    if not any((cand / "default" / "sources.cmake").is_file() for cand in generated_candidates):
        raise AndroidError("the generated game code is missing; build the game on this PC "
                           "first (the launcher, tools/build-preview.ps1 or, for v4, "
                           "tools/build-v4.ps1)")
    directory = build_directory(args)
    environment = with_git(dict(os.environ, ANDROID_NDK_HOME=str(tools.ndk)))
    host_objects = ""
    if shell:
        # TP-3 host split: the release's prebuilt host objects for Android.
        import pinyon_setup
        host_objects = pinyon_setup.install_host_objects(
            pinyon_setup.Progress(False), "android-arm64",
            "v4" if args.title_update_v4 else "base")
        sdk = ["-DREXSDK_DIR=", f"-DPINYON_SHIFT_SHIFTGLUE_KIT={shell.as_posix()}",
               f"-DPINYON_SHIFT_HOST_OBJECTS={Path(host_objects).as_posix() if host_objects else ''}"]
        generator = host_generator()
        if generator:
            sdk.append(f"-DPINYON_SHIFT_REXGLUE_CODEGEN={generator.as_posix()}")
    else:
        sdk = [f"-DREXSDK_DIR={rexsdk_dir().as_posix()}", "-DPINYON_SHIFT_SHIFTGLUE_KIT=",
               "-DPINYON_SHIFT_HOST_OBJECTS="]
    # A folder configured against the other SDK or other host objects is
    # configured again.
    if not configured(directory) or (_cached(directory, "PINYON_SHIFT_SHIFTGLUE_KIT") or "") \
            != (shell.as_posix() if shell else "") or \
            (_cached(directory, "PINYON_SHIFT_HOST_OBJECTS") or "") != \
            (Path(host_objects).as_posix() if host_objects else ""):
        run([tools.cmake, "--preset", preset(args), *sdk,
             f"-DCMAKE_MAKE_PROGRAM={tools.ninja}", f"-DPYTHON_EXECUTABLE={sys.executable}",
             f"-DPython3_EXECUTABLE={sys.executable}"], cwd=ROOT, env=environment)
    command = [tools.cmake, "--build", directory, "--target", "pinyon_shift"]
    if not shell:
        # libadrenotools' hooks, which nothing links (they are loaded from
        # the native library folder for a custom GPU driver); the shell
        # carries them.
        command += [Path(name).stem.removeprefix("lib") for name in ADRENOTOOLS_HOOKS]
    if args.jobs:
        command += ["-j", str(args.jobs)]
    run(command, cwd=ROOT, env=environment)
    if not shell:
        build_fidelityfx(tools, args, environment)
    build_forzatech(tools, args, environment)
    return package(args, tools)


def build_shell(args: argparse.Namespace) -> int:
    """TP-5: the prebuilt APK shell the release workflow attaches: ShiftGlue
    built for Android and installed as a kit (with libadrenotools' hooks and
    FidelityFX), and the app's linked manifest and resources and classes.dex.
    Needs the full toolchain, as a source build does. Nothing game-derived."""
    import pinyon_setup
    tools = Tools()
    missing = tools.missing()
    if missing:
        raise AndroidError("missing " + ", ".join(missing) + " (pinyon.py android doctor --install)")
    sdk = rexsdk_dir()
    revision = _git("rev-parse", "HEAD", cwd=sdk)
    pinned = json.loads((ROOT / "config" / "release-toolchain.json").read_text(
        encoding="utf-8"))["rexglue"]["revision"]
    if revision != pinned:
        raise AndroidError(f"ShiftGlue is at {revision}, but the config pins {pinned}")
    work = WORK / "shell-build"
    tree, prefix = work / "build", work / "shell"
    if prefix.exists():
        shutil.rmtree(prefix)
    environment = with_git(dict(os.environ, ANDROID_NDK_HOME=str(tools.ndk), LDFLAGS=SHELL_LDFLAGS))
    flags = f"{SHELL_FLAGS} -ffile-prefix-map={sdk.as_posix()}=shiftglue"
    toolchain = (tools.ndk / "build" / "cmake" / "android.toolchain.cmake").as_posix()
    android = [f"-DCMAKE_TOOLCHAIN_FILE={toolchain}", f"-DANDROID_ABI={CONFIG['abi']}",
               f"-DANDROID_PLATFORM=android-{CONFIG['min_sdk']}"]
    jobs = ["-j", str(args.jobs)] if args.jobs else []
    run([tools.cmake, "-S", sdk, "-B", tree, "-G", "Ninja", f"-DCMAKE_MAKE_PROGRAM={tools.ninja}",
         "-DCMAKE_BUILD_TYPE=Release", *android, "-DANDROID_STL=c++_shared",
         f"-DCMAKE_C_FLAGS={flags}", f"-DCMAKE_CXX_FLAGS={flags}", "-DREXGLUE_ARM64_MARCH=armv8.2-a",
         "-DREXGLUE_USE_VULKAN=ON", "-DREXGLUE_ENABLE_TRACY=OFF",
         "-DREXGLUE_INSTALL_REGISTER_PACKAGE=OFF", f"-DPYTHON_EXECUTABLE={sys.executable}",
         # Outputs stay in this tree, not the checkout's shared out/android-arm64.
         f"-DREXGLUE_OUTPUT_DIRECTORY={(tree / 'out').as_posix()}",
         f"-DCMAKE_INSTALL_PREFIX={prefix.as_posix()}"], cwd=ROOT, env=environment)
    run([tools.cmake, "--build", tree, "--target", "install", *jobs], cwd=ROOT, env=environment)
    hooks = [Path(name).stem.removeprefix("lib") for name in ADRENOTOOLS_HOOKS]
    run([tools.cmake, "--build", tree, "--target", *hooks, *jobs], cwd=ROOT, env=environment)
    for name in ADRENOTOOLS_HOOKS:
        found = [path for path in tree.glob(f"**/{name}") if "CMakeFiles" not in path.parts]
        if not found:
            raise AndroidError(f"{name} was not built in {tree}")
        shutil.copy2(found[0], prefix / "lib" / name)
    # The generator in the kit is an Android program; the PC uses its own
    # (host_generator), so it goes, with the exported targets' check for it.
    shutil.rmtree(prefix / "bin", ignore_errors=True)
    for targets in (prefix / "lib" / "cmake" / "rexglue").glob("rexglueTargets-*.cmake"):
        lines = targets.read_text(encoding="utf-8").splitlines(keepends=True)
        targets.write_text("".join(line for line in lines if not (
            line.startswith("list(APPEND _cmake_import_check")
            and "rex::rexglue " in line)), encoding="utf-8")
    # FidelityFX, as a source build makes it (build_fidelityfx).
    ffx = work / "fidelityfx-vk"
    run([tools.cmake, "-S", sdk / "thirdparty" / "fidelityfx-vk", "-B", ffx, "-G", "Ninja",
         f"-DCMAKE_MAKE_PROGRAM={tools.ninja}", "-DCMAKE_BUILD_TYPE=Release", *android,
         "-DANDROID_STL=c++_static"], cwd=ROOT, env=environment)
    run([tools.cmake, "--build", ffx, "--target", "amd_fidelityfx_vk", *jobs], cwd=ROOT,
        env=environment)
    upscalers = prefix / "share" / "rexglue" / "upscalers" / "fidelityfx"
    upscalers.mkdir(parents=True, exist_ok=True)
    shutil.copy2(ffx / "ffx-api" / FIDELITYFX_LIBRARY, upscalers / FIDELITYFX_LIBRARY)
    shutil.copy2(sdk / "thirdparty" / "fidelityfx-vk" / "LICENSE.txt", upscalers / "LICENSE.txt")
    for folder, pattern in pinyon_setup.KIT_SOURCES:
        for path in sorted((sdk / folder).glob(pattern)):
            if path.is_file():
                target = prefix / "share" / "rexglue" / "source" / path.relative_to(sdk)
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(path, target)
    # The app's code and resources for this release's version.
    staging = work / "java"
    if staging.exists():
        shutil.rmtree(staging)
    version_name, version_code = release_version()
    base, dex = _java_parts(tools, staging, version_name, version_code, debuggable=False)
    (prefix / "android").mkdir()
    shutil.copy2(base, prefix / "android" / "base.apk")
    shutil.copy2(dex, prefix / "android" / "classes.dex")
    kit = {"schema_version": 1, "platform": "android-arm64", "shiftglue_revision": revision,
           "configuration": "Release", "flags": SHELL_FLAGS, "ndk": CONFIG["android_sdk"]["ndk"],
           "min_sdk": CONFIG["min_sdk"], "version": [version_name, version_code]}
    (prefix / "kit.json").write_text(json.dumps(kit, indent=2) + "\n", encoding="utf-8")
    run([sys.executable, ROOT / "tools" / "repack-toolchain.py", "kit", "--kind", "apk-shell",
         "--source", prefix, "--output", args.output.resolve()], cwd=ROOT)
    return 0


def build_host_objects(args: argparse.Namespace) -> int:
    """TP-3 host split for Android: the base and v4 host objects a release
    attaches, compiled against the shell build_shell just installed, with
    the presets the player's build uses."""
    tools = Tools()
    shell = WORK / "shell-build" / "shell"
    if not (shell / "kit.json").is_file():
        raise AndroidError(f"no shell in {shell} (pinyon.py android shell first)")
    environment = with_git(dict(os.environ, ANDROID_NDK_HOME=str(tools.ndk)))
    for variant, name in (("v4", "android-arm64-release"),):
        command = [sys.executable, ROOT / "tools" / "build-host-objects.py", "--kit", shell,
                   "--platform", "android-arm64", "--preset", name, "--variant", variant,
                   "--output", args.output.resolve(), "--cmake", tools.cmake,
                   f"--define=CMAKE_MAKE_PROGRAM={tools.ninja}"]
        if args.jobs:
            command += ["--jobs", str(args.jobs)]
        run(command, cwd=ROOT, env=environment)
    return 0


def configured(directory: Path) -> bool:
    """Whether CMake finished configuring the build directory. A configure
    that failed or was stopped leaves CMakeCache.txt without build.ninja,
    and every later build then fails to load it (#763)."""
    return (directory / "CMakeCache.txt").is_file() and (directory / "build.ninja").is_file()


def build_fidelityfx(tools: Tools, args: argparse.Namespace, environment: dict) -> None:
    """The FidelityFX library, a separate CMake project (its SDK's own
    build would rebuild the shader permutations with a Windows tool)."""
    source = rexsdk_dir() / "thirdparty" / "fidelityfx-vk"
    if not (source / "CMakeLists.txt").is_file():
        return
    directory = build_directory(args) / "fidelityfx-vk"
    if not configured(directory):
        run([tools.cmake, "-S", source, "-B", directory, "-G", "Ninja",
             f"-DCMAKE_MAKE_PROGRAM={tools.ninja}", "-DCMAKE_BUILD_TYPE=Release",
             f"-DCMAKE_TOOLCHAIN_FILE={(tools.ndk / 'build' / 'cmake' / 'android.toolchain.cmake').as_posix()}",
             f"-DANDROID_ABI={CONFIG['abi']}", f"-DANDROID_PLATFORM=android-{CONFIG['min_sdk']}",
             "-DANDROID_STL=c++_static",
             "-DCMAKE_SHARED_LINKER_FLAGS=-Wl,-z,max-page-size=16384"], cwd=ROOT, env=environment)
    command = [tools.cmake, "--build", directory, "--target", "amd_fidelityfx_vk"]
    if args.jobs:
        command += ["-j", str(args.jobs)]
    run(command, cwd=ROOT, env=environment)


def build_forzatech(tools: Tools, args: argparse.Namespace, environment: dict) -> None:
    """Build Shift Engine's native ForzaTech render & audio .so libraries for Android ARM64."""
    engine = shift_engine_dir()
    if engine is None:
        return
    directory = engine / "out" / "android-arm64-forzatech"
    if not configured(directory):
        fc_args = []
        deps_root = engine / "build" / "_deps"
        if deps_root.is_dir():
            for entry in sorted(deps_root.glob("*-src")):
                if entry.is_dir():
                    dep_name = entry.name[:-4].upper()
                    fc_args.append(f"-DFETCHCONTENT_SOURCE_DIR_{dep_name}={entry.as_posix()}")
        run([tools.cmake, "-S", engine, "-B", directory, "-G", "Ninja",
             f"-DCMAKE_MAKE_PROGRAM={tools.ninja}", "-DCMAKE_BUILD_TYPE=Release",
             f"-DCMAKE_TOOLCHAIN_FILE={(tools.ndk / 'build' / 'cmake' / 'android.toolchain.cmake').as_posix()}",
             f"-DANDROID_ABI={CONFIG['abi']}", f"-DANDROID_PLATFORM=android-{CONFIG['min_sdk']}",
             "-DANDROID_STL=c++_shared", "-DSHIFT_ANDROID_ARM64_ARCH=armv8.2-a",
             "-DSHIFT_BUILD_CARVIEW=OFF", "-DSHIFT_BUILD_LAUNCHER=OFF",
             "-DSHIFT_BUILD_TOOLS=OFF", "-DSHIFT_BUILD_TESTS=OFF",
             "-DSHIFT_BUILD_FORZATECH_RENDER=ON", "-DSHIFT_BUILD_FORZATECH_AUDIO=ON",
             *fc_args], cwd=engine, env=environment)
    command = [tools.cmake, "--build", directory, "--target",
               "shift_forzatech_render", "shift_forzatech_audio"]
    if args.jobs:
        command += ["-j", str(args.jobs)]
    run(command, cwd=engine, env=environment)


def _git(*command: str, cwd: Path = ROOT) -> str:
    """Git's answer, or "unknown" (a launcher install is no Git checkout and
    may have only the pinned MinGit)."""
    git = shutil.which("git")
    if not git:
        toolchain = json.loads((ROOT / "config" / "release-toolchain.json").read_text(
            encoding="utf-8"))["git"]
        mingit = ROOT / toolchain["install_path"] / toolchain["executable"]
        if not mingit.is_file():
            return "unknown"
        git = str(mingit)
    try:
        completed = subprocess.run([git, *command], cwd=cwd, capture_output=True, text=True)
    except OSError:
        return "unknown"
    return completed.stdout.strip() if completed.returncode == 0 else "unknown"


def _source_commit() -> str:
    commit = _git("rev-parse", "HEAD")
    if commit != "unknown":
        return commit
    # A launcher payload records the commit it was packaged from.
    provenance = ROOT / "config" / "source-provenance.json"
    if provenance.is_file():
        return str(json.loads(provenance.read_text(encoding="utf-8")).get("commit", "unknown"))
    return "unknown"


def _dirty(status: str) -> str:
    return "unknown" if status == "unknown" else str(bool(status)).lower()


def _build_manifest(tools: Tools, version_name: str, libraries: list[Path]) -> dict:
    """The provenance the game logs at start and puts in crash reports
    (AP-6.4), as tools/build-preview.ps1 writes it beside the executable."""
    sdk = rexsdk_dir()
    main = next(path for path in libraries if path.name == "libmain.so")
    return {
        "schema_version": 3,
        "configuration": "Release",
        "platform": "android-arm64",
        "version": version_name,
        "cpu_baseline": "armv8.2-a",
        "ndk": CONFIG["android_sdk"]["ndk"],
        "min_sdk": CONFIG["min_sdk"],
        "created_utc": datetime.now(timezone.utc).isoformat(),
        "executable": "libmain.so",
        "executable_sha256": hashlib.sha256(main.read_bytes()).hexdigest().upper(),
        "generated_locally": True,
        "pinyon_shift_commit": _source_commit(),
        "pinyon_shift_dirty": _dirty(_git("status", "--porcelain", "--", ".", ":!BUGS.md",
                                          ":!docs")),
        "rexglue_commit": _git("rev-parse", "HEAD", cwd=sdk),
        "rexglue_dirty": _dirty(_git("status", "--porcelain", cwd=sdk)),
    }


# GPU drivers packaged as assets/drivers/<name>, which the activity installs
# into state/drivers and android_gpu_driver "auto" picks by GPU: the binary
# from .local/android/drivers/<name> (not in the repository), its notice from
# android/drivers/<name>.
BUNDLED_DRIVERS = ["turnip-shift-v1", "turnip-shift-gen8", "turnip-gen8-v37"]

# Qualcomm Adreno Neural Fusion (libanf.so, QTI No-Login Binary License) and
# Qualcomm QNN HTP host runtime (com.qualcomm.qti:qnn-runtime 2.53.0 from Maven
# Central). Cached under .local/android/npu/ (never committed to git) and
# packaged into lib/arm64-v8a/ so Android 16 SELinux permits dlopen().
QNN_RUNTIME_VERSION = "2.53.0"
QNN_RUNTIME_AAR_URL = (
    f"https://repo1.maven.org/maven2/com/qualcomm/qti/qnn-runtime/"
    f"{QNN_RUNTIME_VERSION}/qnn-runtime-{QNN_RUNTIME_VERSION}.aar"
)
ANF_LIB_URL = (
    "https://raw.githubusercontent.com/SnapdragonGameStudios/adreno-neural-fusion/"
    "main/lib/arm64-v8a/libanf.so"
)
ANF_LICENSE_URL = (
    "https://raw.githubusercontent.com/SnapdragonGameStudios/adreno-neural-fusion/"
    "main/LICENSE.txt"
)
QNN_HOST_LIBRARIES = (
    "libQnnHtp.so",
    "libQnnSystem.so",
    "libQnnHtpV73Stub.so",
    "libQnnHtpV75Stub.so",
    "libQnnHtpV79Stub.so",
    "libQnnHtpV81Stub.so",
    "libQnnHtpV85Stub.so",
)


def _download_file(url: str, dst: Path) -> bool:
    import urllib.request

    dst.parent.mkdir(parents=True, exist_ok=True)
    tmp = dst.with_suffix(dst.suffix + ".tmp")
    try:
        with urllib.request.urlopen(url, timeout=60) as resp:
            tmp.write_bytes(resp.read())
        tmp.replace(dst)
        return True
    except Exception as err:
        tmp.unlink(missing_ok=True)
        print(f"warning: failed to fetch {url}: {err}")
        return False


def bundled_npu_runtime() -> tuple[list[Path], list[tuple[Path, str]]]:
    """Ensure cached ARM64 ANF + QNN HTP host .so libraries and license notices."""
    npu_dir = WORK / "npu"
    lib_dir = npu_dir / "lib"
    lic_dir = npu_dir / "licenses"
    lib_dir.mkdir(parents=True, exist_ok=True)
    lic_dir.mkdir(parents=True, exist_ok=True)

    anf_so = lib_dir / "libanf.so"
    anf_lic = lic_dir / "ANF-LICENSE.txt"
    if not anf_so.is_file():
        _download_file(ANF_LIB_URL, anf_so)
    if not anf_lic.is_file():
        _download_file(ANF_LICENSE_URL, anf_lic)

    missing_qnn = [name for name in QNN_HOST_LIBRARIES if not (lib_dir / name).is_file()]
    if missing_qnn:
        aar = npu_dir / f"qnn-runtime-{QNN_RUNTIME_VERSION}.aar"
        if not aar.is_file():
            _download_file(QNN_RUNTIME_AAR_URL, aar)
        if aar.is_file():
            with zipfile.ZipFile(aar, "r") as zf:
                for name in QNN_HOST_LIBRARIES:
                    member = f"jni/arm64-v8a/{name}"
                    if member in zf.namelist():
                        (lib_dir / name).write_bytes(zf.read(member))
                for lic_name, dst_name in (("NOTICE.txt", "QNN-NOTICE.txt"),
                                           ("LICENSE.pdf", "QNN-LICENSE.pdf")):
                    if lic_name in zf.namelist():
                        (lic_dir / dst_name).write_bytes(zf.read(lic_name))

    libs = [p for p in [anf_so, *(lib_dir / n for n in QNN_HOST_LIBRARIES)] if p.is_file()]
    assets = [(p, f"assets/npu/{p.name}") for p in sorted(lic_dir.glob("*")) if p.is_file()]
    models_dir = npu_dir / "models"
    if models_dir.is_dir():
        for p in sorted(models_dir.glob("*")):
            if p.is_file() and (p.name.endswith(".qnn.bin") or p.name.endswith(".npuw") or p.name.endswith(".json")):
                assets.append((p, f"assets/npu/models/{p.name}"))
    return libs, assets


def bundled_driver_files() -> list[tuple[Path, str]]:
    files = []
    for name in BUNDLED_DRIVERS:
        binary = WORK / "drivers" / name
        notice = ROOT / "android" / "drivers" / name
        found = sorted(binary.glob("*")) if binary.is_dir() else []
        if not any(path.suffix == ".so" for path in found):
            print(f"warning: bundled driver {name} is missing from {binary}; not packaged")
            continue
        for path in found + sorted(notice.glob("*")):
            if path.is_file():
                files.append((path, f"assets/drivers/{name}/{path.name}"))
    return files


def _java_parts(tools: Tools, staging: Path, version_name: str, version_code: int,
                debuggable: bool) -> tuple[Path, Path]:
    """The linked manifest and resources (an APK without code) and
    classes.dex, made with aapt2, javac and d8."""
    (staging / "classes").mkdir(parents=True, exist_ok=True)
    (staging / "dex").mkdir(exist_ok=True)
    manifest = (ROOT / "android" / "AndroidManifest.xml").read_text(encoding="utf-8")
    manifest = manifest.replace("<manifest ", f'<manifest package="{PACKAGE}" ', 1)
    (staging / "AndroidManifest.xml").write_text(manifest, encoding="utf-8")
    unsigned = staging / "unsigned.apk"
    # The manifest's resources (the game mode config) compiled for the link.
    resources = staging / "resources.zip"
    run([tools.aapt2, "compile", "--dir", ROOT / "android" / "res", "-o", resources])
    run([tools.aapt2, "link", "-o", unsigned, "-I", tools.android_jar,
         "--manifest", staging / "AndroidManifest.xml", resources,
         "--min-sdk-version", str(CONFIG["min_sdk"]),
         "--target-sdk-version", str(CONFIG["target_sdk"]),
         "--version-name", version_name, "--version-code", str(version_code),
         *(["--debug-mode"] if debuggable else [])])

    sdl_java = rexsdk_dir() / "thirdparty" / "sdl3" / "android-project" / "app" / "src" / "main" \
        / "java"
    sources = sorted(sdl_java.rglob("*.java")) + sorted((ROOT / "android" / "java").rglob("*.java"))
    run([tools.javac, "-source", "1.8", "-target", "1.8", "-nowarn", "-Xlint:-options",
         "-bootclasspath", tools.android_jar, "-classpath", tools.android_jar,
         "-encoding", "UTF-8", "-d", staging / "classes", *sources])
    # One jar of the classes rather than a path per class: d8 is a .bat on
    # Windows, and cmd.exe refuses a command longer than 8191 characters,
    # which the class list reached inside d8.bat even as relative paths
    # (#538, a user folder with a space in its name).
    classes = staging / "classes.jar"
    with zipfile.ZipFile(classes, "w", zipfile.ZIP_DEFLATED) as jar:
        for path in sorted((staging / "classes").rglob("*.class")):
            jar.write(path, path.relative_to(staging / "classes").as_posix())
    run([tools.d8, "--release", "--min-api", str(CONFIG["min_sdk"]), "--lib", tools.android_jar,
         "--output", staging / "dex", classes])
    return unsigned, staging / "dex" / "classes.dex"


def package(args: argparse.Namespace, tools: Tools | None = None) -> int:
    tools = tools or Tools()
    directory = build_directory(args)
    debuggable = getattr(args, "debuggable", False)
    shell = None if debuggable else shell_ready()
    libraries = []
    for name in NATIVE_LIBRARIES + ADRENOTOOLS_HOOKS:
        # The shell's prebuilt runtime and hooks (TP-5), never a copy an
        # earlier source build left in the build folder.
        prebuilt = shell and (name in SHELL_LIBRARIES or name in ADRENOTOOLS_HOOKS)
        for place in [shell / "lib"] if prebuilt else [directory]:
            found = [path for path in place.glob(f"**/{name}") if "CMakeFiles" not in path.parts]
            if found:
                libraries.append(max(found, key=lambda path: path.stat().st_mtime))
                break
        else:
            raise AndroidError(f"{name} is not built in {directory}")
    fidelityfx = (shell / "share" / "rexglue" / "upscalers" / "fidelityfx" if shell
                  else directory / "fidelityfx-vk" / "ffx-api") / FIDELITYFX_LIBRARY
    if fidelityfx.is_file():
        libraries.append(fidelityfx)
    engine = shift_engine_dir()
    ft_places = [directory]
    if engine is not None:
        ft_places.append(engine / "out" / "android-arm64-forzatech" / "libs")
    for name in FORZATECH_LIBRARIES:
        for place in ft_places:
            if not place.is_dir():
                continue
            found = [path for path in place.glob(f"**/{name}") if "CMakeFiles" not in path.parts]
            if found:
                libraries.append(max(found, key=lambda path: path.stat().st_mtime))
                break
    libraries.append(tools.libcxx)

    staging = WORK / "package"
    if staging.exists():
        shutil.rmtree(staging)
    (staging / "lib").mkdir(parents=True)

    version_name, version_code = release_version()
    unsigned = staging / "unsigned.apk"
    if shell:
        shutil.copy2(shell / "android" / "base.apk", unsigned)
        dex = shell / "android" / "classes.dex"
    else:
        unsigned, dex = _java_parts(tools, staging, version_name, version_code, debuggable)

    # The device gets libraries without debug sections; the PC keeps the
    # originals for symbolizing crash reports.
    stripped = []
    for library in libraries:
        target = staging / "lib" / library.name
        run([tools.strip, "--strip-debug", "-o", target, library])
        stripped.append(target)

    # Prebuilt Qualcomm ANF & QNN HTP ARM64 host libraries are already stripped
    # and 16 KiB-aligned; copy verbatim into lib/arm64-v8a/ with their licenses.
    npu_libs, npu_licenses = bundled_npu_runtime()
    for library in npu_libs:
        target = staging / "lib" / library.name
        shutil.copy2(library, target)
        stripped.append(target)

    manifest = _build_manifest(tools, version_name, libraries)
    (staging / "pinyon_shift_build.json").write_text(json.dumps(manifest, indent=2) + "\n",
                                                     encoding="utf-8")
    # Android 15 devices with 16 KiB pages refuse libraries whose load
    # segments are aligned to less (AP-3.5).
    readelf = tools.llvm_bin / _exe("llvm-readelf")
    for library in stripped:
        segments = subprocess.run([str(readelf), "-lW", str(library)], capture_output=True,
                                  text=True).stdout.splitlines()
        aligns = {int(line.split()[-1], 16) for line in segments
                  if line.strip().startswith("LOAD")}
        if not aligns or min(aligns) < 0x4000:
            raise AndroidError(f"{library.name} has load segments aligned below 16 KiB")

    # The shell's files carry the reproducible archive's 1970 times, before
    # ZIP's 1980 epoch: those are written as 1980.
    with zipfile.ZipFile(unsigned, "a", compression=zipfile.ZIP_DEFLATED,
                         strict_timestamps=False) as apk:
        apk.write(dex, "classes.dex")
        apk.write(staging / "pinyon_shift_build.json", "assets/pinyon_shift_build.json")
        for library in stripped:
            apk.write(library, f"lib/{CONFIG['abi']}/{library.name}")
        for path, name in bundled_driver_files():
            apk.write(path, name)
        for path, name in npu_licenses:
            apk.write(path, name)

    output = WORK / "pinyon-shift.apk"
    # Aligned and signed (v2) in tools/apk_sign.py rather than by zipalign,
    # apksigner and keytool (TP-5): the key an earlier build made with keytool
    # is carried over, so this build installs over it.
    signing = WORK / "signing"
    key, certificate = apk_sign.signing_key(signing, signing / "pinyon-shift-local.keystore")
    output.write_bytes(apk_sign.sign(unsigned.read_bytes(), key, certificate))
    # apksigner's v4 signature file from an earlier build; adb would offer it
    # for an incremental install of this one.
    output.with_name(output.name + ".idsig").unlink(missing_ok=True)
    size = output.stat().st_size
    # What the package holds, for the launchers' Android panels (the same
    # record tools/build-android.ps1 writes after the build).
    (WORK / "pinyon-shift.json").write_text(json.dumps({
        "schema_version": 1, "title_update_v4": True,
        "built_utc": datetime.now(timezone.utc).isoformat(), "bytes": size}, indent=2) + "\n",
        encoding="utf-8")
    print(json.dumps({"apk": str(output), "bytes": size, "version": version_name,
                      "libraries": [path.name for path in stripped]}))
    return 0


def install(args: argparse.Namespace) -> int:
    tools = Tools()
    apk = WORK / "pinyon-shift.apk"
    if not apk.is_file():
        raise AndroidError("build the package first (pinyon.py android build)")
    adb(tools, args, "install", "-r", apk)
    return 0


def push_data(args: argparse.Namespace) -> int:
    """The extracted game, pushed with --sync so an interrupted copy resumes
    and an unchanged file is not sent again."""
    tools = Tools()
    game = (args.game_root or ROOT / ".local" / "game" / "base").resolve()
    if not (game / "default.xex").is_file():
        raise AndroidError(f"the extracted game is not at {game}")
    adb(tools, args, "shell", "mkdir", "-p", f"{DEVICE_FILES}/game/base", f"{DEVICE_FILES}/state")
    adb(tools, args, "push", "--sync", f"{game}{os.sep}.", f"{DEVICE_FILES}/game/base")
    # Free roam's pipelines, rebuilt from this disc by the PC's setup (AOT-4).
    # Without them every pipeline the device has not drawn before compiles
    # mid-frame, so a state that has no list yet gets one written here.
    import pinyon_common as common
    import pinyon_shaders
    state = common.state_root(args.state_root)
    pipelines = state / "cache" / "shaders" / "shareable" / AOT_PIPELINES
    extractor = common.find_extractor()
    if not pipelines.is_file() and extractor:
        print(f"Ahead-of-time pipelines: "
              f"{pinyon_shaders.prepare_aot(state, game, extractor.parent, False)}")
    if pipelines.is_file():
        shareable = f"{DEVICE_FILES}/state/cache/shaders/shareable"
        adb(tools, args, "shell", "mkdir", "-p", shareable)
        adb(tools, args, "push", pipelines, f"{shareable}/{AOT_PIPELINES}", stdout=subprocess.DEVNULL)
    share_with_app(tools, args, f"{DEVICE_FILES}/game", f"{DEVICE_FILES}/state")
    return 0


def push_driver(args: argparse.Namespace) -> int:
    """A custom Vulkan driver (Mesa Turnip) packaged for adrenotools, a .zip
    with meta.json and the .so or a folder of them, into the state folder's
    drivers/<name>; the game loads it with --android_gpu_driver=<name>."""
    tools = Tools()
    source = args.driver.resolve()
    name = args.name or source.stem
    staging = WORK / "driver-staging" / name
    if staging.exists():
        shutil.rmtree(staging)
    if source.is_dir():
        shutil.copytree(source, staging)
    else:
        with zipfile.ZipFile(source) as archive:
            archive.extractall(staging)
    if not any(staging.glob("*.so")):
        raise AndroidError(f"{source} holds no driver library (.so)")
    remote = f"{DEVICE_FILES}/state/drivers/{name}"
    adb(tools, args, "shell", "rm", "-rf", remote)
    adb(tools, args, "shell", "mkdir", "-p", remote)
    adb(tools, args, "push", f"{staging}{os.sep}.", remote, stdout=subprocess.DEVNULL)
    share_with_app(tools, args, f"{DEVICE_FILES}/state/drivers")
    print(f"driver {name}: run with --android_gpu_driver={name}")
    return 0


def migrate(args: argparse.Namespace) -> int:
    """Brings a device's game and state from an install under an earlier
    package name (com.pinyonshift.fh1) into this one's folder, which Android
    keeps apart. The state (saves, settings, drivers) is copied and the
    earlier copy left as it was; the extracted game (7.2 GB) is moved, as it
    is rebuilt from the disc with push-data. Nothing already in this
    package's state is overwritten."""
    tools = Tools()
    serial = ["-s", args.serial] if args.serial else []

    def shell(command: str) -> str:
        return subprocess.run([str(tools.adb)] + serial + ["shell", command],
                              capture_output=True, text=True).stdout.strip()

    sources = [name for name in CONFIG.get("previous_packages", [])
               if shell(f"[ -d /sdcard/Android/data/{name}/files/state ] && echo yes") == "yes"]
    if not sources:
        print("no earlier install's files on the device")
        return 0
    old = f"/sdcard/Android/data/{sources[0]}/files"
    adb(tools, args, "shell", "am", "force-stop", PACKAGE)
    for name in sources:
        adb(tools, args, "shell", "am", "force-stop", name)
    adb(tools, args, "shell", "mkdir", "-p", f"{DEVICE_FILES}/state", f"{DEVICE_FILES}/game")
    # cp -n: the new install's own files win; logs are not carried over.
    for entry in shell(f"ls '{old}/state'").split():
        if entry == "logs":
            continue
        adb(tools, args, "shell", "cp", "-R", "-n", f"{old}/state/{entry}", f"{DEVICE_FILES}/state/")
    if shell(f"[ -d '{old}/game/base' ] && echo yes") == "yes":
        if shell(f"[ -e '{DEVICE_FILES}/game/base' ] && echo yes") == "yes":
            print(f"game files already in {DEVICE_FILES}/game/base; the earlier copy is left")
        else:
            adb(tools, args, "shell", "mv", f"{old}/game/base", f"{DEVICE_FILES}/game/base")
    share_with_app(tools, args, f"{DEVICE_FILES}/game", f"{DEVICE_FILES}/state")
    print(f"migrated {old} into {DEVICE_FILES}; uninstall {sources[0]} once the game "
          "shows your save (its state stays until then)")
    return 0


def push_title_update(args: argparse.Namespace) -> int:
    """The verified v4 title update (tools/verify-fh1-title-update.py
    --install <state>) into the device state's title-update-v4, which the v4
    build mounts as update:."""
    tools = Tools()
    source = (args.state_root / "title-update-v4").resolve()
    names = ["default.xexp", "SpeechFacade_default.xexp", "XMediaFacade_default.xexp", "media.zip"]
    if not all((source / name).is_file() for name in names):
        raise AndroidError(f"no verified title update in {source}; install it with "
                           "tools/verify-fh1-title-update.py --install")
    remote = f"{DEVICE_FILES}/state/title-update-v4"
    adb(tools, args, "shell", "mkdir", "-p", remote)
    adb(tools, args, "push", "--sync", *(str(source / name) for name in names), remote,
        stdout=subprocess.DEVNULL)
    share_with_app(tools, args, remote)
    return 0


def _pid(tools: Tools, args: argparse.Namespace) -> str:
    completed = subprocess.run([str(tools.adb)] + (["-s", args.serial] if args.serial else [])
                               + ["shell", "pidof", PACKAGE], capture_output=True, text=True)
    return completed.stdout.strip()


def run_game(args: argparse.Namespace) -> int:
    tools = Tools()
    extras: list[str] = []
    game_arguments = list(args.game_arguments)
    if args.null_gpu:
        game_arguments.append("--gpu_backend=null")
    if args.seed:
        # Routes start from a pinned seed (tools/create-render-seed.py), never
        # from the device's own progress: its user and config replace the
        # state's; the seed on the PC is only read.
        seed = args.seed.resolve()
        if not (seed / "user").is_dir():
            raise AndroidError(f"{seed} is not a render seed (no user folder)")
        # Like the Windows runner's private state per run: nothing a previous
        # run left (caches, backups, mods, repaired saves) carries over; only
        # the logs, crash reports and route output stay.
        kept = ("logs", "crashes", "reports", "render-tests", "render-test-output", "drivers")
        listing = subprocess.run([str(tools.adb)] + (["-s", args.serial] if args.serial else [])
                                 + ["shell", "ls", f"{DEVICE_FILES}/state/"],
                                 capture_output=True, text=True).stdout.split()
        stale = [f"{DEVICE_FILES}/state/{name}" for name in listing
                 if name not in kept and name != "cache"]
        # The title's cache partition is reset, but not the compiled
        # pipelines a player keeps from run to run (cache/shaders).
        if "cache" in listing:
            cache = subprocess.run([str(tools.adb)] + (["-s", args.serial] if args.serial else [])
                                   + ["shell", "ls", f"{DEVICE_FILES}/state/cache/"],
                                   capture_output=True, text=True).stdout.split()
            stale += [f"{DEVICE_FILES}/state/cache/{name}" for name in cache if name != "shaders"]
        if stale:
            adb(tools, args, "shell", "rm", "-rf", *stale)
        for folder in ("user", "config"):
            if (seed / folder).is_dir():
                adb(tools, args, "push", seed / folder, f"{DEVICE_FILES}/state/{folder}",
                    stdout=subprocess.DEVNULL)
    if args.route:
        remote_route = f"{DEVICE_FILES}/state/render-tests/{args.route.name}"
        stamp = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%SZ")
        remote_output = f"{DEVICE_FILES}/state/render-test-output/{args.route.stem}-{stamp}"
        adb(tools, args, "shell", "mkdir", "-p", f"{DEVICE_FILES}/state/render-tests")
        adb(tools, args, "push", args.route.resolve(), remote_route, stdout=subprocess.DEVNULL)
        # A device that slept between runs shows the route over its lock.
        extras += ["--ez", "show_when_locked", "true"]
        extras += ["--es", "env.PINYON_SHIFT_FH1_RENDER_TEST_SCRIPT", remote_route,
                   "--es", "env.PINYON_SHIFT_FH1_RENDER_TEST_OUTPUT", remote_output]
        game_arguments.append("--pinyon_shift_skip_opening_movies=true")
        # As tools/run-fh1-render-test.py does: seeds are fixed snapshots, so
        # keep their car cards (and thumbnails) as saved unless asked.
        if not any("pinyon_shift_repair_car_cards" in argument for argument in game_arguments):
            game_arguments.append("--pinyon_shift_repair_car_cards=false")
        print(f"route output: {remote_output}")
    if args.seed or args.route:
        share_with_app(tools, args, f"{DEVICE_FILES}/state")
    if game_arguments:
        extras += ["--esa", "args", ",".join(game_arguments)]
    adb(tools, args, "shell", "am", "start", "-S", "-W", "-n", f"{PACKAGE}/{ACTIVITY}", *extras,
        stdout=subprocess.DEVNULL)
    if not args.wait:
        return 0
    deadline = time.monotonic() + args.timeout
    time.sleep(3)
    while _pid(tools, args):
        if time.monotonic() > deadline:
            adb(tools, args, "shell", "am", "force-stop", PACKAGE)
            raise AndroidError(f"timed out after {args.timeout} seconds")
        time.sleep(2)
    if not args.route:
        return 0
    result = route_result(tools, args)
    print(json.dumps(result, indent=2))
    return 0 if result["result"] == "pass" else 1


def shader_pack(args: argparse.Namespace) -> int:
    """The device's own SPIR-V shader pack (NN-2.5). SPIR-V packs cannot be
    shipped: they hold translations of the player's game shaders, for one
    device's feature set. So one launch boots to the title with the shader
    capture on, which records every shader the start translates (all that the
    device's pipeline storage names), the PC builds the pack from it with
    tools/native-shader-pack.py, and it goes into the state's shader cache.
    The next start loads translations from it instead of translating them
    (Odin 2: 0.35 to 0.05 s of translation, title 0.24 s sooner)."""
    tools = Tools()
    if _pid(tools, args):
        raise AndroidError("the game is running; stop it first (pinyon.py android stop)")
    state = args.state_root or f"{DEVICE_FILES}/state"
    capture = f"{state}/.local/shader-capture"
    stamp = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%SZ")
    route = ROOT / "config" / "render-tests" / "fh1-shader-capture.fh1test"
    remote_route = f"{state}/render-tests/{route.name}"
    output = f"{state}/render-test-output/shader-capture-{stamp}"
    adb(tools, args, "shell", "rm", "-rf", capture)
    adb(tools, args, "shell", "mkdir", "-p", f"{state}/render-tests")
    adb(tools, args, "push", route, remote_route, stdout=subprocess.DEVNULL)
    share_with_app(tools, args, state)
    # A locked device stops the activity and the route never reaches its stop
    # frame, so show the capture over the lock as `run` does for routes.
    adb(tools, args, "shell", "am", "start", "-S", "-W", "-n", f"{PACKAGE}/{ACTIVITY}",
        "--ez", "show_when_locked", "true",
        "--es", "env.PINYON_SHIFT_STATE_ROOT", state,
        "--es", "env.PINYON_SHIFT_FH1_RENDER_TEST_SCRIPT", remote_route,
        "--es", "env.PINYON_SHIFT_FH1_RENDER_TEST_OUTPUT", output,
        "--es", "env.PINYON_SHIFT_NATIVE_SHADER_CAPTURE_DIR", capture,
        "--esa", "args", "--pinyon_shift_skip_opening_movies=true",
        stdout=subprocess.DEVNULL)
    deadline = time.monotonic() + 300
    time.sleep(3)
    while _pid(tools, args):
        if time.monotonic() > deadline:
            adb(tools, args, "shell", "am", "force-stop", PACKAGE)
            raise AndroidError("the capture launch did not quit within 300 seconds "
                              f"(its route log is in {output})")
        time.sleep(2)
    local = WORK / "shader-captures" / stamp
    local.mkdir(parents=True, exist_ok=True)
    adb(tools, args, "pull", f"{capture}/.", str(local), stdout=subprocess.DEVNULL)
    manifest = local / "shader-manifest.json"
    if not manifest.is_file():
        raise AndroidError("the start translated no shaders: play once so the device has "
                           "pipelines in its storage, then run this again")
    pack_tool = [sys.executable, str(ROOT / "tools" / "native-shader-pack.py")]
    pack = local / "shaders.pnsp"
    subprocess.run(pack_tool + ["build", str(manifest), "--output", str(pack)], check=True,
                   stdout=subprocess.DEVNULL)
    staged = subprocess.run(pack_tool + ["stage", str(pack), "--state-root", str(local / "state")],
                            check=True, capture_output=True, text=True)
    destination = Path(json.loads(staged.stdout)["destination"])
    adb(tools, args, "shell", "mkdir", "-p", f"{state}/cache/shaders/shareable")
    adb(tools, args, "push", destination, f"{state}/cache/shaders/shareable/{destination.name}",
        stdout=subprocess.DEVNULL)
    adb(tools, args, "shell", "rm", "-rf", capture)
    share_with_app(tools, args, f"{state}/cache")
    print(f"shader pack: {destination.name} ({destination.stat().st_size} bytes)")
    return 0


def route_result(tools: Tools, args: argparse.Namespace) -> dict:
    """The newest session's events, judged as tools/run-fh1-render-test.py
    judges a Windows run's (AP-8.1): completed once, every capture taken, no
    failure event."""
    listing = subprocess.run([str(tools.adb)] + (["-s", args.serial] if args.serial else [])
                             + ["shell", "ls", "-t", f"{DEVICE_FILES}/state/logs/"],
                             capture_output=True, text=True).stdout.split()
    sessions = [name for name in listing if name.endswith(".jsonl")]
    if not sessions:
        return {"result": "fail", "reason": "no session log on the device"}
    destination = WORK / "device-logs" / "routes"
    destination.mkdir(parents=True, exist_ok=True)
    for suffix in (".jsonl", ".perf.csv"):
        name = sessions[0][: -len(".jsonl")] + suffix
        subprocess.run([str(tools.adb)] + (["-s", args.serial] if args.serial else [])
                       + ["pull", f"{DEVICE_FILES}/state/logs/{name}", str(destination / name)],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    events = []
    for line in (destination / sessions[0]).read_text(encoding="utf-8",
                                                     errors="replace").splitlines():
        try:
            events.append(json.loads(line))
        except json.JSONDecodeError:
            pass  # a line cut off when the process was stopped
    names = [str(event.get("event", "")) for event in events]
    failures = [event for event in events if str(event.get("event", "")).endswith(".failure")]
    completed = [event for event in events if event.get("event") == "fh1.render_test.complete"]
    captures = [event for event in events if event.get("event") == "fh1.render_test.capture"]
    result = {
        "result": "pass" if completed and not failures else "fail",
        "session": sessions[0],
        "captures": [{"name": event.get("name"), "frame": event.get("frame"),
                      "vehicle": [event.get(f"vehicle_{axis}") for axis in "xyz"]
                      if event.get("vehicle_pose_valid") == "1" else None}
                     for event in captures],
        "failures": failures[:3],
        "events": len(names),
        "log": str(destination / sessions[0]),
    }
    perf = destination / (sessions[0][: -len(".jsonl")] + ".perf.csv")
    if perf.is_file():
        summary = subprocess.run([sys.executable, str(ROOT / "tools" / "summarize-performance.py"),
                                  str(perf), "--format", "json"], capture_output=True, text=True)
        try:
            performance = json.loads(summary.stdout)
            result["simulation_time"] = performance.get("presentation", {}).get("simulation_time")
            result["frame_time_us"] = performance["frames"]["frame_time_us"]
        except (json.JSONDecodeError, KeyError):
            pass
    return result


def stop(args: argparse.Namespace) -> int:
    adb(Tools(), args, "shell", "am", "force-stop", PACKAGE)
    return 0


def pull_logs(args: argparse.Namespace) -> int:
    tools = Tools()
    stamp = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%SZ")
    destination = (args.output or WORK / "device-logs" / stamp).resolve()
    destination.mkdir(parents=True, exist_ok=True)
    for folder in ("logs", "crashes", "reports", "render-test-output"):
        subprocess.run([str(tools.adb)] + (["-s", args.serial] if args.serial else [])
                       + ["pull", f"{DEVICE_FILES}/state/{folder}", str(destination)],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    with (destination / "logcat.txt").open("w", encoding="utf-8", errors="replace") as stream:
        subprocess.run([str(tools.adb)] + (["-s", args.serial] if args.serial else [])
                       + ["logcat", "-d", "-b", "main,crash"], stdout=stream)
    print(destination)
    return 0


def add_parser(commands) -> None:
    android = commands.add_parser("android", help="build and run the game on an Android device")
    sub = android.add_subparsers(dest="android_command", required=True)

    def command(name: str, handler, help_text: str) -> argparse.ArgumentParser:
        parser = sub.add_parser(name, help=help_text)
        parser.add_argument("--serial", help="adb device serial")
        parser.add_argument("--configuration", choices=("Release", "RelWithDebInfo"),
                            default="Release")
        parser.set_defaults(android_handler=handler)
        return parser

    parser = command("doctor", doctor, "check the Android toolchain")
    parser.add_argument("--install", action="store_true", help="install missing SDK packages")
    parser.add_argument("--accept-licenses", action="store_true",
                        help="answer yes to the Android SDK licenses sdkmanager shows")
    parser = command("build", build, "cross-compile the game and package the APK")
    parser.add_argument("--jobs", type=int)
    parser.add_argument("--title-update-v4", action="store_true",
                        help="the v4 title-update build (tools/build-v4.ps1 generates its code)")
    parser.add_argument("--debuggable", action="store_true",
                        help="let adb attach (thread dumps with debuggerd, run-as)")
    parser = command("package", package, "package already built libraries into the APK")
    parser.add_argument("--title-update-v4", action="store_true",
                        help="package the v4 title-update build")
    parser.add_argument("--debuggable", action="store_true",
                        help="let adb attach (thread dumps with debuggerd, run-as)")
    parser = command("shell", build_shell,
                     "build the prebuilt APK shell a release attaches (TP-5)")
    parser.add_argument("--output", type=Path, required=True, help="the shell archive to write")
    parser.add_argument("--jobs", type=int)
    parser = command("host-objects", build_host_objects,
                     "build the prebuilt Android host objects a release attaches (TP-3)")
    parser.add_argument("--output", type=Path, required=True, help="the folder to write them to")
    parser.add_argument("--jobs", type=int)
    command("install", install, "install the APK on the device")
    parser = command("push-data", push_data, "copy the extracted game files to the device")
    parser.add_argument("--game-root", type=Path)
    parser.add_argument("--state-root", type=Path,
                        help="the PC state whose ahead-of-time pipeline list goes too "
                             "(default: .local/preview; the list is written there if missing)")
    parser = command("push-driver", push_driver,
                     "copy a custom Vulkan driver package (Mesa Turnip) to the device")
    parser.add_argument("driver", type=Path, help="an adrenotools driver .zip or folder")
    parser.add_argument("--name", help="the folder name on the device (default: the file's)")
    parser = command("push-title-update", push_title_update,
                     "copy the verified v4 title update to the device")
    parser.add_argument("--state-root", type=Path, required=True,
                        help="the state root it was installed into")
    command("migrate", migrate,
            "bring an earlier package name's game and saves into this install")
    parser = command("run", run_game, "start the game on the device")
    parser.add_argument("--null-gpu", action="store_true", help="no renderer (gpu_backend=null)")
    parser.add_argument("--route", type=Path, help="a render-test route to run")
    parser.add_argument("--seed", type=Path,
                        help="a render seed whose user and config replace the device state's")
    parser.add_argument("--wait", action="store_true", help="wait until the game exits")
    parser.add_argument("--timeout", type=float, default=1800)
    parser.add_argument("game_arguments", nargs="*", help="after --, passed to the game")
    command("stop", stop, "stop the game on the device")
    parser = command("shader-pack", shader_pack,
                     "build the device's SPIR-V shader pack from one capture launch (faster starts)")
    parser.add_argument("--state-root",
                        help="a state folder on the device (default: the app's own)")
    parser = command("pull-logs", pull_logs, "copy logs, crashes and route output to the PC")
    parser.add_argument("--output", type=Path)


def main(args: argparse.Namespace) -> int:
    try:
        return args.android_handler(args)
    except AndroidError as error:
        print(f"error: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    top = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    add_parser(top.add_subparsers(dest="command", required=True))
    sys.exit(main(top.parse_args()))
