# Native dependencies

The bundled binaries target x86-64 Linux with the Ubuntu 26.04 system ABI. Windows and Apple silicon use [separate native dependencies](../packaging/INFERENCE.md). Lie2Me uses C++20. Building and running the app with these libraries requires no Python headers or interpreter. The executable uses a relative RUNPATH for the shared libraries in `lib/`. Preserve the library names and symbolic links.

| Component | Interface and source |
| --- | --- |
| MediaPipe Tasks 0.10.32 | `libmediapipe.so` with a version-specific subset of its exported C interface declared in `include/mp_abi.hpp` in the project root |
| CTranslate2 4.9.4 | Whisper C++ API and matching public headers, packaged OpenMP runtime and Christian Rau's half header |
| ONNX Runtime 1.32.0 | Shared library and provider helper with the versioned ORT API 23 C/C++ headers. The runtime supplies this backwards-compatible interface |
| [ggml 1.3.0](https://github.com/ggml-org/ggml/tree/v1.3.0) | FMAE ViT-Large inference with dynamically loaded CPU and Vulkan backends. Selected headers are in `include/ggml/`. [MIT license](licenses/ggml.txt) |
| nlohmann JSON 3.11.3 | Single-header release under `vendor/include` |
| FFmpeg and JPEG | Header files from the matching Ubuntu 26.04 development packages in `ubuntu26/`. Runtime libraries are provided by the OS. The selected SONAMEs are explicit in CMakeLists.txt |
| GTK 3 and WebKitGTK 4.1 | System libraries. The small set of C entry points is declared in `src/desktop.cpp`. The code uses opaque pointers and the native GLib event loop |

License texts and notices are under `licenses/` and embedded in the headers. The speech activity model listed in the catalog comes from the existing faster-whisper assets. Large external weights have separate terms and are described in MODELS.md. Review dependency notices and model terms before redistribution. Replacing individual shared objects without updating headers and checking the ABI can cause runtime failures.

From this directory, use `sha256sum -c SHA256SUMS` to verify the native library files against this build. Use `./setup.sh --check` from the project root to check the model files separately.

## Optional NVIDIA audio acceleration

Whisper uses cuBLAS 12 on supported CUDA devices. The original Ubuntu development environment used the two runtime libraries from NVIDIA's [CUDA 12.9.1 manifest](https://developer.download.nvidia.com/compute/cuda/redist/redistrib_12.9.1.json) under `vendor/local-cuda/`, next to their original license. The verified Linux x86-64 cuBLAS 12.9.1.4 archive has SHA-256 `546addc4a9d82b8f23aa9ba9274b6bc0429a63008a31c759884ac24880796057`.

This optional directory is outside the Git and packaging file lists. If the local copy is absent, Lie2Me looks for the system library. Without a compatible GPU, driver and cuBLAS, Whisper uses CPU INT8. The Vulkan expression model works independently of CUDA. See [audio processing](../AUDIO.md).

## FMAE runtime

Lie2Me loads the backend modules next to `libggml.so.1` and `libggml-base.so.1`. Keep all four libraries together in `vendor/lib/`.

* `libggml-vulkan.so` uses the system Vulkan loader (`libvulkan.so.1`) and the GPU driver's Vulkan implementation. Lie2Me uses the selected GPU class. Automatic tries discrete devices before integrated ones. Each device must report enough available memory for the 1,213,235,228-byte weights plus 384 MiB. Other allocations and driver support can affect whether initialization succeeds.
* `libggml-cpu.so` is the fallback if GPU initialization fails. The bundled x86-64 module requires SSE4.2, F16C, FMA, BMI2 and AVX2. Set `LIE2ME_FMAE_CPU=1` to bypass GPU initialization. Unset the variable to restore automatic selection.
* MobileFaceNet uses ONNX Runtime. It remains available with Face & body tracking when FMAE is off or cannot run.

## Reproducing the ggml build

The locally built [v1.3.0 source archive](https://github.com/ggml-org/ggml/archive/refs/tags/v1.3.0.tar.gz) had SHA-256 `23607509b44d9a6ced6f0ebfbc19505c014a47395e8edd1082b1a9fc61322832`. The original build used GCC 15.2, CMake, Ninja, Vulkan headers 1.4.341 and `glslc`. Rebuilding the upstream shader tools separately uses their own build dependencies, including a Python 3 interpreter for code generation.

Run these commands from the ggml source tree to build into a separate staging directory.

    cmake -S . -B out -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_INSTALL_PREFIX="$PWD/runtime" -DBUILD_SHARED_LIBS=ON \
      -DGGML_BACKEND_DL=ON -DGGML_CPU=ON -DGGML_NATIVE=OFF \
      -DGGML_SSE42=ON -DGGML_F16C=ON -DGGML_FMA=ON -DGGML_BMI2=ON \
      -DGGML_AVX=ON -DGGML_AVX2=ON -DGGML_AVX512=OFF \
      -DGGML_VULKAN=ON -DGGML_VULKAN_SHADERC_SHARED=OFF \
      -DGGML_BLAS=OFF -DGGML_OPENMP=OFF -DGGML_LLAMAFILE=OFF \
      -DGGML_BUILD_EXAMPLES=OFF -DGGML_BUILD_TESTS=OFF
    cmake --build out
    cmake --install out

The core shared objects and symlinks come from `runtime/lib/`. The backend modules come from `runtime/bin/`. Match the headers to the same build, verify inference on each device, and refresh `SHA256SUMS` when replacing binaries.

## Shader tools and notices

The Vulkan module statically links Shaderc and its compiler dependencies. ggml pins their sources and hashes in [sources.json](https://github.com/ggml-org/ggml/blob/v1.3.0/src/ggml-vulkan/cmake/shaderc/sources.json). The following files reproduce the upstream licenses.

| Component and revision | Notices |
| --- | --- |
| Google [Shaderc](https://github.com/google/shaderc/tree/b64fd42c4a2a9d501c47aca5d3571f7673a5e9cc) | [Apache 2.0](licenses/shaderc.txt) |
| Khronos [glslang](https://github.com/KhronosGroup/glslang/tree/e1b562a8bed273a02f30b59b66a5d499793cede5) | [Licenses](licenses/glslang.txt) and [copyright notices](licenses/glslang-notices.txt) |
| Khronos [SPIRV-Tools](https://github.com/KhronosGroup/SPIRV-Tools/tree/ef96ed763b43b59b33b31b362f09a02b729fa1c9) | [Apache 2.0](licenses/spirv-tools.txt) |
| Khronos [SPIRV-Headers](https://github.com/KhronosGroup/SPIRV-Headers/tree/04fd3caa1e8267e4d95c806cad901181728e1006) | [Upstream license notices](licenses/spirv-headers.txt) |

The Vulkan headers used at build time carry copyright 2015–2026 The Khronos Group Inc. under [Apache 2.0](licenses/shaderc.txt). The ggml CPU module includes YaRN code credited to Jeffrey Quesnelle and Bowen Peng, copyright 2023, under the [MIT license](licenses/ggml.txt).
