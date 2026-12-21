#pragma once
#include "media.hpp"
#include "processor.hpp"
#include "reference.hpp"
namespace sl {
struct Options {
    fs::path models;
    Processor processor = Processor::Auto;
    // Desktop updates can replace a single track. CLI paths remain unchanged.
    std::map<string, fs::path> modelRoots;
    string lipWeightsHash;
    bool vadAvailable = true;
    const fs::path &modelRoot(const string &id) const {
        auto it = modelRoots.find(id);
        return it == modelRoots.end() ? models : it->second;
    }
    bool fast = false, english = false, repair = true, preview = false, game = false, print = false;
    bool recovery = false; // The unpaced second pass over a file that lost work in playback.
    std::set<string> enabled = {"vision", "lips", "audio", "expression"};
    std::shared_ptr<ReferenceStore> refs;
};
class Session {
    struct Impl;
    std::unique_ptr<Impl> impl;

  public:
    Session(Source, Options);
    ~Session();
    void run();
    bool done() const;
    // Stop taking input. Work already queued still finishes, so the last words
    // of a live session are kept, unless the caller has no use for them.
    void cancel(bool discard = false);
    Json state(bool full = false, const Json &poll = Json::object());
    Json action(string key, const Json &request);
};
} // namespace sl
