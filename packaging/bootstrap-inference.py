#!/usr/bin/env python3
"""Stage native inference libraries for Lie2Me on Windows x64 or Apple silicon."""

import argparse
import hashlib
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import sys
from urllib.request import urlopen
from zipfile import ZipFile


ROOT = Path(__file__).resolve().parents[1]
# Only extract the named native libraries. No Python package is installed or
# imported. Keep the versions in sync with vendor/include and include/mp_abi.hpp.
WHEELS = {
    "Windows": {
        "mediapipe": (
            "fe/63/c9172142521fc334fa891be9ef6259a3790502041b395127d63755cb3f0b/"
            "mediapipe-0.10.32-py3-none-win_amd64.whl",
            "438d98977a4e1b0f88070ad16537a328912f847ce9debf236da047b0b483cbfd",
            ["mediapipe/tasks/c/libmediapipe.dll"],
        ),
        "ctranslate2": (
            "e9/43/f99317f20f99afb3a59f96878987d9ef17693c5e1fbbe98e15cb389785f2/"
            "ctranslate2-4.9.4-cp311-cp311-win_amd64.whl",
            "db6ab30a7a1e4d89c65d1fb5f47be029e63b362266e1cdc0fc59149ec39cc735",
            ["ctranslate2/ctranslate2.dll", "ctranslate2/libiomp5md.dll"],
        ),
        "onnxruntime": (
            "07/ff/c797464da311c580ec477077a5c65d7841599a46c35392b5978c0a5ae9a4/"
            "onnxruntime-1.32.0-cp311-cp311-win_amd64.whl",
            "d7e0c45cc5f456ad7805e6dd256a7662736cda9c2fd17becae194eb3c2f6df72",
            ["onnxruntime/capi/onnxruntime.dll", "onnxruntime/capi/onnxruntime_providers_shared.dll"],
        ),
    },
    "Darwin": {
        "mediapipe": (
            "24/d9/ca1be234911c76ccd87a9e0d8210394153cb6ad9b5da65a231aff8769d6f/"
            "mediapipe-0.10.32-py3-none-macosx_11_0_arm64.whl",
            "b62178b7585e0bb8789075c43bbb3e352fbc4a8f765797fded509f86a098b29b",
            ["mediapipe/tasks/c/libmediapipe.dylib"],
        ),
        "ctranslate2": (
            "e5/d6/0d2d397db59560dd03a94ed103de70cf48436c922bd45d429cadebe64e16/"
            "ctranslate2-4.9.4-cp311-cp311-macosx_11_0_arm64.whl",
            "c4531b1c5f0e38c050178bb960e4861aee606c4c75f41008fa0681396cfe173c",
            ["ctranslate2/.dylibs/libctranslate2.4.9.4.dylib"],
        ),
        "onnxruntime": (
            "b7/5d/50be370b540a6cb9ea173503f5418e8315dfe5757400ad7720542d348b94/"
            "onnxruntime-1.32.0-cp311-cp311-macosx_14_0_arm64.whl",
            "366b9e53d07812cc5c92822cecf7563b76a8a0f32ba3bb8dd232a206ac3bcb6c",
            ["onnxruntime/capi/libonnxruntime.1.32.0.dylib"],
        ),
    },
}


def download(url, digest, path):
    if path.is_file() and hashlib.sha256(path.read_bytes()).hexdigest() == digest:
        return path
    print(f"Fetching {path.name}", flush=True)
    with urlopen(url, timeout=90) as response:
        contents = response.read()
    if hashlib.sha256(contents).hexdigest() != digest:
        raise RuntimeError(f"SHA-256 mismatch for {path.name}")
    path.write_bytes(contents)
    return path


def import_library(dll, output, work):
    # Preserve MSVC's decorated C++ names, including the transformer layers.
    listing = subprocess.check_output(["dumpbin.exe", "/nologo", "/exports", dll]).decode("ascii", "replace")
    names = re.findall(r"^[ \t]*\d+[ \t]+[0-9a-f]+[ \t]+[0-9a-f]+[ \t]+(\S+)",
                       listing, re.MULTILINE | re.IGNORECASE)
    if not names:
        raise RuntimeError(f"No named exports found in {dll}")
    definition = work / dll.with_suffix(".def").name
    definition.write_text(f'LIBRARY "{dll.name}"\nEXPORTS\n' + "\n".join(names) + "\n", encoding="ascii")
    subprocess.run(["lib.exe", "/nologo", "/machine:x64", f"/def:{definition}", f"/out:{output}"],
                   cwd=work, check=True)


def install_wheels(system, prefix, work):
    for name, (location, digest, members) in WHEELS[system].items():
        path = download("https://files.pythonhosted.org/packages/" + location, digest, work / Path(location).name)
        with ZipFile(path) as wheel:
            if system == "Windows":
                for member in members:
                    (prefix / "bin" / Path(member).name).write_bytes(wheel.read(member))
                import_library(prefix / "bin" / Path(members[0]).name, prefix / "lib" / f"{name}.lib", work)
            else:
                dylib = prefix / "lib" / f"lib{name}.dylib"
                dylib.write_bytes(wheel.read(members[0]))
                # The wheel install names include /DLC/... and libmediapipe_source.so.
                subprocess.run(["install_name_tool", "-id", "@rpath/" + dylib.name, dylib], check=True)
                subprocess.run(["codesign", "--force", "--sign", "-", dylib], check=True)


def install_ggml(system, prefix, work):
    source = work / "ggml-1.3.0"
    archive = download("https://codeload.github.com/ggml-org/ggml/tar.gz/refs/tags/v1.3.0",
                       "23607509b44d9a6ced6f0ebfbc19505c014a47395e8edd1082b1a9fc61322832",
                       work / "ggml-1.3.0.tar.gz")
    subprocess.run(["cmake", "-E", "tar", "xzf", archive], cwd=work, check=True)
    out = work / "out"
    options = ["-DCMAKE_BUILD_TYPE=Release", f"-DCMAKE_INSTALL_PREFIX={prefix}", "-DBUILD_SHARED_LIBS=ON",
               "-DGGML_NATIVE=OFF", "-DGGML_CPU=ON", "-DGGML_OPENMP=OFF", "-DGGML_BLAS=OFF",
               "-DGGML_BUILD_TESTS=OFF", "-DGGML_BUILD_EXAMPLES=OFF"]
    if system == "Windows":
        # A loadable Vulkan backend lets the app start without a Vulkan driver.
        options += ["-DGGML_BACKEND_DL=ON", "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreadedDLL"]
        # Keep the portable DLL. Build only ggml's AVX2 variant in a second
        # tree so we don't compile every x86 backend or rebuild Vulkan.
        cpu = work / "cpu"
        subprocess.run(["cmake", "-S", source, "-B", cpu, "-G", "Ninja", *options,
                        "-DGGML_CPU_ALL_VARIANTS=ON", "-DGGML_VULKAN=OFF"], check=True)
        subprocess.run(["cmake", "--build", cpu, "--target", "ggml-cpu-haswell"], check=True)
        shutil.copy2(cpu / "bin/ggml-cpu-haswell.dll", prefix / "bin")
        options += ["-DGGML_VULKAN=ON", "-DGGML_AVX=OFF", "-DGGML_AVX2=OFF",
                    "-DGGML_BMI2=OFF", "-DGGML_SSE42=OFF"]
    else:
        options += ["-DGGML_METAL=ON", "-DGGML_METAL_EMBED_LIBRARY=ON", "-DGGML_BACKEND_DL=OFF",
                    "-DCMAKE_OSX_ARCHITECTURES=arm64", "-DCMAKE_OSX_DEPLOYMENT_TARGET=15.5",
                    "-DCMAKE_INSTALL_NAME_DIR=@rpath", "-DCMAKE_INSTALL_RPATH=@loader_path"]
    subprocess.run(["cmake", "-S", source, "-B", out, "-G", "Ninja", *options], check=True)
    subprocess.run(["cmake", "--build", out], check=True)
    subprocess.run(["cmake", "--install", out], check=True)
    if system == "Windows":
        for name in ("ggml.dll", "ggml-base.dll", "ggml-cpu.dll", "ggml-cpu-haswell.dll", "ggml-vulkan.dll"):
            if not (prefix / "bin" / name).is_file():
                raise RuntimeError(f"Missing ggml runtime {name}")
    else:
        for name in ("ggml", "ggml-base", "ggml-cpu", "ggml-metal"):
            library = (prefix / "lib" / f"lib{name}.dylib").resolve(strict=True)
            subprocess.run(["codesign", "--force", "--sign", "-", library], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--prefix", type=Path, default=ROOT / "build" / "inference")
    args = parser.parse_args()
    system, arch = platform.system(), platform.machine().lower()
    if system == "Windows" and arch in ("amd64", "x86_64") and sys.maxsize > 2**32:
        tools = ["cl.exe", "dumpbin.exe", "lib.exe"]
        if os.environ.get("VSCMD_ARG_TGT_ARCH") != "x64":
            parser.error("Open an x64 Native Tools Command Prompt for Visual Studio.")
    elif system == "Darwin" and arch == "arm64":
        tools = ["install_name_tool", "codesign"]
    else:
        parser.error("Use native Windows x64 or Apple silicon Python. Ubuntu uses the bundled vendor/lib.")
    for command in ("cmake", "ninja", *tools):
        if not shutil.which(command):
            parser.error(f"Missing {command}. See packaging/INFERENCE.md.")
    os.environ.setdefault("CMAKE_BUILD_PARALLEL_LEVEL", "4")
    prefix = args.prefix.resolve()
    work = prefix / "work"
    for directory in (work, prefix / "lib", prefix / "bin"):
        directory.mkdir(parents=True, exist_ok=True)
    install_wheels(system, prefix, work)
    install_ggml(system, prefix, work)
    print(f"Native inference libraries installed in {prefix}")


if __name__ == "__main__":
    main()
