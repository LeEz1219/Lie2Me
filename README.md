<p align="center"><img src="ui/lie2me.svg" alt="" width="74" height="74"></p>

<h1 align="center">Lie2Me</h1>

<p align="center"><strong>Say the same sentence twice. What changed?</strong></p>

<p align="center"><a href="https://github.com/LeEz1219/Lie2Me/releases/tag/v0.1.2">v0.1.2 preview</a> · <a href="04-User-Guide.md">Illustrated guide</a> · <a href="https://github.com/LeEz1219/Lie2Me/wiki">Wiki</a> · <a href="06-Build-and-Compile-Guide.md">Build from source</a></p>

Lie2Me is an experimental lip reading and lie detection App that examines both live webcam feed and uploaded clips. It examines how a person speaks and moves then provides educated guesses based on several open-weight ML models. It gives a report, repeat it with a different delivery, and watch the pitch, expression and posture readings alongside the captions. Processing stays on your computer.

![Lie2Me v0.1.2 running on Ubuntu. The audio waveform, English captions and a voice pitch change are visible at 23 seconds.](docs/screenshots/live-captions.png)

*At 23 seconds in [The missing keys](04-User-Guide.md#try-the-missing-keys), a synthetic voice is speaking at a higher pitch. The dial reaches the 100th percentile against this session’s baseline. A pitch change alone can do that. The meter cannot tell whether someone is lying.*

## Try it in 42 seconds

1. [Download the sample WAV](https://raw.githubusercontent.com/LeEz1219/Lie2Me/main/docs/demo/The%20missing%20keys.wav). No camera, microphone or personal recording is needed.
2. Open **Model setup** and install **Audio to English**. In **Session**, click **Open file**, choose the WAV, select **Audio is English** and click **Start session**.
3. Watch for the line about the kitchen table. The voice repeats it at a higher pitch, then returns to its original range. When the session ends, compare the final captions with the [original script](docs/demo/transcript.txt).

Want to play with a friend? Take turns describing a hidden card, sometimes accurately and sometimes with a made-up answer. Use the [Practice lab walkthrough](04-User-Guide.md#6-play-the-scripted-comparison-game) to label each round. Get everyone’s consent first.

| Prepare a live round | Review a finished session |
| --- | --- |
| [![Camera and microphone controls in standby](docs/screenshots/camera-standby.png)](04-User-Guide.md#4-choose-what-to-analyze) | [![The final captions and sound activity in light mode](docs/screenshots/session-summary.png)](04-User-Guide.md#7-finish-and-review-the-session) |
| Pick your inputs and switch the overlay on or off. | Read the final captions, review coverage and export the report. |

## Open Lie2Me

| Platform | Start here |
| --- | --- |
| **Windows x64** | [Download the Windows ZIP](https://github.com/LeEz1219/Lie2Me/releases/download/v0.1.2/Lie2Me-v0.1.2-windows-x64.zip). Extract the whole folder and open `bin\Lie2Me.exe`. **Unsigned, untested prerelease.** |
| **Ubuntu 26.04 amd64** | [Install dependencies](06-Build-and-Compile-Guide.md#ubuntu), run `./setup.sh --without-lips` in the checkout, then `./run.sh`. |
| **Mac with Apple silicon** | Follow the [M-series build guide](06-Build-and-Compile-Guide.md#macos), then open `build/macos/stage/Lie2Me.app`. |

The source and Windows ZIP include the [model catalog](models.tsv). Download the weights you want once, then work offline. English lip reading is [restricted to non-commercial research](MODELS.md). All screenshots here come from the Ubuntu desktop running v0.1.2.

## Guides

Start with the **[one-minute round](04-User-Guide.md#1-play-a-one-minute-round)** if the app is installed. To build from this repository, follow the **[platform guide](06-Build-and-Compile-Guide.md)**.

| Document | What you can find |
| --- | --- |
| [01 · Source code deep dive](01-Source-Code-Deep-Dive.md) | Follow a recording through the app, trace a model update and find the functions and tests behind each operation. |
| [02 · Source models](02-Source-Models.md) | Identify the authors, checkpoints, licenses, inference algorithms, complexity and measured costs. |
| [03 · Medical point of view](03-Medical-Point-of-View.md) | Interpret movement and speech in context, with evidence, clinical examples and safeguards. |
| [04 · User guide](04-User-Guide.md) | Select a GPU, set up models, play a round, read the displays and export results. |
| [05 · Accuracy and testing](05-Accuracy-and-Testing.md) | Reproduce checks, interpret metrics and design a controlled comparison of model revisions. |
| [06 · Build and compile guide](06-Build-and-Compile-Guide.md) | Download, build, verify and debug the desktop on Ubuntu, Windows and Apple silicon. |

## Choose a graphics processor

![Graphics processor dialog on Ubuntu with an Intel Iris Xe and NVIDIA RTX 3050. Discrete GPU is selected before saving.](docs/screenshots/graphics-processor.png)

Before starting a session, click **GPU · Auto** in the top bar next to the appearance button. Select a mode and click **Save**. The button shows the saved preference for this profile. You can change it between sessions without restarting. Wait for any model update to finish first.

| Mode | Expression analysis with FMAE | Audio transcription with Whisper |
| --- | --- | --- |
| Automatic | Tries discrete, integrated, then CPU | Uses a supported NVIDIA GPU on Ubuntu or Windows, or the M-series GPU on macOS, then CPU |
| Integrated GPU | Uses integrated graphics, including Apple silicon | CPU on Ubuntu and Windows, Apple GPU when supported on macOS |
| Discrete GPU | Uses a discrete Vulkan GPU | Uses a compatible NVIDIA GPU or the CPU |
| CPU only | CPU | CPU |

The selector lists device names detected by the expression runtime. Unavailable GPU types are dimmed. Apple M-series graphics appear as integrated. If several GPUs of the same type are available, each model uses its first compatible device in that class. A specific GPU choice falls back to CPU if it cannot run. The preference remains saved if a device is disconnected. Restart Lie2Me after changing drivers or attaching a new GPU.

During a session, **Expression & practice** shows the processor FMAE is using. Hover over the model name for the device name or over **Audio** in **English captions** for the transcription backend. The report JSON includes `processor_preference`, `expression_processor`, `expression_device_name` and `audio_device`. Tracking, lip reading and MobileFaceNet use the CPU. The operating system controls display rendering.

## Choose and update models

Open **Model setup** to choose face and body tracking, expression analysis, audio transcription and translation, or English lip reading. Lie2Me saves your choices for the next session.

**FMAE ViT-Large** is on by default. Keep **Face & body tracking** on to use it. If expression updates feel slow, switch off **FMAE ViT-Large** to use the lighter MobileFaceNet model. Both models cover the same seven expressions.

* **Check for updates** contacts the model publishers and checks the installed files. Select **Update** next to a model to apply a compatible release.
* **Install** appears when files are missing. **Repair** appears when an installation is incomplete or damaged. **Reinstall** checks and prepares the current model again.
* The app uses the included files first. If a file must be downloaded, you can follow progress or cancel. A change takes effect after the model passes its checks. No restart is needed.
* Downloading a fresh FMAE checkpoint transfers about 3.64 GB. Allow 5 GB of free disk space while Lie2Me prepares the 1.21 GB model. A complete, verified local copy is ready to use offline.

End the current session before changing models. **How to read results** is available at the bottom of the Session tab. See [Model information](MODELS.md) for sources, licenses and storage details.

## Camera selection and troubleshooting

On Ubuntu, Lie2Me filters out metadata and output devices, then lists accessible colour cameras before infrared cameras. Windows uses DirectShow. macOS uses AVFoundation and excludes screen capture from the camera list. The desktop and command line default to the first usable input. Choose a different input in the camera menu before starting or specify its exact device ID from `--check` with `--camera`. The app can retry the driver’s default format on the same device. It never switches to a different camera after a failure.

* `./run.sh --check` lists devices without starting a stream.
* `./run.sh --check-camera` explicitly activates the selected webcam for up to five seconds, stopping after 30 frames. It prints dimensions and capture rate without saving video, using a microphone or loading analysis models. Use `./run.sh --check-camera --camera /dev/video0` to select a specific listed camera.
* If the camera is busy, close the other program using it. For permission failures, check your desktop’s camera access settings. After reconnecting a camera, refresh the device list. A manual privacy shutter can block the picture even when frames arrive.
* If a model is unavailable, open **Model setup** and select **Install** or **Repair**.

## First session

1. Select **Camera & mic**, **Camera**, **Mic** or **Open file**. A recording's audio is processed silently. You can disable its audio stream to check the visual track independently. Look under **Model setup** to select the models for the next session.
2. Choose **Audio is English** for direct transcription. Leave it off to translate speech into English. The independent lip track accepts visible English speech. It cannot translate other languages from a silent video.
3. Click **Start session**. For one consenting participant, aim for steady, evenly lit video at 25–30 frames per second or better. Keep the mouth, shoulders and wrists in frame. A dash marks an unavailable measurement. Multiple subjects can suspend measurements. Tracking cannot establish identity.
4. The lip reader requests its first draft after about 1.8 seconds of usable video. Processing adds some delay. Live captions are drafts and can change or disappear. **Add note** marks a time. **End session** drains pending work and opens a summary. Files finish automatically. If tracking falls behind, **Recover skipped work** can run another pass over the original file. The report retains first-pass diagnostics. Lost frames from live devices cannot be replayed.
5. Use **Export report** before opening a new session or closing the window. Open `report.html` for a printable summary. `report.json` holds the detailed history, `timeline.csv` holds per-second measurements, and each nonempty final caption track gets its own SRT file.

The app does not save raw camera or microphone streams. The desktop stores reports, settings and optional practice examples under `~/Lie2Me/`, independently of earlier releases. These files are private by default and unencrypted. Transcripts and labels can be sensitive. Use one instance per profile and set `LIE2ME_HOME` to a separate directory for each participant.

## Arrange session cards

Choose **Session → Arrange cards** before, during or after a session. Drag a card by its handle or use the arrows to move it. The column menu lets you choose **Left**, **Right** or **Full width**. You can reorder the four summary tiles within their row after a session ends.

Choose **Save layout** to keep the arrangement for this profile. **Cancel** discards your changes. To restore the original arrangement, choose **Reset to default** and then **Save layout**.

## Interpreting results

Movement percentages describe separate visible features. A smile coefficient does not measure someone's probability of feeling happy. Visible facial changes are estimates from video. Very brief movement can be missed. Audio and visual captions can disagree because of noise, other speakers, dubbing and recognition errors.

### Expression & practice

Choose a camera or a video file and enable **Face & body tracking** in **Model setup**. The expression card shows which model is active. Hover over the model name to see the device. FMAE follows the [graphics processor preference](#choose-a-graphics-processor). CPU updates can be slower. If FMAE cannot run, the card shows MobileFaceNet as the fallback.

The seven bars show how closely a visible face matches joy, sadness, anger, surprise, fear, disgust and neutral expressions. They add up to about 100%. A dash means there is no usable score yet. The session summary shows the mean of the available scores for each expression. **Session measurements** and reports include peaks.

Pose, lighting, a covered face and differences between participants can affect the scores. The model can miss brief expressions or give a high score to the wrong class. A score of 80% for joy does not mean there is an 80% chance the person feels happy.

The separate **Facial tension** bar tracks brow lowering together with lip pressing. These movements can occur during speech or concentration. They cannot tell you whether a person is stressed. To compare against the participant’s own stress labels, choose **Compare stress and other labels** before a session and follow the steps in [Practice lab](REFERENCE.md).

### Lie Meter Experimental

The **Lie Meter** starts next to the preview. Its switch clears the baseline when turned off. Use **Recalibrate** after a participant change. A dash means the measurements are unavailable, too old or still calibrating.

* **Baseline change** starts after ten usable seconds. It ranks the size of a change in voice pitch, facial movement, expression and posture against 50 samples of earlier behavior in that session. **Voice**, **Face** and **Body** show the same comparison for each group alone. The comparison covers up to a minute and follows slow drift. A reading at the 80th percentile means the change exceeded 40 samples after allowing for jitter, and lasted at least a second. Pitch and lip press carry the most weight, then chin raise and expression.
* **Scripted lie match** requires a practice profile for the same participant. Select **Set up scripted comparison** and enable comparison in **Practice lab**. Label known eight-second examples across sessions. In a new session, a suitable profile can show how closely the last eight seconds match the deliberately false examples, relative to the rest of the session. 50% favors neither answer. The card also shows how many answers it got right in held-out sessions and the separate baseline reading. See [Practice lab](REFERENCE.md) for the minimum data and checks.

The downloadable v0.1.2 ZIP has an earlier meter that shows a percentile in both modes. [Build from source](06-Build-and-Compile-Guide.md) for the readings described here. [Measurements](PERFORMANCE.md#what-the-meter-measures) compare the versions.

These readings do not estimate the probability that a person lied. Movement and voice changes have many possible causes. The baseline percentile clears at the end of the session and stays out of reports. Reports can include practice votes and the scripted match when comparison is enabled.

## Optional command line

After an Ubuntu build, the native executable is at `bin/lie2me`. The examples use the local launcher. The command line uses the application model folder unless you specify `--models` or `LIE2ME_MODELS`. Desktop preferences apply only to the desktop. For `--analyze` and `--live`, use `--processor auto` (the default), `integrated`, `discrete` or `cpu`. Run `--check` for the graphics inventory.

    ./run.sh --open "$HOME/Videos/sample.mp4"
    ./run.sh --analyze sample.mp4 --fast --english --output session.json --export reports
    ./run.sh --analyze sample.mp4 --processor integrated --video-only --output silent.json
    ./run.sh --analyze sample.mp4 --video-only --no-fmae --output lightweight.json
    ./run.sh --analyze sample.mp4 --audio-only --output translated.json
    ./run.sh --live --camera /dev/video0 --mic default --output live.json
    ./run.sh --help

Use Ctrl+C to finish live input. The CLI prints draft and final text to stderr. It writes the report to stdout unless you supply `--output`. Choose a fresh output name to avoid replacing a file. The CLI operates without the practice profile or live meter.

Default file mode follows presentation timestamps. Above 45 fps it analyzes an evenly spaced share of the frames, at least 24 per second. `--no-repair` disables replay. `--fast` processes every frame of a file once, suppresses draft work and waits for queue space when needed. Use this for complete offline analysis. A damaged section of a file is skipped and reported, and the rest is analyzed. `--no-pose-face`, `--no-lips` and `--no-asr` disable individual workers. `--meters-only` uses no trained models. See [earlier benchmarks](PERFORMANCE.md) for speed, memory and limitations.

Use `--no-fmae` to keep face tracking and switch to MobileFaceNet. Set `LIE2ME_FMAE_CPU=1` to run FMAE on the CPU when troubleshooting a graphics driver.

## Build and test

### Ubuntu 26.04 amd64

The bundled Linux native libraries and system headers target this ABI. Vulkan supports the integrated and discrete graphics modes. NVIDIA audio acceleration uses CUDA with cuBLAS 12. See [audio processing](AUDIO.md) for CPU fallback behavior. See [native dependencies](vendor/README.md) for CPU and GPU requirements.

The runtime needs GTK 3, WebKitGTK 4.1, GLib, OpenSSL 3, libjpeg.so.8 and FFmpeg 8 including the `ffmpeg` command. Live inputs use V4L2 and PulseAudio or the PipeWire compatibility service. See `packaging/build-deb.sh` for runtime package names. Build tools include a C++20 compiler, CMake 3.22 or newer, Ninja, pkg-config, GLib and OpenSSL development files, Linux V4L2 headers and libudev development files (libudev-dev). Setup uses curl, Bash and GNU coreutils.

    ./setup.sh --without-lips
    ./verify.sh --without-lips --desktop
    ./run.sh

The source verifier uses CTest, checks the selected models and runs a synthetic audio test with FFmpeg's flite filter. The optional desktop check uses a hidden GTK window under X11 or XWayland and a temporary profile. It does not request camera or mic input. Pass `--without-lips` first when testing a core installation. Use `LIE2ME_JOBS` to adjust build parallelism and `LIE2ME_BUILD` to relocate the build tree.

### Windows and Apple M-series builds

The native ports use Qt 6 WebEngine with the same local UI, analysis code, model catalogue and reports as Ubuntu. Both are development ports. A Windows x64 source build from 18 December 2026 passed all nine test suites and the installed desktop check on a hosted Windows runner using CPU inference. The current source, including the new Lie Meter, passed the same nine suites and the installed desktop check on hosted Windows x64 and Apple silicon machines on 28 December 2026. [Automatic runs](https://github.com/LeEz1219/Lie2Me/actions/workflows/native.yml) repeat this for every code change. The downloadable v0.1.2 Windows ZIP predates these builds. The macOS port targets arm64 on M-series hardware only. Physical camera and microphone capture and Windows GPU acceleration still need hardware testing. See [the native build evidence](05-Accuracy-and-Testing.md#native-build-evidence).

Install a native 64-bit Python 3.10 or newer, CMake, Ninja and a matching desktop Qt 6.7+ kit including **WebEngine**, **WebChannel** and **SVG**. The [native build helper](packaging/build-native.py) uses Python only at build time. It prepares [pinned inference libraries](packaging/INFERENCE.md), runs CTest, stages the app and optionally runs a hidden file-only desktop test. Use the path to the Qt kit containing `bin` and `lib`. The commands below work from a fresh checkout. Use **Model setup** after launch. To exercise all nine native test suites with the pinned models and run the installed desktop smoke test, first prepare the model files as described below.

**Windows x64**

Install Visual Studio 2022 with Desktop development with C++, a Windows SDK, the [Vulkan SDK](https://vulkan.lunarg.com/sdk/home#windows) and a bootstrapped [vcpkg checkout](https://learn.microsoft.com/en-us/vcpkg/get_started/get-started). In an x64 Native Tools Command Prompt, set `VCPKG_ROOT` to the checkout directory and run from this project. Substitute your installed Qt path.

    set "VCPKG_ROOT=C:\src\vcpkg"
    set "VCPKG_OVERLAY_TRIPLETS=%CD%\packaging\windows-release\triplets"
    set "VCPKG_OVERLAY_PORTS=%CD%\packaging\windows-release\ports"
    python packaging\build-native.py --qt C:\Qt\6.10.2\msvc2022_64

The optional overlays use a pinned shared LGPL build of FFmpeg and release dependencies. Omit both overlay lines in a fresh build directory to compile the dependencies with the standard vcpkg triplet.

Open `build/windows/stage/bin/Lie2Me.exe`. Keep the entire `stage` folder together. The [vcpkg manifest](packaging/vcpkg.json) supplies FFmpeg with DirectShow, JPEG and OpenSSL. Vulkan and the optional NVIDIA audio runtime require matching drivers. Allow desktop camera and microphone access in Windows privacy settings when using live inputs.

**Mac with Apple silicon**

Use a native arm64 terminal with [Xcode 26 or newer](https://developer.apple.com/documentation/xcode-release-notes/xcode-26-release-notes) for C++20 thread support. MediaPipe sets a lower bound of macOS 15.5. Libraries installed by Homebrew can require a newer system. Build on the OS you plan to use. Install the [Homebrew FFmpeg 8 package](https://formulae.brew.sh/formula/ffmpeg@8) and development dependencies, then run the helper with your installed Qt kit.

    brew install cmake ninja ffmpeg@8 openssl@3 jpeg-turbo
    python3 packaging/build-native.py --qt "$HOME/Qt/6.10.2/macos"

Open `build/macos/stage/Lie2Me.app`. This build uses Metal for FMAE and can use Metal Performance Shaders for Whisper. The local app bundle includes usage descriptions for camera and microphone access. Grant access to the inputs you want to use. The development bundle uses ad hoc signing. See [Qt WebEngine deployment](https://doc.qt.io/qt-6/qtwebengine-deploying.html) for signing and entitlement requirements before distribution.

After using **Install** in Model setup, close the app. Run `python packaging/collect-models.py` from this checkout (use `python3` on macOS). The helper copies only files matching the pinned hashes from the desktop profile into `models/`. It leaves existing files alone. Use `--include-lips` only for eligible non-commercial research with the lip model installed. A later publisher update can differ from the baseline. Keep the original files to reproduce a test run. Model-dependent tests can skip cases when assets are absent.

On either platform, pass `--skip-bootstrap` on later builds to reuse the inference SDK. The optional `--smoke` test runs the installed app with a temporary profile and a synthetic video. It does not activate the camera or microphone. For hardware validation, check the detected device names, switch modes between sessions and compare the report fields with the requested mode. Test live camera and microphone permissions separately.

## Developer notes

The core runs in C++20. GTK 3 and WebKitGTK on Ubuntu or Qt WebEngine on Windows and macOS display the HTML, CSS and JavaScript interface. The desktop talks directly to the C++ process without a local web server or a Python or Node environment.

* `src/model_manager.cpp` installs and tests staged models. `src/model_catalog.cpp` reads the compiled `models.tsv` catalog and checks for compatible publisher releases. `src/model_transfer.cpp` handles bounded HTTPS downloads.
* `src/camera.cpp` lists devices with libudev and negotiates modes directly with V4L2. `src/media.cpp` reads file timestamps with libavformat and decodes with libavcodec. Device streams use FFmpeg pipes. The Qt host uses `src/camera_qt.cpp` for DirectShow and AVFoundation. `src/session.cpp` manages bounded queues, cancellations, replay, previews and time-ordered reports.
* `src/vision.cpp` runs MediaPipe face and pose tasks in parallel. FMAE ViT-Large uses ggml for expression scoring. `src/fmae_weights.cpp` extracts its inference weights, and `src/expression.cpp` provides the MobileFaceNet option. [Model information](MODELS.md) credits the authors and describes the conversion.
* `src/lips.cpp` aligns mouth patches and runs the ONNX Runtime visual encoder. `src/visual_decoder.cpp` combines CTC scores with the CTranslate2 attention decoder. `src/audio.cpp` runs Silero and native CTranslate2 Whisper. No model weights are trained during a session.
* `src/stats.cpp`, `game.cpp`, `reference.cpp` and `export.cpp` handle summaries, practice, the live meter and output. `src/desktop.cpp` and `src/desktop_qt.cpp` connect the two window hosts to `ui/` through `include/desktop_app.hpp`. Application files and test programs are built by CMake. `vendor/` contains fixed ABI dependencies and their notices.
* Read [vision](VISION.md), [visual speech](VISUAL-SPEECH.md), [audio](AUDIO.md) and [benchmarking](BENCHMARK.md) for details. The separate Parquet crop diagnostic requires the DuckDB CLI. Regular analysis and verification do not.
