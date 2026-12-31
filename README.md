# godot-dlss

**Godot 4.8 with NVIDIA DLSS support.**

This is a community fork of [Godot Engine](https://github.com/godotengine/godot).
It is not affiliated with, sponsored by or endorsed by NVIDIA or the Godot
Foundation. Please report problems with this fork
[here](https://github.com/sidlakkoju/godot-dlss/issues), not to Godot. Godot's
own README is in [README.godot.md](README.godot.md).

The fork adds DLSS Super Resolution to the Vulkan Forward+ renderer on Windows
and Linux. It takes the place of FSR 2 on supported graphics cards, and
everything else keeps using FSR 2. DLSS is off unless you compile it in and
your project turns it on. Without `dlss=yes` you get a normal Godot build.

There are no binary downloads with DLSS. [Licensing](#licensing) explains why.
Releases can include [Web](#web-export-template) and
[Apple export templates](#ios-and-macos-export-templates) built without NVIDIA code.

## Requirements

To run:

- Windows or Linux on x86_64
- An NVIDIA RTX graphics card with a recent driver
- A project using the Forward+ renderer with the Vulkan driver
- NVIDIA's runtime library next to the executable (the build puts it there)

To build, everything
[Godot needs](https://docs.godotengine.org/en/4.8/engine_details/development/compiling/index.html),
Git, and:

- **Windows:** MSVC. MinGW can't link NVIDIA's library.
- **Linux:** Clang and LLD.

Tested on an RTX 5080 with driver 620.85.02 on Linux. Windows builds are
compiled in CI, which has no GPU.

## Building

Get the source and NVIDIA's DLSS SDK 310.9.16. The script downloads the SDK from
[NVIDIA/DLSS](https://github.com/NVIDIA/DLSS) at a pinned commit. Read
[its license](https://github.com/NVIDIA/DLSS/blob/v310.9.16/LICENSE.txt) first,
since using the SDK means accepting it.

```sh
git clone --branch 4.8-dlss https://github.com/sidlakkoju/godot-dlss.git
cd godot-dlss
python misc/scripts/install_dlss_sdk.py
```

On Linux, build the editor and the export templates with:

```sh
scons platform=linuxbsd target=editor dlss=yes use_llvm=yes linker=lld
scons platform=linuxbsd target=template_debug dlss=yes use_llvm=yes linker=lld
scons platform=linuxbsd target=template_release dlss=yes use_llvm=yes linker=lld
```

On Windows, run these from a Visual Studio developer prompt:

```sh
scons platform=windows target=editor dlss=yes d3d12=no
scons platform=windows target=template_debug dlss=yes d3d12=no
scons platform=windows target=template_release dlss=yes d3d12=no
```

You can leave out `d3d12=no` after installing Godot's Direct3D 12 dependencies.
DLSS still only works with the Vulkan driver.

| Option | Default | Effect |
| --- | --- | --- |
| `dlss` | `no` | Compile in DLSS Super Resolution |
| `dlss_sdk_path` | `bin/build_deps/dlss` | Use an SDK in another folder |
| `dlss_frame_generation` | `no` | Compile in the experimental Frame Generation (Linux only) |

The build leaves these files in `bin/` next to the engine:

- `nvngx_dlss.dll` or `libnvidia-ngx-dlss.so`, the runtime DLSS needs
- `NVIDIA-RTX-SDK-LICENSE.txt`, its license

### Web export template

The fork also has changes that make Web games start faster. The `Web template`
workflow builds the template for GDExtension without threads. To build one
yourself, activate Emscripten 6.0.12 and run:

```sh
python misc/scripts/build_web_template.py web_dlink_nothreads_release.zip
```

The workflow prints the SHA-256 of its file. Yours can differ, because the engine
embeds data that Python compresses, and zlib versions compress differently.

### iOS and macOS export templates

The `iOS template` and `macOS template` workflows publish `ios.zip` and
`macos.zip` as build artifacts. Both include debug and release builds.
The iOS libraries target arm64 devices and arm64 simulators. On macOS, Godot
combines the arm64 and x86_64 executables when you export a Universal app.

To build locally on a Mac, install Xcode 26.5, Python 3.14.10 and SCons 4.11.1.
Install the shared dependencies from the repository root.

```sh
python misc/scripts/install_accesskit.py
misc/scripts/install_moltenvk.sh
```

For iOS, run `python misc/scripts/build_ios_template.py ios.zip`. For macOS,
install ANGLE and build the template.

```sh
python misc/scripts/install_angle.py
python misc/scripts/build_macos_template.py macos.zip
```

Each script prints the SHA-256 of the ZIP. CI packages the same binaries twice
with different file timestamps, compares the archives byte for byte and tests
both export modes with Godot 4.8. The workflow summary includes the commit and
the checksum to use when attaching the ZIP to a release.

## Using DLSS in a project

1. In **Project Settings**, turn on **Advanced Settings**, then
   **Rendering > DLSS > Enabled**.
2. Under **Rendering > Scaling 3D**, set **Mode** to FSR 2.2 and **Scale** to
   `0.6667`.
3. Generate a UUID for **Rendering > DLSS > Project ID** before you release.
4. In your export preset, set **Custom Template** to the template you built.
5. After exporting, copy the runtime library and its license from `bin/` to the
   folder with your game's executable. Godot's exporter doesn't do this for you.

Running the project from the editor uses the runtime in `bin/`. The editor's own
viewports never use DLSS.

DLSS shares the viewport settings of FSR 2, so a graphics menu can switch
between all three methods while the game is running:

```gdscript
const DLSS_SUPER_RESOLUTION = 1

func has_dlss() -> bool:
	return RenderingDevice.dlss_get_status().available & DLSS_SUPER_RESOLUTION

func use_dlss() -> void:
	RenderingDevice.dlss_set_mode(DLSS_SUPER_RESOLUTION)
	_upscale()

func use_fsr2() -> void:
	RenderingDevice.dlss_set_mode(0)
	_upscale()

func use_taa() -> void:
	var viewport := get_viewport()
	viewport.scaling_3d_mode = Viewport.SCALING_3D_MODE_BILINEAR
	viewport.scaling_3d_scale = 1.0
	viewport.use_taa = true

func _upscale() -> void:
	var viewport := get_viewport()
	viewport.use_taa = false
	viewport.scaling_3d_mode = Viewport.SCALING_3D_MODE_FSR2
	viewport.scaling_3d_scale = 0.6667
```

`dlss_get_status()` also reports what was `requested` and what is `active`. Check
`active` to confirm DLSS is really running. The log also says so:

```
[DLSS] Super Resolution Quality dispatched 2560x1440 -> 3840x2160
```

If the same project has to run in a stock Godot build, check
`ClassDB.class_has_method("RenderingDevice", "dlss_get_status")` and use
`ClassDB.class_call_static()`, because a direct call won't compile there.

### When DLSS isn't available

The game keeps running with FSR 2 at the same render size:

- **Not supported** (another vendor, an old card or driver, a missing runtime
  library): `available` is `0` and the log gives the reason, if there is one.
- **A viewport DLSS can't handle** (see [limits](#limits)): that viewport uses
  FSR 2.
- **DLSS fails while running:** the next frame uses FSR 2, and DLSS stays off
  until the game restarts.

Set the environment variable `GODOT_DLSS=0` to launch a game without loading any
of NVIDIA's code, or `GODOT_DLSS=1` to load it in a project that has it off.

## Frame Generation

2× DLSS Frame Generation is **experimental. Don't ship it.** It is not in a
normal `dlss=yes` build. It needs `dlss_frame_generation=yes`, then the
**Experimental Frame Generation** project setting, and then your project has to
ask for it with `dlss_set_mode(3)`, or `2` to use it with FSR 2.

- It has only been tested on Linux with X11 or XWayland and an SDR display.
- Khronos validation reports image layout and write-after-write hazards inside
  NVIDIA's library. They also happen in a small Vulkan program without Godot.
- It adds latency, and there is no Reflex integration to reduce it.
- The interface is excluded from interpolation. Thin or newly uncovered details
  can look soft.

## Limits

- Super Resolution has the Quality mode only, at two thirds of the output size
  on each axis. Other scales use FSR 2.
- One viewport at a time. Others in the same frame use FSR 2.
- No stereo rendering (XR).
- Vulkan only. The Direct3D 12 driver, the Mobile and Compatibility renderers,
  macOS, ARM and 32-bit builds are unaffected by this fork.
- No Ray Reconstruction, DLAA, Multi Frame Generation or Reflex.
- A camera that moves more than 4 meters, turns more than about 32 degrees or
  changes its field of view by more than 3 degrees in one frame counts as a cut
  and restarts the image history.

## How this tracks Godot

`4.8-dlss` is the `4.8-stable` tag with a small stack of commits on top, so
`git log 4.8-stable..4.8-dlss` shows every change. Nearly all of the new code is
in [`drivers/vulkan/dlss`](drivers/vulkan/dlss), and the changes to Godot's own
files are behind `#ifdef DLSS_ENABLED` where they affect behavior.

Each stable Godot release gets its own branch, made by moving the commits onto
its tag. Releases are named after the Godot version they are based on:
`4.8-dlss.1`, `4.8-dlss.2` and so on. Changes that aren't about DLSS belong
[upstream](https://github.com/godotengine/godot).

## Licensing

Godot and the changes in this fork are under the [MIT license](LICENSE.txt).

**NVIDIA's SDK is not.** It has
[its own license](https://github.com/NVIDIA/DLSS/blob/v310.9.16/LICENSE.txt), and
this repository contains no files from it. Building with `dlss=yes` links
NVIDIA's static library into the engine, so the binary includes NVIDIA code.
That license allows distributing the SDK inside an application, not on its own.
It doesn't clearly allow handing out an engine for others to redistribute, so
this project publishes source only. Don't publish `dlss=yes` editors or
templates.

Before you release a game that uses DLSS, read the license yourself. Among other
things, it asks you to credit the SDK and show NVIDIA's marks in the game, and
to notify NVIDIA before a commercial release.

NVIDIA, DLSS and GeForce RTX are trademarks of NVIDIA Corporation. Godot is a
trademark of the Godot Foundation.
