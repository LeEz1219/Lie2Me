# 06 · Download, build and troubleshoot Lie2Me v0.1.2

A **checkout** is the folder Git creates with the app's source code. A **compiler** turns the code into a program for your computer. A **build** also prepares the other libraries the program needs. **CTest** runs small checks on that build. A **desktop smoke test** opens the installed app with a short generated file and checks that it reaches its summary. You can do that without turning on a camera or microphone.

## Choose a path

| Your computer | Start here | Program to open after a build |
| --- | --- | --- |
| Ubuntu 26.04, 64-bit Intel or AMD | [Ubuntu](#ubuntu) | `./run.sh` from the checkout |
| 64-bit Windows on Intel or AMD | [Windows](#windows) | `build\windows\stage\bin\Lie2Me.exe` |
| Apple M-series Mac | [macOS](#macos) | `build/macos/stage/Lie2Me.app` |

These instructions target the native desktop. The engine is C++20. Qt displays the local interface on Windows and macOS. Ubuntu uses GTK and WebKitGTK. You do not need a server, Node.js or a Python environment to **run** the installed app. Python on Windows and macOS is a **build** tool.

**Before you start**

1. Read [model terms and credits](MODELS.md). The lip reader is restricted to non-commercial research. This guide defaults to the ten files used for tracking, expression and audio. Add the five visual speech files only if your intended use qualifies.
2. Use an ordinary local folder on a disk with ample free space. The complete set of model files is about 1.65 GB. Preparing FMAE can temporarily require about 5 GB by itself. Compilers, Qt, caches, duplicate staging folders and SDKs need substantially more. Avoid synchronized or network folders during builds.
3. Use one section below. Run commands in order, one block at a time. If a command fails, stop at its **first** error and see [troubleshooting](#troubleshooting). A later missing-file error may simply mean an earlier command failed.
4. The first setup needs internet access to retrieve dependencies and models. A Git checkout contains the [catalog](models.tsv), without the large weights. A build can start with missing models. Install them before judging accuracy or performance. The [user guide](04-User-Guide.md) explains the controls and privacy considerations.
5. If you already have this release in a folder with `CMakeLists.txt`, `src` and `packaging`, skip the clone step. Keep that folder separate from the default `Lie2Me` profile directory in your home folder. Never use your profile directory as scratch space.

## Ubuntu

### 1. Confirm the system

Open Terminal with **Ctrl+Alt+T** and run

```bash
. /etc/os-release
printf '%s\n' "$PRETTY_NAME"
uname -m
lscpu
```

Look for Ubuntu 26.04 and `x86_64`. The packaged x86-64 CPU backend for FMAE expects AVX2, FMA, F16C, SSE4.2 and BMI2. Earlier Ubuntu releases can have different FFmpeg or system library versions. Do not symlink an older library to a newer version number. See [native dependency notes](vendor/README.md).

### 2. Install tools and system libraries

These commands use Ubuntu's package manager. Check the list before accepting the installation. Your password may appear blank as you type. Run the build itself as your regular user.

```bash
sudo apt update
sudo apt install git build-essential cmake ninja-build pkg-config curl ca-certificates \
  libglib2.0-dev libssl-dev libudev-dev linux-libc-dev \
  libgtk-3-0t64 libwebkit2gtk-4.1-0 libjavascriptcoregtk-4.1-0 \
  libjpeg-turbo8 ffmpeg libavcodec62 libavformat62 libavutil60 \
  libswresample6 libswscale9 pulseaudio-utils libvulkan1
```

The [Ubuntu FFmpeg package](https://packages.ubuntu.com/resolute/ffmpeg) provides the command-line tool. The development headers used here are in `vendor/ubuntu26`. A GPU also needs a working graphics driver. The CPU fallback can run without a discrete card.

### 3. Download, verify and build

```bash
mkdir -p "$HOME/src"
cd "$HOME/src"
git clone https://github.com/LeEz1219/Lie2Me.git
cd Lie2Me
git rev-parse --short HEAD
(cd vendor && sha256sum --check --strict SHA256SUMS)
./setup.sh --without-lips
./run.sh --version
```

Expect the library checks to print `OK` and the version to read `Lie2Me v0.1.2 C++20`. Setup retrieves missing model files, checks their sizes and SHA-256 digests, converts the expression checkpoint locally and calls `build.sh`. A normal incremental build with the models already present needs only `./build.sh`. For an offline build with no models yet, that same command compiles the app, and **Model setup** can install assets later.

### 4. Test and open

```bash
./setup.sh --check --without-lips
./verify.sh --without-lips --desktop
./run.sh
```

Use a terminal in your graphical session for the desktop test. It uses X11 or XWayland. On a machine with no desktop use `./verify.sh --without-lips` and test the interface later. Verification runs up to ten named CTest suites, checks the desktop title, reports devices and exercises synthesized speech. The optional desktop check loads generated audio in a temporary profile. If the speech check fails, examine `ffmpeg -filters 2>&1 | grep flite`.

For an eligible research installation, run `./setup.sh` to prepare all 15 files, then `./verify.sh --desktop`. If you want just the weights, run `./setup.sh --models-only`. Existing files with unexpected digests are left in place so that you can inspect or move them first.

### 5. Optional local package

With all 15 assets verified, `./packaging/build-deb.sh` creates an amd64 Debian package in the parent directory. Inspect it with `dpkg-deb --info ../lie2me_0.1.2_amd64.deb`. Use `./packaging/build-archive.sh` for a source and Ubuntu runtime archive. Both include model files. Check all redistribution terms before sharing either. The working checkout and the installed package are separate copies.

## Windows

### First build from a local source folder

Extract the entire Windows source archive into a short, writable location such as `C:\src`. If you already have a checkout containing [Build-Windows.cmd](Build-Windows.cmd), use it directly. Double-click **Build-Windows.cmd** to locate the x64 Visual Studio tools, check the prerequisites below and run the faster release build. The launcher downloads dependencies during the build. Install any missing tools using steps 1 and 3, then run it again. You can skip the clone command in step 2 if you have the source.

To check the setup without downloading or compiling, run the following from PowerShell in the source folder.

```powershell
.\Build-Windows.cmd --check
```

The launcher looks for an MSVC kit under `C:\Qt` and a bootstrapped vcpkg beside the source folder, under `C:\src\vcpkg` or under `C:\vcpkg`. If you installed these elsewhere, set the paths in PowerShell and launch from the same window.

```powershell
$env:QT_ROOT_DIR = 'D:\Qt\6.10.2\msvc2022_64'
$env:VCPKG_ROOT = 'D:\tools\vcpkg'
.\Build-Windows.cmd
```

Open `build\windows\stage\bin\Lie2Me.exe` after the final `Built` line. A first build can pass without model weights. Follow step 5 to exercise inference and the installed UI. For the same release settings use `.\Build-Windows.cmd --skip-bootstrap --smoke` after collecting the models.

Each launch replaces **windows-build.log** in the source folder. If it fails, save this file before retrying. The log includes local paths and tool output. Review it before sharing. For a manual build or to compile FFmpeg from source, use steps 1–4 below in a separate, fresh build tree.

### 1. Install prerequisites

In **Settings → System → About**, check that the system type is x64. This build uses x64 native libraries and Microsoft's toolchain. Install the following from their publishers.

1. [Git for Windows](https://git-scm.com/download/win).
2. [Visual Studio 2022 or its Build Tools](https://visualstudio.microsoft.com/downloads/) with **Desktop development with C++**, the MSVC v143 x64 toolset and a Windows SDK. The editor alone is insufficient.
3. [64-bit Python](https://www.python.org/downloads/windows/) 3.10 or later, [CMake](https://cmake.org/download/) 3.22.1 or later and [Ninja](https://ninja-build.org/). Enable the installers' PATH options where offered. Python 3.12 is a suitable choice.
4. The [Vulkan SDK](https://vulkan.lunarg.com/sdk/home#windows). The build uses its headers and import library to compile the optional compute backend, including on a machine where inference later runs on CPU.
5. Using the [Qt installer](https://doc.qt.io/qt-6/qt-online-installation.html), choose the desktop **MSVC 2022 64-bit** kit. The commands below use Qt 6.10.2. Select Qt WebEngine, WebChannel, Positioning, Shader Tools and SVG support. Prefer one complete kit. Mixing MinGW libraries with MSVC objects can cause link failures.

### 2. Open the correct terminal and download

Open **x64 Native Tools Command Prompt for VS 2022** from Start. Use that prompt for all Windows blocks below. They use Command Prompt syntax. Replace the Qt path if you installed a different kit. Choose a short writable path such as `C:\src` to leave room for nested build folders.

```bat
echo %VSCMD_ARG_TGT_ARCH%
where cl
where dumpbin
where lib
where git
where cmake
where ninja
python --version
echo %VULKAN_SDK%
"%SystemRoot%\System32\curl.exe" --version
if not exist C:\src mkdir C:\src
cd /d C:\src
git clone https://github.com/LeEz1219/Lie2Me.git
cd Lie2Me
git rev-parse --short HEAD
```

Expect `x64` from the first command. Each `where` should print a path. If `python` opens the Store, install a real 64-bit Python distribution, reopen the developer prompt and try again.

### 3. Prepare vcpkg

[vcpkg](https://learn.microsoft.com/en-us/vcpkg/get_started/get-started) installs compatible native libraries. Skip the first two lines if you already have a bootstrapped checkout. Adjust the third line to its actual location.

```bat
git clone https://github.com/microsoft/vcpkg.git C:\src\vcpkg
call C:\src\vcpkg\bootstrap-vcpkg.bat -disableMetrics
set "VCPKG_ROOT=C:\src\vcpkg"
set "QT_ROOT_DIR=C:\Qt\6.10.2\msvc2022_64"
dir "%QT_ROOT_DIR%\lib\cmake\Qt6"
```

These settings apply to this terminal. Reapply the `set` commands when opening a new prompt.

### 4. Choose one dependency path and build

**Faster release build.** The following two settings use the [release-only triplet](packaging/windows-release/triplets/x64-windows.cmake) and an [optional FFmpeg port](packaging/windows-release/ports/ffmpeg/portfile.cmake). The port verifies a fixed SHA-512 for the [shared LGPL Windows build of FFmpeg](https://github.com/FFmpeg-Builds/FFmpeg-Builds/releases/tag/autobuild-2026-11-30-12-45). The publisher keeps the last build of each month for two years and other builds for 14 days, so pin a month-end build when updating it. It avoids compiling FFmpeg twice. These settings affect vcpkg in this prompt, so use a dedicated terminal.

```bat
set "VCPKG_OVERLAY_TRIPLETS=%CD%\packaging\windows-release\triplets"
set "VCPKG_OVERLAY_PORTS=%CD%\packaging\windows-release\ports"
```

**Standard source build.** To have vcpkg compile the libraries from the pinned [manifest](packaging/vcpkg.json), skip the two overlay settings in a fresh prompt. Expect a substantially longer first build. Choose the approach before creating the build directory.

For either path, run from `C:\src\Lie2Me`

```bat
python packaging\build-native.py --qt "%QT_ROOT_DIR%"
```

The [bootstrap helper](packaging/bootstrap-inference.py) verifies native wheel downloads, creates import libraries and compiles ggml. The [build helper](packaging/build-native.py) then configures CMake, builds, runs tests, installs Qt and stages the application. The first run can spend many minutes compiling third-party components with little output. Wait for a final `Built` message before opening the app.

```bat
start "" "build\windows\stage\bin\Lie2Me.exe"
```

Keep the **entire** stage directory together. The executable needs DLLs, Qt platform plugins, the WebEngine subprocess, resources and UI files. Copying just the EXE will lose those dependencies. If a second PC reports a missing MSVCP140 or VCRUNTIME140 DLL, install the [Microsoft Visual C++ x64 Redistributable](https://learn.microsoft.com/en-us/cpp/windows/latest-supported-vc-redist) on that PC.

### 5. Verify with real model files

Read [model preparation](#model-preparation), follow steps 1–3 and close Lie2Me. Then return to the same prompt and run this block once. For the full research set, add `--include-lips` to the first command.

```bat
python packaging\collect-models.py
python packaging\build-native.py --qt "%QT_ROOT_DIR%" --skip-bootstrap --smoke
```

The second command reuses the inference SDK, reconfigures tests with the assets present, stages a fresh directory and runs a generated video from outside the source tree. The old stage is retained under `build\windows\previous-*` on a successful replacement. Look for the final `Built` line from the Python helper after `--smoke`. Windows can hide `Native desktop smoke passed.` in a GUI process. Running a Windows GUI program directly in Command Prompt can return immediately without console output. The Python helper waits for the process and checks its exit code.

### 6. Check the hosted runs

[Windows and macOS](https://github.com/LeEz1219/Lie2Me/actions/workflows/native.yml) builds the desktop on GitHub's Windows x64 and Apple silicon machines, runs the native suites and launches the installed app with a generated video. It runs for pull requests and for changes on `main`, except when only the guides change. To start it yourself, open **Actions → Windows and macOS → Run workflow**. The [workflow file](.github/workflows/native.yml) installs the same tools as the steps above. On Windows it calls `Build-Windows.cmd`.

One job downloads and verifies the models with `setup.sh`, then shares them through the repository's cache. English lip reading stays out because of its non-commercial terms, so the lip suite skips its model checks. The inference libraries and the vcpkg packages are cached too, and compile again when the bootstrap script, the manifest or an overlay changes.

Open a job for the timings of each command and suite. Its **logs** artifact holds `ctest.xml` and `LastTest.log` for 14 days. The `fmae` suite reports the selected device. The Windows runner has no usable Vulkan adapter, so a CPU result for all four preferences is expected. Confirm GPU routing, cameras and microphones on a real computer.

GitHub cancels a macOS job that gets no machine within about 15 minutes. The job then has no steps and mentions capacity constraints. That says nothing about the app. Choose **Re-run failed jobs** later.

## macOS

### 1. Check the Mac and tools

Open **Apple menu → About This Mac**. Check that the chip is Apple M-series. Open **Terminal** and run

```bash
uname -m
sw_vers -productVersion
/usr/bin/curl --version
```

Expect `arm64`. If an M-series Mac says `x86_64`, close a Terminal configured for Rosetta and use a native terminal. This target excludes Intel Macs. The MediaPipe library requires at least macOS 15.5, and dependencies can raise that minimum. The cloud validation used macOS 26.7.3. An app linked to libraries built for macOS 26 cannot be assumed to run on 15.5.

For building, start with macOS 15.6 or later as described in the [native dependency notes](packaging/INFERENCE.md). Install [Xcode 26 or later](https://developer.apple.com/xcode/system-requirements/) appropriate for your macOS version. Open it once and let it install components. Check the selected tools with `xcodebuild -version`. If the command reports CommandLineTools, select the installed Xcode in **Xcode → Settings → Locations → Command Line Tools**. The app uses C++20 joining threads.

### 2. Install dependencies and clone

Use the [Homebrew installation instructions](https://docs.brew.sh/Installation). Follow the shell setup printed by the installer. Install a native desktop Qt kit with WebEngine, WebChannel, Positioning, Shader Tools and SVG support using the [Qt installer](https://doc.qt.io/qt-6/qt-online-installation.html). The example uses Qt 6.10.2.

```bash
brew install cmake ninja python ffmpeg@8 openssl@3 jpeg-turbo
python3 -c 'import platform, sys; print(platform.machine(), sys.version)'
mkdir -p "$HOME/src"
cd "$HOME/src"
git clone https://github.com/LeEz1219/Lie2Me.git
cd Lie2Me
git rev-parse --short HEAD
export QT_ROOT_DIR="$HOME/Qt/6.10.2/macos"
ls "$QT_ROOT_DIR/lib/cmake/Qt6"
```

Check for an arm64 Python version 3.10 or newer. If the last command cannot find the directory, replace the example with your actual kit location. Reapply the export command if you start another terminal.

### 3. Build and launch

```bash
python3 packaging/build-native.py --qt "$QT_ROOT_DIR"
open build/macos/stage/Lie2Me.app
```

The helper prepares CPU and Metal backends, runs the native tests, stages Qt and the capture executable, verifies dynamic library paths and signs the development bundle locally. Keep the app bundle intact. The build is intended for local testing. Distribution requires separate [signing and deployment work](https://doc.qt.io/qt-6/qtwebengine-deploying.html).

### 4. Verify the installed app

Read [model preparation](#model-preparation), follow steps 1–3 and quit the app. Run this block once. For the full research set, add `--include-lips` to the first command.

```bash
python3 packaging/collect-models.py
python3 packaging/build-native.py --qt "$QT_ROOT_DIR" --skip-bootstrap --smoke
```

A successful run prints the smoke result and the path inside `Lie2Me.app/Contents/MacOS`. Previous staging copies remain under `build/macos/previous-*`. To inspect the staged binary directly, run

```bash
build/macos/stage/Lie2Me.app/Contents/MacOS/Lie2Me --version
file build/macos/stage/Lie2Me.app/Contents/MacOS/Lie2Me
```

Look for v0.1.2 and an arm64 Mach-O binary.

## Model preparation

**Ubuntu users who completed setup can skip this step.** These instructions let you test a staged Windows or macOS app with the same baseline as the developers. They are optional for a player using the profile's copies.

1. Launch the app following the first build. Leave the session stopped. Open **Model setup** and look for **Install** next to the missing groups. Use the baseline that ships in the code before you check for newer revisions.
2. Install **Face & body tracking**, **FMAE ViT-Large** and **Audio to English**, one at a time. Let each finish. A slow final conversion can continue after data transfer. Keep tracking enabled to use FMAE. These three groups contain ten files.
3. For non-commercial research with permission to use the visual speech model, you can also install **English lip reading**. This adds five files. Leave it off otherwise.
4. Quit the app. Return to the block for your platform. Run the `collect-models.py` command for your platform from the checkout, adding `--include-lips` only for the complete set. Expect `Verified 10 model files` or `Verified 15 model files`. The collector reads the receipt in the local profile, checks every requested size and SHA-256 against [models.tsv](models.tsv) and copies verified weights into `models`. It never needs a video or practice history. Keep the destination on a local filesystem supporting hard links.
5. Now rerun the native build command with `--skip-bootstrap --smoke`. The installer stages every regular, non-symlink file at a catalogue path present at configuration time. It does not repeat the collector’s hash checks. Running the collector without `--include-lips` leaves any existing lip files untouched. To build without them, use a clean checkout with no `models/vsr` directory. The smoke test uses a temporary, separate profile. Simply installing weights in your personal profile does not make them appear in that test.
6. Reopen the newly staged program and try the practice exercise in the [user guide](04-User-Guide.md). This manual run is a useful final check of your display, inputs and permissions.

On Windows the default profile is `%USERPROFILE%\Lie2Me`. On macOS and Ubuntu it is `$HOME/Lie2Me`. To use a different profile, set `LIE2ME_HOME` before launching and collecting, or give the collector `--profile` followed by the full profile directory. Keep the profile and the checkout separate. `LIE2ME_ROOT` can override where the executable looks for the interface and `LIE2ME_MODELS` can redirect its baseline weights. Clear old overrides when testing a standalone installation. The collector always writes to the checkout's `models` directory.

If you installed a newer revision, its hashes may legitimately differ. Keep that profile intact. Use a fresh profile with this version's catalogue for baseline testing, or use the verified files from a separate eligible installation. Do not change the digests to force a pass. The [updater walkthrough](01-Source-Code-Deep-Dive.md#how-model-updates-work) explains how revisions, receipts and temporary files interact.

## Reading verification results

* **Configured** means CMake found the tools and produced build instructions. **Built** at the end of the native helper means compilation, tests and staging succeeded. A stale program can still open after a failed build. Always check the last command's result.
* **100% tests passed** covers only registered tests. Use `ctest --test-dir build -N` on Ubuntu. Replace `build` with `build\windows` or `build/macos` on the other platforms. Check the list before comparing runs. Expect ten suites on Ubuntu and nine on the native Qt builds. Missing model groups can skip cases inside a passing suite without changing the suite count. With the audio models installed, Qt builds use a [fixed speech clip](tests/fixtures/README.md) and Ubuntu generates the phrase with the FFmpeg `flite` filter. Inspect `Testing/Temporary/LastTest.log` inside the build directory.
* **Native desktop smoke passed.** confirms that the program reached the expected state using a generated input. It does not validate camera capture, microphone quality, transcript accuracy, GPU speed or the meaning of a score.
* To check real devices, first open a short, consented test file with **CPU only** selected. Stop the session, change the graphics preference, repeat the same input and compare the actual processor reported by the app. Then try the camera and microphone separately. A platform with only one GPU cannot demonstrate a switch between two physical adapters. Keep the recording conditions identical. See [accuracy and testing](05-Accuracy-and-Testing.md) for the difference between a successful launch and an accuracy result.

## Troubleshooting

### Identify which step failed

| Symptom | First action |
| --- | --- |
| Command missing or a different Python launches | Reopen the correct terminal. Check `where` on Windows or `command -v` on Unix. Reapply the directory settings in the platform section. |
| Download fails or file verification stops | Check disk space, internet access and the first reported filename. The updater uses the system curl executable checked in the prerequisites. Keep the expected hashes. Move a damaged local file aside before retrying. A missing upstream revision requires a verified replacement from the maintainer. |
| CMake cannot find Qt6, WebEngine or a native library | Check the kit path, CPU architecture and modules. After changing compiler, kit or vcpkg overlay, close the app, rename the affected build directory and start with a new one. Keep `models` and the profile. |
| Compilation stops with a memory or resource error | Reduce parallelism. Use `LIE2ME_JOBS=2 ./build.sh` on Ubuntu, `set CMAKE_BUILD_PARALLEL_LEVEL=2` in the Windows prompt, or `export CMAKE_BUILD_PARALLEL_LEVEL=2` on macOS. |
| Program opens but models are missing | Check the profile and asset directories above, repair a damaged group and repeat verification. After collecting, rerun the build to stage the files. |
| Window appears empty | Confirm that you kept the whole staged tree. Check QtWebEngineProcess and the Qt plugins on the native Qt platforms. On Ubuntu start from a graphical terminal and check the WebKitGTK runtime. |
| No camera or microphone | Close other capture apps. Check Windows **Privacy & security** or macOS **Privacy & Security** for both permissions. On Ubuntu check `ls /dev/video*` and `pactl list short sources`. Test the same input in the OS's own recorder. |
| Different processor than requested | Confirm the selected model is enabled and supports the backend. Check the graphics driver and the runtime information. NVIDIA Whisper requires cuBLAS 12 on [Windows](packaging/INFERENCE.md) or [Ubuntu](vendor/README.md). Try CPU. For a diagnostic run set `LIE2ME_FMAE_CPU=1` and `LIE2ME_WHISPER_CPU=1` before launch. Clear them before repeating a GPU test. |

### Ubuntu debugging

Read the first failing suite in the CTest output. Reproduce it with verbose output. For a native crash, install `gdb` using `sudo apt install gdb` and create a separate debug build.

```bash
ctest --test-dir build --rerun-failed --output-on-failure -V
cmake -S . -B build/debug -G Ninja -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON
cmake --build build/debug --parallel 2
LIE2ME_ROOT="$PWD" LIE2ME_MODELS="$PWD/models" gdb --args "$PWD/build/debug/lie2me" --check
```

At the debugger prompt type `run`. If the process stops on an error, enter `bt` for the stack trace, then `quit`. Remove `--check` to start the actual window under the debugger. If the loader fails before launch, inspect `ldd bin/lie2me` for missing libraries and repeat the vendor checksum check.

### Windows debugging

Keep the x64 tools prompt open. A locked DLL can be caused by a running copy of the app. Close it cleanly before rebuilding. To repeat a failed test directly, restore the search paths the Python helper normally sets for its child processes.

```bat
set "PATH=%QT_ROOT_DIR%\bin;%CD%\build\windows\vcpkg_installed\x64-windows\tools\ffmpeg;%CD%\build\windows\vcpkg_installed\x64-windows\bin;%CD%\build\inference\bin;%PATH%"
ctest --test-dir build\windows --rerun-failed --output-on-failure -V
type build\windows\Testing\Temporary\LastTest.log
dumpbin /dependents build\windows\stage\bin\Lie2Me.exe
```

If just the expression suite is slow, use `ctest --test-dir build\windows -R "^fmae$" -V`. On a computer without a compatible Vulkan driver all four choices can report CPU. The test can take several minutes because it checks the large model repeatedly. If you want a more responsive session on a slow CPU, switch off **FMAE ViT-Large** and leave **Face & body tracking** enabled. This selects MobileFaceNet.

Check the listed third-party DLLs beside the EXE. Use a new prompt for a standalone check so the development paths cannot hide a missing DLL. In Visual Studio use **Debug → Attach to Process**, select the running staged `Lie2Me.exe`, reproduce the error and open **Call Stack**. This distribution uses Release libraries. Optimized frames may omit locals. For source-level diagnosis use a separate `RelWithDebInfo` CMake build with the same toolchain and Release dependencies. Avoid mixing Debug and Release C++ runtimes.

### macOS debugging

```bash
export PATH="$QT_ROOT_DIR/bin:$(brew --prefix ffmpeg@8)/bin:$PATH"
ctest --test-dir build/macos --rerun-failed --output-on-failure -V
app=build/macos/stage/Lie2Me.app
codesign --verify --deep --strict --verbose=2 "$app"
otool -L "$app/Contents/MacOS/Lie2Me"
lldb -- "$app/Contents/MacOS/Lie2Me" --check
```

Use `run`, `bt` and `quit` as above. If the app exits with a missing library or invalid signature, rebuild with native arm64 dependencies and stage again. Editing a signed bundle by hand can invalidate it. Verify the operating system minimum of the failing library and check that the system has permission to run your local build. Leave system security protections on.

### Reporting a problem

Record your OS version and CPU architecture, `git rev-parse --short HEAD`, selected and actual processors, enabled model groups, the exact failing command, the first error and the failing test name. Repeat with a synthetic clip if possible. Review output for names, personal paths, transcripts and private data before posting. Do not upload your profile, recordings, licensed weights or full memory dumps to a public issue.
