#pragma once
#include "util.hpp"
#include <array>
namespace sl {
// Transient cue-change measurements. The active session owns all baseline samples.
class Game {
    // Equal intervals of observed time keep frame rate and missing data from
    // giving one cue a disproportionate influence on the reference distribution.
    static constexpr size_t samples = 50;
    using Baseline = std::array<double, samples>;
    struct Reading {
        double points, change;
        std::shared_ptr<const Baseline> baseline;
    };
    struct Track {
        double t = -1, since = -1, observed = 0, variance = 0, fast = 0, base = 0;
        size_t filled = 0;
        Baseline calibration{};
        double center = 0, unit = 1;
        std::shared_ptr<const Baseline> baseline;
        void update(double t, double v);
        Reading score(int index);
    };
    struct Row {
        double t, observed = 0;
        std::map<int, Reading> ready;
        string note;
    };
    std::array<Track, 7> signals{};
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
    static Json empty(string status, double elapsed = 0);
};
} // namespace sl
