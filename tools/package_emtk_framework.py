"""Build, inspect, and package the clean native-only EMTK b422845 framework DLL.

Usage:
    python tools/package_emtk_framework.py TOOLKIT_ROOT OUTPUT_DIR [--target-dir DIR]

TOOLKIT_ROOT must be a git checkout of ExanimaModding/Toolkit at UPSTREAM_COMMIT
with its Detours submodule initialized. This script resets any working-tree edits
in TOOLKIT_ROOT, applies tools/emtk-native-b422845.patch, compiles emtk_framework
from Rust source with path remapping (/Brepro, no local user/drive paths), runs
binary safety/inspection checks, and writes EMTK-native-b422845-win64(.zip).
"""
from __future__ import annotations

import argparse
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

import build as excamera_build  # noqa: E402

UPSTREAM_COMMIT = "b422845374d579e155dd4a07d85b5ebc0f779650"
PATCH_PATH = ROOT / "tools" / "emtk-native-b422845.patch"
PACKAGE_NAME = "EMTK-native-b422845-win64"
ZIP_TIME = (1980, 1, 1, 0, 0, 0)

FORBIDDEN_SUBSTRINGS = (
    b"load_script_addon",
    b"set_script_reload_callback",
    b"ScriptRuntime",
    b"ws2_32.dll",
    b"winhttp.dll",
    b"wininet.dll",
    b"C:\\Users\\",
    b"c:\\users\\",
    b"hunte",
)


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def write_text(path: Path, content: str) -> None:
    path.write_text(content, encoding="utf-8", newline="\n")


def inspect_pe_binary(data: bytes, label: str, required_marker: bytes) -> None:
    if len(data) < 4096 or not data.startswith(b"MZ"):
        raise ValueError(f"Built {label} is missing a valid MZ header")
    lower = data.lower()
    for needle in FORBIDDEN_SUBSTRINGS:
        if needle.lower() in lower:
            raise ValueError(
                f"{label} failed binary inspection: found forbidden marker {needle.decode('ascii', 'replace')!r}"
            )
    if required_marker not in data:
        raise ValueError(f"{label} is missing expected code marker {required_marker!r}")


def inspect_framework_dll(dll: bytes) -> None:
    inspect_pe_binary(dll, "emtk_framework.dll", b"Native plugin enabled")


def inspect_launcher_exe(exe: bytes) -> None:
    inspect_pe_binary(exe, "emtk_launcher.exe", b"saved plugin settings.toml")


def prepare_and_build_binaries(
    toolkit_root: Path, target_dir: Path, patch_path: Path = PATCH_PATH
) -> tuple[bytes, bytes]:
    head = subprocess.check_output(
        ["git", "-c", f"safe.directory={toolkit_root}", "rev-parse", "HEAD"],
        cwd=toolkit_root,
        text=True,
    ).strip()
    if head != UPSTREAM_COMMIT:
        raise ValueError(f"Expected Toolkit checkout at {UPSTREAM_COMMIT}, got {head}")
    if not patch_path.is_file():
        raise FileNotFoundError(f"Missing native EMTK patch: {patch_path}")

    subprocess.run(
        ["git", "-c", f"safe.directory={toolkit_root}", "reset", "--hard", "HEAD"],
        cwd=toolkit_root,
        check=True,
    )
    subprocess.run(
        ["git", "-c", f"safe.directory={toolkit_root}", "clean", "-fd"],
        cwd=toolkit_root,
        check=True,
    )
    subprocess.run(
        ["git", "-c", f"safe.directory={toolkit_root}", "apply", str(patch_path)],
        cwd=toolkit_root,
        check=True,
    )

    target_dir.mkdir(parents=True, exist_ok=True)
    vcvars = Path(excamera_build.find_vcvarsall())
    userprofile = os.environ.get("USERPROFILE", "")
    cargo_home = os.environ.get("CARGO_HOME") or (str(Path(userprofile) / ".cargo") if userprofile else "")
    rustup_home = os.environ.get("RUSTUP_HOME") or (str(Path(userprofile) / ".rustup") if userprofile else "")

    remaps = [f"--remap-path-prefix={toolkit_root}=/toolkit", f"--remap-path-prefix={target_dir}=/target"]
    for host_path, mapped in ((cargo_home, "/cargo"), (rustup_home, "/rustup"), (userprofile, "/user")):
        if host_path:
            remaps.append(f"--remap-path-prefix={host_path}={mapped}")
    remaps.extend(["-C", "link-arg=/Brepro", "-C", "link-arg=/PDBALTPATH:emtk_native.pdb"])

    env = os.environ.copy()
    env["CARGO_TARGET_DIR"] = str(target_dir)
    existing_flags = env.get("RUSTFLAGS", "").strip()
    env["RUSTFLAGS"] = (existing_flags + " " if existing_flags else "") + " ".join(remaps)
    env["EMTK_VCVARS"] = str(vcvars)
    env["EMTK_SRC"] = str(toolkit_root)

    cargo_cmd = "cargo +nightly build --locked --release -p emtk_framework -p emtk_launcher"
    if (toolkit_root / "rust-toolchain.toml").is_file() or (toolkit_root / "rust-toolchain").is_file():
        cargo_cmd = "cargo build --locked --release -p emtk_framework -p emtk_launcher"

    with tempfile.TemporaryDirectory(prefix="emtk-cmd-", dir=target_dir) as cmd_dir:
        cmd_path = Path(cmd_dir) / "_build_emtk.cmd"
        write_text(
            cmd_path,
            "\n".join(
                [
                    "@echo off",
                    "chcp 65001 >nul",
                    "setlocal DisableDelayedExpansion",
                    'call "%EMTK_VCVARS%" >nul || exit /b 1',
                    'if defined VCToolsInstallDir set "LIB=%LIB%;%VCToolsInstallDir%lib\\onecore\\x64"',
                    'cd /d "%EMTK_SRC%" || exit /b 1',
                    f"{cargo_cmd} || exit /b 1",
                    "exit /b 0",
                ]
            )
            + "\n",
        )
        rc = subprocess.run(["cmd.exe", "/d", "/v:off", "/c", str(cmd_path)], cwd=cmd_dir, env=env).returncode
        if rc:
            raise RuntimeError(f"Cargo build of EMTK binaries failed with exit code {rc}")

    dll_path = target_dir / "release" / "emtk_framework.dll"
    exe_path = target_dir / "release" / "emtk_launcher.exe"
    if not dll_path.is_file():
        raise FileNotFoundError(f"Expected built DLL not found: {dll_path}")
    if not exe_path.is_file():
        raise FileNotFoundError(f"Expected built launcher not found: {exe_path}")
    dll = dll_path.read_bytes()
    exe = exe_path.read_bytes()
    inspect_framework_dll(dll)
    inspect_launcher_exe(exe)
    return dll, exe


def prepare_and_build_dll(toolkit_root: Path, target_dir: Path, patch_path: Path = PATCH_PATH) -> bytes:
    dll, _ = prepare_and_build_binaries(toolkit_root, target_dir, patch_path)
    return dll


def stage_package(
    toolkit_root: Path,
    dll: bytes,
    stage: Path,
    patch_path: Path = PATCH_PATH,
    launcher: bytes | None = None,
) -> None:
    inspect_framework_dll(dll)
    if launcher is not None:
        inspect_launcher_exe(launcher)
    patch_data = patch_path.read_bytes()
    mit_data = (toolkit_root / "LICENSE-MIT").read_bytes()
    apache_data = (toolkit_root / "LICENSE-APACHE").read_bytes()
    dll_digest = sha256(dll)
    launcher_line = f"\nBuilt Launcher SHA256: {sha256(launcher)}" if launcher is not None else ""

    (stage / "install").mkdir(parents=True)
    (stage / "install" / "emtk_framework.dll").write_bytes(dll)
    if launcher is not None:
        (stage / "install" / "emtk_launcher.exe").write_bytes(launcher)
    (stage / "licenses").mkdir()
    (stage / "licenses" / "LICENSE-MIT").write_bytes(mit_data)
    (stage / "licenses" / "LICENSE-APACHE").write_bytes(apache_data)
    (stage / "source").mkdir()
    (stage / "source" / patch_path.name).write_bytes(patch_data)

    write_text(
        stage / "SOURCE-BUILD.txt",
        f"""EMTK native-plugin framework & launcher settings patch
======================================================

Target: Windows x64, EMTK 0.1.0-dev
Pinned upstream Toolkit commit: {UPSTREAM_COMMIT}
Upstream repository: https://github.com/ExanimaModding/Toolkit
Source patch: source/{patch_path.name}
Patch SHA256: {sha256(patch_data)}
Built DLL SHA256: {dll_digest}{launcher_line}

What this patch changes (and does NOT change):
- Enables EMTK's native plugin loader (`config.toml` -> `enable` / `disable`) for
  mods enabled in your active EMTK profile, confined to each mod's own folder.
- Finishes EMTK Launcher's `Settings` tab (`settings.toml` checkboxes, sliders,
  dropdowns, and text inputs) where upstream b422845 left a blank UI placeholder.
- Fixes stock EMTK 0.1.0-dev partial `.rpk` archive reads and caches `.rpk` handles
  on open instead of querying paths on every `ReadFile` call.
- Keeps EMTK's debug console window off unless `EMTK_CONSOLE=1` is set.
- Contains NO script-runtime hooks and NO network imports.

Rebuild from source:
1. Clone https://github.com/ExanimaModding/Toolkit and check out {UPSTREAM_COMMIT}
   with submodules (`git submodule update --init --recursive`).
2. Apply `source/{patch_path.name}` (`git apply source/{patch_path.name}`).
3. From an x64 Visual Studio Developer Prompt with Rust nightly:
       cargo +nightly build --locked --release -p emtk_framework -p emtk_launcher

Verify official GitHub Actions build provenance:
    gh attestation verify install\\emtk_framework.dll --repo NecrosisDev/ExCamera --signer-workflow NecrosisDev/ExCamera/.github/workflows/release.yml
""",
    )

    write_text(
        stage / "PLAYER-INSTALL-ROLLBACK.txt",
        """EMTK native framework & launcher install & rollback (Windows x64)
=================================================================

When you need this:
Stock EMTK 0.1.0-dev (commit b422845) leaves native `.dll` plugin startup
disabled and the launcher `Settings` tab blank. Replace `emtk_framework.dll`
and `emtk_launcher.exe` once so EMTK can load `ExCamera` and display its
launcher settings.
(If you use `ExCamera.exe` from `ExCamera-<version>-minimal.zip` instead of EMTK,
you do NOT need EMTK or this package.)

Install
1. Close Exanima and EMTK (`emtk_launcher.exe`).
2. Open the folder containing `emtk_launcher.exe`.
3. Back up `emtk_framework.dll` and `emtk_launcher.exe` (e.g. `.backup`).
4. Copy `install\\emtk_framework.dll` and `install\\emtk_launcher.exe` from this ZIP into that folder.
5. Launch `emtk_launcher.exe`, enable ExCamera, configure any launcher toggles under Settings, and click Launch.

Rollback
1. Close Exanima and EMTK.
2. Restore your `.backup` copies of `emtk_framework.dll` and `emtk_launcher.exe`.

Note: Use this `b422845` package only with an EMTK 0.1.0-dev (`b422845`)
installation. It does not touch your saves, profiles, or game files.
""",
    )

    sums = []
    for path in sorted(p for p in stage.rglob("*") if p.is_file()):
        relative = path.relative_to(stage).as_posix()
        sums.append(f"{sha256(path.read_bytes())}  {relative}\n")
    write_text(stage / "SHA256SUMS.txt", "".join(sums))


def package_framework(toolkit_root: Path, output_dir: Path, target_dir: Path | None = None) -> tuple[Path, Path, str]:
    toolkit_root = toolkit_root.resolve()
    output_dir = output_dir.resolve()
    if not (toolkit_root / ".git").exists():
        raise ValueError(f"Toolkit root is not a git checkout: {toolkit_root}")
    output_dir.mkdir(parents=True, exist_ok=True)
    effective_target = (target_dir or (output_dir / ".cargo-target")).resolve()

    dll, exe = prepare_and_build_binaries(toolkit_root, effective_target)
    package_dir = output_dir / PACKAGE_NAME
    archive_path = output_dir / f"{PACKAGE_NAME}.zip"

    with tempfile.TemporaryDirectory(prefix="emtk-stage-", dir=output_dir) as temporary:
        temporary_path = Path(temporary)
        stage = temporary_path / PACKAGE_NAME
        stage.mkdir()
        stage_package(toolkit_root, dll, stage, launcher=exe)
        archive_temp = temporary_path / archive_path.name
        with zipfile.ZipFile(archive_temp, "w") as archive:
            for path in sorted(p for p in stage.rglob("*") if p.is_file()):
                relative = path.relative_to(temporary_path).as_posix()
                info = zipfile.ZipInfo(relative, date_time=ZIP_TIME)
                info.external_attr = 0o644 << 16
                archive.writestr(info, path.read_bytes(), compress_type=zipfile.ZIP_DEFLATED, compresslevel=9)
        if package_dir.exists():
            shutil.rmtree(package_dir)
        shutil.copytree(stage, package_dir)
        shutil.copyfile(archive_temp, archive_path)

    digest = sha256(archive_path.read_bytes())
    write_text(archive_path.with_suffix(".zip.sha256"), f"{digest}  {archive_path.name}\n")
    return package_dir, archive_path, digest


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("toolkit_root", type=Path)
    parser.add_argument("output_dir", type=Path)
    parser.add_argument("--target-dir", type=Path, default=None, help="Cargo target directory (kept off C:)")
    args = parser.parse_args()
    package_dir, archive_path, digest = package_framework(args.toolkit_root, args.output_dir, args.target_dir)
    print(f"PACKAGE={package_dir}")
    print(f"ZIP={archive_path}")
    print(f"ZIP_SHA256={digest}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
