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
