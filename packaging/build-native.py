#!/usr/bin/env python3
"""Build, test and stage the desktop with the target OS's native tools."""

import argparse
import csv
import os
from pathlib import Path
import platform
import subprocess
import sys
import tempfile
import time


ROOT = Path(__file__).resolve().parents[1]


def run(title, *args, cwd=ROOT, **kwargs):
    actions = os.environ.get("GITHUB_ACTIONS") == "true"
    print(("::group::" if actions else "== ") + title, flush=True)
    print("+", *args, flush=True)
    started = time.monotonic()
    try:
        subprocess.run(args, cwd=cwd, check=True, **kwargs)
    finally:
        print(f"{title} elapsed {time.monotonic() - started:.1f}s", flush=True)
        if actions:
            print("::endgroup::", flush=True)


def missing_smoke_models():
    # The video check requires both systems to be ready in the installed
    # app. native.cmake stages regular files from the checkout only.
    with (ROOT / "models.tsv").open(encoding="utf-8", newline="") as catalog:
        for group, name, size, *_ in csv.reader(catalog, delimiter="\t"):
            if group in ("vision", "expression"):
                path = ROOT / "models" / name
                if path.is_symlink() or not path.is_file() or path.stat().st_size != int(size):
                    yield name


def smoke(executable, ffmpeg):
    # Test the installed executable with its own UI, helpers and model files.
    # Don't let a source checkout or an active user profile mask staging bugs.
    env = os.environ.copy()
    for key in ("LIE2ME_ROOT", "LIE2ME_MODELS", "QT_PLUGIN_PATH", "QT_QPA_PLATFORM_PLUGIN_PATH",
                "QTWEBENGINEPROCESS_PATH", "QTWEBENGINE_RESOURCES_PATH", "QTWEBENGINE_LOCALES_PATH"):
        env.pop(key, None)
    if platform.system() == "Windows":
        # A Qt or SDK bin directory on PATH can hide an incomplete package.
        windows = Path(os.environ["SYSTEMROOT"])
        env["PATH"] = os.pathsep.join(map(str, (executable.parent, windows / "System32", windows)))
    with tempfile.TemporaryDirectory() as folder:
        profile = Path(folder) / "profile"
        env["LIE2ME_HOME"] = str(profile)
        env["LIE2ME_SMOKE_REPORT"] = "1"
        clip = Path(folder) / "Test clip.mkv"
        run("Generate test video", ffmpeg, "-nostdin", "-v", "error", "-f", "lavfi", "-i",
            "testsrc2=size=320x240:rate=25:duration=3", "-c:v", "ffv1", clip,
            cwd=folder, env=env, timeout=60)
        try:
            run("Launch staged desktop", executable, "--ui-smoke", clip, cwd=folder, env=env, timeout=180,
                stderr=subprocess.STDOUT)
        finally:
            report = profile / "smoke.json"
            if report.is_file():
                print("Desktop checks", report.read_text(encoding="utf-8"), flush=True)
            else:
                print("The desktop did not report its final UI state.", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--qt", type=Path, default=os.environ.get("QT_ROOT_DIR"),
                        help="Qt kit directory containing bin and lib, defaults to QT_ROOT_DIR")
    parser.add_argument("--skip-bootstrap", action="store_true", help="Reuse the staged inference SDK")
    parser.add_argument("--smoke", action="store_true", help="Also run the installed desktop with synthetic video")
    args = parser.parse_args()
    if not args.qt or not (args.qt / "lib/cmake/Qt6").is_dir():
        parser.error("Provide the native Qt kit using --qt or QT_ROOT_DIR.")
    qt = args.qt.resolve()
    system = platform.system()
    if system not in ("Darwin", "Windows"):
        parser.error("On Ubuntu use ./build.sh and ./verify.sh --desktop.")
    if args.smoke:
        missing = list(missing_smoke_models())
        if missing:
            parser.error("--smoke needs baseline files in the checkout's models directory. "
                         "Run packaging/collect-models.py after setup. Missing or invalid files include "
                         + ", ".join(missing))
    work = ROOT / "build" / ("macos" if system == "Darwin" else "windows")
    stage = work / "stage"
    settings = ["-DCMAKE_BUILD_TYPE=Release", "-DBUILD_TESTING=ON"]
    prefixes = [qt]
    tools = [qt / "bin"]
    if system == "Windows":
        vcpkg = Path(os.environ.get("VCPKG_ROOT", ""))
        toolchain = vcpkg / "scripts/buildsystems/vcpkg.cmake"
        if not toolchain.is_file():
            parser.error("Set VCPKG_ROOT to a bootstrapped vcpkg checkout.")
        settings += [f"-DCMAKE_TOOLCHAIN_FILE={toolchain.resolve().as_posix()}",
                     f"-DVCPKG_MANIFEST_DIR={(ROOT / 'packaging').as_posix()}", "-DVCPKG_MANIFEST_MODE=ON",
                     "-DVCPKG_TARGET_TRIPLET=x64-windows"]
        deps = work / "vcpkg_installed/x64-windows"
        tools += [deps / "tools/ffmpeg", deps / "bin", ROOT / "build/inference/bin"]
        exe = stage / "bin/Lie2Me.exe"
        ffmpeg = exe.with_name("ffmpeg.exe")
    else:
        for formula in ("ffmpeg@8", "jpeg-turbo", "openssl@3"):
            prefix = Path(subprocess.check_output(["brew", "--prefix", formula], text=True).strip())
            prefixes.append(prefix)
            tools.append(prefix / "bin")
        settings += ["-DCMAKE_OSX_ARCHITECTURES=arm64", "-DCMAKE_OSX_DEPLOYMENT_TARGET=15.5",
                     f"-DPython3_EXECUTABLE={sys.executable}"]
        exe = stage / "Lie2Me.app/Contents/MacOS/Lie2Me"
        ffmpeg = exe.with_name("ffmpeg")
    if not args.skip_bootstrap:
        run("Prepare inference libraries", sys.executable, ROOT / "packaging/bootstrap-inference.py")
    original = os.environ["PATH"]
    os.environ["PATH"] = os.pathsep.join([str(t) for t in tools] + [original])
    settings.append("-DCMAKE_PREFIX_PATH=" + ";".join(p.as_posix() for p in prefixes))
    run("Configure dependencies and project", "cmake", "-S", ROOT, "-B", work, "-G", "Ninja", *settings)
    run("Compile and link", "cmake", "--build", work, "--parallel", os.environ.get("CMAKE_BUILD_PARALLEL_LEVEL", "4"))
    run("Run native tests", "ctest", "--test-dir", work, "--output-on-failure", "--no-tests=error",
        "--output-junit", work / "ctest.xml")
    # Never let files left by a previous deployment mask a missing dependency.
    # Keep the last working build until the new staging and smoke checks pass.
    with tempfile.TemporaryDirectory(dir=work) as folder:
        new = Path(folder) / "stage"
        run("Stage application", "cmake", "--install", work, "--prefix", new)
        os.environ["PATH"] = original
        if args.smoke:
            smoke(new / exe.relative_to(stage), new / ffmpeg.relative_to(stage))
        if stage.exists():
            previous = Path(tempfile.mkdtemp(prefix="previous-", dir=work)) / "stage"
            stage.rename(previous)
            print("Previous build saved in", previous)
        new.rename(stage)
    print("Built", exe)


if __name__ == "__main__":
    main()
