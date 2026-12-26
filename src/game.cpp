#include "game.hpp"
#include <numeric>
namespace sl {
struct Cue {
    const char *key;
    const char *name;
    double weight, scale;
    double drop = 1; // How much a decrease counts against an increase.
};
// Weights follow the mean effect sizes in DePaulo et al. 2003 (doi 10.1037/0033-2909.129.1.74),
// relative to pitch at d = .21. Lip press .16, blinks .07, posture shifts .05, brow lowering .04, head
// movement .02 and hand movement 0. Only pitch and lip press differ reliably between true and false
// statements. The rest keep a small say because this person may be an exception.
// Both reliable cues go up in false statements. Counting drops in full would hide a small rise, since
// ordinary speech wanders to both sides of its mean.
static const Cue cues[] = {{"lips_pressed", "Lip press", .75, .25, .25}, {"brow_lower", "Brow lowering", .2, .25},
                           {"head_turn", "Head turn", .1, .35},          {"hand_motion", "Hand motion", .1, .35},
                           {"torso_motion", "Torso motion", .25, .30},   {"blink", "Blink rate", .35, .25},
                           {"pitch", "Voice pitch", 1, .15, .25}};
void Game::Track::update(double stamp, double v, double bridge) {
    if (!std::isfinite(v) || stamp <= t)
        return;
    double dt = stamp - t;
    if (t < 0 || dt > 15) {
        since = stamp;
        fast = base = v;
        variance = observed = 0;
        filled = scored = 0;
        history.clear();
        baseline.reset();
    } else {
        if (dt <= bridge)
            observed += dt;
        if (dt > 1) {
            fast = v;
            since = stamp;
        } else
            fast += (1 - std::exp(-dt / 1.5)) * (v - fast);
        double a = 1 - std::exp(-std::min(dt, .2) / (observed < 10 ? std::max(.5, observed) : 45.)),
               diff = v - base;
        base += a * diff;
        variance = (1 - a) * (variance + a * diff * diff);
    }
    // Bounded per signal, even on long-running streams.
    while ((filled + 1) * spacing <= observed + 1e-6) {
        ++filled;
        history.push_back(fast);
        if (history.size() > longest + delay)
            history.pop_front();
    }
    t = stamp;
}
Game::Reading Game::Track::score(int i) {
    const double scale = cues[i].scale * (i == 6 ? std::max(65., base) : 1.);
    const double noise = std::min(scale, std::sqrt(variance));
    const double points = std::clamp((fast - base - .25 * noise) / std::max(scale, 1.5 * noise), 0., 1.);
    // A percentile requires actual observations. Compare both upward and
    // downward departures from the mean of this person's earlier samples.
    auto departure = [&](double x) { return x < center ? cues[i].drop * (center - x) : x - center; };
    if (scored != filled) {
        const size_t count = history.size() - std::min(delay, history.size() - samples);
        center = std::accumulate(history.begin(), history.begin() + count, 0.) / count;
        unit = std::max(scale, 1.5 * noise);
        auto ref = std::make_shared<Baseline>();
        for (size_t j = 0; j < samples; ++j)
            (*ref)[j] = departure(history[j * count / samples]) / unit;
        baseline = ref;
        scored = filled;
    }
    double change = departure(fast);
    // About half of running speech is voiced, so a second of voiced sound
    // takes two. With less, ordinary intonation raises twice the false alarms.
    for (auto it = history.end() - (i == 6 ? 2 * hold : hold); it != history.end(); ++it)
        change = std::min(change, (*it > center) == (fast > center) ? departure(*it) : 0.);
    return {points, change / unit, baseline};
}
void Game::record(deque<Row> &q, double t, const vector<int> &valid, string note) {
    Row row{t, 0, {}, std::move(note)};
    for (int i : valid) {
        auto &a = signals[i];
        if (a.t < 0 || t - a.t > 1)
            continue;
        row.observed = std::max(row.observed, a.observed);
        if (a.filled >= samples && t - a.since >= .3 - 1e-6)
            row.ready[i] = a.score(i);
    }
    q.push_back(std::move(row));
    if (q.size() > 400)
        q.pop_front();
}
void Game::pitch(double t, double hz) {
    if (hz > 0) {
        // Fewer than half of the blocks in running speech are voiced. Count the
        // consonants and short pauses between them, or ten seconds of talking
        // would take most of half a minute.
        signals[6].update(t, hz, 1.);
        record(audioRows, t, {6});
    } else
        record(audioRows, t, {}, "Waiting for clear speech");
}
void Game::resetFace(double t) {
    signals = {};
    blinks.clear();
    eyeStart = lastEye = lastFace = -1;
    conflict = t;
    audioRows.clear();
    while (!pitchHistory.empty() && pitchHistory.front().first <= t)
        pitchHistory.pop_front();
    for (auto [stamp, hz] : pitchHistory)
        pitch(stamp, hz);
}
void Game::audio(double t, const Json &m) {
    if (t <= conflict || (!pitchHistory.empty() && t <= pitchHistory.back().first))
        return;
    double hz = m.contains("pitch_hz") && m["pitch_hz"].is_number() ? m["pitch_hz"].get<double>() : 0.;
    const bool clear = m.value("speech", false) && m.value("clip_fraction", 0.) < .01;
    if (!(hz >= 65 && hz <= 500))
        hz = 0;
    // A consonant has no pitch but does not end the word. The last reading
    // stands until speech stops or a second has passed.
    if (clear && !hz)
        return;
    if (!clear)
        hz = 0;
    pitchHistory.emplace_back(t, hz);
    if (pitchHistory.size() > 400)
        pitchHistory.pop_front();
    pitch(t, hz);
}
void Game::video(double t, const Json &v) {
    if (!videoRows.empty() && t <= videoRows.back().t)
        return;
    string quality = getstr(v, "quality");
    // Another person may be in view, or the face jumped. Start over.
    const bool reset = v.value("faces", 0) > 1 || quality == "Face and pose disagree" || quality == "Reacquiring face";
    if (reset || (lastFace >= 0 && t - lastFace > 3))
        resetFace(t);
    // The tracker also restarts after a single missed frame or a second body
    // without a second face. Most of these last a tenth of a second, so keep
    // the baseline and only withhold the reading.
    if (reset || v.value("face_reset", false) || !v.value("face", false)) {
        waitFace = lastFace < 0;
        record(videoRows, t, {}, "Need one visible face");
        return;
    }
    if (waitFace) {
        resetFace(t);
        waitFace = false;
    }
    lastFace = t;
    if (v.value("camera_motion", false)) {
        record(videoRows, t, {}, "Hold the camera steady");
        return;
    }
    vector<int> valid;
    auto &scores = v.at("scores");
    for (int i = 0; i < 5; i++) {
        auto key = cues[i].key;
        if (!scores.contains(key) || !scores[key].is_number())
            continue;
        if ((!i && !v.value("mouth_ok", v.value("lip_ok", true))) || (i == 1 && !v.value("eye_ok", true)) ||
            (i >= 3 && !v.value("pose_fresh", true)))
            continue;
        signals[i].update(t, scores[key]);
        valid.push_back(i);
    }
    if (v.value("rapid_ok", false) && v.value("eye_ok", true)) {
        if (lastEye < 0 || t - lastEye > .26) {
            blinks.clear();
            eyeStart = t;
        }
        lastEye = t;
        if (v.contains("events"))
            for (auto &e : v["events"])
                if (e.value("kind", "") == "blink")
                    blinks.push_back(e.at("t"));
        while (!blinks.empty() && t - blinks.front() > 10)
            blinks.pop_front();
        if (t - eyeStart >= 5) {
            signals[5].update(t, blinks.size() / std::min(10., t - eyeStart));
            valid.push_back(5);
        }
    }
    record(videoRows, t, valid, valid.empty() ? "Waiting for reliable tracking" : "");
}
Json Game::empty(string status, double elapsed) {
    return {{"points", nullptr},
            {"change_percentile", nullptr},
            {"status", status},
            {"calibrated_seconds", rnd(std::min(10., elapsed), 1)},
            {"changes", Json::array()},
            {"cues", 0}};
}
Json Game::state(double now) const {
    auto latest = [&](const deque<Row> &rows, double at) -> const Row * {
        for (auto it = rows.rbegin(); it != rows.rend(); ++it)
            if (it->t <= at + 1e-7)
                return now - it->t <= 1 ? &*it : nullptr;
        return nullptr;
    };
    auto v = latest(videoRows, now), a = latest(audioRows, now);
    if (useVideo && !v)
        return empty("Waiting for one visible face");
    if (v && !v->note.empty())
        return empty(v->note);
    double at = std::min(v ? v->t : now, a ? a->t : now), progress = 0, sum = 0, w = 0;
    Baseline reference{};
    double magnitude = 0;
    string note = "Waiting for usable signals";
    vector<std::pair<double, string>> strongest;
    Json used = Json::array(), changes = Json::array();
    for (bool video : {true, false}) {
        auto r = latest(video ? videoRows : audioRows, at);
        if (!r) {
            if (video && useVideo)
                return empty("Waiting for one visible face");
            continue;
        }
        if (video && !r->note.empty())
            return empty(r->note);
        if (!video && a && !a->note.empty()) {
            note = a->note;
            continue;
        }
        progress = std::max(progress, r->observed);
        for (const auto &[i, x] : r->ready) {
            const double b = cues[i].weight;
            sum += b * x.points;
            magnitude += b * x.change;
            for (size_t j = 0; j < samples; ++j)
                reference[j] += b * (*x.baseline)[j];
            w += b;
            used.push_back(cues[i].name);
            if (x.change > .025)
                strongest.emplace_back(-x.change * b, cues[i].name);
        }
    }
    if (!w)
        return empty(progress >= 10. - 1e-6 ? "Rechecking signal"
                     : progress > 0         ? "Calibrating"
                                            : note,
                     progress);
    std::sort(strongest.begin(), strongest.end());
    for (auto &entry : strongest)
        if (changes.size() < 3)
            changes.push_back(entry.second);
    // Strict rank with a small deadband. A still face or constant pitch
    // stays at zero, even if the tracker produces sub-resolution jitter.
    const auto below = std::count_if(reference.begin(), reference.end(), [&](double x) {
        return x + .025 * w < magnitude;
    });
    return {{"points", rnd(100 * sum / w, 2)},
            {"change_percentile", 100. * below / samples},
            {"baseline_samples", samples},
            {"cues", used.size()},
            {"status", "Change from baseline"},
            {"calibrated_seconds", 10},
            {"contributing", used},
            {"changes", changes},
            {"t", rnd(at, 3)}};
}
} // namespace sl
