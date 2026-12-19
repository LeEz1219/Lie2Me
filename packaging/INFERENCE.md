# Native inference libraries for Windows and Apple silicon

Run the bootstrap once on each target before configuring the desktop build.
Ubuntu already has a separate [native library set](../vendor/README.md).
This step prepares the inference engines. The desktop build also needs Qt,
FFmpeg, JPEG, OpenSSL and the model files described in the [README](../README.md).

Use CMake 3.22.1 or later, Ninja and a native 64-bit Python 3.10 or later.
Python runs the build helper only. The desktop uses the C++ libraries directly.

## Windows x64

Install Visual Studio 2022 with Desktop development with C++, a Windows SDK,
and a current [Vulkan SDK](https://vulkan.lunarg.com/sdk/home#windows).
Open an **x64 Native Tools Command Prompt** after installing the SDK. From
the project root run

    python packaging/bootstrap-inference.py

Use the MSVC Release configuration with the dynamic CRT (`/MD`). The script
uses DUMPBIN and [LIB /DEF](https://learn.microsoft.com/en-us/cpp/build/reference/working-with-import-libraries-and-export-files)
to make import libraries under `build/inference/lib`. Preserve the original
DLL names under `build/inference/bin` when copying them beside `lie2me.exe`.
These include the Intel OpenMP runtime for CTranslate2 and the separately
loaded ggml CPU and Vulkan backends. The Windows bootstrap builds both
`ggml-cpu.dll` (portable x64) and `ggml-cpu-haswell.dll` (AVX2). Windows
must report AVX2 support and ggml must accept the processor features before
the faster module runs. If it cannot load, the portable module remains
available. Refresh older SDKs by running the bootstrap again. Cached builds
should key both `bin` and `lib` on the bootstrap script's contents.

A graphics driver with Vulkan support
is needed for GPU expression analysis. The CPU backend works without a
Vulkan loader. NVIDIA Whisper acceleration additionally uses cuBLAS 12
(`cublas64_12.dll` and its dependencies).

## macOS on Apple M-series

Use macOS 15.6 or later with [Xcode 26](https://developer.apple.com/documentation/xcode-release-notes/xcode-26-release-notes)
or newer and the command line tools to build with C++20 `std::jthread`.
The MediaPipe dylib specifies macOS 15.5 as its minimum in `LC_BUILD_VERSION`.
Use an arm64 terminal and Python installation. From the project root run

    python3 packaging/bootstrap-inference.py

The script builds ggml with CPU and Metal registered at link time and embeds
the Metal shader sources. It changes the wheel libraries' install names to
`@rpath` and signs the dylibs for local development. Keep all the
`build/inference/lib/*.dylib` files together, preserving ggml's versioned
links. The executable needs an rpath to that directory or to its packaged
Frameworks directory. Distribution signing and notarization are separate.

## Reproducing the build

The [bootstrap](bootstrap-inference.py) checks SHA-256 for every downloaded
archive before extraction and reuses verified downloads under
`build/inference/work`. An optional `--prefix PATH` changes the entire
staging directory. Pass the same path to CMake with `-DINFERENCE_ROOT=PATH`.
Use a short path on Windows for nested shader compiler
builds. Set `CMAKE_BUILD_PARALLEL_LEVEL` to adjust the default of four jobs.

| Library | Pinned source | Interface used by Lie2Me |
| --- | --- | --- |
| [MediaPipe 0.10.32](https://pypi.org/project/mediapipe/0.10.32/#files) | Native Tasks library from each platform wheel | [C declarations](../include/mp_abi.hpp) |
| [CTranslate2 4.9.4](https://pypi.org/project/ctranslate2/4.9.4/#files) | Platform wheel's separate C++ library | Matching [C++ headers](../vendor/include/ctranslate2) for Whisper and the visual decoder |
| [ONNX Runtime 1.32.0](https://pypi.org/project/onnxruntime/1.32.0/#files) | Platform wheel's native runtime | [C API 23](../vendor/include/onnxruntime_c_api.h) |
| [ggml 1.3.0](https://github.com/ggml-org/ggml/tree/v1.3.0) | Source build with CPU plus the platform GPU backend | Matching [ggml headers](../vendor/include/ggml) |

The first Windows build also downloads Shaderc and its own dependencies
using [ggml's pinned manifest](https://github.com/ggml-org/ggml/blob/v1.3.0/src/ggml-vulkan/cmake/shaderc/sources.json).
Keep the [dependency notices](../vendor/licenses) and review the terms for
the platform runtimes and [model files](../MODELS.md) before redistribution.
