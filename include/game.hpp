#pragma once
#include "util.hpp"
#include <array>
namespace sl {
// Transient cue-change measurements. The active session owns all baseline samples.
class Game {
    // Equal intervals of observed time keep frame rate and missing data from
    // giving one cue a disproportionate influence on the reference distribution.
    static constexpr double spacing = .2;
    // Fifty samples start the meter and always represent the reference.
    static constexpr size_t samples = 50;
    // The reference then grows to a minute and follows slow drift. It trails
    // the present by up to 10 s so that a change is not at once its own norm.
    static constexpr size_t longest = 300, delay = 50;
    // A departure counts once it has lasted one second on the same side, or
    // two seconds of speech for pitch. Smoothed readings wander past a short
    // reference in ordinary speech.
    static constexpr size_t hold = 5;
    using Baseline = std::array<double, samples>;
    struct Reading {
        double points, change;
        std::shared_ptr<const Baseline> baseline;
    };
    struct Track {
        double t = -1, since = -1, observed = 0, variance = 0, fast = 0, base = 0;
        size_t filled = 0, scored = 0;
        deque<double> history;
        double center = 0, unit = 1;
        std::shared_ptr<const Baseline> baseline;
        // Longer steps than the bridge do not count as observed time.
        void update(double t, double v, double bridge = .26);
        Reading score(int index);
    };
    struct Row {
        double t, observed = 0;
        std::map<int, Reading> ready;
        string note;
    };
    std::array<Track, 9> signals{};
    deque<Row> videoRows, audioRows;
    deque<std::pair<double, double>> pitchHistory;
    deque<double> blinks;
    double eyeStart = -1, lastEye = -1, lastFace = -1, conflict = -1;
    bool waitFace = false, useVideo;
    void resetFace(double);
    void pitch(double, double);
    void record(deque<Row> &, double, const vector<int> &, string = {});

  public:
    explicit Game(bool withVideo) : useVideo(withVideo) {}
    void video(double, const Json &);
    void audio(double, const Json &);
    Json state(double) const;
    // Another expression model scores the same face differently.
    void restartExpression();
    static Json empty(string status, double elapsed = 0);
};
} // namespace sl
