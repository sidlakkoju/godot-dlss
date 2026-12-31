#!/usr/bin/env python3

import plistlib
import shutil
import subprocess
from pathlib import Path

from apple_template import BIN, DEPS, MOLTENVK, ROOT, TARGETS, Files, compile_template, run

XCODE = ROOT / "misc/dist/apple_embedded_xcode"
ACCESSKIT = DEPS / "accesskit/lib/ios/AccessKit.xcframework"
LIBRARIES = ("libgodot", "libgodot_camera")
DEVICE = "ios-arm64"
SIMULATOR = "ios-arm64_x86_64-simulator"


def build(target: str, directory: Path, scons_args: list[str]) -> None:
    if not (ACCESSKIT / "Info.plist").is_file():
        raise SystemExit("Run python misc/scripts/install_accesskit.py first.")
    for simulator in (False, True):
        compile_template(
            "ios",
            target,
            "arm64",
            scons_args,
            f"simulator={'yes' if simulator else 'no'}",
            f"metal={'no' if simulator else 'yes'}",
            f"vulkan={'no' if simulator else 'yes'}",
        )
        suffix = ".simulator" if simulator else ""
        for library in LIBRARIES:
            source = BIN / f"{library}.ios.template_{target}.arm64{suffix}.a"
            subprocess.run(["lipo", source, "-verify_arch", "arm64"], check=True)
            shutil.copyfile(source, directory / source.name)


def package(directory: Path) -> Files:
    files: Files = {}
    for name in (
        "PrivacyInfo.xcprivacy",
        "data.pck",
        "godot_apple_embedded.xcodeproj/project.pbxproj",
        "godot_apple_embedded.xcodeproj/project.xcworkspace/contents.xcworkspacedata",
        "godot_apple_embedded.xcodeproj/xcshareddata/xcschemes/godot_apple_embedded.xcscheme",
        "godot_apple_embedded/godot_apple_embedded-Info.plist",
        "godot_apple_embedded/godot_apple_embedded.entitlements",
        "godot_apple_embedded/export_options.plist",
        "godot_apple_embedded/dummy.cpp",
        "godot_apple_embedded/dummy.h",
        "godot_apple_embedded/dummy.swift",
        "godot_apple_embedded/dylibs/empty",
        "godot_apple_embedded/en.lproj/InfoPlist.strings",
        "godot_apple_embedded/Launch Screen.storyboard",
        "godot_apple_embedded/Images.xcassets/SplashImage.imageset/Contents.json",
        "godot_apple_embedded/Images.xcassets/SplashImage.imageset/splash@2x.png",
        "godot_apple_embedded/Images.xcassets/SplashImage.imageset/splash@3x.png",
    ):
        files[name] = XCODE / name

    for target in TARGETS:
        for library in LIBRARIES:
            framework = f"{library}.ios.{target}.xcframework"
            plist = f"{framework}/Info.plist"
            metadata = plistlib.loads((XCODE / plist).read_bytes())
            for entry in metadata["AvailableLibraries"]:
                entry["SupportedArchitectures"] = ["arm64"]
            files[plist] = plistlib.dumps(metadata, sort_keys=False)
            for identifier, suffix in ((DEVICE, ""), (SIMULATOR, ".simulator")):
                folder = f"{framework}/{identifier}"
                files[f"{folder}/empty"] = XCODE / folder / "empty"
                files[f"{folder}/{library}.a"] = directory / f"{library}.ios.template_{target}.arm64{suffix}.a"

        for name in ("Info.plist", "xros-arm64/empty", "xros-arm64-simulator/empty"):
            placeholder = f"libgodot_camera.visionos.{target}.xcframework/{name}"
            files[placeholder] = XCODE / placeholder

    for framework, simulator, library in (
        (ACCESSKIT, "ios-arm64-simulator", "libaccesskit.a"),
        (MOLTENVK, SIMULATOR, "libMoltenVK.a"),
    ):
        for name in ("Info.plist", f"{DEVICE}/{library}", f"{simulator}/{library}"):
            files[f"{framework.name}/{name}"] = framework / name
    return files


if __name__ == "__main__":
    run("iOS", build, package)
