#include "lie2me_version.hpp"
#include "cpu.hpp"
#include "desktop.hpp"
#include "export.hpp"
#include "fmae.hpp"
#ifdef LIE2ME_QT
#include <QApplication>
#include <QDir>
#else
#include <glib.h>
#endif
#include <sys/stat.h>
#include <csignal>
extern "C" {
#include <libavutil/log.h>
}
using namespace sl;
namespace {
volatile std::sig_atomic_t interrupted = 0;
void stopped(int) { interrupted = 1; }
fs::path envpath(const char *key, fs::path fallback) {
    auto val = getenv(key);
    return val && *val ? utf8Path(val) : fallback;
}
// Explicit opt-in camera diagnostic. Use the application's complete capture path
// but omit the session, preview, model workers, microphone and report writer.
int checkCamera(const string &cameraId) {
    auto src = capture(cameraId, "");
    std::atomic_bool stop{false};
    int frames = 0, width = 0, height = 0;
    double first = 0, last = 0;
    Feed feed{src, stop, now(),
              [&](const std::shared_ptr<const Frame> &f) {
                  if (!frames) {
                      width = f->w;
                      height = f->h;
                      first = f->t;
                  }
                  last = f->t;
                  if (++frames >= 30)
                      stop = true;
              },
              [](AudioBlock) { throw runtime_error("Unexpected audio in camera check."); },
              [](const string &issue) { std::cerr << issue << "\n"; }};
    std::signal(SIGINT, stopped);
    std::signal(SIGTERM, stopped);
    std::jthread cancel([&](std::stop_token token) {
        while (!token.stop_requested() && !interrupted && now() - feed.start < 5.)
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        stop = true;
    });
    feed.run(true);
    cancel.request_stop();
    if (frames < 2 || last <= first)
        throw runtime_error("Camera check ended before a stream of frames arrived.");
    std::cout << src.camera.back() << " delivered " << frames << " frames at " << width << "x" << height
              << " (" << str((frames - 1) / (last - first), 1) << " FPS).\n";
    return 0;
}
int mainLoop(int argc, char **argv) {
#ifndef _WIN32
    umask(0077);
#endif
    av_log_set_level(AV_LOG_ERROR);
#ifdef LIE2ME_QT
    bool gui = true;
    for (int i = 1; i < argc; ++i) {
        std::string_view arg(argv[i]);
        if (arg == "--analyze" || arg == "--live" || arg == "--check-camera" || arg == "--check" ||
            arg == "--version" || arg == "--help" || arg == "-h")
            gui = false;
    }
    QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
    std::unique_ptr<QCoreApplication> app;
    if (gui)
        app = std::make_unique<QApplication>(argc, argv);
    else
        app = std::make_unique<QCoreApplication>(argc, argv);
    const auto bin = QDir(QCoreApplication::applicationDirPath()).filesystemAbsolutePath();
    auto resources = bin.parent_path();
#ifdef __APPLE__
    resources /= "Resources";
#endif
    const auto userHome = QDir::home().filesystemAbsolutePath();
#else
    const auto resources = fs::canonical("/proc/self/exe").parent_path().parent_path();
    const fs::path userHome = g_get_home_dir();
#endif
    auto root = envpath("LIE2ME_ROOT", resources);
#ifdef __linux__
    if (!fs::exists(root / "ui" / "index.html") && fs::exists("ui/index.html"))
        root = fs::current_path();
#endif
    auto home = envpath("LIE2ME_HOME", userHome / "Lie2Me");
    Options options;
    options.models = envpath("LIE2ME_MODELS", root / "models");
    fs::path input, initial, output, bundle;
    string camera = "auto", mic = "default";
    bool processorArg = false;
    bool check = false, cameraTest = false, live = false, video = true, audio = true, smoke = false;
    for (int i = 1; i < argc; i++) {
        string arg = argv[i];
        auto value = [&]() {
            if (++i >= argc)
                throw runtime_error("Missing value for " + arg);
            return string(argv[i]);
        };
        if (arg == "--help" || arg == "-h") {
            std::cout << appName << R"( · Native C++20
  lie2me [--open FILE]                      Launch the desktop app
  lie2me --analyze FILE [--fast] [--output REPORT.json]
  lie2me --live [--camera /dev/video0] [--mic default]
  lie2me --check                            List devices and model inventory
  lie2me --check-camera [--camera DEVICE]   Open camera briefly and count frames without saving
Options
  --video-only | --audio-only    Select a single input
  --no-pose-face | --no-fmae | --no-lips | --no-asr | --meters-only
  --processor MODE               auto, integrated, discrete or cpu (--analyze or --live)
  --english                      Transcribe English audio directly
  --no-repair                    Disable a playback recovery pass
  --models DIRECTORY             Override the local model directory
  --export DIRECTORY             Save a private HTML, JSON, CSV and SRT bundle
End a live session with Ctrl+C. Captions are hypotheses. Lie Meter Experimental is available on the desktop.
)";
            return 0;
        } else if (arg == "--version") {
            std::cout << appName << " C++20\n";
            return 0;
        } else if (arg == "--open")
            initial = utf8Path(value());
        else if (arg == "--analyze")
            input = utf8Path(value());
        else if (arg == "--live")
            live = true;
        else if (arg == "--check")
            check = true;
        else if (arg == "--check-camera")
            cameraTest = true;
        else if (arg == "--camera")
            camera = value();
        else if (arg == "--mic")
            mic = value();
        else if (arg == "--output")
            output = utf8Path(value());
        else if (arg == "--export")
            bundle = utf8Path(value());
        else if (arg == "--models")
            options.models = utf8Path(value());
        else if (arg == "--processor") {
            auto p = parseProcessor(value());
            if (!p) throw runtime_error("Choose auto, integrated, discrete or cpu.");
            options.processor = *p;
            processorArg = true;
        } else if (arg == "--english")
            options.english = true;
        else if (arg == "--fast")
            options.fast = true;
        else if (arg == "--no-repair")
            options.repair = false;
        else if (arg == "--video-only")
            audio = false;
        else if (arg == "--audio-only")
            video = false;
        else if (arg == "--meters-only")
            options.enabled.clear();
        else if (arg == "--no-pose-face")
            options.enabled.erase("vision");
        else if (arg == "--no-fmae")
            options.enabled.erase("expression");
        else if (arg == "--no-lips")
            options.enabled.erase("lips");
        else if (arg == "--no-asr")
            options.enabled.erase("audio");
        else if (arg == "--ui-smoke") {
            initial = utf8Path(value());
            smoke = true;
        } else
            throw runtime_error("Unknown option " + arg + ". Run --help for usage.");
    }
    if (int(check) + int(cameraTest) + int(live) + int(!initial.empty()) + int(!input.empty()) > 1 || (!video && !audio))
        throw runtime_error("Choose one input mode.");
    if (processorArg && !live && input.empty())
        throw runtime_error("--processor requires --live or --analyze.");
    if (options.fast && input.empty())
        throw runtime_error("--fast requires --analyze");
    if (cameraTest) {
        if (!video || !output.empty() || !bundle.empty())
            throw runtime_error("Camera checks require video and cannot save output.");
        return checkCamera(camera);
    }
    if (check) {
        std::cout << dump(Json{{"version", appVersion},
                               {"graphics", graphicsInventory()},
                               {"runtime", "C++20"},
                               {"assets_present", inventory(options.models)},
                               {"devices", devices()},
                               {"models", pathUtf8(options.models)}},
                          2)
                  << "\n";
        return 0;
    }
    if (!options.enabled.empty())
        configureInferenceMemory();
    if (input.empty() && !live) {
        try {
            return desktop(root, home, initial, options, smoke);
        } catch (const std::exception &e) {
            if (!smoke)
                desktopError(e.what());
            throw;
        }
    }
    if (!input.empty() && !output.empty() && fs::exists(output) && fs::equivalent(output, input))
        throw runtime_error("Output must differ from input.");
    Source src = live ? capture(video ? camera : "", audio ? mic : "") : probe(input);
    src.select(video, audio);
    options.print = true;
    Session session(src, options);
    std::signal(SIGINT, stopped);
    std::signal(SIGTERM, stopped);
    std::jthread worker([&] { session.run(); });
    while (!session.done()) {
        if (interrupted)
            session.cancel();
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    worker.join();
    auto report = session.state(true);
    if (!output.empty())
        write_private(output, dump(report, 2) + "\n");
    else
        std::cout << dump(report, 2) << "\n";
    if (!bundle.empty())
        std::cerr << "Exported " << export_bundle(report, bundle) << "\n";
    for (string key : {"warnings", "errors"})
        for (auto &s : report.at(key))
            std::cerr << s.get<string>() << "\n";
    if (!output.empty())
        std::cerr << "Analyzed " << report["duration"] << " s, " << report["frames"] << " frames. Saved "
                  << output << "\n";
    return report.at("errors").empty() ? 0 : 1;
}
} // namespace
int main(int argc, char **argv) {
    try {
        return mainLoop(argc, argv);
    } catch (const std::exception &e) {
        std::cerr << "Lie2Me: " << e.what() << "\n";
        return 1;
    }
}
