#include "stats.hpp"
#include <tuple>
namespace sl {
static const vector<string> regions = {
    "face",          "pose",          "eye_ok",     "lip_ok",        "rapid_ok",
    "wrist_visible", "torso_visible", "pose_fresh", "camera_motion", "camera_compensated"};
void Stats::record(bool vid, double t, double n, Json vals, const Json &observed) {
    if (!std::isfinite(t) || !std::isfinite(n) || n <= 0 || t < 0 || t > 1e9)
        return;
    auto &q = vid ? videoWindow : audioWindow;
    (vid ? vc : ac) = t + n;
    for (auto &[k, v] : vals.items()) {
        if (v.is_boolean())
            v = v.get<bool>() ? 1. : 0.;
        if (v.is_number() && std::isfinite(v.get<double>()))
            metrics[vid][k].add(v, n);
    }
    for (int sec = int(t); sec < t + n - 1e-9; sec++) {
        auto w = std::min(t + n, double(sec + 1)) - std::max(t, double(sec));
        if (w <= 1e-9)
            continue;
        auto &bin = times[vid][sec];
        bin.span[vid ? "video_seconds" : "audio_seconds"] += w;
        if (vid)
            for (auto &k : regions)
                bin.span[k + "_seconds"] += w * observed.value(k, false);
        for (auto &[k, v] : vals.items())
            if (v.is_number() && std::isfinite(v.get<double>()))
                bin.group[k].add(v, w);
    }
    q.push_back({t, n, std::move(vals)});
    while (!q.empty() && q.front().t < t - 9)
        q.pop_front();
}
void Stats::video(double t, double n, const Json &r) {
    n = std::clamp(n, .000001, .25);
    ++frames;
    videoSeconds += n;
    face += r.value("face", false);
    pose += r.value("pose", false);
    lip += r.value("lip_ok", false);
    rapid += r.value("rapid_ok", false);
    for (auto &k : regions)
        coverage[k] += n * r.value(k, false);
    auto values = r.value("scores", Json::object());
    if (r.contains("angles"))
        values.update(r["angles"]);
    record(true, t, n, std::move(values), r);
}
void Stats::audio(double t, double n, const Json &r) {
    audioSeconds += n;
    active += n * r.value("active", false);
    clipped += n * r.value("clip_fraction", 0.);
    record(false, t, n, r, nullptr);
}
void Stats::replace(Stats &&next, bool vid, bool aud) {
    if (vid) {
        metrics[1] = std::move(next.metrics[1]);
        times[1] = std::move(next.times[1]);
        videoWindow = std::move(next.videoWindow);
        coverage = std::move(next.coverage);
        videoSeconds = next.videoSeconds;
        std::tie(frames, face, pose, lip, rapid) = std::tie(next.frames, next.face, next.pose, next.lip, next.rapid);
        vc = next.vc;
    }
    if (aud) {
        metrics[0] = std::move(next.metrics[0]);
        times[0] = std::move(next.times[0]);
        audioWindow = std::move(next.audioWindow);
        std::tie(audioSeconds, active, clipped) = std::tie(next.audioSeconds, next.active, next.clipped);
        ac = next.ac;
    }
}
Json Stats::features(bool vid, bool aud) const {
    double t = clock(vid, aud);
    if (t < 7.95 || (vid && aud && std::abs(vc - ac) > .8))
        return nullptr;
    Json result = Json::object();
    auto group = [&](const deque<Sample> &q, const vector<string> &names, bool body = false) {
        double first = -1, last = -1, total = 0;
        int count = 0;
        vector<double> sum(names.size()), squares(names.size());
        for (auto &sample : q) {
            double weight = std::min(t, sample.t + sample.n) - std::max(t - 8, sample.t);
            if (weight <= 1e-7)
                continue;
            auto &v = sample.values;
            if (!std::all_of(names.begin(), names.end(),
                             [&](const string &key) { return v.contains(key) && v[key].is_number(); }))
                continue;
            if (first < 0)
                first = sample.t;
            if (last >= 0 && sample.t - last > .65)
                return false;
            last = sample.t;
            total += weight;
            count++;
            for (size_t i = 0; i < names.size(); i++) {
                double x = v[names[i]];
                sum[i] += weight * x;
                squares[i] += weight * x * x;
            }
        }
        if ((!body && count < 40) || total + 1e-7 < (body ? 1.2 : 6.4) || last - first < 7.2)
            return false;
        for (size_t i = 0; i < names.size(); i++) {
            double mean = sum[i] / total;
            result[names[i] + "_mean"] = rnd(mean, 6);
            result[names[i] + "_sd"] = rnd(std::sqrt(std::max(0., squares[i] / total - mean * mean)), 6);
        }
        return true;
    };
    if (aud && !group(audioWindow, {"level", "active"}))
        return nullptr;
    if (vid) {
        if (!group(videoWindow, {"smile", "brow_raise", "brow_lower", "eye_closure", "jaw_open", "mouth_motion",
                                 "head_turn"}))
            return nullptr;
        group(videoWindow, {"shoulder_tilt", "torso_motion"}, true);
    }
    return result;
}
Json Stats::summary() const {
    Json m = Json::object(), o = Json::object();
    for (auto &group : metrics)
        for (auto &[key, a] : group)
            m[key] = {{"mean", rnd(a.sum / a.weight, 5)},
                      {"max", rnd(a.peak, 5)},
                      {"samples", a.n},
                      {"seconds", rnd(a.weight, 3)}};
    for (auto &k : regions)
        o[k] = coverage.contains(k) ? rnd(coverage.at(k), 3) : 0.;
    return {{"frames", frames},
            {"face_frames", face},
            {"pose_frames", pose},
            {"lip_frames", lip},
            {"rapid_frames", rapid},
            {"duration", rnd(std::max(vc, ac))},
            {"video_seconds", rnd(videoSeconds, 3)},
            {"audio_seconds", rnd(audioSeconds, 3)},
            {"active_seconds", rnd(active, 3)},
            {"clipped_seconds", rnd(clipped)},
            {"observed_seconds", o},
            {"metrics", m}};
}
Json Stats::timeline() const {
    std::map<int, Json> rows;
    for (auto &track : times)
        for (auto &[sec, b] : track) {
            auto &r = rows[sec];
            r["t"] = sec;
            for (auto &[k, a] : b.group)
                r[k] = rnd(a.sum / a.weight, 5);
            for (auto &[k, v] : b.span)
                r[k] = rnd(v, 5);
        }
    Json list = Json::array();
    for (auto &[_, r] : rows)
        list.push_back(std::move(r));
    return list;
}
} // namespace sl
