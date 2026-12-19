// Score independent audio and English visual captions without echoing transcripts.
#include "lips_benchmark.hpp"

using namespace sl;
using namespace sl::bench;
namespace {
constexpr const char *tracks[] = {"audio", "lips"};

struct Options {
    string input, reference, expect = "either";
    bool silence = false, paced = false, english = false, noRepair = false, report = false, json = false;
};

Options parse(int argc, char **argv) {
    Options o;
    int refs = 0;
    for (int i = 1; i < argc; ++i) {
        string a = argv[i];
        if (a == "--help" || a == "-h") {
            std::cout << "benchmark VIDEO_OR_REPORT (--reference TEXT | --reference-file FILE | --silence)\n"
                         "          [--session-report | --paced] [--english] [--no-repair]\n"
                         "          [--expect either|both|audio|lips] [--json]\n";
            std::exit(0);
        }
        if (a == "--reference") {
            ++refs;
            o.reference = argument(i, argc, argv);
        } else if (a == "--reference-file") {
            ++refs;
            o.reference = read(argument(i, argc, argv));
        } else if (a == "--silence") {
            ++refs;
            o.silence = true;
        } else if (a == "--expect")
            o.expect = argument(i, argc, argv);
        else if (a == "--paced")
            o.paced = true;
        else if (a == "--english")
            o.english = true;
        else if (a == "--no-repair")
            o.noRepair = true;
        else if (a == "--session-report")
            o.report = true;
        else if (a == "--json")
            o.json = true;
        else if (!a.starts_with("-") && o.input.empty())
            o.input = a;
        else
            throw runtime_error("Unexpected argument. Run benchmark --help.");
    }
    if (refs != 1)
        throw runtime_error("Select exactly one reference or --silence.");
    if (o.report && (o.paced || o.english || o.noRepair))
        throw runtime_error("Analysis flags apply only to new recordings.");
    if (!fs::is_regular_file(o.input))
        throw runtime_error("Select a readable local file.");
    if (o.expect != "audio" && o.expect != "lips" && o.expect != "both" && o.expect != "either")
        throw runtime_error("Choose either, both, audio or lips for --expect.");
    return o;
}

Json score(const Json &session, const Json &captions, const Words &ref, double duration, bool silence) {
    Json scores = Json::object();
    if (!captions.is_array())
        throw runtime_error("Missing caption array.");
    for (string source : tracks) {
        std::multimap<double, string> pieces;
        for (auto &c : captions)
            if (c.at("source") == source)
                pieces.emplace(c.at("start").get<double>(), c.at("text").get<string>());
        string text;
        for (auto &p : pieces) {
            text += p.second;
            text += ' ';
        }
        auto hypothesis = words(text);
        const string kind = source == "lips" ? "video" : "audio";
        const string model = session.value("models", Json::object()).value(source, "unknown model state");
        const bool missing = session.contains("kinds") && !has(session["kinds"], kind);
        const bool available = !hypothesis.empty() || (model == "ready" && !missing);
        Json row = {{"segments", pieces.size()},
                    {"words", hypothesis.size()},
                    {"edits", nullptr},
                    {"wer", nullptr},
                    {"false_words_per_minute", nullptr}};
        if (!available) {
            row["status"] = "unavailable";
            row["reason"] = missing ? "no " + kind + " input" : model;
        } else if (silence) {
            row["status"] = hypothesis.empty() ? "quiet" : "false_positive";
            row["false_words_per_minute"] = 60. * hypothesis.size() / duration;
        } else {
            const size_t edits = bench::distance(ref, hypothesis);
            row["status"] = hypothesis.empty() ? "abstained" : "decoded";
            row["edits"] = edits;
            row["wer"] = double(edits) / ref.size();
        }
        scores[source] = std::move(row);
    }
    return scores;
}

Json measure(const Json &session, const Words &ref, double elapsed, bool silence) {
    const double duration = session.at("duration");
    const int frames = session.at("frames");
    const Json dropped = session.value("dropped", Json::object());
    const int inputs = session.value("input_frames", frames + dropped.value("video", 0));
    if (!(duration > 0 && std::isfinite(duration) && elapsed > 0 && std::isfinite(elapsed) && frames >= 0 &&
          inputs >= frames))
        throw runtime_error("Invalid media duration or frame count.");
    Json result = {{"duration_s", duration},
                   {"elapsed_s", elapsed},
                   {"media_seconds_per_second", duration / elapsed},
                   {"frames", frames},
                   {"input_frames", inputs},
                   {"reference_words", ref.size()},
                   {"silence", silence},
                   {"processed_fraction", inputs ? Json(double(frames) / inputs) : Json(nullptr)},
                   {"frames_per_second", frames ? Json(frames / elapsed) : Json(nullptr)},
                   {"tracks", score(session, session.at("captions"), ref, duration, silence)},
                   {"models", session.value("models", Json::object())},
                   {"warnings", session.value("warnings", Json::array())},
                   {"dropped", dropped}};
    if (session.contains("live_captions"))
        result["live_tracks"] = score(session, session["live_captions"], ref, duration, silence);
    for (auto key :
         {"source_fps", "processing_seconds", "finish_seconds", "caption_latency_seconds",
          "display_latency_seconds", "skip_counts", "observed_seconds", "video_seconds", "audio_seconds",
          "audio_mode", "max_input_gap_seconds", "max_feed_skew_seconds", "queue_peak", "lip_dropped_frames"})
        if (session.contains(key))
            result[key] = session[key];
    if (session.contains("replay") && session["replay"].is_object()) {
        const auto &replay = session["replay"];
        for (auto key : {"status", "frames", "input_frames", "dropped", "skip_counts", "lip_dropped_frames"})
            if (replay.contains(key))
                result["replay"][key] = replay[key];
    }
    for (string name : {"face", "pose", "lip", "rapid"}) {
        string key = name + "_frames";
        if (!session.contains(key) && (name == "lip" || name == "rapid"))
            continue;
        int observed = session.at(key);
        if (observed < 0 || observed > frames)
            throw runtime_error("Invalid " + name + " coverage.");
        result[key] = observed;
        result[name + "_fraction"] = frames ? Json(double(observed) / frames) : Json(nullptr);
        result[name + "_input_fraction"] = inputs ? Json(double(observed) / inputs) : Json(nullptr);
    }
    return result;
}

struct TempReport {
    fs::path directory;
    TempReport() {
        char *path = g_dir_make_tmp("lie2me-bench-XXXXXX", nullptr);
        if (!path)
            throw runtime_error("Could not create a private report directory.");
        directory = path;
        g_free(path);
    }
    ~TempReport() {
        std::error_code ec;
        fs::remove(directory / "session.json", ec);
        fs::remove(directory, ec);
    }
};

Json run(const Options &o) {
    const auto ref = words(o.reference);
    if (!o.silence && ref.empty())
        throw runtime_error("Supply at least one reference word.");
    if (o.report) {
        auto session = Json::parse(read(o.input));
        auto result = measure(session, ref, session.at("processing_seconds"), o.silence);
        result["session_report"] = true;
        return result;
    }
    TempReport temp;
    const auto exe = fs::canonical("/proc/self/exe").parent_path() / "lie2me";
    auto path = temp.directory / "session.json";
    vector<string> cmd = {exe.string(), "--analyze", fs::absolute(o.input).string(), "--output",
                          path.string()};
    if (!o.paced)
        cmd.emplace_back("--fast");
    if (o.noRepair)
        cmd.emplace_back("--no-repair");
    if (o.english)
        cmd.emplace_back("--english");
    const double start = now();
    run_command(std::move(cmd)); // g_spawn_sync, without a shell or transcript output
    const double elapsed = now() - start;
    auto result = measure(Json::parse(read(path)), ref, elapsed, o.silence);
    result.update({{"paced", o.paced}, {"english", o.english}, {"no_repair", o.noRepair}});
    return result;
}

string pct(const Json &n) { return n.is_null() ? "unavailable" : str(n.get<double>() * 100, 1) + "%"; }

void render(const Json &result) {
    std::cout << "Media " << str(result.at("duration_s")) << " s   Wall time " << str(result.at("elapsed_s"))
              << " s   Throughput " << str(result.at("media_seconds_per_second")) << "× real time\n";
    if (result.at("input_frames") > 0) {
        std::cout << "Processed " << result.at("frames") << " of " << result.at("input_frames")
                  << " input frames (" << pct(result.at("processed_fraction")) << ")\n";
        if (result.at("frames") > 0)
            std::cout << "Analysis speed " << str(result.at("frames_per_second"), 1) << " frames/s\n";
        for (string name : {"face", "pose", "lip", "rapid"})
            if (result.contains(name + "_fraction"))
                std::cout << name << " coverage   " << pct(result.at(name + "_input_fraction"))
                          << " of input   " << pct(result.at(name + "_fraction")) << " of processed frames\n";
    } else
        std::cout << "No video frames. Face and pose coverage unavailable.\n";
    if (result.at("silence").get<bool>())
        std::cout << "Negative control without speech\n";
    else
        std::cout << "Reference length   " << result.at("reference_words") << " words\n";
    for (string source : tracks)
        for (string group : {"live_tracks", "tracks"}) {
            if (!result.contains(group))
                continue;
            const auto &row = result.at(group).at(source);
            std::cout << (source == "audio" ? "Audio → English" : "Visual-only English")
                      << (group == "tracks" ? "   Final   " : "   Live   ");
            if (row.at("status") == "unavailable")
                std::cout << "Unavailable (" << getstr(row, "reason") << ")";
            else if (!row.at("false_words_per_minute").is_null())
                std::cout << row.at("words") << " false words   " << str(row.at("false_words_per_minute"))
                          << " false words/min";
            else
                std::cout << "WER " << pct(row.at("wer")) << "   " << row.at("edits") << " edits   "
                          << row.at("words") << " words in " << row.at("segments") << " segments   "
                          << getstr(row, "status");
            std::cout << '\n';
        }
    for (string key : {"models", "dropped", "skip_counts", "replay"})
        if (result.contains(key))
            std::cout << key << "   " << dump(result.at(key)) << '\n';
    for (const auto &warning : result.at("warnings"))
        std::cout << "Warning   " << warning.get<string>() << '\n';
    std::cout << "Throughput includes startup.\n";
    if (result.contains("finish_seconds") && result.at("finish_seconds").is_number())
        std::cout << "Finalization time   " << str(result.at("finish_seconds")) << " s\n";
    for (string key : {"caption_latency_seconds", "display_latency_seconds"})
        if (result.contains(key))
            for (const auto &[source, values] : result.at(key).items()) {
                auto &lag = values.at("lag_after_end");
                std::cout << (key == "caption_latency_seconds" ? "Decoder" : "Display") << " delay after "
                          << source << " caption end   Median " << str(lag.at("p50"))
                          << " s   95th percentile " << str(lag.at("p95")) << " s   " << values.at("segments")
                          << " segments\n";
            }
    if (!result.at("silence").get<bool>())
        std::cout << "Use English speech for visual WER. Translation wording may differ.\n";
}

bool ok(const Options &options, const Json &scores) {
    int checked = 0, passed = 0;
    for (string key : tracks) {
        if (options.expect != "both" && options.expect != "either" && key != options.expect)
            continue;
        auto &row = scores.at(key);
        if (options.silence && options.expect == "either" && row.at("status") == "unavailable")
            continue;
        ++checked;
        passed += options.silence ? row.at("status") == "quiet" : row.at("words") > 0;
    }
    return (options.expect == "either" && !options.silence) ? passed > 0 : checked > 0 && checked == passed;
}
} // namespace

int main(int argc, char **argv) {
    try {
        const auto options = parse(argc, argv);
        const auto result = run(options);
        if (options.json)
            std::cout << dump(result, 2) << '\n';
        else
            render(result);
        return ok(options, result.at("tracks")) ? 0 : 1;
    } catch (const std::exception &e) {
        std::cerr << "benchmark: " << e.what() << '\n';
        return 2;
    }
}
