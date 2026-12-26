#pragma once
#include "util.hpp"
#include <array>
namespace sl {
class Stats {
    struct Metric {
        double sum = 0, weight = 0, peak = 0;
        int n = 0;
        void add(double x, double dt) {
            sum += dt * x;
            weight += dt;
            peak = n ? std::max(peak, x) : x;
            ++n;
        }
    };
    using Group = std::map<string, Metric>;
    struct Sample {
        double t, n;
        Json values;
        int blinks = 0;
        bool eyes = false; // Blinks could be seen in this frame.
    };
    struct Second {
        Group group;
        std::map<string, double> span;
    };
    // Audio and video measure different things at their own pace. Keep them
    // apart so that reprocessing one track can replace just that half.
    std::array<Group, 2> metrics;
    std::array<std::map<int, Second>, 2> times;
    deque<Sample> videoWindow, audioWindow;
    std::map<string, double> coverage;
    double videoSeconds = 0, active = 0, clipped = 0;
    int face = 0, pose = 0, lip = 0, rapid = 0;
    void record(bool, double, double, Json, const Json &);

  public:
    double vc = 0, ac = 0, audioSeconds = 0;
    int frames = 0;
    double clock(bool video, bool audio) const { return video && audio ? std::min(vc, ac) : video ? vc : ac; }
    void video(double t, double dt, const Json &);
    void audio(double t, double dt, const Json &);
    void replace(Stats &&next, bool video, bool audio);
    Json features(bool video, bool audio) const;
    // The same eight seconds for the scripted comparison. Adds the cues with
    // the best support in deception research. A missing cue is left out, so a
    // short look away does not discard the others.
    Json cues(bool video, bool audio) const;
    Json summary() const;
    Json timeline() const;
};
// The usual cue values of this session. A camera, microphone gain or mood that
// differs between sessions moves a raw value further than any answer does.
class SessionNorm {
    struct Mean {
        double sum = 0;
        int n = 0;
    };
    std::map<string, Mean> earlier;
    deque<std::pair<double, Json>> recent;
    int windows = 0;

  public:
    // One window per second. The window under test never joins its own norm.
    void add(double t, Json window);
    Json relative(double t, const Json &window);
};
} // namespace sl
