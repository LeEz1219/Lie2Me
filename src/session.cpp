#include "lie2me_version.hpp"
#include "session.hpp"
#include "cpu.hpp"
#include "channel.hpp"
#include "audio.hpp"
#include "vision.hpp"
#include "model_catalog.hpp"
#include "lips.hpp"
#include "stats.hpp"
#include "game.hpp"
namespace sl {
namespace {
using detail::Channel;
using detail::Image;
Json latency(const Json &rows, string field) {
    Json result = Json::object();
    for (string kind : {"lips", "audio"}) {
        vector<double> lag, delay;
        for (auto &r : rows)
            if (r.contains(field) && r.at("source") == kind) {
                double stamp = r[field];
                lag.push_back(std::max(0., stamp - r["end"].get<double>()));
                delay.push_back(std::max(0., stamp - r["start"].get<double>()));
            }
        auto distribution = [](const vector<double> &v) {
            return Json{{"p50", rnd(quantile(v, .5), 3)}, {"p95", rnd(quantile(v, .95), 3)}};
        };
        if (!lag.empty())
            result[kind] = {{"segments", lag.size()},
                            {"lag_after_end", distribution(lag)},
                            {"delay_from_start", distribution(delay)}};
    }
    return result;
}
void chronological(Json &rows) {
    std::stable_sort(rows.begin(), rows.end(), [](auto &a, auto &b) { return a.at("start") < b.at("start"); });
}
void increment(Json &j, string key) { j[key] = j.value(key, 0) + 1; }
Json uniqueCounts(const Json &captions) {
    Json counts = Json::object();
    for (auto &row : captions)
        increment(counts, row.at("source"));
    return counts;
}
} // namespace
struct Session::Impl {
    Source src;
    Options cfg;
    std::recursive_mutex mu;
    std::atomic_bool stop = false, complete = false;
    std::atomic<int> inputs = 0;
    string audioDevice;
    string phase = "starting", uid = uuid(), lipStatus;
    double started = 0, finishStart = 0, wall = 0, finish = 0, inputV = 0, inputA = 0, skew = 0, rate = 0,
           lastRate = -1, gameStart = -1;
    Stats stats;
    fmae::Device expressionDevice;
    Json models = {{"vision", "off"}, {"expression", "off"}, {"audio", "off"}, {"lips", "off"}},
         drops = {{"video", 0}, {"audio", 0}, {"lips", 0}}, gaps = {{"video", 0.}, {"audio", 0.}};
    int lostLips = 0, seq = 0, captionId = 0, revision = 0, cached = -1;
    int activityRevision = 0;
    Json video = Json::object(), audio = Json::object(), notices = Json::array(), errors = Json::array(),
         events = Json::array(), eventCounts = Json::object();
    Json skipped = Json::array(), skipCounts = Json::object(), notes = Json::array(), captions = Json::array(),
         live = Json::array(), history = Json::array();
    Json recent = Json::array(), counts = Json::object(), replay = nullptr;
    std::map<std::pair<string, double>, Json> drafts;
    deque<double> wave, samples, stamps, conflicts;
    Json matches = Json::object(), comparisons = Json::array(), held = nullptr;
    double lastReference = -1, heldAt = 0, lastSave = -10, matchTime = -1;
    Json scriptedRank = nullptr;
    std::shared_ptr<ReferenceSnapshot> snapshot;
    std::shared_ptr<Impl> follow;
    std::unique_ptr<Game> meter;
    std::atomic_bool gameRequested{false};
    std::unique_ptr<Vision> tracker;
    std::unique_ptr<LipStream> reader;
    std::unique_ptr<EnglishASR> asr;
    Image frame;
    vector<uint8_t> prior, current;
    Channel<Image> vq{3, detail::allowTrackingBurst};
    Channel<AudioChunk> aq{8};
    Channel<std::pair<double, Json>> rq{1};
    Impl(Source s, Options o) : src(std::move(s)), cfg(std::move(o)) {
        gameRequested = cfg.game;
        if (cfg.game)
            meter = std::make_unique<Game>(src.vi >= 0);
    }
    void warn(string m, bool err = false) {
        std::lock_guard lock(mu);
        auto &dest = err ? errors : notices;
        if (dest.size() < 50 && !has(dest, m))
            dest.push_back(m.substr(0, 450));
    }
    void skip(string kind, double start, double end, string why) {
        std::lock_guard lock(mu);
        increment(skipCounts, kind + " · " + why);
        if (!skipped.empty()) {
            auto &p = skipped.back();
            if (p["track"] == kind && p["reason"] == why && std::abs(p["end"].get<double>() - start) < .002) {
                p["end"] = rnd(end, 5);
                return;
            }
        }
        skipped.push_back({{"track", kind},
                           {"start", rnd(start, 5)},
                           {"end", rnd(std::max(end, start), 5)},
                           {"reason", why}});
    }
    void cancel() {
        stop = true;
        std::lock_guard lock(mu);
        if (follow)
            follow->cancel();
    }
    double clock() const {
        double t = !cfg.fast && phase == "running" ? now() - started : 0.;
        if (!src.live && src.total > 0)
            t = std::min(t, src.total);
        return std::max({inputA, inputV, t});
    }
    bool stale(bool v) const {
        return phase == "running" && !cfg.fast && (v ? src.vi : src.ai) >= 0 &&
               clock() - (v ? stats.vc : stats.ac) > 1.;
    }
    double refTime() const { return stats.clock(src.vi >= 0, src.ai >= 0); }
    void compare(bool force = false) {
        if (!snapshot)
            return;
        double t = refTime();
        if (!force && t - lastReference < 1.)
            return;
        lastReference = t;
        rq.send({rnd(t, 3), stats.features(src.vi >= 0, src.ai >= 0)}, false, true);
    }
    void refLoop() {
        std::pair<double, Json> query;
        while (rq.receive(query)) {
            try {
                Json rank = nullptr;
                auto result = query.second.is_null() ? Json::object() : snapshot->estimate(query.second, &rank);
                std::lock_guard lock(mu);
                matches = std::move(result);
                scriptedRank = std::move(rank);
                matchTime = query.first;
                if (std::any_of(matches.begin(), matches.end(),
                                [](auto &r) { return r.value("status", "") == "ready"; }) &&
                    (comparisons.empty() || comparisons.back()["t"] != query.first))
                    comparisons.push_back({{"t", query.first}, {"neighbors", matches}});
            } catch (std::exception &e) {
                warn(e.what());
            }
        }
    }
    void veto(double t) {
        std::lock_guard lock(mu);
        conflicts.push_back(t);
        if (conflicts.size() > 4096)
            conflicts.pop_front();
        for (auto it = captions.begin(); it != captions.end();) {
            if (it->at("source") == "lips" && it->at("start") <= t && it->at("end") > t) {
                int id = it->at("id");
                if (id > 0 && size_t(id) <= history.size())
                    history[id - 1]["withdrawn"] = "Multiple people detected";
                if (!it->value("provisional", false))
                    skip("lips", it->at("start"), it->at("end"), "Multiple people detected");
                it = captions.erase(it);
                ++revision;
            } else
                ++it;
        }
    }
    void publish(string kind, Json rows, double start) {
        std::lock_guard lock(mu);
        if (kind == "lips" && !rows.empty()) {
            double end = rows.back().at("end");
            if (std::any_of(conflicts.begin(), conflicts.end(),
                            [&](double t) { return start <= t && t < end; })) {
                if (!rows.front().value("provisional", false))
                    skip(kind, start, end, "Multiple people detected");
                rows.clear();
            }
        }
        auto key = std::make_pair(kind, start);
        ++revision;
        if (drafts.contains(key))
            captions.erase(std::remove_if(captions.begin(), captions.end(),
                                          [&](const Json &c) {
                                              return c.at("source") == kind && c.value("provisional", false) &&
                                                     c.at("start") >= start - 1e-6;
                                          }),
                           captions.end());
        double when = now() - started;
        for (auto &c : rows) {
            c["id"] = ++captionId;
            c["provisional"] = c.value("provisional", false);
            if (!cfg.fast) {
                c["ready_at"] = rnd(when, 3);
                c["lag_after_end"] = rnd(std::max(0., when - c["end"].get<double>()), 3);
                c["delay_from_start"] = rnd(std::max(0., when - c["start"].get<double>()), 3);
                history.push_back(c);
                if (cfg.print)
                    std::cerr << str(c["start"]) << " " << kind << " "
                              << (c["provisional"] == true ? "draft" : "final") << " " << getstr(c, "text")
                              << "\n";
            }
            captions.push_back(c);
        }
        if (!cfg.fast) {
            if (!rows.empty() && rows.front().value("provisional", false))
                drafts[key] = rows;
            else {
                auto &preview = drafts.contains(key) ? drafts.at(key) : rows;
                for (auto &c : preview)
                    live.push_back(c);
                drafts.erase(key);
            }
        }
    }
    void loadTrack(const string &k) {
        if (stop)
            return;
        if (!cfg.enabled.contains(k) || (k == "audio" ? src.ai : src.vi) < 0)
            return;
        {
            std::lock_guard lock(mu);
            if (!inventory(cfg.modelRoot(k)).at(k).get<bool>()) {
                models[k] = "missing";
                warn(k + " model files missing. Open Model setup to install or repair this model.");
                return;
            }
            models[k] = "loading";
        }
        try {
            if (k == "vision")
                tracker = std::make_unique<Vision>(cfg.modelRoot(k), !cfg.fast, cfg.preview);
            if (k == "expression") {
                auto device = tracker->useFmae(cfg.modelRoot(k) / catalog::expressionWeights, cfg.processor);
                std::lock_guard lock(mu);
                expressionDevice = device;
                if (device.processor == Processor::Cpu && cfg.processor != Processor::Auto &&
                    cfg.processor != Processor::Cpu)
                    warn("FMAE couldn’t use the selected GPU. Using the CPU for this session.");
            }
            if (k == "audio")
                asr = std::make_unique<EnglishASR>(cfg.modelRoot(k), cfg.english, cfg.processor);
            if (k == "lips")
                reader = std::make_unique<LipStream>(
                    cfg.modelRoot(k), bool(tracker), cfg.fast,
                    [this](Json r, double t) { publish("lips", std::move(r), t); },
                    [this](double a, double b, string w) { skip("lips", a, b, w); },
                    [this](string w) { warn(w); }, cfg.lipWeightsHash, src.live ? 0. : src.total);
            std::lock_guard lock(mu);
            models[k] = "ready";
            if (k == "audio") audioDevice = asr->usingGpu() ? "GPU" : "CPU";
        } catch (std::exception &e) {
            std::lock_guard lock(mu);
            models[k] = "error";
            warn(k + " model failed. " + e.what());
        }
    }
    void init() {
        // Whisper is independent of the two visual tracks. Keep the visual
        // order so lip preparation knows whether landmark annotations exist.
        const bool audioInParallel = src.ai >= 0 && src.vi >= 0 && cfg.enabled.contains("audio") &&
                                     availableProcessors() >= 8;
        std::exception_ptr audioFailure;
        std::jthread loading;
        if (audioInParallel)
            loading = std::jthread([&] {
                try {
                    loadTrack("audio");
                } catch (...) {
                    audioFailure = std::current_exception();
                }
            });
        loadTrack("vision");
        if (tracker) loadTrack("expression");
        loadTrack("lips");
        if (loading.joinable()) {
            loading.join();
            if (audioFailure)
                std::rethrow_exception(audioFailure);
        } else
            loadTrack("audio");
        // Give back the encoder's temporary loading buffers before decoding
        // the first frame. The inference workers retain the actual weights.
        if (reader)
            releaseInferenceMemory();
        if (stop)
            return;
        if (src.vi >= 0 && src.fps > 0 && src.fps < 20)
            warn("Low video frame rate. Fast movements may be missed.");
        if (cfg.refs) {
            if (!src.live) {
                std::ifstream f(src.file, std::ios::binary);
                string data(1024 * 1024, 0);
                f.read(data.data(), data.size());
                data.resize(f.gcount());
                uid = hash(data + std::to_string(fs::file_size(src.file)));
            }
            snapshot = cfg.refs->snapshot(uid);
        }
    }
    void tracked(const Image &image, Json r) {
        const double t = image->t;
        if (r.is_null())
            r = {{"scores", Json::object()}, {"quality", tracker ? "Tracking unavailable" : "Face tracking off"}};
        if (tracker && reader) {
            if (r.value("faces", 0) > 1 || r.value("poses", 0) > 1 ||
                getstr(r, "quality") == "Face and pose disagree")
                veto(t);
            if (r.contains("faces"))
                reader->mark(t, r);
            else
                reader->mark(t, nullptr);
        }
        if (r.erase("expression_error")) {
            std::lock_guard lock(mu);
            models["expression"] = "error";
            expressionDevice = {};
            warn("FMAE failed during inference. Using MobileFaceNet for this session.");
        }
        r.erase("alignment");
        r.erase("lip_features");
        auto &sm = current;
        sm.clear();
        sm.reserve(8192);
        for (int y = 0; y < image->h; y += std::max(1, image->h / 48))
            for (int x = 0; x < image->w; x += std::max(1, image->w / 80))
                sm.push_back(image->rgb[(y * image->w + x) * 3 + 1]);
        if (sm.size() == prior.size() && !sm.empty()) {
            int n = 0;
            for (size_t i = 0; i < sm.size(); i++)
                n += std::abs(sm[i] - prior[i]) > 12;
            r["scores"]["scene_change"] = double(n) / sm.size();
        }
        prior.swap(sm);
        auto status = reader ? reader->status() : "";
        std::lock_guard lock(mu);
        ++seq;
        if (cfg.preview)
            frame = image;
        lipStatus = status;
        stamps.push_back(now());
        if (stamps.size() > 50)
            stamps.pop_front();
        if (meter && t >= gameStart)
            meter->video(t, r);
        stats.video(t, image->duration, r);
        if (r.contains("events"))
            for (auto &e : r["events"]) {
                events.push_back(e);
                ++activityRevision;
                increment(eventCounts, getstr(e, "label"));
            }
        video = std::move(r);
        compare();
    }
    void videoLoop() {
        // File-only batching. Never delay live preview for a second frame.
        bool pair = cfg.fast && tracker && src.fps >= 20 && availableProcessors() >= 8;
        std::array<Image, 2> batch;
        while (vq.receive(batch[0])) {
            const int count = pair && vq.receive(batch[1]) ? 2 : 1;
            std::array<Json, 2> rows;
            try {
                if (count == 2)
                    rows = tracker->processPair(*batch[0], *batch[1]);
                else if (tracker)
                    rows[0] = tracker->process(*batch[0]);
            } catch (const std::exception &e) {
                pair = false;
                std::lock_guard lock(mu);
                models["vision"] = "error";
                warn("Tracking failed. " + string(e.what()));
            }
            for (int i = 0; i < count; ++i) {
                try {
                    tracked(batch[i], std::move(rows[i]));
                } catch (const std::exception &e) {
                    if (reader)
                        reader->mark(batch[i]->t, nullptr);
                    warn("Video analysis failed. " + string(e.what()));
                }
                batch[i].reset();
            }
        }
        if (reader) {
            try {
                reader->finish();
                std::lock_guard lock(mu);
                drops["lips"] = reader->dropped();
                lostLips = reader->dropped_frames();
                lipStatus = reader->status();
                if (reader->failed())
                    models["lips"] = "error";
            } catch (std::exception &e) {
                std::lock_guard lock(mu);
                models["lips"] = "error";
                warn(e.what());
            }
        }
    }
    void audioLoop() {
        AudioChunk chunk;
        while (aq.receive(chunk)) {
            try {
                auto rows = asr->transcribe(chunk);
                {
                    std::lock_guard lock(mu);
                    audioDevice = asr->usingGpu() ? "GPU" : "CPU";
                }
                if (rows.empty()) {
                    if (chunk.provisional)
                        continue;
                    skip("audio", chunk.start, chunk.end, "No speech decoded");
                }
                for (auto &r : rows)
                    r["provisional"] = chunk.provisional;
                publish("audio", std::move(rows), chunk.start);
            } catch (std::exception &e) {
                std::lock_guard lock(mu);
                models["audio"] = "error";
                warn("Audio decoding failed. " + string(e.what()));
                if (!chunk.provisional) {
                    skip("audio", chunk.start, chunk.end, "Decoder error");
                    publish("audio", Json::array(), chunk.start);
                }
            }
        }
    }
    void submit(vector<AudioChunk> chunks) {
        if (!asr)
            return;
        for (auto &c : chunks) {
            if (c.provisional && aq.pending() >= 2)
                continue;
            double a = c.start, b = c.end;
            if (!aq.send(std::move(c), cfg.fast)) {
                std::lock_guard lock(mu);
                increment(drops, "audio");
                skip("audio", a, b, "Decoder queue full");
                warn("Some audio work was skipped under load.");
            }
        }
    }
    bool pace(double t) {
        if (cfg.fast || src.live)
            return !stop;
        while (!stop) {
            double left = started + t - now();
            if (left <= 0)
                break;
            std::this_thread::sleep_for(std::chrono::duration<double>(std::min(.02, left)));
        }
        return !stop;
    }
    void input(bool vid, double t, double n) {
        std::lock_guard lock(mu);
        auto &last = vid ? inputV : inputA;
        string key = vid ? "video" : "audio";
        if (last > 0 && t - last > (vid ? .08 : .025)) {
            gaps[key] = std::max(gaps.at(key).get<double>(), rnd(t - last));
            skip(key, last, t, "Input gap");
            warn("Input gap preserved in " + key + ".");
        }
        last = t + n;
        if (src.live && inputV > 0 && inputA > 0)
            skew = std::max(skew, std::abs(inputV - inputA));
        if (vid) {
            ++inputs;
            samples.push_back(t);
            while (samples.size() > 2 && samples[1] < t - 3.)
                samples.pop_front();
            double span = t - samples.front();
            if (span >= 2 && t - lastRate >= 1) {
                rate = rnd((samples.size() - 1) / span, 1);
                lastRate = t;
                if (rate < 20)
                    warn("Delivered frame rate fell below 20 FPS.");
            }
        }
    }
    void captureLoop(bool vid) {
        std::unique_ptr<SpeechWindows> windows;
        try {
            bool gate = cfg.vadAvailable && (bool(asr) || gameRequested.load());
            if (!vid)
                windows = std::make_unique<SpeechWindows>(cfg.modelRoot("audio"), cfg.fast, gate);
            double last = -1;
            Feed feed{src,
                      stop,
                      started,
                      [&](Image image) {
                          double t = image->t, n = image->duration;
                          if (!pace(t))
                              return;
                          input(true, t, n);
                          if (reader)
                              reader->push(image);
                          if (!vq.send(image, cfg.fast)) {
                              if (reader && tracker)
                                  reader->mark(t, nullptr);
                              std::lock_guard lock(mu);
                              increment(drops, "video");
                              skip("video", t, t + n, "Tracking queue full");
                              warn("Some video frames were skipped under load.");
                          }
                      },
                      [&](AudioBlock block) {
                          double t = block.t, n = block.duration();
                          if (last >= 0 && t - last > .025)
                              submit(windows->flush());
                          last = t + n;
                          if (!pace(t + n))
                              return;
                          input(false, t, n);
                          // When transcription is off, pitch still needs speech gating.
                          // Only the audio worker owns these windows. Never reset an ASR utterance.
                          const bool needed = cfg.vadAvailable && (bool(asr) || gameRequested.load());
                          if (gate != needed) {
                              windows = std::make_unique<SpeechWindows>(cfg.modelRoot("audio"), cfg.fast, needed);
                              gate = needed;
                          }
                          auto [m, chunks] = windows->push(block);
                          {
                              std::lock_guard lock(mu);
                              if (!windows->gate_error.empty())
                                  warn("Speech detector unavailable. Using level gating for captions. " +
                                       windows->gate_error);
                              if (meter && t >= gameStart)
                                  meter->audio(t + n, m);
                              stats.audio(t, n, m);
                              audio = m;
                              wave.push_back(m.value("level", 0.));
                              if (wave.size() > 140)
                                  wave.pop_front();
                              compare();
                          }
                          submit(std::move(chunks));
                      },
                      [&](string warning) { warn(std::move(warning)); }};
            feed.run(vid);
        } catch (std::exception &e) {
            if (!stop)
                warn(string(vid ? "Video" : "Audio") + " input failed. " + e.what(), true);
        }
        if (windows)
            try {
                submit(windows->flush());
            } catch (std::exception &e) {
                warn(e.what());
            }
        if (vid)
            vq.close();
        else
            aq.close();
    }
    void repair() {
        if (cfg.fast || !cfg.repair || src.live || stop || !errors.empty())
            return;
        bool lost = std::any_of(drops.begin(), drops.end(), [](auto &n) { return n > 0; });
        if (!lost && !std::any_of(captions.begin(), captions.end(),
                                  [](auto &r) { return r.value("limited_tracking", false); }))
            return;
        auto opts = cfg;
        opts.fast = true;
        opts.preview = opts.game = opts.repair = opts.print = false;
        opts.refs.reset();
        auto next = std::make_shared<Impl>(src, opts);
        {
            std::lock_guard lock(mu);
            if (stop)
                return;
            follow = next;
            replay = {{"status", "running"},
                      {"dropped", drops},
                      {"lip_dropped_frames", lostLips},
                      {"frames", stats.frames},
                      {"input_frames", inputs.load()},
                      {"warnings", notices},
                      {"skip_counts", skipCounts},
                      {"skipped", skipped},
                      {"caption_counts", uniqueCounts(captions)}};
        }
        next->run();
        std::lock_guard lock(mu);
        follow.reset();
        if (stop) {
            replay["status"] = "cancelled";
            warn("Recovery cancelled. First pass retained.");
            return;
        }
        bool ok = next->errors.empty() && next->inputs == inputs && next->stats.frames == inputs &&
                  std::abs(next->stats.audioSeconds - stats.audioSeconds) <= .025;
        for (auto &[k, v] : models.items())
            if ((v == "ready" || v == "error") && next->models[k] != "ready")
                ok = false;
        for (auto &n : next->drops)
            if (n != 0)
                ok = false;
        if (!ok) {
            replay["status"] = "failed";
            warn("Recovery incomplete. First pass retained.");
            return;
        }
        replay["status"] = "complete";
        stats = std::move(next->stats);
        events = std::move(next->events);
        ++activityRevision;
        eventCounts = std::move(next->eventCounts);
        captions = std::move(next->captions);
        for (auto &c : captions)
            c["id"] = ++captionId;
        ++revision;
        skipped = std::move(next->skipped);
        skipCounts = std::move(next->skipCounts);
        drops = next->drops;
        lostLips = next->lostLips;
        notices = next->notices;
        models = next->models;
        expressionDevice = next->expressionDevice;
        audioDevice = next->audioDevice;
        lipStatus = next->lipStatus;
        warn("Reprocessed the file. Live captions and delays describe the first pass.");
    }
    void run() {
        double begin = now();
        std::jthread refs, tracking, decoding, vc, ac;
        try {
            init();
            if (!stop) {
                {
                    std::lock_guard lock(mu);
                    started = now();
                    phase = "running";
                }
                if (snapshot)
                    refs = std::jthread([&] { refLoop(); });
                if (src.vi >= 0)
                    tracking = std::jthread([&] { videoLoop(); });
                if (asr)
                    decoding = std::jthread([&] { audioLoop(); });
                if (src.vi >= 0)
                    vc = std::jthread([&] { captureLoop(true); });
                if (src.ai >= 0)
                    ac = std::jthread([&] { captureLoop(false); });
                if (vc.joinable())
                    vc.join();
                if (ac.joinable())
                    ac.join();
                {
                    std::lock_guard lock(mu);
                    finishStart = now();
                    phase = "finishing";
                }
                if (tracking.joinable())
                    tracking.join();
                if (decoding.joinable())
                    decoding.join();
                reader.reset();
                tracker.reset();
                asr.reset();
                {
                    std::lock_guard lock(mu);
                    if (!inputs && stats.audioSeconds == 0 && !stop && errors.empty())
                        warn("No samples analyzed.", true);
                }
                {
                    std::lock_guard lock(mu);
                    if (!drafts.empty()) {
                        for (auto &[_, rows] : drafts)
                            for (auto &c : rows)
                                live.push_back(c);
                        drafts.clear();
                        captions.erase(std::remove_if(captions.begin(), captions.end(),
                                                      [](auto &c) { return c.value("provisional", false); }),
                                       captions.end());
                        ++revision;
                        warn("Unconfirmed drafts were removed from the final transcript.");
                    }
                }
                {
                    std::lock_guard lock(mu);
                    if (snapshot)
                        compare(true);
                }
                repair();
                {
                    std::lock_guard lock(mu);
                    if (inputs > 0 && models["lips"] == "ready" &&
                        std::none_of(captions.begin(), captions.end(),
                                     [](auto &c) { return c["source"] == "lips"; }))
                        warn("No visual captions. " + lipStatus);
                    if (std::any_of(captions.begin(), captions.end(),
                                    [](auto &r) { return r.value("limited_tracking", false); }))
                        warn("Some captions have limited face tracking.");
                }
            }
        } catch (std::exception &e) {
            warn(string("Session failed. ") + e.what(), true);
            cancel();
        }
        vq.close();
        aq.close();
        if (vc.joinable())
            vc.join();
        if (ac.joinable())
            ac.join();
        if (tracking.joinable())
            tracking.join();
        if (decoding.joinable())
            decoding.join();
        rq.close();
        if (refs.joinable())
            refs.join();
        reader.reset();
        tracker.reset();
        asr.reset();
        snapshot.reset();
        if (cfg.preview && (src.vi >= 0 || src.ai >= 0))
            releaseInferenceMemory();
        std::lock_guard lock(mu);
        chronological(captions);
        chronological(live);
        meter.reset();
        wall = rnd(now() - begin, 3);
        if (finishStart > 0)
            finish = rnd(now() - finishStart, 3);
        phase = !errors.empty() && stats.frames == 0 && stats.audioSeconds == 0 ? "failed" : "done";
        complete = true;
    }
    void ack(const Json &request) {
        if (!request.contains("painted") || !request["painted"].is_number() || !request.contains("seen") ||
            !request["seen"].is_array())
            return;
        double at = now() - started - std::max(0., epoch() - request["painted"].get<double>() / 1000);
        for (auto &id : request.at("seen"))
            if (id.is_number_integer() && id > 0 && id <= history.size()) {
                auto &c = history.at(id.get<size_t>() - 1);
                if (!c.contains("shown_at"))
                    c["shown_at"] = rnd(std::max(at, c.value("ready_at", 0.)), 3);
            }
    }
    Json state(bool full, const Json &request) {
        std::unique_lock lock(mu);
        ack(request);
        if (cached != revision) {
            counts = uniqueCounts(captions);
            recent = Json::array();
            int a = 0, v = 0;
            for (auto it = captions.rbegin(); it != captions.rend() && (a < 60 || v < 60); ++it) {
                auto &n = it->at("source") == "audio" ? a : v;
                if (n++ < 60)
                    recent.push_back(*it);
            }
            chronological(recent);
            cached = revision;
        }
        double fps =
            stamps.size() < 2 ? 0 : (stamps.size() - 1) / std::max(.001, stamps.back() - stamps.front());
        Json expired = Json::array();
        if (stale(true))
            expired.push_back("video");
        if (stale(false))
            expired.push_back("audio");
        // Only desktop clients that acknowledge a revision can receive
        // incremental updates. A missed response is retried until acknowledged.
        // The final view, reports and all other clients remain self-contained.
        const bool compact = !full && !complete && request.value("compact", false);
        Json s = {{"name", src.title},
                  {"phase", phase},
                  {"kinds", src.kinds()},
                  {"models", models},
                  {"processor_preference", processorName(cfg.processor)},
                  {"expression_processor", expressionDevice.type.empty() ? "" : processorName(expressionDevice.processor)},
                  {"expression_device", expressionDevice.type},
                  {"expression_device_name", expressionDevice.name},
                  {"audio_device", audioDevice},
                  {"errors", errors},
                  {"warnings", notices},
                  {"dropped", drops},
                  {"caption_counts", counts},
                  {"revision", revision},
                  {"event_counts", eventCounts},
                  {"fps", rnd(fps, 1)},
                  {"input_frames", inputs.load()},
                  {"total", src.total},
                  {"live", src.live},
                  {"lip_status", lipStatus},
                  {"processing_seconds", complete ? Json(wall) : Json(nullptr)},
                  {"finish_seconds", complete ? Json(finish) : Json(nullptr)},
                  {"reference_enabled", bool(cfg.refs)},
                  {"neighbors", expired.empty() ? matches : Json::object()},
                  {"source_fps", src.live ? rate : src.fps},
                  {"current_fps", rate},
                  {"max_input_gap_seconds", gaps},
                  {"max_feed_skew_seconds", src.live && inputV && inputA ? Json(rnd(skew)) : Json(nullptr)},
                  {"skip_counts", skipCounts},
                  {"queue_peak", {{"video", vq.peak.load()}, {"audio", aq.peak.load()}}},
                  {"lip_dropped_frames", lostLips},
                  {"audio_mode", cfg.english ? "English transcription" : "Translate to English"},
                  {"stopped", stop.load()}};
        if (!compact || request.value("revision", -1) != revision)
            s["captions"] = full ? captions : recent;
        if (!compact || request.value("activity_revision", -1) != activityRevision) {
            s["events"] = full ? events : tail(events, 40);
            s["notes"] = notes;
        }
        if (!full)
            s["activity_revision"] = activityRevision;
        if (compact) {
            s["frames"] = stats.frames;
            s["audio_seconds"] = rnd(stats.audioSeconds, 3);
        } else {
            s["skipped"] = full ? skipped : tail(skipped, 25);
            s.update(stats.summary());
        }
        s["duration"] = rnd(std::max({clock(), stats.vc, stats.ac}));
        if (!replay.is_null()) {
            if (full)
                s["replay"] = replay;
            else
                for (auto &[key, value] : replay.items())
                    if (key != "skipped")
                        s["replay"][key] = value;
            if (follow)
                s["replay"]["progress"] = double(follow->inputs) / std::max(1, inputs.load());
        }
        if (complete) {
            s["caption_latency_seconds"] = latency(history, "ready_at");
            s["display_latency_seconds"] = latency(history, "shown_at");
        }
        if (full) {
            s["version"] = appVersion;
            s["runtime"] = "C++20";
            s["timeline"] = stats.timeline();
            s["reference_history"] = comparisons;
            s["reference_history_source"] = replay.is_null() ? "session" : "first pass";
            s["interpretation"] =
                "Observable changes and participant-provided practice labels cannot establish hidden mental "
                "states or truthfulness. Check both independent captions against the source.";
            if (!cfg.fast) {
                s["live_captions"] = live;
                s["caption_history"] = history;
            }
        } else {
            s["expired"] = expired;
            s["video"] = has(expired, "video") ? Json{{"quality", "Waiting for fresh video"}} : video;
            s["audio"] = has(expired, "audio") ? Json::object() : audio;
            s["wave"] = has(expired, "audio") ? Json::array() : Json(wave);
            s["seq"] = seq;
            s["game_enabled"] = bool(meter);
            s["game"] = nullptr;
            if (meter && phase == "running") {
                s["game"] = src.vi >= 0 && models["vision"] != "ready"
                                ? Game::empty("Enable face tracking or select audio only")
                                : meter->state(clock());
                if (s["game"].at("change_percentile").is_number() && !scriptedRank.is_null() &&
                    expired.empty() && matchTime >= gameStart + 8 && clock() - matchTime <= 1.6)
                    s["game"]["scripted_match"] = scriptedRank;
            }
            if (frame && seq != request.value("seq", -1) && !has(expired, "video") &&
                (!compact || request.value("preview", true))) {
                auto tmp = frame;
                lock.unlock();
                s["image"] = preview(*tmp);
            }
        }
        return s;
    }
    Json action(string key, const Json &req) {
        std::unique_lock lock(mu);
        if (key == "stop")
            cancel();
        else if (key == "paint") {
            ack(req);
            return latency(history, "shown_at");
        } else if (key == "game") {
            if (phase != "running" || stop)
                throw runtime_error("Start a session before switching the meter.");
            const bool enabled = req.at("enabled").get<bool>();
            if (enabled != bool(meter)) {
                meter = enabled ? std::make_unique<Game>(src.vi >= 0) : nullptr;
                gameStart = clock();
                gameRequested = enabled;
            }
            return {{"enabled", enabled}};
        } else if (key == "calibrate") {
            if (!meter || phase != "running")
                throw runtime_error("Start a session with the meter enabled first.");
            meter = std::make_unique<Game>(src.vi >= 0);
            gameStart = clock();
        } else if (key == "note") {
            auto text = trim(getstr(req, "text"));
            if (text.empty() || text.size() > 1200)
                throw runtime_error("Enter a short note.");
            notes.push_back({{"t", rnd(clock(), 2)}, {"text", text}});
            ++activityRevision;
        } else if (key == "captions") {
            int start = std::max(0, req.value("start", 0)), size = std::clamp(req.value("size", 60), 1, 60),
                n = 0;
            Json list = Json::array();
            for (auto &c : captions)
                if (c.at("source") == req.at("source")) {
                    if (n >= start && n - start < size)
                        list.push_back(c);
                    n++;
                }
            return {{"rows", list}, {"total", n}};
        } else if (key == "freeze") {
            if (!cfg.refs || stale(true) || stale(false) || phase == "starting")
                throw runtime_error("Need fresh observations with Practice Lab enabled.");
            auto features = stats.features(src.vi >= 0, src.ai >= 0);
            if (features.is_null() || refTime() - lastSave < 7.99999)
                throw runtime_error("Need eight new seconds of steady observations.");
            held = features;
            heldAt = refTime();
            return {{"end", rnd(heldAt, 2)}, {"features", held.size()}};
        } else if (key == "save") {
            if (!cfg.refs || held.is_null())
                throw runtime_error("Freeze a window first.");
            auto features = held;
            held = nullptr;
            auto stamp = heldAt;
            lock.unlock();
            try {
                auto r = cfg.refs->add(features, req.at("labels"), uid);
                lock.lock();
                lastSave = stamp;
                return r;
            } catch (...) {
                lock.lock();
                held = features;
                throw;
            }
        } else
            throw runtime_error("Unknown session action.");
        return {{"ok", true}};
    }
};
Session::Session(Source s, Options o) : impl(std::make_unique<Impl>(std::move(s), std::move(o))) {}
Session::~Session() = default;
void Session::run() { impl->run(); }
bool Session::done() const { return impl->complete; }
void Session::cancel() { impl->cancel(); }
Json Session::state(bool full, const Json &req) { return impl->state(full, req); }
Json Session::action(string key, const Json &req) { return impl->action(std::move(key), req); }
} // namespace sl
