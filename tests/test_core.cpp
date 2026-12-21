#include "lie2me_version.hpp"
#include "session.hpp"
#include "channel.hpp"
#include "stats.hpp"
#include "game.hpp"
#include "export.hpp"
#include "settings.hpp"
#include "instance_lock.hpp"
#include <cassert>
#include <chrono>
using namespace sl;
namespace {
using namespace std::chrono_literals;
struct Temp {
    fs::path dir = fs::temp_directory_path() / ("sl-engine-" + uuid());
    Temp() { fs::create_directory(dir); }
    ~Temp() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};
void desktopSettings() {
    Temp tmp;
    const auto file = tmp.dir / "settings.json";
    const Json defaults{{"theme", "auto"}, {"layout", nullptr}, {"processor", "auto"}};
    const Json layout{{"left", Json::array()},
                      {"right", {"game", "details", "feed"}},
                      {"bottom", {"events", "estimates", "movement", "matches", "captions"}},
                      {"summary", {"frames", "duration", "sound", "lips"}}};
    assert(settings::load(file) == defaults);
    write_private(file, R"({"theme":"dark"})");
    const auto reply = settings::update(file, "layout", {{"layout", layout}});
    assert(reply.at("layout") == layout && settings::load(file).at("theme") == "dark");
    assert(settings::processor(file) == Processor::Auto);
    for (const auto p : {Processor::Integrated, Processor::Discrete, Processor::Auto, Processor::Cpu}) {
        settings::update(file, "processor", {{"processor", processorName(p)}});
        assert(settings::processor(file) == p);
    }
    settings::update(file, "theme", {{"theme", "light"}});
    assert(settings::processor(file) == Processor::Cpu);
    assert(settings::load(file).at("layout") == layout);
    const auto original = read(file);
    auto reject = [&](const string &key, const Json &request) {
        bool rejected = false;
        try {
            settings::update(file, key, request);
        } catch (const runtime_error &) {
            rejected = true;
        }
        assert(rejected && read(file) == original);
    };
    reject("theme", {{"theme", 1}});
    reject("layout", Json::object());
    reject("processor", {{"processor", "GPU"}});
    reject("processor", {{"processor", 1}});
    reject("processor", {{"processor", "auto"}, {"theme", "auto"}});
    auto bad = layout;
    bad["bottom"][0] = "feed"; // Duplicate between columns.
    reject("layout", {{"layout", bad}});
    bad = layout;
    bad["summary"][2] = "frames";
    reject("layout", {{"layout", bad}});
    bad = layout;
    bad["right"][0] = 42;
    reject("layout", {{"layout", bad}});
    bad = layout;
    bad.erase("left");
    reject("layout", {{"layout", bad}});
    settings::update(file, "layout", {{"layout", nullptr}});
    assert(settings::load(file).at("layout").is_null() && settings::load(file).at("theme") == "light");
    write_private(file, dump(Json{{"theme", "dark"}, {"layout", bad}}));
    assert(settings::load(file).at("layout").is_null() && settings::load(file).at("theme") == "dark");
    write_private(file, dump(Json{{"theme", 0}, {"layout", layout}}));
    assert(settings::load(file).at("theme") == "auto" && settings::load(file).at("layout") == layout);
    write_private(file, R"({"processor":"bogus","theme":"dark"})");
    assert(settings::processor(file) == Processor::Auto && settings::load(file).at("theme") == "dark");
    write_private(file, "{malformed");
    assert(settings::load(file) == defaults);
}
void weights() {
    Stats s;
    for (int i = 0; i < 30; i++)
        s.video(i / 30., 1. / 30, {{"face", true}, {"scores", {{"smile", 0.}}}});
    for (int i = 0; i < 10; i++)
        s.video(1 + i / 10., .1, {{"face", true}, {"scores", {{"smile", 1.}}}});
    auto j = s.summary();
    assert(j["metrics"]["smile"]["mean"] == .5 && j["observed_seconds"]["face"] == 2.);
    s.video(5.9, .2, {{"scores", Json::object()}});
    auto rows = s.timeline();
    assert(rows.size() == 4 && rows[2]["t"] == 5 && rows[3]["t"] == 6);
    assert(rows[2]["video_seconds"] == .1 && rows[3]["video_seconds"] == .1);
    Stats a;
    for (int i = 0; i < 80; i++)
        a.audio(i / 10., .1, {{"active", i >= 40}, {"level", .2}});
    auto f = a.features(false, true);
    assert(f["active_mean"] == .5 && f["level_sd"] == 0);
    a.audio(13., .1, {{"active", true}, {"level", .2}});
    assert(a.features(false, true).is_null());
}
void game() {
    auto voice = [](Game &m, int i) {
        m.audio(i / 10., {{"speech", true}, {"pitch_hz", i >= 120 ? 160 : 110}});
    };
    auto frame = [](Game &m, int i) {
        m.video(i / 10., {{"faces", 1}, {"face", true}, {"scores", {{"head_turn", i >= 120 ? .6 : 0.}}}});
    };
    Game a(true), b(true), c(true);
    for (int i = 0; i <= 160; i++) {
        frame(a, i);
        voice(a, i);
        frame(b, i);
        voice(c, i);
        if (i < 100) {
            assert(a.state(i / 10.)["points"].is_null());
            assert(a.state(i / 10.)["change_percentile"].is_null());
        } else if (i < 120) {
            assert(a.state(i / 10.)["change_percentile"] == 0.);
            assert(a.state(i / 10.)["baseline_samples"] == 50);
        }
    }
    for (int i = 0; i <= 160; i++) {
        voice(b, i);
        frame(c, i);
    }
    assert(a.state(16.) == b.state(16.) && a.state(16.) == c.state(16.));
    assert(a.state(16.)["points"] > 50.);
    assert(a.state(16.)["change_percentile"] == 100.);
    assert(a.state(17.1)["points"].is_null());
    assert(a.state(17.1)["change_percentile"].is_null());
    a.video(16.1, {{"faces", 2}, {"face", false}});
    assert(a.state(16.1)["points"].is_null());
    assert(a.state(16.1)["change_percentile"].is_null());
    for (int i = 162; i <= 220; i++) {
        frame(a, i);
        voice(a, i);
    }
    assert(a.state(22.)["points"].is_null());
    Game m(false);
    for (int i = 0; i <= 160; i++)
        voice(m, i);
    assert(m.state(16.)["points"] > 50.);
    m.audio(16.1, {{"speech", false}, {"pitch_hz", 160}});
    assert(m.state(16.1)["points"].is_null());
    for (int i = 162; i < 300; i++)
        m.audio(i / 10., {{"pitch_hz", 120}, {"speech", true}, {"clip_fraction", .05}});
    assert(m.state(29.9)["points"].is_null());
    for (int i = 300; i < 360; i++)
        voice(m, i);
    // The 14 s gap retains the baseline after the short reacquisition period.
    assert(m.state(35.9)["points"].is_number());
    // More than 15 s without a usable sample requires a new 10 s calibration.
    for (int i = 520; i < 580; i++)
        voice(m, i);
    assert(m.state(57.9)["points"].is_null());
    for (int i = 580; i <= 630; i++)
        voice(m, i);
    assert(m.state(63.)["points"].is_number());
    assert(m.state(63.)["change_percentile"] == 0.);
    // A pitch drop also counts as a departure from the reference speaker.
    Game low(false);
    for (int i = 0; i <= 390; ++i)
        low.audio(i / 30., {{"pitch_hz", i <= 300 ? 175. : 110.}, {"speech",true}});
    assert(low.state(13.)["change_percentile"] == 100.);
    low.audio(13.1, {{"pitch_hz", 175.}, {"speech",false}});
    assert(low.state(13.1)["change_percentile"].is_null());
    Game noise(false);
    for (int i = 0; i <= 120; ++i)
        noise.audio(i / 10., {{"pitch_hz", 150. + (i % 2) * .02}, {"speech",true}});
    assert(noise.state(12.)["change_percentile"] == 0.);
}
void meterStability() {
    auto speak = [](Game &m, double from, double to, auto pitch) {
        for (int i = int(std::lround(from * 10)); i < int(std::lround(to * 10)); ++i)
            m.audio(i / 10., {{"pitch_hz", pitch(i / 10.)}, {"speech", true}});
    };
    // Ordinary intonation. The first ten seconds are flatter than the rest.
    auto natural = [](double t) { return 150. + (t < 10 ? 4. : 12.) * std::sin(t * .9) + 6. * std::sin(t * 2.3); };
    Game calm(false);
    int high = 0, readings = 0;
    for (int s = 0; s < 120; ++s) {
        speak(calm, s, s + 1, natural);
        const auto rank = calm.state(s + .9)["change_percentile"];
        if (s >= 40 && rank.is_number()) {
            ++readings;
            high += rank >= 95.;
        }
    }
    assert(readings == 80 && high <= 8);
    // A real departure that lasts still reaches the top, then becomes the norm.
    speak(calm, 120, 125, [&](double t) { return natural(t) + 60; });
    assert(calm.state(124.9)["change_percentile"] >= 95.);
    speak(calm, 125, 240, [&](double t) { return natural(t) + 60; });
    assert(calm.state(239.9)["change_percentile"] < 95.);
    // A change must last a second on the same side.
    Game blip(false);
    speak(blip, 0, 20, [](double) { return 150.; });
    speak(blip, 20, 20.5, [](double) { return 260.; });
    assert(blip.state(20.4)["change_percentile"] == 0.);
    speak(blip, 20.5, 22.5, [](double) { return 260.; });
    assert(blip.state(22.4)["change_percentile"] == 100.);
}
void separateTracks() {
    Stats first, second;
    for (int i = 0; i < 20; ++i) {
        first.audio(i / 10., .1, {{"level", .2}, {"active", true}});
        second.audio(i / 10., .1, {{"level", .9}, {"active", false}});
        if (i < 10)
            first.video(i / 10., .1, {{"scores", {{"smile", .1}}}});
        second.video(i / 10., .1, {{"scores", {{"smile", .5}}}});
    }
    auto merged = first;
    merged.replace(Stats(second), true, false);
    auto s = merged.summary();
    assert(s["frames"] == 20 && s["metrics"]["smile"]["mean"] == .5 && s["metrics"]["level"]["mean"] == .2);
    assert(s["active_seconds"] == 2. && s["video_seconds"] == 2. && merged.timeline().size() == 2);
    assert(merged.timeline()[1]["smile"] == .5 && merged.timeline()[1]["level"] == .2);
    merged = first;
    merged.replace(Stats(second), false, true);
    s = merged.summary();
    assert(s["frames"] == 10 && s["metrics"]["level"]["mean"] == .9 && s["active_seconds"] == 0.);
}
void instanceLock() {
#ifndef _WIN32
    Temp tmp;
    const auto file = tmp.dir / "profile" / "instance.lock";
    auto first = std::make_unique<InstanceLock>(file);
    assert(first->held());
    bool refused = false;
    try {
        InstanceLock second(file);
    } catch (const runtime_error &) {
        refused = true;
    }
    assert(refused);
    first.reset();
    assert(InstanceLock(file).held());
#endif
}
// Sound that outlasts the picture, as in many edited clips.
void shorterTrack() {
    Temp tmp;
    const auto file = tmp.dir / "short picture.mkv";
    run_command({"ffmpeg", "-v", "error", "-f", "lavfi", "-i", "testsrc2=s=128x80:r=25:d=1", "-f", "lavfi", "-i",
                 "sine=frequency=220:sample_rate=16000:duration=10", "-c:v", "ffv1", "-c:a", "pcm_s16le",
                 pathUtf8(file)});
    Options opts;
    opts.enabled.clear();
    opts.fast = true;
    opts.models = tmp.dir;
    opts.refs = std::make_shared<ReferenceStore>(tmp.dir / "practice.json");
    Session s(probe(file), opts);
    s.run();
    assert(s.action("freeze", Json::object())["end"] == 10.);
    assert(s.action("save", {{"labels", {{"calm", true}}}})["total"] == 1);
    opts.fast = false;
    Session paced(probe(file), opts);
    std::jthread runner([&] { paced.run(); });
    const double until = now() + 6;
    while (now() < until && paced.state()["duration"] < 2.6)
        std::this_thread::sleep_for(20ms);
    const auto view = paced.state();
    assert(view["phase"] == "running" && view["expired"].empty());
    assert(view["video"]["quality"] == "The video track has ended" && view["audio"].contains("level"));
    const double asked = now();
    paced.cancel(true);
    runner.join();
    assert(now() - asked < 2 && paced.state(true)["errors"].empty());
}
void channelLimits() {
    using detail::Channel;
    using detail::Image;
    auto frame = [](double t) -> Image {
        auto f = std::make_shared<Frame>();
        f->t = t;
        return f;
    };
    Channel<Image> tracking(3, detail::allowTrackingBurst);
    // Even 60 fps cannot exceed five waiting frames.
    for (int i = 0; i < 5; ++i)
        assert(tracking.send(frame(i / 60.), false));
    assert(!tracking.send(frame(5. / 60.), false));
    assert(tracking.peak == 5 && tracking.pending() == 5);
    tracking.close();
    assert(!tracking.send(frame(.2), false));
    Image result;
    for (int i = 0; i < 5; ++i)
        assert(tracking.receive(result) && result->t == i / 60.);
    assert(!tracking.receive(result));

    // A sparse or discontinuous feed must not build extra latency.
    Channel<Image> sparse(3, detail::allowTrackingBurst);
    for (int i = 0; i < 3; ++i)
        assert(sparse.send(frame(i * .05), false));
    assert(!sparse.send(frame(.15), false));
    assert(!sparse.send(frame(-.1), false));
    assert(sparse.send(frame(.14), false));
    assert(!sparse.send(frame(.141), false));
    assert(sparse.receive(result) && result->t == 0.);
    assert(sparse.send(frame(.18), false));
    assert(sparse.peak == 4);

    // Other consumers retain bounded FIFO and latest-only behavior.
    Channel<int> latest(1);
    assert(latest.send(1, false) && !latest.send(2, false));
    assert(latest.send(3, false, true));
    int n = 0;
    assert(latest.receive(n) && n == 3 && latest.pending() == 0);
    assert(latest.send(4, true));
    std::jthread producer([&] { assert(!latest.send(5, true)); });
    latest.close();
    producer.join();
    assert(latest.receive(n) && n == 4 && !latest.receive(n));
}
void session() {
    Temp tmp;
    auto file = tmp.dir / "test clip.mkv";
    run_command({"ffmpeg", "-v", "error", "-f", "lavfi", "-i", "testsrc2=s=128x80:r=30:d=8", "-f", "lavfi",
                 "-i", "sine=frequency=220:sample_rate=16000:duration=8", "-c:v", "ffv1", "-c:a", "pcm_s16le",
                 pathUtf8(file)});
    auto src = probe(file);
    Options opts;
    opts.enabled.clear();
    opts.fast = true;
    opts.preview = true;
    opts.game = true;
    opts.models = tmp.dir;
    Session s(src, opts);
    s.run();
    auto report = s.state(true);
    assert(s.done() && report["frames"] == 240 && report["input_frames"] == 240 && report.at("errors").empty());
    assert(report.at("version") == appVersion);
    assert(report.at("timeline").size() == 8 && report["audio_seconds"] == 8.);
    assert(report["metrics"]["scene_change"]["samples"] == 239);
    assert(!report.contains("image") && !report.contains("game") &&
           dump(report).find("lie_meter") == string::npos);
    auto view = s.state();
    assert(view.contains("image") && view["game"].is_null());
    assert(!s.state(false, {{"seq", view.at("seq")}}).contains("image"));
    s.action("note", {{"text", "Test <note>"}});
    auto path = export_bundle(s.state(true), tmp.dir / "reports");
    assert(Json::parse(read(path / "report.json"))["notes"].size() == 1);
    assert(read(path / "report.html").find(appName) != string::npos);
    assert(read(path / "report.html").find("&lt;note&gt;") != string::npos);
    src.select(false, true);
    opts.refs = std::make_shared<ReferenceStore>(tmp.dir / "practice.json");
    Session p(src, opts);
    p.run();
    assert(p.action("freeze", {})["end"] == 8.);
    assert(p.action("save", {{"labels", {{"calm", true}}}})["total"] == 1);
    bool rejected = false;
    try {
        p.action("freeze", {});
    } catch (std::exception &) {
        rejected = true;
    }
    assert(rejected);
    opts.fast = false;
    opts.refs.reset();
    src = probe(file);
    Session paced(src, opts);
    std::jthread runner([&] { paced.run(); });
    double until = now() + 4;
    while (now() < until && !paced.done() && paced.state()["frames"] < 4)
        std::this_thread::sleep_for(20ms);
    auto poll = paced.state();
    assert(poll["phase"] == "running" && poll["frames"] >= 4);
    assert(poll.at("game_enabled") && !poll["game"].is_null());
    Json request = {{"compact", true}, {"preview", false}, {"revision", poll.at("revision")},
                    {"activity_revision", poll.at("activity_revision")}};
    auto delta = paced.state(false, request);
    assert(!delta.contains("captions") && !delta.contains("events") && !delta.contains("notes"));
    assert(!delta.contains("image") && !delta.contains("metrics") && delta.at("frames") >= 4);
    paced.action("note", {{"text", "Marker"}});
    auto changed = paced.state(false, request);
    assert(changed.at("notes").size() == 1 && changed.at("activity_revision") != request.at("activity_revision"));
    assert(paced.state(false, request).at("notes") == changed.at("notes")); // missed response
    request["activity_revision"] = changed.at("activity_revision");
    request["preview"] = true;
    auto resumed = paced.state(false, request);
    assert(!resumed.contains("notes") && resumed.contains("image"));
    assert(paced.action("game", {{"enabled", false}}).at("enabled") == false);
    auto disabled = paced.state();
    assert(!disabled.at("game_enabled") && disabled.at("game").is_null());
    assert(paced.action("game", {{"enabled", true}}).at("enabled") == true);
    assert(paced.state()["game"]["points"].is_null());
    paced.action("calibrate", {});
    paced.cancel();
    runner.join();
    auto result = paced.state(true, request);
    assert(result.at("notes").size() == 1 && result.contains("metrics") && result.contains("captions"));
    auto finalView = paced.state(false, request);
    assert(finalView.contains("captions") && finalView.contains("metrics") && finalView.at("notes").size() == 1);
    assert(result["stopped"] == true && result["frames"] < 240 && result["errors"].empty());
    assert(!result.contains("game") && !result.contains("game_enabled") && !paced.state()["game_enabled"]);
    bool ended = false;
    try {
        paced.action("game", {{"enabled", true}});
    } catch (const std::exception &) {
        ended = true;
    }
    assert(ended);
    Source live;
    live.live = true;
    live.vi = live.ai = 0;
    live.title = "Generated";
    live.camera = {"-re", "-f", "lavfi", "-i", "testsrc2=s=128x80:r=25:d=10"};
    live.mic = {"-re", "-f", "lavfi", "-i", "sine=frequency=270:sample_rate=16000:duration=10"};
    Session device(live, opts);
    std::jthread w([&] { device.run(); });
    until = now() + 6;
    while (!device.done() && now() < until) {
        auto state = device.state();
        if (state["frames"] >= 5 && state["audio_seconds"] > .1)
            break;
        std::this_thread::sleep_for(30ms);
    }
    device.cancel();
    w.join();
    auto finished = device.state(true);
    assert(finished["frames"] >= 5 && finished["audio_seconds"] > .1 && finished["errors"].empty());
    assert(finished["stopped"] == true && finished["max_feed_skew_seconds"].is_number());
}
} // namespace
int main() {
    desktopSettings();
    weights();
    game();
    meterStability();
    separateTracks();
    instanceLock();
    shorterTrack();
    channelLimits();
    session();
    std::cout << "Session, timing, game, practice and private exports passed.\n";
}
