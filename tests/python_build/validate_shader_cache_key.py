#!/usr/bin/env python3
"""Checks which engine changes keep the shaders players already have, and which discard them."""

import shutil
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "servers/rendering/renderer_rd"))

import shader_cache_key as key  # noqa: E402


def main():
    with tempfile.TemporaryDirectory() as folder:
        copy = Path(folder)
        files = sorted(f.relative_to(ROOT) for f in {*key._files(ROOT), ROOT / key.DEVICE})
        for file in files:
            (copy / file).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(ROOT / file, copy / file)
        before = key.fingerprint(copy)
        assert before == key.fingerprint(ROOT)
        seen = {before}

        # Every input has its own effect on the key.
        for file in files:
            if file.as_posix() == key.DEVICE:
                continue
            data = (copy / file).read_bytes()
            (copy / file).write_bytes(data + b"\n// changed\n")
            changed = key.fingerprint(copy)
            assert changed not in seen, f"{file} doesn't change the key"
            assert key.get_key("commit", root=copy) == changed, "a changed input kept a verified cache"
            seen.add(changed)
            (copy / file).write_bytes(data.replace(b"\n", b"\r\n"))
            assert key.fingerprint(copy) == before, f"{file}: line endings change the key"
            (copy / file).write_bytes(data)

        # Only the two functions that compile shaders count in the device.
        device = copy / key.DEVICE
        data = device.read_text(encoding="utf-8")
        device.write_text(data + "\n// changed\n", encoding="utf-8")
        assert key.fingerprint(copy) == before
        for name in key.DEVICE_FUNCTIONS:
            start = data.index("{\n", data.index(f"RenderingDevice::{name}(")) + 2
            device.write_text(data[:start] + "\t// changed\n" + data[start:], encoding="utf-8")
            assert key.fingerprint(copy) not in seen, f"{name} doesn't change the key"
            device.write_text(
                data.replace(f"RenderingDevice::{name}(", f"RenderingDevice::{name}_moved("), encoding="utf-8"
            )
            try:
                key.fingerprint(copy)
            except ValueError:
                pass
            else:
                raise AssertionError(f"{name} went missing unnoticed")
        device.write_text(data, encoding="utf-8")

        assert key.get_key("commit", builtin_libraries=False, root=copy) == "commit"
        key.VERIFIED = {before: "older release"}
        assert key.get_key("commit", root=copy) == "older release"
    print(f"Shader cache key: {len(files)} inputs checked")


if __name__ == "__main__":
    main()
