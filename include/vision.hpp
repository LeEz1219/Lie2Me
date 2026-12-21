#pragma once

#include "common.hpp"
#include "fmae.hpp"
#include <array>
#include <filesystem>
#include <memory>

namespace sl {

// Stateful, chronological stream. One consumer per instance.
class Vision {
public:
    Vision(const std::filesystem::path& models, bool live = false, bool overlay = true);
    ~Vision();
    fmae::Device useFmae(const std::filesystem::path& file, Processor processor = Processor::Auto);
    // Unpaced files only. Keeps FMAE on a CPU near the speed of playback by
    // sampling it less often, at most every 0.96 s of video.
    void limitCpuCost();
    Json process(const Frame& frame);
    // For unpaced files. Keeps the face graph and all temporal measurements
    // chronological. Each picture gets a full pose evaluation.
    std::array<Json, 2> processPair(const Frame& first, const Frame& second);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Single-image fallback for visual speech alignment. Returns null on loss.
class BlazeFace {
public:
    explicit BlazeFace(const std::filesystem::path& models);
    ~BlazeFace();
    Json locate(const Frame& frame);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace sl
