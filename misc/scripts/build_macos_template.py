#!/usr/bin/env python3

import subprocess
from pathlib import Path

from apple_template import BIN, DEPS, MOLTENVK, ROOT, TARGETS, Files, compile_template, run

ARCHITECTURES = ("arm64", "x86_64")
CONTENTS = "macos_template.app/Contents"


def build(target: str, directory: Path, scons_args: list[str]) -> None:
    for arch in ARCHITECTURES:
        for dependency in (
            MOLTENVK / "macos-arm64_x86_64/libMoltenVK.a",
            DEPS / f"accesskit/lib/macos/{arch}/static/libaccesskit.a",
            DEPS / f"angle-{arch}-macos/libANGLE.macos.{arch}.a",
        ):
            if not dependency.is_file():
                raise SystemExit(f"Missing macOS template dependency: {dependency}")
        compile_template(
            "macos",
            target,
            arch,
            scons_args,
            "angle=yes",
            "vulkan=yes",
            f"vulkan_sdk_path={MOLTENVK}",
            f"metal={'yes' if arch == 'arm64' else 'no'}",
        )
        binary = directory / f"godot_macos_{target}.{arch}"
        subprocess.run(["strip", "-o", binary, BIN / f"godot.macos.template_{target}.{arch}"], check=True)
        binary.chmod(0o755)
        subprocess.run(["lipo", binary, "-verify_arch", arch], check=True)


def package(directory: Path) -> Files:
    files: Files = {}
    for name in ("Info.plist", "PkgInfo", "Resources/icon.icns", "Resources/PrivacyInfo.xcprivacy"):
        files[f"{CONTENTS}/{name}"] = ROOT / "misc/dist" / CONTENTS / name
    for target in TARGETS:
        for arch in ARCHITECTURES:
            name = f"godot_macos_{target}.{arch}"
            files[f"{CONTENTS}/MacOS/{name}"] = directory / name
    return files


if __name__ == "__main__":
    run("macOS", build, package)
