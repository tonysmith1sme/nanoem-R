# nanoem-R

[![Build Status](https://github.com/tonysmith1sme/nanoem-R/workflows/CI/badge.svg)](https://github.com/tonysmith1sme/nanoem-R/actions) [![License: MPL 2.0](https://img.shields.io/badge/License-MPL%202.0-blue.svg)](https://opensource.org/licenses/MPL-2.0) [![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](https://opensource.org/licenses/MIT)

nanoem-R is a cross-platform application compatible with [MMD (MikuMikuDance)](https://sites.google.com/view/vpvp/).

Based on [nanoem](https://github.com/hkrn/nanoem).

"R" stands for "Refactoring."

- [All Releases](https://github.com/tonysmith1sme/nanoem-R/releases)
- [Usage Manual](https://tonysmith1sme.github.io/nanoem-R_docs/) (Japanese)

## Screenshot

![nanoem-R screenshot](docs/images/application/nanoem-r-preview.png)

## What is the difference between nanoem and nanoem-R?
nanoem-R builds on [nanoem](https://github.com/hkrn/nanoem) with improvements to MMD project compatibility, rendering, and animation editing.

- **MME compatibility.** Most MikuMikuEffect (MME) effects tested on Windows work in nanoem-R, including ray-mmd 1.5.2, ikBokeh, and Particle_Offset_SJ. Particle animations follow the project timeline during playback and video export.
- **Alembic import.** Stream fixed-topology character and cloth animations from Ogawa and legacy HDF5 files, assign textures and MME effects, and relink external caches after moving a project. See the [Alembic import guide](docs/alembic.md) (Chinese).
- **Project loading and diagnostics.** When opening PMM projects, nanoem-R can locate moved assets and restore per-material effect assignments from the accompanying EMM file. The MME log opens automatically to report missing effects and shader compilation errors.
- **Rendering on Windows.** Choose CPU or GPU skinning and select the graphics adapter on multi-GPU systems. Direct3D 11 shares textures and reuses render targets to reduce video memory use.
- **Video export.** The Windows build bundles FFmpeg for H.264 export, with hardware encoding options such as NVENC on supported GPUs.
- **Animation editing.** Improved IK handling fixes [leg shaking](https://nanoem.readthedocs.io/ja/latest/trouble_shooting.html#id12), and refined Bézier interpolation makes camera motion smoother.
- **Font support.** Use system fonts in the interface to display Chinese characters correctly.

## Background and Design Concept

MikuMikuDance (a.k.a MMD) is created on Windows via DirectX9. As such, it's unavailable to run on non-Windows deployment unless you use a virtual machine or emulation layer such as Wine.

nanoem was originally created to address the issue of non-Windows compatibility as well as the possibility it may not work in the future due to Windows reason. It was originally designed for macOS but now it's now designed to run on non-macOS as well and supports ARM CPU such as Apple M1 and RaspberryPi, multiple graphics backends (DirectX11/Metal/OpenGL).

It also has model editing feature similar to PMXEditor's one which allows for some model editing. This was also implemented for the same reason mentioned above.

nanoem is designed to achieve both of the following goals.

* Portability
* Lightweight startup
* Small size

## How to build?

### Prerequisites

- [cmake](https://cmake.org) (>= 3.5)
- C++14 compliant compiler
  - confirmed on Clang and Visual Studio 2017
- [git](https://git-scm.com)
- [ninja-build](https://ninja-build.org/)
  - Optional but recommend on macOS/Linux

### Minimum build instruction

See also [GitHub Action Workflow](.github/workflows/main.yml).

```bash
git submodule update --init --recursive

# needs setting NANOEM_TARGET_COMPILER explicitly when the compiler is clang (default is gcc on Linux)
export NANOEM_TARGET_COMPILER=clang
cmake -P scripts/build.cmake
mkdir out
cd out
cmake -G Ninja ..
cmake --build .

# OpenGL 3.3 Core Profile or higher is required to run on Linux
cd sapp && ./nanoem
```

<details>
<summary>Options Table of scripts/build.cmake</summary>

|Name|Description|
|---|---|
|`NANOEM_TARGET_ARCHITECTURES`|Target architectures to build. The default value is `x86_64` (non macOS) or `ub` (means Universal Binary, macOS).|
|`NANOEM_TARGET_CONFIGURATIONS`|Target configurations for cmake. The default value is `debug;release`.|
|`NANOEM_TARGET_MACOS_VERSION`|Target macOS version. Same as [CMAKE_OSX_DEPLOYMENT_TARGET](https://cmake.org/cmake/help/latest/variable/CMAKE_OSX_DEPLOYMENT_TARGET.html).|
|`NANOEM_TARGET_GENERATOR`|Target generator for cmake. The option will pass as `cmake -G ${NANOEM_TARGET_GENERATOR}`|
|`NANOEM_TARGET_COMPILER`|Target compiler for cmake.|
|`NANOEM_TARGET_TOOLSET`|Target toolset for cmake. The option will pass as `cmake -T {NANOEM_TARGET_TOOLSET}`|
|`NANOEM_MAKE_PROGRAM`|Make program to use for cmake. Same as [CMAKE_MAKE_PROGRAM](https://cmake.org/cmake/help/latest/variable/CMAKE_MAKE_PROGRAM.html).|
|`NANOEM_DISABLE_BUILD_NANOMSG`|Disable building [nanomsg](https://nanomsg.org/).|
|`NANOEM_DISABLE_BUILD_TBB`|Disable building [Threading Building Blocks](https://www.intel.com/content/www/us/en/developer/tools/oneapi/onetbb.html).|
|`NANOEM_ENABLE_BUILD_ICU4C`|Enable building [ICU](https://github.com/unicode-org/icu/). You must run following command `git clone https://github.com/unicode-org/icu/ dependencies/icu` before enabling the option.|
|`NANOEM_ENABLE_BUILD_MIMALLOC`|Enable building [mimalloc](https://github.com/microsoft/mimalloc).|
|`NANOEM_ENABLE_BUILD_SPIRV_TOOLS`|Enable building [SPIRV-Tools](https://github.com/KhronosGroup/SPIRV-Tools).|
|`NANOEM_ENABLE_BUILD_SENTRY_NATIVE`|Enable building [Sentry C/C++ SDK](https://github.com/getsentry/sentry-native).|
|`NANOEM_ENABLE_BUILD_LIBSOUNDIO`|Enable building [libsoundio](http://libsound.io). You must run following command `git clone https://github.com/andrewrk/libsoundio dependencies/libsoundio` before enabling the option.|
|`NANOEM_ENABLE_BUILD_GLFW`|Enable building [GLTF](https://www.glfw.org). You must run following command `git clone https://github.com/glfw/glfw dependencies/libsoundio` before enabling the option.|
|`NANOEM_ENABLE_BUILD_FFMPEG`|Enable building [ffmpeg](http://ffmpeg.org). You must run following command `git clone https://github.com/ffmpeg/ffmpeg dependencies/ffmpeg` before enabling the option.|
|`NANOEM_ENABLE_BUILD_YAMLCPP`|Enable building [yaml-cpp](https://github.com/jbeder/yaml-cpp). You must run following command `git clone https://github.com/jbeder/yaml-cpp dependencies/yaml-cpp` before enabling the option.|

</details>

## Architecture

- [Architecture Document](docs/architecture.rst) (Japanese)
- [MME rendering path, compiler options and validation checklist](docs/mme-render-path.md) (Chinese)

## About License

- nanoem component is licensed under [MIT/X11 License](LICENSE.MIT).
- emapp/win32/macos/glfw/sapp components are licensed under [Mozilla Public License](LICENSE.MPL).

## Contributors

<a href="https://github.com/tonysmith1sme/nanoem-R/graphs/contributors">
  <img src="https://contributors-img.web.app/image?repo=tonysmith1sme/nanoem-R" />
</a>
