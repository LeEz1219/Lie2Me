#pragma once

#include "common.hpp"
#include <array>
#include <complex>
#include <optional>
#include <span>
#include <stdexcept>

namespace sl::lips {

using Point = std::complex<double>;
using Anchors = std::array<Point, 4>; // eye centers in image order, nose and mouth
using Mouth = std::array<uint8_t, 88 * 88>;

inline constexpr int defaultWidth = 8;

struct QualityError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct Patch {
    double t = 0, duration = 0;
    bool detected = false;
    std::optional<bool> usable;
    std::optional<double> motion;
    Mouth pixels;
};
using PatchRef = std::shared_ptr<const Patch>;

bool installed(const std::filesystem::path &models);
std::vector<size_t> sampleIndices(std::span<const double> times);
Mouth crop(const Frame &frame, const Anchors &source, const Anchors &reference);
// Standalone (no face mesh) fallback for an otherwise fixed time split.
// Samples must be chronological and include lookahead after the deadline.
size_t quietBoundary(std::span<const PatchRef> samples, size_t deadline);
std::string decode(std::span<const float> scores, const std::vector<std::string> &tokens, int beamWidth = 1);

// One detector consumer and one inference consumer per instance. QualityError
// denotes an unusable interval. Other exceptions indicate processing failures.
class VisualSpeech {
  public:
    // Pass an explicit beam for diagnostics and model installation so a
    // local speed override cannot silently bypass the joint decoder test.
    explicit VisualSpeech(const std::filesystem::path &models, const std::string &weightsHash = {},
                          std::optional<int> beamWidth = {});
    ~VisualSpeech();
    const Anchors &reference() const;
    std::optional<Anchors> locate(const Frame &frame, const Json &alignment = nullptr);
    std::string predict(std::span<const Mouth> crops, int width = defaultWidth, size_t first = 0,
                        size_t stop = std::dynamic_extent, std::string *greedyResult = nullptr,
                        std::string *ctcResult = nullptr);
    std::string transcribe(std::span<const std::shared_ptr<const Frame>> frames);
    std::string transcribeCrops(std::span<const PatchRef> samples, double start, double end, bool final);

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace sl::lips

namespace sl {

class LipStream {
  public:
    using Publish = std::function<void(Json, double)>;
    using Skipped = std::function<void(double, double, std::string)>;
    using Warn = std::function<void(std::string)>;

    LipStream(const std::filesystem::path &models, bool tracked, bool fast, Publish publish, Skipped skipped,
              Warn warn, const std::string &weightsHash = {}, double expectedEnd = 0);
    ~LipStream();
    void push(std::shared_ptr<const Frame> frame);
    // When tracking, mark every pushed frame in order. Use a null result on
    // failed or skipped tracking. Unpaced processing waits for these marks.
    void mark(double t, const Json &result);
    void finish();
    // Drop queued frames and phrases. finish() then returns without decoding them.
    void abandon();
    std::string status() const;
    int dropped() const;
    int dropped_frames() const;
    bool failed() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace sl
