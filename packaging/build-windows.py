"""Check an x64 Windows toolchain and log a local release build."""

import argparse
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]


def find_kit(base, pattern, required):
    def version(path):
        return tuple(int(n) for n in re.findall(r"\d+", path.relative_to(base).parts[0]))

    for kit in sorted(base.glob(pattern), key=version, reverse=True):
        if all((kit / file).is_file() for file in required):
            return kit


def check_tools(env, skip_bootstrap, report):
    errors = []
    report(f"Python {platform.python_version()} ({platform.machine()}) at {sys.executable}")
    if platform.machine().lower() not in ("amd64", "x86_64") or sys.maxsize <= 2**32:
        errors.append("Use native x64 Windows and a 64-bit Python interpreter.")
    if env.get("VSCMD_ARG_TGT_ARCH") != "x64":
        errors.append("Open x64 Native Tools Command Prompt for VS 2022 or install "
                      "Build Tools with Desktop development with C++.")
    for tool in ("cl", "link", "dumpbin", "lib", "rc", "mt", "cmake", "ctest", "ninja", "git"):
        path = shutil.which(tool + ".exe", path=env["PATH"])
        if not path:
            errors.append(f"Missing {tool}.exe on PATH.")
            continue
        report(f"{tool}: {path}")
        if tool in ("cmake", "ctest"):
            output = subprocess.check_output([path, "--version"], text=True)
            version = re.search(r"version (\d+)\.(\d+)\.(\d+)", output)
            if not version or tuple(map(int, version.groups())) < (3, 22, 1):
                errors.append(f"Update {tool} to 3.22.1 or later.")

    qt_files = ["bin/windeployqt.exe", "lib/Qt6Core.lib"]
    for module in ("Qt6", "Qt6Widgets", "Qt6WebChannel", "Qt6WebEngineWidgets"):
        qt_files.append(f"lib/cmake/{module}/{module}Config.cmake")
    qt = env.get("QT_ROOT_DIR") or find_kit(Path(r"C:\Qt"), "6.*/msvc2022_64", qt_files)
    if qt:
        report(f"Qt: {qt}")
        missing = [name for name in qt_files if not (Path(qt) / name).is_file()]
        if missing:
            errors.append("Incomplete MSVC Qt kit. Missing " + ", ".join(missing))
        env["QT_ROOT_DIR"] = str(qt)
    else:
        errors.append(r"Set QT_ROOT_DIR to an MSVC x64 kit with WebEngine and WebChannel, "
                      r"e.g. C:\Qt\6.10.2\msvc2022_64.")

    vcpkg = Path(env.get("VCPKG_ROOT", ""))
    if (vcpkg / "vcpkg.exe").is_file() and (vcpkg / "scripts/buildsystems/vcpkg.cmake").is_file():
        report(f"vcpkg: {vcpkg}")
    else:
        errors.append("Set VCPKG_ROOT to a vcpkg checkout after running bootstrap-vcpkg.bat.")

    if not skip_bootstrap:
        files = ["Include/vulkan/vulkan.h", "Lib/vulkan-1.lib"]
        sdk = env.get("VULKAN_SDK") or find_kit(Path(r"C:\VulkanSDK"), "*", files)
        if sdk and all((Path(sdk) / file).is_file() for file in files):
            report(f"Vulkan SDK: {sdk}")
            env["VULKAN_SDK"] = str(sdk)
        else:
            errors.append("Install the x64 Vulkan SDK or point VULKAN_SDK at its folder.")
    elif not (ROOT / "build/inference/lib/ggml.lib").is_file():
        errors.append("Run once without --skip-bootstrap to prepare the inference SDK.")
    elif not (ROOT / "build/inference/bin/ggml-cpu-haswell.dll").is_file():
        report("WARNING: The inference SDK predates the AVX2 CPU module. Expression analysis on the CPU "
               "will be several times slower. Run once without --skip-bootstrap to refresh it.")
    return errors


def main(log):
    def report(message):
        print(message, flush=True)
        print(message, file=log, flush=True)

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="Check prerequisites without downloading or building")
    parser.add_argument("--skip-bootstrap", action="store_true", help="Reuse an existing inference SDK")
    parser.add_argument("--smoke", action="store_true", help="Also test the staged app with installed models")
    args = parser.parse_args()
    if sys.platform != "win32":
        report("Run Build-Windows.cmd on Windows x64.")
        return 1
    env = os.environ.copy()
    errors = check_tools(env, args.skip_bootstrap, report)
    if errors:
        for error in errors:
            report("ERROR: " + error)
        report("See the Windows section of 06-Build-and-Compile-Guide.md, then retry.")
        return 1
    report("Windows prerequisite checks passed.")
    if args.check:
        return 0

    overlay = ROOT / "packaging/windows-release"
    env["VCPKG_OVERLAY_TRIPLETS"] = str(overlay / "triplets")
    env["VCPKG_OVERLAY_PORTS"] = str(overlay / "ports")
    env.setdefault("CMAKE_BUILD_PARALLEL_LEVEL", "3")
    env.setdefault("VCPKG_MAX_CONCURRENCY", "3")
    env["CTEST_PARALLEL_LEVEL"] = "1"
    env["PYTHONIOENCODING"] = "utf-8"
    command = [sys.executable, "-u", ROOT / "packaging/build-native.py", *sys.argv[1:]]
    report("Starting release build. The first build downloads and compiles dependencies.")
    if not args.smoke:
        report("Model-dependent tests can skip missing assets. Desktop smoke test disabled.")
    with subprocess.Popen(command, cwd=ROOT, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                          encoding="utf-8", errors="replace") as process:
        for line in process.stdout:
            report(line.rstrip("\r\n"))
    if process.returncode:
        report(f"Build failed (exit {process.returncode}). See the first error above.")
    return process.returncode


if __name__ == "__main__":
    with (ROOT / "windows-build.log").open("a", encoding="utf-8") as log:
        try:
            sys.exit(main(log))
        except (OSError, subprocess.CalledProcessError) as exc:
            print(f"ERROR: {exc}", file=log)
            sys.exit(f"ERROR: {exc}")
