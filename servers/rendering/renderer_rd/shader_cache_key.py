"""Works out which engine builds can share the shaders a player already has on disk.

ShaderRD names each cache folder with a hash of the shader's own source, its defines and
an engine key. The engine key used to be the Git commit, so every update compiled every
shader again, even when the result was the same down to the last byte. The key below is a
hash of the engine files that decide the result and that the folder name doesn't cover
already. Changing any of them starts a new cache.

When unsure, the key is the commit, as before. Metal and Direct3D 12 always add the commit
to their file names (see ShaderRD), because their compilers aren't part of this hash.
"""

import hashlib
import re
from pathlib import Path

# Files, or folders read recursively, that turn GLSL into the bytes in a cache file.
INPUTS = [
    # Expands includes, puts the stages together and writes the cache file.
    "glsl_builders.py",
    "servers/rendering/renderer_rd/shader_rd.cpp",
    "servers/rendering/renderer_rd/shader_rd.h",
    "servers/rendering/shader_include_db.cpp",
    "servers/rendering/shader_include_db.h",
    # GLSL to SPIR-V.
    "modules/glslang",
    "thirdparty/glslang",
    "thirdparty/spirv-headers",
    # Reflection data and the container. The enums in the commons header are stored as numbers.
    "servers/rendering/rendering_device_commons.cpp",
    "servers/rendering/rendering_device_commons.h",
    "servers/rendering/rendering_shader_container.cpp",
    "servers/rendering/rendering_shader_container.h",
    "servers/rendering/renderer_rd/spirv-reflect",
    "thirdparty/spirv-reflect",
    "drivers/vulkan/rendering_shader_container_vulkan.cpp",
    "drivers/vulkan/rendering_shader_container_vulkan.h",
    "thirdparty/misc/smolv.cpp",
    "thirdparty/misc/smolv.h",
    "core/io/compression.cpp",
    "core/io/compression.h",
]
SUFFIXES = {".c", ".cpp", ".glsl", ".h", ".hpp", ".inl", ".py"}

# Built-in includes are added to a shader after its own source was hashed.
SHADERS = "servers/rendering/renderer_rd/shaders"

# The rest of this file changes often and never touches a cache file.
DEVICE = "servers/rendering/rendering_device.cpp"
DEVICE_FUNCTIONS = ["shader_compile_spirv_from_source", "shader_compile_binary_from_spirv"]

# Inputs checked to give the same cache files, byte for byte, as an earlier release whose
# key was its commit. Players keep the cache that release made. Add an entry only after
# comparing the files of both builds.
VERIFIED = {
    # 4.8-dlss.1
    "e169fff3ca62b03b71401c7cbefe6d3c6c17fc63c4f1fe44767893235cce895b": "7a0f5b2917b2650607b53646344bc82333d4c242",
    # The thread that needs a shader helps compile it.
    "4a800a25144e54247a6a9bc4e5eb4e56bee9510b69c9c34a5b1ed16c3f19579c": "7a0f5b2917b2650607b53646344bc82333d4c242",
}


def _read(path):
    # The key must not depend on the line endings of the checkout.
    return path.read_bytes().replace(b"\r\n", b"\n")


def _files(root):
    for name in INPUTS:
        path = root / name
        if path.is_dir():
            yield from (f for f in path.rglob("*") if f.suffix in SUFFIXES or f.name == "SCsub")
        else:
            yield path
    yield from (root / SHADERS).rglob("*_inc.glsl")


def fingerprint(root="."):
    """Hash of every input. Raises if one is missing, so a moved file can't go unnoticed."""
    root = Path(root)
    result = hashlib.sha256()

    def add(name, data):
        result.update(f"{name}\0{len(data)}\0".encode())
        result.update(data)

    for file in sorted(set(_files(root)), key=lambda f: f.relative_to(root).as_posix()):
        add(file.relative_to(root).as_posix(), _read(file))
    device = _read(root / DEVICE).decode("utf-8")
    for name in DEVICE_FUNCTIONS:
        found = re.findall(rf"^[^\s#/][^\n]*\bRenderingDevice::{name}\([^\n]*\{{\n.*?^\}}", device, re.M | re.S)
        if len(found) != 1:
            raise ValueError(f"Expected one {name}() in {DEVICE}, found {len(found)}. Update shader_cache_key.py.")
        add(name, found[0].encode())
    return result.hexdigest()


def get_key(commit, builtin_libraries=True, root="."):
    """The engine key. A system glslang isn't covered by the hash, so it keeps the commit."""
    if not builtin_libraries:
        return commit
    current = fingerprint(root)
    return VERIFIED.get(current, current)


def key_builder(target, source, env):
    from methods import generated_wrapper

    with generated_wrapper(str(target[0])) as file:
        file.write(f'static const char *const SHADER_CACHE_ENGINE_KEY = "{source[0].read()}";\n')
