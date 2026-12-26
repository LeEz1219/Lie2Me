#pragma once
#include "common.hpp"
#include <mutex>

namespace sl {

// All fitting happens before capture. Each active session sees a fixed profile.
class ReferenceSnapshot {
public:
    // The optional match is transient. Ordinary estimates still contain
    // just the label counts and the held-out validation summary.
    // The scripted label is judged on measurements relative to the session's
    // own norm. Every other label may describe a whole session, so those use
    // the plain features.
    Json estimate(const Json& features, Json* scriptedMatch = nullptr, const Json& relative = nullptr) const;

private:
    friend class ReferenceStore;
    struct Impl;
    std::shared_ptr<const Impl> impl_;
    explicit ReferenceSnapshot(const Json& rows);
};

// Share one instance per profile in the process.
class ReferenceStore {
public:
    explicit ReferenceStore(const std::filesystem::path& filename);
    // Move an unreadable profile aside and start an empty one. Reports the new
    // name of the old file. A file that cannot be read or moved still throws.
    static std::shared_ptr<ReferenceStore> open(const std::filesystem::path& filename,
                                                std::filesystem::path* damaged);
    Json status();
    Json add(const Json& features, const Json& labels, const std::string& uid, const Json& relative = nullptr);
    Json clear();
    std::shared_ptr<ReferenceSnapshot> snapshot(const std::string& uid = {});

private:
    std::filesystem::path file_;
    std::mutex mutex_;
    Json rows_ = Json::array();
    std::shared_ptr<ReferenceSnapshot> current_;
    const std::shared_ptr<ReferenceSnapshot>& current_locked();
};
} // namespace sl
