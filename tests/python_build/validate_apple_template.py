#!/usr/bin/env python3

import argparse
import os
import plistlib
import shutil
import subprocess
import tempfile
import zipfile
from pathlib import Path


def check_ios(folder: Path) -> None:
    project = folder / "Test.xcodeproj"
    settings = (project / "project.pbxproj").read_text()
    assert "dummy.cpp in Sources" in settings
    assert (folder / "Test/dummy.cpp").is_file()
    assert (project / "xcshareddata/xcschemes/Test.xcscheme").is_file()
    for name in ("Test", "Test_camera", "MoltenVK", "AccessKit"):
        framework = folder / f"{name}.xcframework"
        assert framework.name in settings, framework
        metadata = plistlib.loads((framework / "Info.plist").read_bytes())
        variants = set()
        for entry in metadata["AvailableLibraries"]:
            if entry["SupportedPlatform"] == "ios":
                variants.add(entry.get("SupportedPlatformVariant", "device"))
                assert "arm64" in entry["SupportedArchitectures"]
                library = framework / entry["LibraryIdentifier"] / entry["LibraryPath"]
                assert library.stat().st_size > 0, library
        assert variants == {"device", "simulator"}, framework


def check_macos(folder: Path) -> None:
    binary = folder / "Test.app/Contents/MacOS/Test"
    assert os.access(binary, os.X_OK)
    description = subprocess.check_output(["file", "-b", binary], text=True)
    assert "arm64" in description and "x86_64" in description, description


def main() -> None:
    parser = argparse.ArgumentParser(description="Test debug and release exports using a Godot 4.8 editor.")
    parser.add_argument("editor", type=Path)
    parser.add_argument("template", type=Path)
    args = parser.parse_args()
    template = args.template.resolve()
    platform = {"ios.zip": "iOS", "macos.zip": "macOS"}[template.name]
    with zipfile.ZipFile(template) as archive:
        assert archive.namelist() == sorted(set(archive.namelist()))
        for entry in archive.infolist():
            assert entry.date_time == (1980, 1, 1, 0, 0, 0), entry.filename
            if "/Contents/MacOS/godot_" in entry.filename:
                assert (entry.external_attr >> 16) & 0o777 == 0o755, entry.filename

    Path("logs").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(dir="logs") as directory:
        root = Path(directory).resolve()
        project = root / "project"
        project.mkdir()
        shutil.copyfile(Path(__file__).resolve().parents[1] / "data/images/icon.png", project / "icon.png")
        (project / "project.godot").write_text("""config_version=5
[application]
config/name="Test"
config/icon="res://icon.png"
run/main_scene="res://main.tscn"
[rendering]
textures/vram_compression/import_etc2_astc=true
""")
        (project / "main.tscn").write_text('[gd_scene format=3]\n\n[node name="Main" type="Node"]\n')
        (project / "export_presets.cfg").write_text(f"""[preset.0]
name="Test"
platform="{platform}"
export_filter="all_resources"
include_filter=""
exclude_filter=""

[preset.0.options]
custom_template/debug="{template}"
custom_template/release="{template}"
application/bundle_identifier="org.example.test"
application/app_store_team_id="XXXXXXXXXX"
application/export_project_only=true
modules/camera=true
privacy/camera_usage_description="Test camera export"
binary_format/architecture="universal"
codesign/codesign=0
""")
        for target in ("debug", "release"):
            folder = root / target
            folder.mkdir()
            output = folder / ("Test.xcodeproj" if platform == "iOS" else "Test.app")
            subprocess.run(
                [args.editor.resolve(), "--headless", "--path", project, f"--export-{target}", "Test", output],
                check=True,
            )
            if platform == "iOS":
                check_ios(folder)
            else:
                check_macos(folder)
            print(f"{platform} {target} export passed")


if __name__ == "__main__":
    main()
