# 01 · Lie2Me source code deep dive

This guide follows v0.1.2 from the first click to the last exported cue. Start with the two traces below to understand ownership. Use the [function reference](#function-reference) for the implementation of a particular routine. The design rationale here is inferred from the code, tests and observable failure modes. It does not claim a historical design decision when no record exists.

[Entry points](#two-ways-into-one-analysis-engine) · [Timing](#time-buffering-and-recovery) · [Updating models](#how-model-updates-work) · [Inference](#inference-feedback-and-persistence) · [Build](#build-and-verification-entry-points) · [Function reference](#function-reference)

## Two ways into one analysis engine

```mermaid
flowchart TD
    GUI["Local HTML and JavaScript"] --> Host["GTK + WebKitGTK or Qt WebEngine"]
    Host --> App["DesktopApp.action"]
    App --> Manager["ModelManager.configure"]
    Manager --> Config["Session options and model paths"]
    CLI["CLI arguments"] --> Config
    Config --> Session["Session.run"]
    Session --> Feed["File or live stream"]
    Feed --> Video["Timed RGB frames"]
    Feed --> PCM["Mono PCM blocks"]
    Video --> Tracking["Face, pose and expression"]
    Tracking --> Measurements["Statistics and events"]
    Tracking --> Mouth["Visual speech"]
    Video --> Mouth
    PCM --> Gate["Activity and speech windows"]
    Gate --> ASR["Whisper"]
    Gate --> Measurements
    ASR --> Captions["Caption revisions"]
    Mouth --> Captions
    Measurements --> Practice["Optional reference comparison"]
    Measurements --> Meter["Optional live change meter"]
    Practice --> Snapshot["Report snapshot"]
    Captions --> Snapshot
    Measurements --> Snapshot
    Snapshot --> Export["HTML, CSV, JSON and SRT"]
```

**Trace A. Opening a file.** [mainLoop](src/main.cpp) determines whether the invocation needs a GUI, resolves resource and profile roots, parses arguments and selects the console, camera diagnostic or desktop path. The desktop sets up an installed local page. Its [init](ui/app.js) request returns model readiness, graphics inventory, devices, report location, saved preferences and optional file metadata. In a smoke test it substitutes empty input lists so the test can run without accessing a camera.

1. In the page, the Open file handler requests `file`. The host presents a native file picker. Only its selection is passed to [DesktopApp](include/desktop_app.hpp). A JSON field supplied by page code cannot choose a filesystem path. The host probes first and remembers the path only after a successful probe.
2. The user selects tracks and clicks Start. JavaScript disables overlapping requests and submits the mode, tracks and analysis options. A second guard in C++ prevents a still-running session from being replaced.
3. [ModelManager::configure](src/model_manager.cpp) reads the saved processor and intersects the requested models with ready, enabled tracks. A per-track root lets a repaired audio pack coexist with an unchanged visual pack. Disabling vision also removes FMAE because the classifier needs a localized face.
4. The host constructs a [Session](include/session.hpp), owns it by shared pointer and starts a joining thread. The page polls snapshots. Large media and model buffers never cross the bridge as JSON. A resized preview and drawing data can cross when requested.
5. At end of input, the pipeline flushes trailing samples, closes channels, joins workers and considers file recovery. A finished snapshot permits export. A new session clears the prior export-folder action. Saving an export before starting again preserves the old history.

**Trace B. A recording with both audio and visual speech.** Follow one decoded frame through [media.cpp](src/media.cpp). Its RGB data, duration and source timestamp live together. The preview, tracker and mouth pipeline can hold a shared immutable image. The tracking worker computes landmarks, optionally schedules expression work, then sends a time-matched mark to visual speech. Mouth preprocessing can receive an image before its tracking mark arrives. It must either match the mark, use an allowed alternative or reject the interval. Feeding an arbitrary later face into an earlier crop would contaminate every subsequent decoder step.

The audio input follows its own timestamps through [SpeechWindows](src/audio.cpp). A speech interval can have a draft and later a final transcript. Visual speech estimates English directly from mouth images. It receives neither the soundtrack nor Whisper's vocabulary choices. Agreement is therefore useful for inspection but gives no statistical independence guarantee. Both tracks can be wrong about the same name.

### Why the two window hosts share a dispatcher

The application's trusted interface is small. The [GTK host](src/desktop.cpp) passes serialized work to a worker and delivers replies on the main loop. The [Qt host](src/desktop_qt.cpp) wraps a single-worker pool behind a WebChannel promise. Local navigation, native file selection and UI thread ownership belong to the host. Model, session and profile rules belong to the shared dispatcher. This prevents different button semantics on each OS. See the [GLib main-loop documentation](https://docs.gtk.org/glib/func.idle_add.html) and [Qt WebChannel asynchronous return handling](https://doc.qt.io/qt-6/qwebchannel.html).

| Request family | Effect and guard |
| --- | --- |
| `init`, `devices`, `refs`, `poll` | Get initial state, refresh available inputs, inspect saved example counts or read the live snapshot. Polling before start yields idle state. |
| `theme`, `layout`, `processor` | Validate a single setting and preserve the others. Changing processor requires an idle analysis and model manager. |
| `modelStatus`, `modelAction`, `modelToggle`, `modelCancel` | Read status or request one validated change. The manager serializes install jobs. The desktop allows status reads during a session. |
| `file`, `start`, `reset`, `stop` | Select an input, create a session, discard a completed view or request cooperative shutdown. Reset joins the old runner. |
| `paint`, `captions`, `note` | Control preview delivery, page through one source in batches of at most 60, or add trimmed, bounded text at the current clock. |
| `game`, `calibrate` | Enable or remove the in-memory meter, or start a new baseline for a running meter. |
| `freeze`, `save`, `erase` | Freeze valid features, attach known labels and persist them, or clear the profile outside a running session. Save restores the held example on failure. |
| `export`, `show` | Write a completed report, then open only its known directory. |

### Callbacks and state ownership

The functions in [app.js](ui/app.js) also register short, anonymous event handlers. The file, refresh, audio and video checkboxes re-evaluate the available input modes. Theme changes reapply the palette and waveform. Mesh toggles redraw the last overlay. Start, stop and reset manage pending UI state in addition to native commands. Export remembers a native output directory. The note, freeze and erase dialogs validate form input and dispatch on confirmation. Model polling and layout drag handlers are enclosed in their respective setup functions, so their timers, drag state and unsaved edits do not share global session state.

The desktop owns the active session and reference store. Inference workers own model instances. The session mutex protects updates read together by a snapshot. Queue mutexes govern the handoff of work. In particular, saving a practice example copies the held input and unlocks the session while the reference store writes the file. If this write fails, the held example is restored for another attempt. These details matter when extending a callback to do slow work.

## Time, buffering and recovery

[FFmpeg's send and receive API](https://ffmpeg.org/doxygen/8.0/group__lavc__encdec.html) separates input packets from output frames. One packet need not yield one frame. The decoder handles buffering and draining, turns presentation times into a local time axis, converts images and resamples audio. A packet that cannot be decoded in a file is skipped, counted and reported, and later packets are still used. A live device stops instead. File input can be replayed. A live device cannot reproduce an observation already lost. That difference determines queue behavior.

| Channel | Capacity and policy | Consequence |
| --- | --- | --- |
| Tracking images | Three nominal slots. A nonblocking producer may admit up to two extra images while the incoming and oldest waiting timestamps differ by 0–140 ms. | A short inference stall can recover without replay. A long stall cannot grow storage without bound. |
| Recognition windows | Eight pending requests. The sender selects the waiting policy. | Audio work has its own budget, separate from the frame queue. |
| Practice matching | One request with replacement. Ordinary comparisons are scheduled about once per source second. | An obsolete queued window may be replaced by the newest one. This is appropriate for live feedback, not counting all windows. |

For the frame queue, let `n` be occupancy under its lock. Admission beyond three requires `n − 3 < 2`. An admitted item raises occupancy by one. Starting empty, induction gives `n ≤ 5` after every enqueue or dequeue. This bound applies to that queue alone. Frames being decoded, displayed, cropped or evaluated, plus the model and growing report history, also use memory. Queue capacity alone is insufficient to estimate process RAM.

[Session::Impl::veto](src/session.cpp) records a conflict time when multiple subjects invalidate a visual interval. A conflicting visual cue that was already visible can be removed, its history marked withdrawn and a final interval counted as skipped. Pollers need a revision number because the list may shrink. Counting rows delivered to the UI would overstate retained captions.

The recovery pass is conditional. Fast, live, stopped, explicitly unrepaired and errored sessions bypass it. A dropped item, a caption with limited tracking or expression scores that arrive too late can trigger replay. Only the affected track is decoded again, and its results are merged with the untouched track. On a CPU the replay spaces expression inference 0.12–0.96 seconds apart, in proportion to its measured cost. Stopping any unpaced session discards queued work. A second, fast session suppresses preview, game feedback, practice comparison and recursive repair. The original records remain until the candidate passes frame count, audio duration (25 ms tolerance), model readiness, error and drop checks. A canceled or incomplete recovery leaves the first pass in place. Full coverage means the engine processed the observations, without establishing that every label was correct.

## How model updates work

Read [the manifest](models.tsv), [catalogue expansion](src/model_catalog.cpp), [manager](src/model_manager.cpp), [transfer implementation](src/model_transfer.cpp) and [model panel](ui/models.js) together. Updating is a transaction across a slow network, large binary files and a small local selection file. Exposing half of a new tokenizer beside old weights would make a model look installed while changing what its IDs mean.

### The three records to distinguish

* The pinned baseline comes from tab-separated fields for group, relative name, exact size, SHA-256 and recovery source. CMake embeds the catalogue at build time. A text editor changing a deployed TSV cannot silently redirect the running binary.
* The installed selection lives in the profile's `models.json`. It can select an owned subdirectory of `model-packs/`. A group can be enabled, disabled, incomplete, or running a different verified revision. The theme, layout and processor live separately in `settings.json`.
* An offer is candidate metadata from an explicit update check. It is applied only after an install job succeeds. A failed publisher lookup and a broken local file require different remedies.

| Track | Evidence for offering a change | Compatibility requirement |
| --- | --- | --- |
| Vision | Google object generations and metadata for supported task files | Only known files can change. The manager also needs the compatible lightweight expression asset. |
| FMAE | A changed published checkpoint digest, valid repository revision, timestamp and expected source size | Only the supported tensor inventory and byte layout can be converted. A changed README is insufficient. |
| Whisper | A changed model digest plus compatible companion records | Tokenizer, vocabulary and configuration checks keep the pinned model family together. A revision record is generated locally when needed. |
| Visual speech | A changed supported encoder artifact | The encoder, token table, visual preprocessing and attention decoder must remain compatible. An arbitrary ONNX file with a matching extension is insufficient. |

### One install from request to commit

1. The panel requests `modelAction` with an ID and operation. The C++ manager checks its own track state. Missing assets imply Install, partial assets imply Repair, changed or legacy packs imply Update and a ready, unchanged pack permits Reinstall. An explicit check uses an empty ID. Buttons cannot bypass these conditions.
2. The manager copies the track state for a stop-aware worker. The UI continues to poll a job record containing progress and a message. Concurrent changes are rejected. A check verifies local files, then fetches size-limited metadata. Incompatible publisher layouts can require a new app version.
3. A unique staging directory isolates writes. The installer checks disk space and prefers verified application or installed files where possible. An intact bundled FMAE model can be tested directly to avoid another 1.21 GB copy. Repair of a damaged update can return to the pinned release.
4. [The transfer routine](src/model_transfer.cpp) starts system curl with an argument vector, disables user curl configuration, restricts the protocols to HTTPS, bounds redirects and time, and counts received bytes itself. Metadata requests are bounded at 512 KiB. Ranged downloads also have a byte cap in case the server ignores Range. Cancellation is checked during copies and between phases. A child exit, short read or verification failure cannot establish a ready model.
5. Ordinary assets are checked against expected size and digest. Google generation metadata can include a provider MD5 value. The manager records an installation SHA-256 when required. A locally computed digest detects later changes but cannot independently authenticate the initial publisher. Transport, publisher metadata and local integrity checks have different roles.
6. FMAE requires a verified training checkpoint and a narrowly defined [tensor extractor](src/fmae_weights.cpp). The output is a separate file with a separate digest. The [attention converter](src/attention_weights.cpp) uses the verified inclusive range 708,836,480–969,252,067 of its source, exactly 260,415,588 bytes. Neither path executes a downloaded Python pickle.
7. After the copy phase, the manager exercises the candidate through its model-specific test, using the profile processor where appropriate. This is a compatibility check. A model that loads can still regress on a particular population, language or camera.
8. A final cancellation check precedes selection. The worker writes the new selection, marks an owned staging directory for retention, retires obsolete owned files and publishes the new state. An exception before selection leaves the old choice intact and ordinary scope cleanup removes uncommitted staging. A hard power loss can leave orphaned files. There is no distributed transaction or multi-instance locking guarantee.

For example, suppose a Whisper download fails after the tokenizer arrived. Verify that the previous profile still resolves the same model root, the partial directory is not selected, the job reports a failure and a second attempt can start. [test_models.cpp](tests/test_models.cpp) uses injected metadata and transfers to exercise failures without relying on a live publisher. A real download additionally tests DNS, TLS, quotas and server behavior.

### Extending the catalogue

Changing a checkpoint is an interface change until proven otherwise. Check provenance and terms, tensor shapes, names, normalization, vocabulary, output semantics and hardware requirements. Update the manifest and metadata constraints together. Add a positive fixture, a digest mismatch, a truncated input, a cancellation, an incompatible revision and a failed activation test. Inspect a fresh profile and an upgraded profile separately. A new source digest alone cannot show that a change improves recognition.

## Inference, feedback and persistence

* [Vision](src/vision.cpp) owns the MediaPipe handles, evaluates face and pose and converts results into geometry and events. [mp_abi.hpp](include/mp_abi.hpp) declares external create, detect, release-result, close, image and error functions. It is a versioned binary interface. Replacing a shared library without checking these declarations risks misinterpreting memory. Reuse of a face handle also requires respecting video timestamps.
* [Expression](src/expression.cpp) prepares aligned face inputs. FMAE may run asynchronously in real time. A reset invalidates work from a prior face. The lightweight model remains available when the larger path is unavailable. A seven-class softmax describes relative output scores within the trained vocabulary.
* [Processor policy](include/processor.hpp) persists a class. FMAE Automatic tries discrete then integrated then CPU. An explicit class cannot silently cross to the other GPU class. CPU is the final fallback for a usable model. Apple Metal devices are classified as integrated. Whisper independently checks whether CUDA or Apple's MPS supports the requested class and precision. Its first failed GPU decoding window can retry on CPU. Inspect the report fields `processor_preference`, `expression_processor`, `expression_device_name` and `audio_device` together.
* [Visual decoding](src/visual_decoder.cpp) tracks blank and nonblank CTC path mass. Adjacent repeated tokens may collapse, whereas an intervening blank can produce a second symbol. A beam approximation limits candidate growth. Joint decoding adds information from encoder states and a learned sequence decoder. See [visual speech](VISUAL-SPEECH.md) for interfaces and failure cases.
* [The change meter](src/game.cpp) tracks lip press, brow lowering, blink rate and facial expression, chin raise, head turn, hand and torso motion, and pitch when supported. It samples a baseline at 0.2-second steps of usable observation time. Fast smoothing, background adaptation and the trailing one-minute reference serve different purposes. The cue weights follow published effect sizes. Losing the face for up to three seconds withholds the reading and keeps the baseline. The displayed rank uses normalized departures and a margin that grows with the total cue weight, so a cue with little evidence behind it cannot fill the dial alone. Voice, face and body also get a rank of their own. A change in camera angle, lighting or activity can cause a real change in the measured signal.
* [Practice](src/reference.cpp) groups examples by available feature keys and known labels. It scales coordinates using the training fold, includes cutoff ties around five neighbors, and excludes an entire original session during validation. The scripted label uses a linear score on changes from the session norm instead. Saving more examples from the same recording cannot create more independent sessions. Live feedback and profile status have distinct gates. See [the reference specification](REFERENCE.md).
* [Stats](src/stats.cpp) separately aggregates per-frame observations, block measurements and time windows. [Export](src/export.cpp) builds printable and machine-readable derivatives without saving the raw streams. The temporary live meter is omitted. Notes, transcript text and labels can still be sensitive. Keep profiles separate.

## Build and verification entry points

[setup.sh](setup.sh) implements `usage`, `die`, `verify` and `cleanup`. It checks the manifest first, downloads only missing assets, converts special checkpoints and publishes a verified temporary file by same-directory hard link. A mismatched existing file is left alone. [build.sh](build.sh) configures CMake and installs local binaries. [run.sh](run.sh) sets process defaults and hands off to the executable. [verify.sh](verify.sh) checks assets and version consistency, runs CTest and exercises synthetic audio. Its desktop option uses a temporary profile.

[stage_runtime](packaging/stage.sh) assembles a checked Ubuntu tree using an explicit model list. [The Debian builder](packaging/build-deb.sh) adds package metadata and a native entry. [The archive builder](packaging/build-archive.sh) also includes sources and tests. These packaging scripts can include large and restricted assets. Keep the public source repository separate from a package intended for an authorized user. [native.cmake](packaging/native.cmake) stages the alternative desktop and app assets on Windows and macOS.

The [Windows triplet](packaging/windows-release/triplets/x64-windows.cmake) limits the optional fast path to release dependencies. Its [FFmpeg port](packaging/windows-release/ports/ffmpeg/portfile.cmake) verifies a pinned archive, stages the shared libraries, headers and tools and carries the accompanying license. This avoids having to compile the full media stack in two configurations for one release executable. A change here needs a fresh capture and packaging test.

## Function reference

Each row links to named definitions in the project's implementation files, including constructors, destructors, overloads, local named helpers, test drivers and the JavaScript controllers. Read adjacent symbols in source order. A row groups helpers that enforce one contract. Inline anonymous callbacks are discussed with their registering routine or the command table. Imported C declarations, compiler-generated members and third-party code under `vendor/` belong to their respective library interfaces. The links target this revision's line numbers.

The index covers 697 named definitions in 62 files. A name can occur in multiple rows because of overloads, alternate platform implementations and class scope. Use the links below to jump to a subsystem, or use your browser's Find command for an exact symbol.

| To investigate | Start here | Follow through to |
| --- | --- | --- |
| A processor choice that falls back | [Selector](#uiappjs) and [policy](#includeprocessorhpp) | [Expression device](#srcfmaecpp), [audio runtime](#srcaudiocpp), [routing tests](#teststest_fmaecpp) |
| A failed download or a stale model | [Model panel](#uimodelsjs) and [manager](#srcmodel_managercpp) | [Catalogue](#srcmodel_catalogcpp), [transfer](#srcmodel_transfercpp), [failure tests](#teststest_modelscpp) |
| A gap in captions | [Session](#srcsessioncpp) and [media decoding](#srcmediacpp) | [Audio windows](#srcaudiocpp), [lip crops](#srclipscpp), [visual search](#srcvisual_decodercpp) |
| An unexpected reading or report | [Tracking](#srcvisioncpp) and [meter](#srcgamecpp) | [Practice](#srcreferencecpp), [statistics](#srcstatscpp), [export](#srcexportcpp) |
| A platform-specific issue | [Shared dispatcher](#includedesktop_apphpp) | [GTK](#srcdesktopcpp), [Qt](#srcdesktop_qtcpp), [native staging](#packagingbuild-nativepy) |

### [src/attention_weights.cpp](src/attention_weights.cpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`Converter::number`](src/attention_weights.cpp#L28), [`Converter::name`](src/attention_weights.cpp#L32), [`Converter::tensor`](src/attention_weights.cpp#L37) | The converter reads numeric fields, names and tensors from an expected sequence. A malformed shape or offset must fail before unrelated bytes can become weights. |
| [`Converter::append`](src/attention_weights.cpp#L55), [`Converter::linear`](src/attention_weights.cpp#L78), [`Converter::norm`](src/attention_weights.cpp#L105), [`Converter::positions`](src/attention_weights.cpp#L113) | Append values, project linear layers, normalize and generate positional data in the CTranslate2 model layout. A standalone decoder needs neither training state nor evaluation of Python objects. |
| [`Converter::Converter`](src/attention_weights.cpp#L128), [`Converter::run`](src/attention_weights.cpp#L134), [`convert`](src/attention_weights.cpp#L168) | Bind streams and convert the pinned checkpoint slice in order. This keeps inference files small and makes a converted copy independently verifiable. |

### [src/audio.cpp](src/audio.cpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`rounded`](src/audio.cpp#L38), [`pitch`](src/audio.cpp#L40), [`power`](src/audio.cpp#L73) | Round displayed measurements, estimate periodicity for pitch and accumulate signal energy. Separating energy from periodicity lets unvoiced input have a level without a fictitious fundamental. |
| [`measure`](src/audio.cpp#L79) | Compute block measurements for stats, the game and the waveform. Clipping and usable speech are different questions. |
| [`SpeechGate::SpeechGate`](src/audio.cpp#L97), [`SpeechGate::reset`](src/audio.cpp#L104), [`SpeechGate::active`](src/audio.cpp#L105) | Construct the recurrent Silero detector, clear its memory on discontinuities and infer activity across audio blocks. Reusing recurrent state improves continuity within a stream only. |
| [`SpeechWindows::Impl::clear`](src/audio.cpp#L150), [`SpeechWindows::Impl::chunk`](src/audio.cpp#L157) | Reset buffers and assemble time-bounded PCM into a recognition request. The provisional flag keeps revisions distinguishable. |
| [`SpeechWindows::Impl::finish`](src/audio.cpp#L161), [`SpeechWindows::Impl::cut`](src/audio.cpp#L166), [`SpeechWindows::Impl::append`](src/audio.cpp#L194) | Finish a phrase, cut long windows and append incoming samples. This bounds decoder input while retaining speech near a boundary. |
| [`SpeechWindows::SpeechWindows`](src/audio.cpp#L221), [`SpeechWindows::~SpeechWindows`](src/audio.cpp#L229), [`SpeechWindows::push`](src/audio.cpp#L231), [`SpeechWindows::flush`](src/audio.cpp#L261) | Own the segmenter, feed new blocks and drain the last phrase at end of input. A final pause is unnecessary for a file that ends mid-sentence. |
| [`transform`](src/audio.cpp#L279), [`LogMel::LogMel`](src/audio.cpp#L304), [`LogMel::features`](src/audio.cpp#L329) | The Fourier transform supplies spectra. The constructor prepares reusable windows and Mel filters and the feature method produces the normalized model input. Reuse avoids setting up the same filters per phrase. |
| [`thread_budget`](src/audio.cpp#L364) | Limit the CPU decoder pool so vision and audio can run together. |
| [`append_piece`](src/audio.cpp#L372), [`segments`](src/audio.cpp#L396) | Append vocabulary pieces and turn timestamp tokens into time-bounded caption rows. Punctuation and whitespace depend on how pieces join. |
| [`model_path`](src/audio.cpp#L432), [`whisper_device`](src/audio.cpp#L448) | Resolve an intact model tree, then check processor policy, runtime support and FP16 availability. A missing optional accelerator must leave a usable CPU path. |
| [`EnglishASR::Impl::load`](src/audio.cpp#L481), [`EnglishASR::Impl::Impl`](src/audio.cpp#L503) | Build one decoder and a compatible Mel transform, choosing the GPU when permitted and a supported CPU compute type otherwise. Translation requires a multilingual checkpoint. |
| [`EnglishASR::EnglishASR`](src/audio.cpp#L511), [`EnglishASR::~EnglishASR`](src/audio.cpp#L513), [`EnglishASR::usingGpu`](src/audio.cpp#L514) | Own the recognition worker through its implementation object and expose the runtime choice without leaking model lifetimes into the UI. |
| [`EnglishASR::transcribe`](src/audio.cpp#L516), [`EnglishASR::Impl::decode`](src/audio.cpp#L533) | Reject invalid windows, ignore silence, encode once, detect language when required, construct the transcription or translation prompt and search for tokens. A failed GPU window gets one CPU retry. |

### [src/camera.cpp](src/camera.cpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`infrared`](src/camera.cpp#L15) | Identify likely infrared devices to keep color cameras first when offering an automatic choice. |
| [`Device::Device`](src/camera.cpp#L22), [`Device::~Device`](src/camera.cpp#L23), [`Device::Device`](src/camera.cpp#L24), [`Device::operator=`](src/camera.cpp#L25) | Scope the V4L2 handle to a single owner and forbid copying to avoid closing another object's file descriptor. |
| [`Device::query`](src/camera.cpp#L27), [`Device::captures`](src/camera.cpp#L35), [`Device::modes`](src/camera.cpp#L44) | Query capabilities, distinguish capture endpoints from metadata nodes and list usable modes. An accessible device node alone says little about image support. |
| [`enumerate`](src/camera.cpp#L72), [`modeFor`](src/camera.cpp#L115), [`choices`](src/camera.cpp#L131), [`preferred`](src/camera.cpp#L146) | Enumerate candidate nodes and rank formats, dimensions and frame rates before opening a stream. A fallback should sacrifice format preference before sacrificing the user's camera choice. |
| [`devices`](src/camera.cpp#L176), [`capture`](src/camera.cpp#L188) | Supply the UI inventory and construct the selected camera and microphone arguments from it. A missing selection fails explicitly. |

### [src/camera_qt.cpp](src/camera_qt.cpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`deviceListing`](src/camera_qt.cpp#L13) | Run the installed FFmpeg device listing with a deadline and read its diagnostic stream. Device listing commonly returns a nonzero exit status even when it lists inputs. |
| [`devices`](src/camera_qt.cpp#L31), [`capture`](src/camera_qt.cpp#L35) | Delegate parsing and input construction to the driver-specific helpers. Refresh inventory at start to catch removed equipment. |

### [src/desktop.cpp](src/desktop.cpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`DesktopApp::showFolder`](src/desktop.cpp#L46) | Open the folder created by the exporter through the native desktop. |
| [`Bridge::Call::~Call`](src/desktop.cpp#L68), [`Bridge::Bridge`](src/desktop.cpp#L78), [`Bridge::~Bridge`](src/desktop.cpp#L80) | Keep message and web-view lifetimes bounded by the bridge, and join the worker during shutdown. A pending reply needs its native handle until delivery. |
| [`Bridge::loop`](src/desktop.cpp#L88), [`Bridge::deliver`](src/desktop.cpp#L110) | Serialize native actions on one worker, then deliver replies through the UI event loop. Inference and filesystem calls must not freeze painting. |
| [`Bridge::message`](src/desktop.cpp#L121), [`Bridge::decide`](src/desktop.cpp#L192) | Decode incoming requests and restrict navigation around the installed page, keeping the native bridge away from remote pages. |
| [`desktop`](src/desktop.cpp#L215) | Construct the GTK window and WebKit host, connect handlers and run the event loop. Smoke mode uses a hidden surface and an explicit result. |

### [src/desktop_qt.cpp](src/desktop_qt.cpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`DesktopApp::showFolder`](src/desktop_qt.cpp#L25) | Queue opening a local folder on the QApplication thread because GUI calls belong on that thread. |
| [`LocalAssets::LocalAssets`](src/desktop_qt.cpp#L36), [`LocalAssets::interceptRequest`](src/desktop_qt.cpp#L37) | Bind the canonical UI directory and reject other origins. Inline image previews remain possible without an HTTP service. |
| [`LocalPage::acceptNavigationRequest`](src/desktop_qt.cpp#L48), [`LocalPage::LocalPage`](src/desktop_qt.cpp#L53) | Bind a web page to its initial URL and restrict main-frame navigation to that document. |
| [`Bridge::Bridge`](src/desktop_qt.cpp#L80), [`Bridge::~Bridge`](src/desktop_qt.cpp#L85), [`Bridge::postMessage`](src/desktop_qt.cpp#L90) | Own a one-worker pool, drain it on teardown and resolve requests via futures. The native chooser runs on the GUI thread. Limits on message size and pending count bound queued work. |
| [`clientScript`](src/desktop_qt.cpp#L136) | Inject the bundled WebChannel client and a promise adapter before page scripts. Both hosts can use the same JavaScript call sites. |
| [`desktop`](src/desktop_qt.cpp#L167) | Create a private profile, view and channel with a local icon and navigation guard. A renderer termination or smoke timeout produces failure. |

### [src/export.cpp](src/export.cpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`field`](src/export.cpp#L37), [`number`](src/export.cpp#L42), [`flag`](src/export.cpp#L46) | Read optional JSON fields with explicit type checks so absent measurements survive as empty or fallback values. |
| [`escape`](src/export.cpp#L48), [`name`](src/export.cpp#L63), [`track`](src/export.cpp#L78), [`pct`](src/export.cpp#L79), [`seconds`](src/export.cpp#L80), [`metric`](src/export.cpp#L81) | Escape HTML and present labels, tracks, percentages, seconds and metric values consistently. Escaping is essential for free-text notes and captions. |
| [`millis`](src/export.cpp#L89), [`clockText`](src/export.cpp#L93), [`at`](src/export.cpp#L103), [`count`](src/export.cpp#L104) | Convert timestamps into clock strings, look up indexed rows and extract counts. Shared rounding prevents conflicting subtitle and page times. |
| [`table`](src/export.cpp#L106), [`csv`](src/export.cpp#L122), [`finalCues`](src/export.cpp#L153), [`subtitles`](src/export.cpp#L166) | Create tables, quote CSV data, retain finalized cues and produce per-track SubRip text. Superseded drafts would otherwise duplicate speech. |
| [`chart`](src/export.cpp#L190), [`expressionSummary`](src/export.cpp#L246), [`comparison`](src/export.cpp#L276) | Draw inline charts and summarize expressions and participant comparisons. Keeping visualization self-contained allows offline reading. |
| [`timing`](src/export.cpp#L298), [`countsTable`](src/export.cpp#L316), [`report`](src/export.cpp#L322) | Format timing and count details and assemble the printable HTML document. Diagnostic context travels with results. |
| [`prepare`](src/export.cpp#L461), [`export_bundle`](src/export.cpp#L474) | Prepare export content and write it into a new report directory, cleaning incomplete output after errors. Export should never overwrite an earlier session. |

### [src/expression.cpp](src/expression.cpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`center`](src/expression.cpp#L28), [`alignFace`](src/expression.cpp#L38), [`probabilities`](src/expression.cpp#L86), [`smooth`](src/expression.cpp#L100) | Find the alignment center, warp to the expected face geometry, convert logits into normalized scores and smooth repeated estimates. Scores are model outputs, independent of the practice labels. |
| [`LargeExpression::infer`](src/expression.cpp#L121), [`LargeExpression::run`](src/expression.cpp#L126), [`LargeExpression::invalidate`](src/expression.cpp#L153) | Run the large classifier off the tracking thread and invalidate work tied to an old face. A result crossing a reset could otherwise be assigned to another observation. |
| [`LargeExpression::LargeExpression`](src/expression.cpp#L159), [`LargeExpression::device`](src/expression.cpp#L164), [`LargeExpression::reset`](src/expression.cpp#L173), [`LargeExpression::process`](src/expression.cpp#L177) | Initialize the heavy worker, report its backend, reset its state and coordinate image submissions with results. Asynchronous operation limits interference with tracking. |
| [`options`](src/expression.cpp#L203), [`ExpressionModel::Impl::Impl`](src/expression.cpp#L227), [`ExpressionModel::Impl::infer`](src/expression.cpp#L231) | Create bounded ONNX session options and a lightweight classifier. Face alignment and tensor preprocessing must match the exported network. |
| [`ExpressionModel::ExpressionModel`](src/expression.cpp#L239), [`ExpressionModel::~ExpressionModel`](src/expression.cpp#L241), [`ExpressionModel::useFmae`](src/expression.cpp#L242), [`ExpressionModel::usingFmae`](src/expression.cpp#L249), [`ExpressionModel::reset`](src/expression.cpp#L251), [`ExpressionModel::process`](src/expression.cpp#L256) | Manage both models, choose FMAE when requested and usable, clear history at boundaries and return optional scores to the measurement worker. |

### [src/fmae.cpp](src/fmae.cpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`registry`](src/fmae.cpp#L25) | Load or look up a backend once under a mutex. Windows and Linux use application-relative plugin paths. Apple uses its linked Metal registry. |
| [`adapters`](src/fmae.cpp#L75), [`backend`](src/fmae.cpp#L101) | Enumerate real GPU classes, skip known software adapters, check spare memory and initialize the requested device. CPU workers have a thread limit. |
| [`context`](src/fmae.cpp#L116), [`cpuOverride`](src/fmae.cpp#L123), [`graphicsDevices`](src/fmae.cpp#L128) | Allocate graph metadata, honor the troubleshooting override and expose device descriptions from the same registry used during inference. |
| [`Model::Impl::weight`](src/fmae.cpp#L149), [`Model::Impl::linear`](src/fmae.cpp#L154), [`Model::Impl::norm`](src/fmae.cpp#L159) | Read weights with the expected dimensions and construct reusable linear and normalization operations. A single fixed stream layout avoids parsing a training graph at runtime. |
| [`Model::Impl::attention`](src/fmae.cpp#L164), [`Model::Impl::build`](src/fmae.cpp#L176), [`Model::Impl::Impl`](src/fmae.cpp#L197) | Construct attention and transformer blocks, allocate persistent graph buffers and transfer validated weights once. Each prediction can reuse allocations. |
| [`Model::Model`](src/fmae.cpp#L225), [`Model::~Model`](src/fmae.cpp#L251), [`Model::device`](src/fmae.cpp#L252) | Try only permitted device classes before the CPU, own resources with the model and report the actual chosen device. The preference alone cannot describe a fallback. |
| [`Model::predict`](src/fmae.cpp#L257), [`testModel`](src/fmae.cpp#L270) | Validate patch dimensions, execute the graph and require finite class logits. The updater also performs a trial prediction to catch runtime failures before activation. |

### [src/fmae_weights.cpp](src/fmae_weights.cpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`check`](src/fmae_weights.cpp#L15), [`u16`](src/fmae_weights.cpp#L19), [`u32`](src/fmae_weights.cpp#L20) | Check format assumptions and decode little-endian header integers explicitly. Corrupt offsets must not cause unbounded reads. |
| [`elements`](src/fmae_weights.cpp#L28), [`positions`](src/fmae_weights.cpp#L38), [`convert`](src/fmae_weights.cpp#L86) | Validate tensor element counts and positional layout, then extract the required arrays in inference order. Only the supported checkpoint structure can be converted. |

### [src/game.cpp](src/game.cpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`Game::Track::update`](src/game.cpp#L47), [`Game::Track::score`](src/game.cpp#L80) | Accumulate usable time, maintain fast and background estimates, keep a trailing minute of samples, reduce it to fifty and normalize change that has lasted a second, or two seconds of speech for pitch. Both upward and downward deviations can move the percentile. Drops in pitch, lip press and chin height and a more pleasant face count for less. The strongest absolute changes supply the highlights. |
| [`Game::record`](src/game.cpp#L104) | Assemble timestamped readings from sufficiently recent, calibrated signals. Sharing immutable snapshots prevents later samples from changing the baseline attached to an earlier reading. |
| [`unpleasant`](src/game.cpp#L36), [`Game::restartExpression`](src/game.cpp#L139) | Reduce the seven expression scores to one direction, from clearly pleasant to clearly unpleasant. Start that signal over when FMAE fails and MobileFaceNet takes its place. |
| [`Game::pitch`](src/game.cpp#L118), [`Game::resetFace`](src/game.cpp#L128), [`Game::audio`](src/game.cpp#L140), [`Game::video`](src/game.cpp#L158) | Update pitch, start over after a second face, a jump or more than three seconds without a face, and ingest gated audio and video observations. A consonant keeps the last pitch. The meter never observes a truth label. |
| [`Game::empty`](src/game.cpp#L223), [`Game::state`](src/game.cpp#L231) | Construct an explicit unavailable state or combine fresh cues and rank the current change against their baseline, for all cues and for each channel. A gap or insufficient evidence should yield no score. |

### [src/lips.cpp](src/lips.cpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`verify`](src/lips.cpp#L47), [`meanFace`](src/lips.cpp#L74), [`threads`](src/lips.cpp#L109) | Validate visual model assets, read the alignment template and budget CPU threads. Fail early on a layout the encoder cannot consume. |
| [`quantile`](src/lips.cpp#L113), [`center`](src/lips.cpp#L122), [`eyeGap`](src/lips.cpp#L124), [`changed`](src/lips.cpp#L126) | Compute robust geometry summaries, eye centers and separation, and detect discontinuities before treating successive mouths as the same track. |
| [`validateFrame`](src/lips.cpp#L130), [`validated`](src/lips.cpp#L135) | Check frame dimensions and storage before image operations. Shared validation prevents malformed RGB input from reaching an unchecked pixel read. |
| [`addLogs`](src/lips.cpp#L163), [`beam`](src/lips.cpp#L169) | Accumulate alternate log paths stably and search candidate CTC prefixes. Combining probability mass over paths avoids deciding solely from the highest-scoring frame token. |
| [`quality`](src/lips.cpp#L211), [`installed`](src/lips.cpp#L245) | Screen crop sequences and test asset availability. A present file and a usable sequence answer separate questions. |
| [`sampleIndices`](src/lips.cpp#L252), [`crop`](src/lips.cpp#L284) | Select indices on the model time grid and generate aligned mouth images. A change in camera frame rate should not directly change speech rate in the network. |
| [`activity`](src/lips.cpp#L322), [`quietBoundary`](src/lips.cpp#L343) | Estimate inter-crop activity and identify low-motion positions for splitting long utterances, reducing cuts through moving lips. |
| [`render`](src/lips.cpp#L393), [`bestPath`](src/lips.cpp#L412) | Turn tokens into text and compute the greedy path by handling blanks and repeats. This provides a low-cost alternative to a wider decoder search. |
| [`openEncoder`](src/lips.cpp#L427), [`decode`](src/lips.cpp#L448) | Open the ONNX encoder with the expected session configuration and convert scores or hidden states into a caption hypothesis. |
| [`VisualSpeech::Impl::Impl`](src/lips.cpp#L470), [`VisualSpeech::VisualSpeech`](src/lips.cpp#L512), [`VisualSpeech::~VisualSpeech`](src/lips.cpp#L515), [`VisualSpeech::reference`](src/lips.cpp#L516) | Construct and release a visual recognizer, expose the fixed reference geometry and keep model data scoped to that recognizer. |
| [`VisualSpeech::locate`](src/lips.cpp#L518), [`VisualSpeech::predict`](src/lips.cpp#L531), [`VisualSpeech::transcribeCrops`](src/lips.cpp#L600), [`VisualSpeech::transcribe`](src/lips.cpp#L623) | Locate a usable face, run prediction and transcribe either prepared crops or source frames. The crop entry point also supports isolated decoder comparisons. |
| [`Input::t`](src/lips.cpp#L705), [`Input::precise`](src/lips.cpp#L709), [`clipEnd`](src/lips.cpp#L719), [`screen`](src/lips.cpp#L730) | Expose input timestamps and landmark availability, bound the final clip and exclude samples that cannot support a usable caption. |
| [`LipStream::Impl::Impl`](src/lips.cpp#L793), [`LipStream::Impl::finish`](src/lips.cpp#L811), [`LipStream::Impl::setStatus`](src/lips.cpp#L833), [`LipStream::Impl::notice`](src/lips.cpp#L838) | Set up the stream's preparation and decoder workers, coordinate completion and publish status or warnings. A local tracking problem need not stop unrelated analysis. |
| [`LipStream::Impl::skip`](src/lips.cpp#L849), [`LipStream::Impl::push`](src/lips.cpp#L860), [`LipStream::Impl::mark`](src/lips.cpp#L893), [`LipStream::Impl::next`](src/lips.cpp#L932) | Account for skipped work, enqueue input and match it with later tracking marks before consuming the next item. Bounded waits keep stalled tracking from blocking live video. |
| [`LipStream::Impl::conflicted`](src/lips.cpp#L954), [`LipStream::Impl::submit`](src/lips.cpp#L960), [`LipStream::Impl::commit`](src/lips.cpp#L980) | Screen conflicts, submit a draft or final job and advance the utterance boundary. Committing a prefix preserves an unconsumed tail for the next utterance. |
| [`LipStream::Impl::closeGap`](src/lips.cpp#L997), [`LipStream::Impl::gap`](src/lips.cpp#L1004), [`LipStream::Impl::paused`](src/lips.cpp#L1014) | Track interruptions, close a gap and decide when processing may resume. Missing video is different from observed stillness. |
| [`LipStream::Impl::store`](src/lips.cpp#L1031), [`LipStream::Impl::anchor`](src/lips.cpp#L1063), [`LipStream::Impl::alignOne`](src/lips.cpp#L1105), [`LipStream::Impl::clearAnchors`](src/lips.cpp#L1126) | Store crops, maintain landmark anchors, align a pending sample and reset anchors after a break. Reusing compatible geometry limits jitter. |
| [`LipStream::Impl::reject`](src/lips.cpp#L1133), [`LipStream::Impl::flush`](src/lips.cpp#L1138), [`LipStream::Impl::accept`](src/lips.cpp#L1158) | Reject or accept each candidate observation and flush remaining samples at a boundary. Rejected observations still contribute to coverage diagnostics. |
| [`LipStream::Impl::prepareLoop`](src/lips.cpp#L1193), [`LipStream::Impl::processJob`](src/lips.cpp#L1235), [`LipStream::Impl::decodeLoop`](src/lips.cpp#L1279) | The preparation worker turns timed input into jobs. The job handler runs inference and emits results, and the decoder loop serializes jobs so newer revisions can replace drafts in order. |
| [`LipStream::LipStream`](src/lips.cpp#L1300), [`LipStream::~LipStream`](src/lips.cpp#L1304), [`LipStream::push`](src/lips.cpp#L1305), [`LipStream::mark`](src/lips.cpp#L1306), [`LipStream::finish`](src/lips.cpp#L1307) | Own the asynchronous pipeline and provide the session with input, tracking-mark and completion methods. The destructor and explicit drain protect worker lifetimes. |
| [`LipStream::status`](src/lips.cpp#L1309), [`LipStream::dropped`](src/lips.cpp#L1313), [`LipStream::dropped_frames`](src/lips.cpp#L1314), [`LipStream::failed`](src/lips.cpp#L1315) | Return current status, counts for dropped work and frames, and fatal failures. These are separate from the quality of returned words. |

### [src/main.cpp](src/main.cpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`stopped`](src/main.cpp#L20), [`envpath`](src/main.cpp#L21) | Set a signal-safe interruption flag and resolve environment overrides through the UTF-8 path adapter. Cleanup runs in normal control flow. |
| [`checkCamera`](src/main.cpp#L27) | Exercise the actual camera path with a time and frame bound, without microphone, model workers or report writing. |
| [`mainLoop`](src/main.cpp#L60), [`main`](src/main.cpp#L244) | Parse switches, establish application and model roots, select desktop or console processing, and map top-level exceptions to an exit status. |

### [src/media.cpp](src/media.cpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`check`](src/media.cpp#L27), [`Input::~Input`](src/media.cpp#L49) | Turn FFmpeg return codes into failures and release streams, pipes or helper processes. Shutdown must work even after partial initialization. |
| [`Input::remember`](src/media.cpp#L74), [`Input::drain`](src/media.cpp#L85), [`Input::diagnosis`](src/media.cpp#L106) | Retain bounded diagnostic text, drain the helper's stderr and convert failures to an actionable reason. A noisy helper must not block its own media pipe. |
| [`Input::progress`](src/media.cpp#L139), [`Input::interrupted`](src/media.cpp#L143), [`Input::pull`](src/media.cpp#L151), [`Input::open`](src/media.cpp#L186) | Track read progress and interruptions, pull bytes and open either a file or a process-backed stream. Cancellation must break a stalled input. |
| [`rate`](src/media.cpp#L266), [`FramePool::acquire`](src/media.cpp#L278) | Interpret frame rates and reuse RGB frame storage only after its consumers release it. Shared immutable frames avoid independent preview and inference copies. |
| [`Decoder::~Decoder`](src/media.cpp#L308), [`Decoder::init`](src/media.cpp#L315), [`Decoder::image`](src/media.cpp#L377) | Manage decoder, resampler and scaler resources, initialize for the selected stream and produce display-oriented images. Rotation must be reflected in downstream geometry too. |
| [`command`](src/media.cpp#L422), [`probe`](src/media.cpp#L438) | Assemble capture arguments and inspect file streams and duration. Probe results decide whether a selected track can actually run. |
| [`Feed::run`](src/media.cpp#L476) | Demux, decode, convert timestamps and deliver video or PCM through callbacks. Handle delayed frames and end-of-stream draining so the last observations are included. |

### [src/model_catalog.cpp](src/model_catalog.cpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`included`](src/model_catalog.cpp#L9), [`require`](src/model_catalog.cpp#L28), [`hex`](src/model_catalog.cpp#L32), [`digits`](src/model_catalog.cpp#L35) | Parse the compiled manifest and validate format, hexadecimal digests and decimal identifiers. Remote metadata cannot add arbitrary local paths. |
| [`googleMetadata`](src/model_catalog.cpp#L38), [`date`](src/model_catalog.cpp#L44), [`sibling`](src/model_catalog.cpp#L49) | Build approved metadata queries, parse dates and locate a particular published file. Repository-level timestamps alone cannot prove weights changed. |
| [`files`](src/model_catalog.cpp#L57), [`label`](src/model_catalog.cpp#L102) | Expand a track into bounded files and verified revision metadata, then derive a human-readable version label. |
| [`latest`](src/model_catalog.cpp#L115) | Compare publisher generations, revisions, dependencies and digests to the installed track. Reject incompatible structures before presenting an update. |

### [src/model_manager.cpp](src/model_manager.cpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`checkpoint`](src/model_manager.cpp#L23), [`checksum`](src/model_manager.cpp#L30), [`verified`](src/model_manager.cpp#L79) | Check cancellation, stream local digests and match each candidate against the expected length and checksum. An interrupted check cannot establish trust. |
| [`Track::action`](src/model_manager.cpp#L167), [`Track::total`](src/model_manager.cpp#L172), [`Track::status`](src/model_manager.cpp#L178), [`Track::inspect`](src/model_manager.cpp#L188) | Derive the available action, byte count and UI state from readiness and offered revisions. Inspection checks whether the local pack is whole. |
| [`Stage::Stage`](src/model_manager.cpp#L226), [`Stage::~Stage`](src/model_manager.cpp#L236) | Create a uniquely named directory under the profile store and remove it on scope exit unless explicitly retained. Cancellation and failure share cleanup. |
| [`completeVisionPack`](src/model_manager.cpp#L246), [`testModel`](src/model_manager.cpp#L270) | Complete a legacy vision pack from verified files when possible and test candidate runtimes before changing the active model. |
| [`ModelManager::Impl::Impl`](src/model_manager.cpp#L303), [`ModelManager::Impl::save`](src/model_manager.cpp#L391) | Reconstruct tracks from local preferences and the selected model tree. Save model choices as a coherent snapshot so a partial install cannot become active. |
| [`ModelManager::Impl::retire`](src/model_manager.cpp#L403), [`ModelManager::Impl::status`](src/model_manager.cpp#L420), [`ModelManager::Impl::progress`](src/model_manager.cpp#L426) | Retire only an owned obsolete pack, report current track states and publish progress under synchronization. Bundled files are shared inputs. |
| [`ModelManager::Impl::check`](src/model_manager.cpp#L431) | Verify local tracks and request bounded publisher metadata. An offline or incompatible publisher must leave a working installation usable. |
| [`ModelManager::Impl::restoreExpression`](src/model_manager.cpp#L471) | Fetch and check a large checkpoint, convert only the required tensors and remove scratch data. The source digest and converted digest refer to different byte streams. |
| [`ModelManager::Impl::install`](src/model_manager.cpp#L496) | Select verified local copies or download missing data into staging, convert special assets, exercise the model, save the new manifest and retire the superseded pack. |
| [`ModelManager::Impl::run`](src/model_manager.cpp#L599), [`ModelManager::Impl::action`](src/model_manager.cpp#L624) | Resolve the job in one worker and validate each command against its current track state. Cancellation requests cooperative stop and a second modifying operation cannot overlap. |
| [`ModelManager::ModelManager`](src/model_manager.cpp#L659), [`ModelManager::~ModelManager`](src/model_manager.cpp#L661), [`ModelManager::action`](src/model_manager.cpp#L666), [`ModelManager::configure`](src/model_manager.cpp#L669) | Own the worker, expose model actions and snapshot selected roots, enabled tracks, processor and digest constraints into the next session's options. |

### [src/model_transfer.cpp](src/model_transfer.cpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`download`](src/model_transfer.cpp#L190) | Stream HTTPS through a curl child with bounded time, size and redirects, optionally requesting an exact byte range. Account for bytes again while copying, propagate cancellation and remove partial destinations. |

### [src/reference.cpp](src/reference.cpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`measurements`](src/reference.cpp#L20), [`validate_change`](src/reference.cpp#L38), [`validate_labels`](src/reference.cpp#L46), [`session_key`](src/reference.cpp#L54) | Sort and validate finite feature values, restrict labels to known Boolean keys and map session identifiers to stable digests. Consistent order lets numeric distances mean the same thing across files. |
| [`Validation::accuracy`](src/reference.cpp#L67), [`Counts::status`](src/reference.cpp#L76), [`Counts::rank`](src/reference.cpp#L88) | Compute balanced accuracy, expose validation counts and pick the measurement set to report. |
| [`weights`](src/reference.cpp#L102), [`inclusive`](src/reference.cpp#L120), [`Nearest::yes`](src/reference.cpp#L125), [`nearest`](src/reference.cpp#L132) | Construct feature scales, retain equal-distance neighbors and count positive votes after excluding ineligible observations. A tie at the cutoff must not depend on insertion order. |
| [`Profile::fit_group`](src/reference.cpp#L167), [`Profile::fit`](src/reference.cpp#L213) | Fit within compatible feature schemas and labels, withholding a session when measuring generalization. Vectors with different missing features cannot simply be subtracted. |
| [`Scripted::fit_linear`](src/reference.cpp#L268), [`Scripted::calibrate`](src/reference.cpp#L316), [`Scripted::beatsChance`](src/reference.cpp#L337), [`Scripted::fit`](src/reference.cpp#L354) | Combine the cues of a scripted answer into one score, calibrate it on held-out sessions and decide whether the answers can be told apart at all. |
| [`ReferenceSnapshot::Impl::Impl`](src/reference.cpp#L469), [`inputs`](src/reference.cpp#L433), [`ReferenceSnapshot::Impl::centered`](src/reference.cpp#L453), [`ReferenceSnapshot::Impl::status`](src/reference.cpp#L493), [`ReferenceSnapshot::ReferenceSnapshot`](src/reference.cpp#L515), [`ReferenceSnapshot::estimate`](src/reference.cpp#L517) | Hold a fitted view of saved examples, keep scripted answers with sound, picture or both apart, supply a session norm for older examples, expose coverage and produce estimates for compatible new observations. Fixed snapshots avoid learning from a session while scoring it. |
| [`ReferenceStore::ReferenceStore`](src/reference.cpp#L563), [`ReferenceStore::current_locked`](src/reference.cpp#L601), [`ReferenceStore::status`](src/reference.cpp#L606), [`ReferenceStore::snapshot`](src/reference.cpp#L611) | Load stored observations, rebuild the cached view under lock when needed and return its status or a stable snapshot. |
| [`ReferenceStore::add`](src/reference.cpp#L623), [`ReferenceStore::clear`](src/reference.cpp#L648) | Validate and persist new examples or clear the store and invalidate cached comparisons. Changes to the persistent examples apply to future snapshots. |

### [src/session.cpp](src/session.cpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`latency`](src/session.cpp#L15), [`chronological`](src/session.cpp#L35), [`increment`](src/session.cpp#L43), [`uniqueCounts`](src/session.cpp#L44) | Normalize delay diagnostics, sort results by source time, update counters and count distinct captions. A caption revision is different from another utterance. |
| [`Session::Impl::Impl`](src/session.cpp#L96), [`Session::Impl::warn`](src/session.cpp#L103), [`Session::Impl::skip`](src/session.cpp#L109), [`Session::Impl::cancel`](src/session.cpp#L124) | Construct the per-session graph, collect warnings and skips and propagate stop to workers and any recovery pass. |
| [`Session::Impl::clock`](src/session.cpp#L134), [`Session::Impl::stale`](src/session.cpp#L148), [`Session::Impl::refTime`](src/session.cpp#L152) | Compute presentation and measurement clocks, detect stale streams and choose a reference timestamp grounded in captured data. Wall time and source time can diverge. |
| [`Session::Impl::compare`](src/session.cpp#L153), [`Session::Impl::change`](src/session.cpp#L163), [`Session::Impl::refLoop`](src/session.cpp#L169) | Schedule comparison windows, relate their cues to the session so far and run participant matching on a separate consumer. A latest-only queue keeps expensive reference work off the tracker. |
| [`Session::Impl::veto`](src/session.cpp#L190), [`Session::Impl::publish`](src/session.cpp#L208) | Veto incompatible visual intervals and merge incoming caption drafts or final rows by identity. A new result must not resurrect a vetoed interval. |
| [`Session::Impl::loadTrack`](src/session.cpp#L255), [`Session::Impl::init`](src/session.cpp#L299) | Start only requested models with usable tracks, isolate load errors, and overlap independent initialization where possible. Vision must exist before the expression extension. |
| [`Session::Impl::tracked`](src/session.cpp#L350), [`Session::Impl::videoLoop`](src/session.cpp#L414), [`Session::Impl::audioLoop`](src/session.cpp#L466) | Consume tracked measurements, process frames in the vision worker and decode utterances in the audio worker. Each publishes through synchronized session state. |
| [`Session::Impl::submit`](src/session.cpp#L499), [`Session::Impl::pace`](src/session.cpp#L514), [`Session::Impl::input`](src/session.cpp#L525) | Submit bounded speech work, pace ordinary file playback and build media callbacks. Fast analysis can wait for capacity where live input cannot. |
| [`Session::Impl::captureLoop`](src/session.cpp#L551) | Drive one selected input with error and termination handling so consumers can drain when capture stops. |
| [`Session::Impl::repair`](src/session.cpp#L631) | Conditionally rerun an intact recording without the real-time deadline. Accept only complete frame, audio, model and drop checks. Retain first-pass diagnostics on failure or cancellation. |
| [`Session::Impl::run`](src/session.cpp#L734) | Orchestrate startup, feeding, queue closure, worker joins, optional recovery and terminal state. Finishing input precedes completion of outstanding inference. |
| [`Session::Impl::ack`](src/session.cpp#L850), [`Session::Impl::state`](src/session.cpp#L862), [`Session::Impl::action`](src/session.cpp#L992) | Acknowledge delivered changes, build UI or report snapshots and apply allowed mutations such as stopping, adding notes or saving a label. Report generation excludes the live game meter. |
| [`Session::Session`](src/session.cpp#L1063), [`Session::~Session`](src/session.cpp#L1064), [`Session::run`](src/session.cpp#L1065), [`Session::done`](src/session.cpp#L1066), [`Session::cancel`](src/session.cpp#L1067) | Own the opaque implementation, run it on the caller's worker, report completion and propagate shutdown. Clients do not manipulate individual worker locks. |
| [`Session::state`](src/session.cpp#L1068), [`Session::action`](src/session.cpp#L1069) | Forward read-only snapshots and interactive requests through a narrow facade shared by both desktop hosts. |

### [src/stats.cpp](src/stats.cpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`Stats::record`](src/stats.cpp#L7), [`Stats::video`](src/stats.cpp#L42), [`Stats::audio`](src/stats.cpp#L57) | Record per-signal aggregates and feed video and audio measurements on their respective source clocks. A missing metric does not count as a zero. |
| [`Stats::features`](src/stats.cpp#L81), [`Stats::summary`](src/stats.cpp#L236), [`Stats::timeline`](src/stats.cpp#L259) | Assemble window features for participant comparison, summarize the session and emit one-second timeline rows. These products have different time horizons. |
| [`Stats::cues`](src/stats.cpp#L130), [`SessionNorm::add`](src/stats.cpp#L212), [`SessionNorm::relative`](src/stats.cpp#L216) | Measure the cues for the scripted comparison and subtract the mean of earlier windows in the session. A cue that is missing for part of the window does not discard the others. |

### [src/util.cpp](src/util.cpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`hash`](src/util.cpp#L21), [`uuid`](src/util.cpp#L29) | Generate a deterministic digest where repeatable grouping matters and a new random identifier for independent outputs or sessions. |
| [`write_private`](src/util.cpp#L35), [`run_command`](src/util.cpp#L65) | Write private files with replacement safeguards and invoke native commands with argument vectors. Avoid shell interpolation of user paths. |
| [`preview`](src/util.cpp#L101), [`graphicsInventory`](src/util.cpp#L150), [`inventory`](src/util.cpp#L156) | Produce compressed previews and report available graphics adapters and installed model families. Inventory is cheaper than loading full inference graphs. |

### [src/vision.cpp](src/vision.cpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`checked`](src/vision.cpp#L29), [`validate`](src/vision.cpp#L39), [`makeImage`](src/vision.cpp#L51) | Validate task results and input bounds and wrap RGB memory for MediaPipe. The source frame must outlive the call that consumes its pixels. |
| [`Detector::Detector`](src/vision.cpp#L62), [`Detector::Detector`](src/vision.cpp#L71), [`Detector::operator=`](src/vision.cpp#L72), [`Detector::~Detector`](src/vision.cpp#L73) | Own one task handle. Copy operations are deleted so the matched cleanup function runs once per handle. |
| [`Owned::Owned`](src/vision.cpp#L86), [`Owned::Owned`](src/vision.cpp#L87), [`Owned::operator=`](src/vision.cpp#L88), [`Owned::~Owned`](src/vision.cpp#L89), [`Owned::reset`](src/vision.cpp#L90), [`Owned::detect`](src/vision.cpp#L96) | Give detector outputs scoped ownership and clear an old result before the next detection. MediaPipe allocates nested result fields with its own release contract. |
| [`PoseWorker::run`](src/vision.cpp#L115), [`PoseWorker::PoseWorker`](src/vision.cpp#L129), [`PoseWorker::~PoseWorker`](src/vision.cpp#L131), [`PoseWorker::submit`](src/vision.cpp#L136), [`PoseWorker::wait`](src/vision.cpp#L141), [`PoseWorker::last`](src/vision.cpp#L145) | Maintain a dedicated pose worker. Submit a bounded unit of work, wait for a result when needed and reuse a valid previous observation when a pose evaluation is skipped. |
| [`Point::operator+`](src/vision.cpp#L150), [`Point::operator-`](src/vision.cpp#L151), [`Point::operator/`](src/vision.cpp#L152), [`Point::inside`](src/vision.cpp#L153), [`Point::pair`](src/vision.cpp#L154), [`distance`](src/vision.cpp#L157), [`bounded`](src/vision.cpp#L160) | Implement vector arithmetic, coordinate validity, pair conversion, distance and clamping. Shared geometry keeps derived measurements in compatible units. |
| [`BlazeFace::Impl::Impl`](src/vision.cpp#L168), [`BlazeFace::BlazeFace`](src/vision.cpp#L172), [`BlazeFace::~BlazeFace`](src/vision.cpp#L173), [`BlazeFace::locate`](src/vision.cpp#L175) | Hold the short-range face detector and return landmarks suitable for visual speech alignment when a crop can be supported. |
| [`Vision::Impl::Impl`](src/vision.cpp#L209), [`Vision::Impl::poseDue`](src/vision.cpp#L214), [`Vision::Impl::pair`](src/vision.cpp#L225), [`Vision::Impl::process`](src/vision.cpp#L264), [`Vision::Vision`](src/vision.cpp#L308), [`Vision::~Vision`](src/vision.cpp#L310), [`Vision::useFmae`](src/vision.cpp#L311), [`Vision::process`](src/vision.cpp#L317), [`Vision::processPair`](src/vision.cpp#L318) | Coordinate face and pose tasks, choose when a new pose is due, process current observations or pipeline a pair and attach FMAE on demand. |
| [`clipped`](src/vision.cpp#L330), [`rounded`](src/vision.cpp#L331), [`midpoint`](src/vision.cpp#L332), [`roll`](src/vision.cpp#L333), [`pixels`](src/vision.cpp#L338) | Bound and round reported values, derive midpoints, orientation and pixel coordinates from landmarks. Display rounding happens after geometry. |
| [`line`](src/vision.cpp#L352), [`headAngles`](src/vision.cpp#L361), [`green`](src/vision.cpp#L383), [`contrast`](src/vision.cpp#L387) | Draw or sample geometric features, estimate head orientation, extract green-channel values and compute contrast. These helpers feed overlays and quality checks. |
| [`Border::Border`](src/vision.cpp#L407), [`Border::changed`](src/vision.cpp#L420), [`copyCorners`](src/vision.cpp#L436), [`translation`](src/vision.cpp#L445) | Compare the frame border and corner samples for scene or camera motion. Apparent participant movement may have been caused by the camera. |
| [`event`](src/vision.cpp#L516), [`quantile`](src/vision.cpp#L521), [`Pulse::step`](src/vision.cpp#L534) | Emit timed events, estimate robust quantiles and advance a pulse detector for threshold crossings. Counting state transitions avoids one event per positive frame. |
| [`coefficients`](src/vision.cpp#L574), [`has`](src/vision.cpp#L585), [`shapeScores`](src/vision.cpp#L588), [`eyeScore`](src/vision.cpp#L607) | Extract named blendshapes, check signal availability and combine features into expression and eye estimates. Missing coefficients cannot automatically support a positive event. |
| [`Measurements::Impl::clearFace`](src/vision.cpp#L638), [`Measurements::Impl::clear`](src/vision.cpp#L649), [`Measurements::Impl::holdEvents`](src/vision.cpp#L656) | Clear per-face and global histories or inhibit events during a disturbance. This limits carryover across cuts, tracking loss and new subjects. |
| [`Measurements::Impl::camera`](src/vision.cpp#L675), [`Measurements::Impl::body`](src/vision.cpp#L704) | Measure scene stability and use visible pose points to update body motion, scale and geometry. Partial or ambiguous poses cannot support every signal. |
| [`Measurements::Impl::happy`](src/vision.cpp#L753), [`Measurements::Impl::expressions`](src/vision.cpp#L776), [`Measurements::Impl::mouth`](src/vision.cpp#L798) | Track smile-related observations, integrate classifier scores and calculate mouth behavior. Shape coefficients and learned class scores remain distinct. |
| [`Measurements::Impl::face`](src/vision.cpp#L839), [`Measurements::Impl::process`](src/vision.cpp#L928) | Combine landmarks and timed features into frame observations with optional overlays. Quality and subject count govern which downstream consumers get values. |
| [`Measurements::Measurements`](src/vision.cpp#L996), [`Measurements::~Measurements`](src/vision.cpp#L1002), [`Measurements::useFmae`](src/vision.cpp#L1003), [`Measurements::process`](src/vision.cpp#L1010) | Provide the public measurement lifetime, optional expression extension and processing entry point used by the vision wrapper and controlled tests. |

### [src/visual_decoder.cpp](src/visual_decoder.cpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`logSum`](src/visual_decoder.cpp#L22), [`Reader::Reader`](src/visual_decoder.cpp#L37), [`Reader::get_model_id`](src/visual_decoder.cpp#L38), [`Reader::get_file`](src/visual_decoder.cpp#L39) | Accumulate alternative log scores safely and expose prepared byte streams through CTranslate2's reader interface. The decoder needs only the converted inference weights. |
| [`Choice::operator<`](src/visual_decoder.cpp#L60), [`joint`](src/visual_decoder.cpp#L67), [`expand`](src/visual_decoder.cpp#L73) | Order beam candidates, combine evidence and expand a prefix with possible next tokens. Bounded search makes the compute budget predictable at a given width. |
| [`PrefixEvidence::PrefixEvidence`](src/visual_decoder.cpp#L117), [`PrefixEvidence::before`](src/visual_decoder.cpp#L128), [`PrefixEvidence::extension`](src/visual_decoder.cpp#L134), [`PrefixEvidence::complete`](src/visual_decoder.cpp#L143), [`PrefixEvidence::extend`](src/visual_decoder.cpp#L145) | Initialize CTC evidence and compute prefix, extension and completion scores with separate blank and repeated-symbol paths. Extension reuses already computed evidence. |
| [`VisualDecoder::Impl::Impl`](src/visual_decoder.cpp#L170), [`VisualDecoder::VisualDecoder`](src/visual_decoder.cpp#L174), [`VisualDecoder::~VisualDecoder`](src/visual_decoder.cpp#L178), [`VisualDecoder::predict`](src/visual_decoder.cpp#L180) | Create and own the attention decoder, consume encoder states and return the selected token sequence. The public interface hides model-specific storage and search state. |

### [include/capture_devices.hpp](include/capture_devices.hpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`parse`](include/capture_devices.hpp#L10) | Interpret DirectShow monikers or AVFoundation sections and identifiers, exclude displays and disambiguate duplicate labels. A friendly name alone need not uniquely identify an input. |
| [`select`](include/capture_devices.hpp#L79) | Validate current device IDs against the list and construct preferred and fallback FFmpeg arguments for the same input. Empty selections disable the corresponding track. |

### [include/channel.hpp](include/channel.hpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`allowTrackingBurst`](include/channel.hpp#L16) | Permit at most two extra waiting images when their timestamp span is at most 140 ms. This absorbs short inference stalls without allowing sustained queue growth. |
| [`Channel::Channel`](include/channel.hpp#L31), [`Channel::send`](include/channel.hpp#L36) | Require positive capacity and select blocking, drop or replacement behavior at send time. The queue and its peak are updated together under the mutex. |
| [`Channel::receive`](include/channel.hpp#L56), [`Channel::pending`](include/channel.hpp#L66), [`Channel::close`](include/channel.hpp#L70) | Receive in FIFO order, inspect occupancy and wake waiters at close. Consumers may drain items accepted before closure. |

### [include/common.hpp](include/common.hpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`AudioBlock::duration`](include/common.hpp#L19) | Translate the stored PCM sample count to seconds with the shared audio format so timing follows actual decoded samples. |

### [include/cpu.hpp](include/cpu.hpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`configureInferenceMemory`](include/cpu.hpp#L17), [`releaseInferenceMemory`](include/cpu.hpp#L26), [`availableProcessors`](include/cpu.hpp#L33) | Tune and trim glibc arenas only where available. Respect Linux CPU affinity when budgeting workers and fall back to a portable concurrency estimate elsewhere. |

### [include/desktop_app.hpp](include/desktop_app.hpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`DesktopApp::~DesktopApp`](include/desktop_app.hpp#L24), [`DesktopApp::DesktopApp`](include/desktop_app.hpp#L28), [`DesktopApp::fileinfo`](include/desktop_app.hpp#L36) | Construct profile-scoped services and probe an optional file. Shutdown requests cancellation before joining the worker. |
| [`DesktopApp::action`](include/desktop_app.hpp#L44) | Dispatch the allowlisted JSON commands. Check session and model-task preconditions, persist settings, freeze session options and export reports through native APIs. |

### [include/ffmpeg_qt.hpp](include/ffmpeg_qt.hpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`ffmpegPath`](include/ffmpeg_qt.hpp#L8) | Resolve a bundled capture executable first, then use supported system locations. Listing and capture need compatible device drivers. |

### [include/game.hpp](include/game.hpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`Game::Game`](include/game.hpp#L50) | Record whether the session has video. Signal selection and readiness depend on the input tracks. |

### [include/lips_benchmark.hpp](include/lips_benchmark.hpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`words`](include/lips_benchmark.hpp#L16), [`distance`](include/lips_benchmark.hpp#L58), [`argument`](include/lips_benchmark.hpp#L74) | Normalize UTF-8 transcripts consistently, compute edit distance and check CLI arguments. Reproducible scoring needs an explicit tokenization contract. |

### [include/media.hpp](include/media.hpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`Source::kinds`](include/media.hpp#L14), [`Source::select`](include/media.hpp#L22) | Describe available tracks and apply a valid audio or video selection. Only selected streams consume worker resources. |

### [include/processor.hpp](include/processor.hpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`processorName`](include/processor.hpp#L12), [`parseProcessor`](include/processor.hpp#L21) | Round-trip stable policy names across JSON and CLI, rejecting unknown strings. Driver indices are not stable across reboots. |
| [`allowCuda`](include/processor.hpp#L27), [`gpuOrder`](include/processor.hpp#L32) | Admit CUDA only for permitted modes and provide an ordered, bounded list of compatible expression backends. Explicit choices never silently switch to another GPU class. |

### [include/session.hpp](include/session.hpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`Options::modelRoot`](include/session.hpp#L13) | Resolve a model-specific override before the common model directory, so updated packs can coexist with bundled assets. |

### [include/settings.hpp](include/settings.hpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`validLayout`](include/settings.hpp#L6), [`validTheme`](include/settings.hpp#L25) | Require every card and summary tile exactly once in its permitted group and validate the theme enumeration. Invalid preferences cannot break page layout. |
| [`load`](include/settings.hpp#L29), [`processor`](include/settings.hpp#L44), [`update`](include/settings.hpp#L50) | Recover valid fields independently, expose a typed processor and validate a single change before persisting the whole settings object. One preference change preserves other fields. |

### [include/stats.hpp](include/stats.hpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`Stats::Metric::add`](include/stats.hpp#L9), [`Stats::clock`](include/stats.hpp#L40) | Add an observation to metric accumulators and align the feature clock with the streams in use. Time windows must be comparable across sources. |

### [include/util.hpp](include/util.hpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`pathUtf8`](include/util.hpp#L24), [`utf8Path`](include/util.hpp#L28) | Translate between filesystem paths and UTF-8 at application boundaries, especially on Windows with native wide paths. |
| [`now`](include/util.hpp#L31), [`epoch`](include/util.hpp#L34), [`rnd`](include/util.hpp#L37), [`str`](include/util.hpp#L41) | Separate monotonic timing from epoch timestamps and round or format output at the requested precision. |
| [`quantile`](include/util.hpp#L46), [`tail`](include/util.hpp#L53), [`trim`](include/util.hpp#L56) | Compute order statistics, bound retained data and normalize incidental whitespace for display or parsing. |
| [`getstr`](include/util.hpp#L60), [`has`](include/util.hpp#L63), [`dump`](include/util.hpp#L64), [`read`](include/util.hpp#L67) | Read typed string members, test collection membership and serialize or load data. Central accessors make absent and malformed fields predictable. |

### [include/visual_decoder.hpp](include/visual_decoder.hpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`PrefixEvidence::PrefixEvidence`](include/visual_decoder.hpp#L28) | Provide the default evidence state used while setting up incremental CTC candidates. |

### [ui/app.js](ui/app.js)

| Source entry | Behavior and rationale |
| --- | --- |
| [`$`](ui/app.js#L2), [`all`](ui/app.js#L3), [`setText`](ui/app.js#L4), [`esc`](ui/app.js#L8) | Find page elements, update text and escape content destined for markup. File names, captions and user labels are data. |
| [`time`](ui/app.js#L9), [`pct`](ui/app.js#L10), [`ratio`](ui/app.js#L11), [`active`](ui/app.js#L18), [`done`](ui/app.js#L19), [`videoSelected`](ui/app.js#L20) | Format time, percentages and ratios and decide whether the current session and input selection enable a control. |
| [`call`](ui/app.js#L21), [`toast`](ui/app.js#L24), [`on`](ui/app.js#L28), [`tab`](ui/app.js#L29) | Call the native promise bridge, surface feedback, connect handlers and switch tabs. Native errors need a visible recovery path. |
| [`device`](ui/app.js#L37), [`pick`](ui/app.js#L44), [`select`](ui/app.js#L62), [`group`](ui/app.js#L76) | Populate input lists, select files and tracks, and group displayed observations. The UI submits IDs from the offered inventory. |
| [`renderExpressions`](ui/app.js#L93), [`cssVar`](ui/app.js#L133), [`wave`](ui/app.js#L136) | Paint expression rows and the audio waveform using the current palette. A missing estimate and a measured zero are displayed differently. |
| [`applyTheme`](ui/app.js#L147), [`displayProcessor`](ui/app.js#L155), [`chooseProcessor`](ui/app.js#L165), [`names`](ui/app.js#L166) | Apply appearance and processor preferences, label the toolbar, list detected devices and submit one valid radio selection. Preserve an unavailable saved choice visibly until the user changes it. |
| [`statuses`](ui/app.js#L195), [`drawOverlay`](ui/app.js#L223), [`line`](ui/app.js#L240) | Translate native states for display and draw overlay geometry on the displayed video. Coordinates must follow the fitted image. |
| [`inputFailure`](ui/app.js#L241), [`update`](ui/app.js#L247) | Surface input-specific recovery suggestions and reconcile a new snapshot with controls, live cards and completion state. |
| [`displayTable`](ui/app.js#L331), [`captionLine`](ui/app.js#L337), [`showPages`](ui/app.js#L341), [`poll`](ui/app.js#L361) | Format rows and caption lines, page through long lists and request updates. Revision-aware rendering avoids duplicating provisional text. |
| [`table`](ui/app.js#L423), [`matchHTML`](ui/app.js#L424), [`changeGame`](ui/app.js#L430), [`ordinal`](ui/app.js#L454), [`renderGame`](ui/app.js#L458) | Present comparison tables, control the experimental meter, form ordinal labels and display the percentile or the scripted match with current evidence. Clear accessibility values when unavailable. |
| [`renderChannels`](ui/app.js#L532) | Show the separate ranks for voice, face and body under the dial. A channel without a usable signal gets a dash. |
| [`practiceRows`](ui/app.js#L544), [`renderRef`](ui/app.js#L556), [`dialog`](ui/app.js#L570) | Present participant examples and validation status, and use the shared dialog for confirmation or structured inputs. The native layer rechecks every mutation. |
| [`gaugeVisible`](ui/app.js#L597), [`smokePreview`](ui/app.js#L604), [`shown`](ui/app.js#L606), [`smokeLayout`](ui/app.js#L619), [`smokeExpressions`](ui/app.js#L630), [`smokeMeter`](ui/app.js#L659), [`checkSmoke`](ui/app.js#L680) | Exercise loading state, preview, visibility, arrangement, expression and meter display with controlled inputs, then combine completion assertions for the native test. |
| [`init`](ui/app.js#L707) | Fetch the initial state, restore saved settings, populate model and input controls and enable the optional smoke sequence. Event handlers in this file implement the transitions discussed above. |

### [ui/icons.js](ui/icons.js)

| Source entry | Behavior and rationale |
| --- | --- |
| [`glyph`](ui/icons.js#L34) | Return consistent inline SVG glyphs from the app's own icon set, avoiding network requests and platform-specific font symbols. |

### [ui/layout.js](ui/layout.js)

| Source entry | Behavior and rationale |
| --- | --- |
| [`setupCardLayout`](ui/layout.js#L5), [`byId`](ui/layout.js#L7), [`visible`](ui/layout.js#L17), [`snapshot`](ui/layout.js#L18) | Initialize the editor, resolve visible cards and snapshot the current order. Cancel must have a stable starting layout. |
| [`announce`](ui/layout.js#L22), [`apply`](ui/layout.js#L23), [`refresh`](ui/layout.js#L28) | Announce changes to assistive technology, apply the chosen order and update movement controls after each operation. |
| [`move`](ui/layout.js#L42), [`step`](ui/layout.js#L54), [`edit`](ui/layout.js#L105), [`cancel`](ui/layout.js#L125) | Move a card or step it with keyboard-friendly controls, enter editing and restore the snapshot when canceled. |
| [`beginDrag`](ui/layout.js#L161), [`updateTarget`](ui/layout.js#L173), [`scrollDrag`](ui/layout.js#L198), [`finishDrag`](ui/layout.js#L208) | Capture the dragged card, compute a drop target, scroll near edges and finish or unwind the interaction. Persist only a deliberate save. |

### [ui/models.js](ui/models.js)

| Source entry | Behavior and rationale |
| --- | --- |
| [`setupModels`](ui/models.js#L4), [`byId`](ui/models.js#L5), [`busy`](ui/models.js#L18), [`selected`](ui/models.js#L19), [`enabled`](ui/models.js#L20), [`sizeText`](ui/models.js#L21) | Establish the local UI controller, find elements, query busy and selection state, derive enabled tracks and format transfer sizes. |
| [`find`](ui/models.js#L41), [`render`](ui/models.js#L51), [`request`](ui/models.js#L98), [`schedule`](ui/models.js#L131), [`setSession`](ui/models.js#L136) | Find a model row, render action and progress states, request updates, schedule status refreshes and lock edits during sessions. The background job remains native. |

### [ui/portrait.js](ui/portrait.js)

| Source entry | Behavior and rationale |
| --- | --- |
| [`portrait`](ui/portrait.js#L11) | Draw the audio-only waveform or hide the canvas when the static illustration or video should be visible. No camera image is needed for this view. |

### [packaging/bootstrap-inference.py](packaging/bootstrap-inference.py)

| Source entry | Behavior and rationale |
| --- | --- |
| [`download`](packaging/bootstrap-inference.py#L64), [`import_library`](packaging/bootstrap-inference.py#L76) | Fetch digest-pinned native artifacts and build an MSVC import library from exported symbol names. Preserve decorated names for C++ linking. |
| [`install_wheels`](packaging/bootstrap-inference.py#L89), [`install_ggml`](packaging/bootstrap-inference.py#L105), [`main`](packaging/bootstrap-inference.py#L144) | Extract only the needed wheel libraries, build the correct ggml backend set, check the host and stage the native SDK. Python is a build tool only. |

### [packaging/build-native.py](packaging/build-native.py)

| Source entry | Behavior and rationale |
| --- | --- |
| [`run`](packaging/build-native.py#L16), [`smoke`](packaging/build-native.py#L42), [`main`](packaging/build-native.py#L72) | Run commands fail-fast, generate a synthetic movie and test the installed app with an isolated profile. The driver configures host dependencies, builds, tests and promotes a successful staging directory. |

### [packaging/bundle-macos.py](packaging/bundle-macos.py)

| Source entry | Behavior and rationale |
| --- | --- |
| [`inspect`](packaging/bundle-macos.py#L15), [`otool`](packaging/bundle-macos.py#L16) | Inspect arm64 load commands and install names, collecting external references and search paths from Mach-O binaries. |
| [`bundle`](packaging/bundle-macos.py#L27), [`expand`](packaging/bundle-macos.py#L39), [`resolve`](packaging/bundle-macos.py#L42) | Traverse bundle dependencies, expand loader-relative names and resolve candidates. Relocate external libraries, validate closure and ad hoc sign the development bundle. |

### [packaging/collect-models.py](packaging/collect-models.py)

| Source entry | Behavior and rationale |
| --- | --- |
| [`matches`](packaging/collect-models.py#L17) | Check size and streaming SHA-256 before accepting an asset. An identically named publisher update may represent a different revision. |
| [`collect`](packaging/collect-models.py#L27) | Resolve only canonical pack identifiers from a local profile, preflight the requested files, verify staged copies and create absent assets by hard link. Existing files, practice examples and other profile data stay untouched. |

### [tools/benchmark.cpp](tools/benchmark.cpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`parse`](tools/benchmark.cpp#L14), [`score`](tools/benchmark.cpp#L62), [`measure`](tools/benchmark.cpp#L103) | Parse the evaluation manifest, score the returned data and derive per-run measurements. Keep correctness and throughput separate for comparisons. |
| [`TempReport::TempReport`](tools/benchmark.cpp#L154), [`TempReport::~TempReport`](tools/benchmark.cpp#L161), [`run`](tools/benchmark.cpp#L168) | Create a temporary report per invocation, launch the requested analysis and clean up after parsing. Reusing an earlier report could falsely turn a failed run into a success. |
| [`pct`](tools/benchmark.cpp#L197), [`render`](tools/benchmark.cpp#L199), [`ok`](tools/benchmark.cpp#L256), [`main`](tools/benchmark.cpp#L271) | Format metrics, check acceptance gates and drive the benchmark. Treat a missing denominator explicitly when interpreting percentages. |

### [tools/compare_decoders.cpp](tools/compare_decoders.cpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`fail`](tools/compare_decoders.cpp#L15), [`child`](tools/compare_decoders.cpp#L22), [`audio`](tools/compare_decoders.cpp#L34) | Surface child failures and run controlled synthetic speech through the recognition pipeline. Comparing text with known prompts tests more than model loading. |
| [`frames`](tools/compare_decoders.cpp#L91), [`label`](tools/compare_decoders.cpp#L138), [`visual`](tools/compare_decoders.cpp#L154), [`main`](tools/compare_decoders.cpp#L237) | Prepare input frames and labels and drive visual decoding comparisons. Identical inputs let search strategies be compared independently of capture. |

### [tools/evaluate_events.cpp](tools/evaluate_events.cpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`seconds`](tools/evaluate_events.cpp#L11), [`label`](tools/evaluate_events.cpp#L17), [`group`](tools/evaluate_events.cpp#L23), [`match`](tools/evaluate_events.cpp#L38) | Validate time units and labels, group compatible events and pair predictions with references one to one. Repeated detections must not all earn credit for one reference. |
| [`metrics`](tools/evaluate_events.cpp#L67), [`evaluate`](tools/evaluate_events.cpp#L82), [`main`](tools/evaluate_events.cpp#L133) | Calculate event metrics, evaluate the input sets and produce the CLI result. The chosen time tolerance belongs with every reported score. |

### [tools/prepare_attention.cpp](tools/prepare_attention.cpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`main`](tools/prepare_attention.cpp#L4) | Convert the verified visual decoder byte range into the inference format. This command-line entry point lets setup reuse the application's converter. |

### [tools/prepare_fmae.cpp](tools/prepare_fmae.cpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`main`](tools/prepare_fmae.cpp#L4) | Convert a verified expression checkpoint through the same implementation that the desktop updater uses. Identical output digests protect parity. |

### [tests/test_audio.cpp](tests/test_audio.cpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`require`](tests/test_audio.cpp#L20), [`tone`](tests/test_audio.cpp#L24), [`test_measurements`](tests/test_audio.cpp#L31), [`test_segmenter`](tests/test_audio.cpp#L48) | Generate controlled tones and assert level, pitch and phrase boundary behavior, including interrupted or discontinuous audio. |
| [`fixture`](tests/test_audio.cpp#L93), [`test_models`](tests/test_audio.cpp#L119), [`main`](tests/test_audio.cpp#L167) | Synthesize speech where FFmpeg supports it and check activity, decoder startup, processor policy and available transcripts. Check the log for an optional speech skip. |

### [tests/test_capture.cpp](tests/test_capture.cpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`rejects`](tests/test_capture.cpp#L10), [`syntheticPipe`](tests/test_capture.cpp#L21), [`main`](tests/test_capture.cpp#L49) | Verify device parsing and selection errors for both desktop drivers. Under Qt, exercise video and audio subprocess pipes with synthetic streams. |

### [tests/test_core.cpp](tests/test_core.cpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`Temp::Temp`](tests/test_core.cpp#L16), [`Temp::~Temp`](tests/test_core.cpp#L17), [`desktopSettings`](tests/test_core.cpp#L22) | Use a temporary directory to test independent setting changes and invalid values without touching a real profile. |
| [`weights`](tests/test_core.cpp#L80), [`game`](tests/test_core.cpp#L100), [`channelLimits`](tests/test_core.cpp#L442), [`session`](tests/test_core.cpp#L487), [`main`](tests/test_core.cpp#L597) | Check weight handling, meter behavior, bounded queues and a synthetic end-to-end session, including cancellation. |
| [`meterStability`](tests/test_core.cpp#L171), [`briefLoss`](tests/test_core.cpp#L203), [`voicedBlocks`](tests/test_core.cpp#L245), [`smallRise`](tests/test_core.cpp#L263), [`combinedChannels`](tests/test_core.cpp#L283), [`sessionNorm`](tests/test_core.cpp#L337) | Feed the meter ordinary intonation, single missed frames, consonants and small rises. Check that voice, face and body changes add up and that a head turn alone does not count. Check that the session norm cancels out steady differences. |

### [tests/test_export.cpp](tests/test_export.cpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`require`](tests/test_export.cpp#L7), [`test`](tests/test_export.cpp#L10), [`testExpressions`](tests/test_export.cpp#L89), [`main`](tests/test_export.cpp#L122) | Build report fixtures and check serialization, escaping, caption output and expression summaries. Platform-specific permission checks cover POSIX outputs. |

### [tests/test_fmae.cpp](tests/test_fmae.cpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`reference`](tests/test_fmae.cpp#L24), [`realtime`](tests/test_fmae.cpp#L56), [`main`](tests/test_fmae.cpp#L96) | Compare two deterministic inputs with independent reference logits and exercise reset and asynchronous delivery. Requested GPU class and actual result device are checked separately. |

### [tests/test_lips.cpp](tests/test_lips.cpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`expect`](tests/test_lips.cpp#L16), [`image`](tests/test_lips.cpp#L25), [`prefixProbabilities`](tests/test_lips.cpp#L35), [`phraseBoundary`](tests/test_lips.cpp#L74), [`mechanics`](tests/test_lips.cpp#L107) | Make controlled images, compare prefix probabilities, exercise phrase boundaries and validate alignment mechanics independently of the large model. |
| [`realModels`](tests/test_lips.cpp#L164), [`main`](tests/test_lips.cpp#L256) | Exercise installed visual weights where available. The small checks still run on a source-only checkout. |

### [tests/test_media.cpp](tests/test_media.cpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`require`](tests/test_media.cpp#L8), [`near`](tests/test_media.cpp#L12), [`TempFolder::TempFolder`](tests/test_media.cpp#L19), [`TempFolder::~TempFolder`](tests/test_media.cpp#L20), [`TempFolder::generate`](tests/test_media.cpp#L24), [`Capture::run`](tests/test_media.cpp#L38) | Own a temporary recording directory, generate controlled inputs, collect both streams and compare measurements with tolerances. |
| [`cadence`](tests/test_media.cpp#L56), [`discontinuities`](tests/test_media.cpp#L87), [`rotation`](tests/test_media.cpp#L117), [`sharedFrames`](tests/test_media.cpp#L221), [`simulatedLive`](tests/test_media.cpp#L246) | Cover cadence, timestamp jumps, rotation, shared buffer lifetimes and synthetic real-time delivery. This suite targets the Linux path. |
| [`captureFailures`](tests/test_media.cpp#L276), [`RestorePath::~RestorePath`](tests/test_media.cpp#L295), [`negotiation`](tests/test_media.cpp#L335), [`main`](tests/test_media.cpp#L358) | Force capture failures and format negotiation scenarios, restoring the overridden search path even on scope exit. |

### [tests/test_models.cpp](tests/test_models.cpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`waitForJob`](tests/test_models.cpp#L12), [`Scratch::Scratch`](tests/test_models.cpp#L35), [`Scratch::~Scratch`](tests/test_models.cpp#L36), [`rejected`](tests/test_models.cpp#L41), [`testTransfer`](tests/test_models.cpp#L47), [`start`](tests/test_models.cpp#L67) | Poll bounded test jobs, isolate pack storage and assert rejected actions. These helpers make asynchronous state transitions testable. |
| [`expressionMetadata`](tests/test_models.cpp#L71), [`testExpressionCatalog`](tests/test_models.cpp#L79) | Exercise failed transfer cleanup and controlled expression metadata, including incompatible changes and unchanged weights. |
| [`testCatalog`](tests/test_models.cpp#L125), [`testProfile`](tests/test_models.cpp#L161), [`testRepair`](tests/test_models.cpp#L267), [`testLegacyVision`](tests/test_models.cpp#L304) | Validate catalogue expansion, profile choices, repair and migration of older vision packs. Check selection persistence across manager instances. |
| [`testDecoderRepair`](tests/test_models.cpp#L344), [`testExpressionDownload`](tests/test_models.cpp#L371), [`testDownload`](tests/test_models.cpp#L431), [`main`](tests/test_models.cpp#L496) | Verify decoder and expression restoration, cancellation, retry and update behavior with injected transfer responses. The available inventory controls heavyweight coverage. |

### [tests/test_reference.cpp](tests/test_reference.cpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`require`](tests/test_reference.cpp#L7), [`expect_error`](tests/test_reference.cpp#L11), [`Scratch::~Scratch`](tests/test_reference.cpp#L20), [`collect`](tests/test_reference.cpp#L28), [`test_profile`](tests/test_reference.cpp#L40), [`test_ties`](tests/test_reference.cpp#L113), [`test_persistence`](tests/test_reference.cpp#L141), [`main`](tests/test_reference.cpp#L280) | Build labeled windows in a scratch profile and check admission, ties, withheld sessions and persistence. Remove examples on teardown. |
| [`test_damaged`](tests/test_reference.cpp#L178), [`test_brief_pause`](tests/test_reference.cpp#L261), [`test_session_shift`](tests/test_reference.cpp#L194), [`test_unusable`](tests/test_reference.cpp#L221), [`test_noise`](tests/test_reference.cpp#L238) | Check damaged files, short pauses, large differences between sessions, examples without current cues and profiles without any difference. |

### [tests/test_vision.cpp](tests/test_vision.cpp)

| Source entry | Behavior and rationale |
| --- | --- |
| [`require`](tests/test_vision.cpp#L14), [`point`](tests/test_vision.cpp#L19), [`Fixture::Fixture`](tests/test_vision.cpp#L34), [`Fixture::position`](tests/test_vision.cpp#L48), [`Fixture::score`](tests/test_vision.cpp#L64), [`Fixture::run`](tests/test_vision.cpp#L67) | Create deterministic landmark fixtures and synthetic scores, then pass them through the measurement interface. Geometry bugs can be tested without a recorded person. |
| [`checkMeasurements`](tests/test_vision.cpp#L73), [`checkTracking`](tests/test_vision.cpp#L108), [`checkPoseCoverage`](tests/test_vision.cpp#L136), [`checkSignals`](tests/test_vision.cpp#L169), [`checkTurnedFace`](tests/test_vision.cpp#L199), [`checkPan`](tests/test_vision.cpp#L233), [`checkExpressions`](tests/test_vision.cpp#L268), [`checkModels`](tests/test_vision.cpp#L315), [`main`](tests/test_vision.cpp#L347) | Check measurement values, subject changes, pose coverage, signals, faces turned to the side, camera movement, expressions and optional installed model execution. These assertions do not measure population accuracy. |
