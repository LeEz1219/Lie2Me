#pragma once
#include "util.hpp"
namespace sl {
struct Source {
    fs::path file;
    string title;
    double fps = 0, total = 0, origin = 0;
    int vi = -1, ai = -1;
    double vo = 0, ao = 0;
    bool live = false;
    // Decode every frame but deliver one in this many. See analysisStride.
    int stride = 1;
    vector<string> camera, fallback, mic;
    Json kinds() const {
        Json k = Json::array();
        if (vi >= 0)
            k.push_back("video");
        if (ai >= 0)
            k.push_back("audio");
        return k;
    }
    void select(bool video, bool audio) {
        if (!video)
            vi = -1;
        if (!audio)
            ai = -1;
        if (vi < 0 && ai < 0)
            throw runtime_error("No usable selected input stream.");
    }
};
// Faces and lips are measured at 24–36 fps. Following a 60 fps recording frame
// by frame doubles the work and makes slower computers fall behind playback.
inline int analysisStride(double fps) {
    const int n = std::isfinite(fps) ? std::clamp(int(std::lround(fps / 30.)), 1, 16) : 1;
    return n > 1 && fps / n < 24 - .05 ? n - 1 : n;
}
Source probe(const fs::path &path);
Source capture(string camera, string mic);
Json devices();
struct Feed {
    Source src;
    std::atomic_bool &stop;
    double start;
    std::function<void(std::shared_ptr<const Frame>)> video;
    std::function<void(AudioBlock)> audio;
    std::function<void(string)> warning;
    void run(bool is_video);
};
} // namespace sl
