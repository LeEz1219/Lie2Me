#pragma once
#include "session.hpp"
#include "model_transfer.hpp"

namespace sl {
// Called by the desktop bridge, with at most one background job at a time.
class ModelManager {
    struct Impl;
    std::unique_ptr<Impl> impl;

  public:
    using Download = std::function<decltype(model_transfer::download)>;
    ModelManager(fs::path bundled, fs::path selected, fs::path home,
                 Download transfer = model_transfer::download);
    ~ModelManager();
    Json action(const string &key, const Json &request = Json::object());
    void configure(Options &options) const;
};
} // namespace sl
