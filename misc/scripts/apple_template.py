import argparse
import hashlib
import os
import shutil
import subprocess
import tempfile
import zipfile
from collections.abc import Callable
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BIN = ROOT / "bin"
DEPS = BIN / "build_deps"
MOLTENVK = DEPS / "MoltenVK.xcframework"
TARGETS = ("release", "debug")
Files = dict[str, Path | bytes]


def compile_template(platform: str, target: str, arch: str, scons_args: list[str], *flags: str) -> None:
    subprocess.run(
        [
            "scons",
            *scons_args,
            "-j6",
            f"platform={platform}",
            f"target=template_{target}",
            f"arch={arch}",
            "production=yes",
            "dlss=no",
            "accesskit=yes",
            "use_volk=no",
            "redirect_build_objects=no",
            "import_env_vars=DEVELOPER_DIR,ZERO_AR_DATE,SOURCE_DATE_EPOCH",
            *flags,
        ],
        cwd=ROOT,
        env=dict(os.environ, ZERO_AR_DATE="1", SOURCE_DATE_EPOCH="0", PYTHONHASHSEED="0"),
        check=True,
    )


def write_template(output: Path, files: Files) -> None:
    for name, source in files.items():
        if isinstance(source, Path) and not source.stat().st_size and name != "data.pck":
            raise ValueError(f"Empty template file: {source}")
    directories = {f"{parent}/" for name in files for parent in Path(name).parents if parent != Path(".")}
    with zipfile.ZipFile(output, "w") as archive:
        for name in sorted(files.keys() | directories):
            info = zipfile.ZipInfo(name)
            info.create_system = 3
            if name in directories:
                info.external_attr = (0o40755 << 16) | 0x10
                archive.writestr(info, b"")
                continue
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = (0o100755 if "/Contents/MacOS/" in name else 0o100644) << 16
            source = files[name]
            if isinstance(source, bytes):
                archive.writestr(info, source)
            else:
                with source.open("rb") as src, archive.open(info, "w") as dst:
                    shutil.copyfileobj(src, dst)

    digest = hashlib.sha256()
    with output.open("rb") as template:
        for block in iter(lambda: template.read(1024 * 1024), b""):
            digest.update(block)
    print(f"{digest.hexdigest()}  {output.name}")


def run(
    platform: str,
    build: Callable[[str, Path, list[str]], None],
    package: Callable[[Path], Files],
) -> None:
    parser = argparse.ArgumentParser(description=f"Build the {platform} export template. Extra arguments go to SCons.")
    parser.add_argument("output", type=Path, help="Output ZIP, or binaries directory with --build-only.")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--build-only", choices=TARGETS, help="Build one configuration without packaging it.")
    mode.add_argument("--package-only", type=Path, metavar="DIR", help="Use both configurations built in DIR.")
    args, scons_args = parser.parse_known_args()
    if args.build_only:
        args.output.mkdir(parents=True, exist_ok=True)
        build(args.build_only, args.output, scons_args)
    elif args.package_only:
        write_template(args.output, package(args.package_only))
    else:
        BIN.mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(dir=BIN) as directory:
            for target in TARGETS:
                build(target, Path(directory), scons_args)
            write_template(args.output, package(Path(directory)))
