#!/usr/bin/env python3

if __name__ != "__main__":
    raise SystemExit(f'Utility script "{__file__}" should not be used as a module!')

import argparse
import os
import subprocess
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../"))

from misc.utility.color import Ansi, color_print

# Nothing from this SDK may be committed to the repository. After updating the
# version, set the commit the tag points to and test on real hardware.
dlss_version = "310.9.16"
dlss_commit = "9981c6350dc58c0ce21f024fd65e31e851c31689"

parser = argparse.ArgumentParser(description="Download the NVIDIA DLSS SDK, which `scons dlss=yes` builds against.")
parser.add_argument(
    "--platform",
    choices=["linuxbsd", "windows"],
    default="windows" if os.name == "nt" else "linuxbsd",
    help="The platform to download libraries for. Defaults to the current one.",
)
args = parser.parse_args()

# Sync with the default value of `dlss_sdk_path` in `SConstruct`.
root_folder = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../"))
deps_folder = os.path.join(root_folder, "bin", "build_deps")
dlss_folder = os.path.join(deps_folder, "dlss")
lib_folder = "lib/Windows_x86_64" if args.platform == "windows" else "lib/Linux_x86_64"


def git(*arguments):
    return subprocess.check_output(["git", "-C", dlss_folder, *arguments], text=True).strip()


color_print(f"{Ansi.BOLD}NVIDIA DLSS SDK {dlss_version}")
print(f"By using it you accept NVIDIA's license: https://github.com/NVIDIA/DLSS/blob/v{dlss_version}/LICENSE.txt")
if not os.path.isdir(os.path.join(dlss_folder, ".git")):
    os.makedirs(deps_folder, exist_ok=True)
    # Fetch only the headers and one platform's libraries.
    subprocess.run(
        ["git", "clone", "--quiet", "--depth=1", "--filter=blob:none", "--sparse", "-c", "advice.detachedHead=false"]
        + ["--branch", f"v{dlss_version}", "https://github.com/NVIDIA/DLSS.git", dlss_folder],
        check=True,
    )
if git("rev-parse", "HEAD") != dlss_commit:
    sys.exit(f'"{dlss_folder}" is not DLSS SDK {dlss_version}. Delete the folder and run this script again.')
git("sparse-checkout", "set", "include", lib_folder)

color_print(f'{Ansi.GREEN}The DLSS SDK was installed to "{dlss_folder}" successfully!')
color_print(f'{Ansi.GREEN}You can now build Godot with DLSS support by running "scons dlss=yes".')
