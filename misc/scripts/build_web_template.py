#!/usr/bin/env python3

if __name__ != "__main__":
    raise SystemExit(f'Utility script "{__file__}" should not be used as a module!')

import argparse
import hashlib
import os
import subprocess
import sys
import zipfile

parser = argparse.ArgumentParser(
    description="Build the Web export template for GDExtension without threads, with the settings of Godot's own "
    "releases. Needs the Emscripten version in `.github/workflows/web_template.yml`. Extra arguments go to SCons."
)
parser.add_argument("output", help="Where to write the template, for example web_dlink_nothreads_release.zip.")
args, scons_args = parser.parse_known_args()

root_folder = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../"))
built = os.path.join(root_folder, "bin", "godot.web.template_release.wasm32.nothreads.dlink.zip")
expected = [
    "godot.audio.position.worklet.js",
    "godot.audio.worklet.js",
    "godot.html",
    "godot.js",
    "godot.offline.html",
    "godot.service.worker.js",
    "godot.side.wasm",
    "godot.wasm",
]

subprocess.run(
    [
        "scons",
        "platform=web",
        "target=template_release",
        "production=yes",
        "dlink_enabled=yes",
        "threads=no",
        "redirect_build_objects=no",
        *scons_args,
    ],
    cwd=root_folder,
    check=True,
)

with zipfile.ZipFile(built) as archive:
    files = {name: archive.read(name) for name in sorted(archive.namelist())}
if list(files) != expected:
    sys.exit(f"Unexpected files in the template: {list(files)}")

# SCons stores when each file was built. Leave that out, so that CI builds the same file from the same commit again.
with zipfile.ZipFile(args.output, "w") as archive:
    for name, data in files.items():
        info = zipfile.ZipInfo(name)
        info.compress_type = zipfile.ZIP_DEFLATED
        info.external_attr = 0o644 << 16
        archive.writestr(info, data)
        print(f"{hashlib.sha256(data).hexdigest()}  {name}")

with open(args.output, "rb") as file:
    print(f"{hashlib.sha256(file.read()).hexdigest()}  {os.path.basename(args.output)}")
