#include "game.hpp"
#include <numeric>
namespace sl {
enum Channel { Voice, Face, Body };
static constexpr const char *channelNames[] = {"Voice", "Face", "Body"};
struct Cue {
    const char *key;
    const char *name;
    Channel channel;
    double weight, scale;
    double drop = 1; // How much a decrease counts against an increase.
};
enum { LipPress, BrowLower, HeadTurn, HandMotion, TorsoMotion, Blink, Pitch, Chin, Expression };
// Weights follow the mean effect sizes in DePaulo et al. 2003 (doi 10.1037/0033-2909.129.1.74),
// relative to pitch at d = .21. Lip press .16, facial pleasantness -.12, blinks .07, posture shifts .05,
// brow lowering .04, head movement -.02 and hand movement 0. Chin raise is .25, but from four studies that
// disagree, and a tilted head has other causes, so it gets half of its share. Only pitch, lip press, chin
// raise and pleasantness differ reliably between true and false statements. The rest keep a small say
// because this person may be an exception.
// Each reliable cue has a direction. Counting the opposite in full would hide a small change, since
// ordinary behavior wanders to both sides of its mean.
static const Cue cues[] = {{"lips_pressed", "Lip press", Face, .75, .12, .25},
                           {"brow_lower", "Brow lowering", Face, .2, .25},
                           {"head_turn", "Head turn", Body, .1, .35},
                           {"hand_motion", "Hand motion", Body, .1, .35},
                           {"torso_motion", "Torso motion", Body, .25, .30},
                           {"blink", "Blink rate", Face, .35, .25},
                           {"pitch", "Voice pitch", Voice, 1, .15, .25},
                           {"head_pitch", "Chin raise", Body, .6, 10, .25}, // Degrees
                           {"expression", "Facial expression", Face, .57, .25, .25}};
// A change must outweigh the reference by this share of the total weight. Without
// it, a head turn or another cue with almost no evidence behind it could fill the
// dial whenever everything else is still.
static constexpr double margin = .05;
// From 0 for a clearly pleasant face to 1 for a clearly unpleasant one.
static std::optional<double> unpleasant(const Json &scores) {
    double x = 1;
    for (auto [key, sign] : {std::pair{"expression_joy", -1}, {"expression_anger", 1}, {"expression_disgust", 1},
                             {"expression_fear", 1}, {"expression_sadness", 1}}) {
        auto it = scores.find(key);
        if (it == scores.end() || !it->is_number())
            return {};
        x += sign * it->get<double>();
    }
    return x / 2;
}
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
    const double scale = cues[i].scale * (i == Pitch ? std::max(65., base) : 1.);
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
    for (auto it = history.end() - (i == Pitch ? 2 * hold : hold); it != history.end(); ++it)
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
        signals[Pitch].update(t, hz, 1.);
        record(audioRows, t, {Pitch});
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
void Game::restartExpression() { signals[Expression] = {}; }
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
    for (int i = LipPress; i <= TorsoMotion; i++) {
        auto key = cues[i].key;
        if (!scores.contains(key) || !scores[key].is_number())
            continue;
        if ((i == LipPress && !v.value("mouth_ok", v.value("lip_ok", true))) ||
            (i == BrowLower && !v.value("eye_ok", true)) || (i >= HandMotion && !v.value("pose_fresh", true)))
            continue;
        signals[i].update(t, scores[key]);
        valid.push_back(i);
    }
    if (auto angles = v.find("angles"); angles != v.end())
        if (auto pitch = angles->find("head_pitch"); pitch != angles->end() && pitch->is_number()) {
            signals[Chin].update(t, *pitch);
            valid.push_back(Chin);
        }
    if (auto x = unpleasant(scores)) {
        signals[Expression].update(t, *x);
        valid.push_back(Expression);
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
            signals[Blink].update(t, blinks.size() / std::min(10., t - eyeStart));
            valid.push_back(Blink);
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
    double at = std::min(v ? v->t : now, a ? a->t : now), progress = 0, sum = 0;
    // The last total covers all channels.
    struct Total {
        Baseline reference{};
        double magnitude = 0, weight = 0;
        void add(const Reading &x, double b) {
            magnitude += b * x.change;
            weight += b;
            for (size_t j = 0; j < samples; ++j)
                reference[j] += b * (*x.baseline)[j];
        }
        // Strict rank with a margin. A still face or constant pitch stays at
        // zero, even if the tracker produces sub-resolution jitter.
        double rank() const {
            return 100. * std::count_if(reference.begin(), reference.end(), [&](double x) {
                return x + margin * weight < magnitude;
            }) / samples;
        }
    };
    std::array<Total, std::size(channelNames) + 1> totals;
    auto &all = totals.back();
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
            all.add(x, b);
            totals[cues[i].channel].add(x, b);
            used.push_back(cues[i].name);
            if (x.change > .025)
                strongest.emplace_back(-x.change * b, cues[i].name);
        }
    }
    if (!all.weight)
        return empty(progress >= 10. - 1e-6 ? "Rechecking signal"
                     : progress > 0         ? "Calibrating"
                                            : note,
                     progress);
    std::sort(strongest.begin(), strongest.end());
    for (auto &entry : strongest)
        if (changes.size() < 3)
            changes.push_back(entry.second);
    Json channels = Json::array();
    for (size_t i = 0; i < std::size(channelNames); ++i)
        if (totals[i].weight)
            channels.push_back({{"name", channelNames[i]}, {"percentile", totals[i].rank()}});
    return {{"points", rnd(100 * sum / all.weight, 2)},
            {"change_percentile", all.rank()},
            {"channels", channels},
            {"baseline_samples", samples},
            {"cues", used.size()},
            {"status", "Change from baseline"},
            {"calibrated_seconds", 10},
            {"contributing", used},
            {"changes", changes},
            {"t", rnd(at, 3)}};
}
} // namespace sl
