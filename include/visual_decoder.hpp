#pragma once

#include <filesystem>
#include <memory>
#include <span>
#include <vector>

namespace sl::lips {
// A CTC prefix state keeps the two possible endings at each frame. A
// repeated token can only extend paths whose previous token ended blank.
class PrefixEvidence {
    struct Endings {
        double blank, label, total;
    };
    std::vector<Endings> path;
    size_t length = 0;
    int last = -1;

  public:
    PrefixEvidence(std::span<const float> scores, int vocabulary);
    // Log probability of *all* completions starting with this extension.
    double extension(std::span<const float> scores, int vocabulary, int token) const;
    // Log probability of the exact token sequence, including trailing blanks.
    double complete() const;
    PrefixEvidence extend(std::span<const float> scores, int vocabulary, int token) const;

  private:
    PrefixEvidence() = default;
    double before(size_t frame, int token) const;
};

class VisualDecoder {
    struct Impl;
    std::unique_ptr<Impl> impl_;

  public:
    explicit VisualDecoder(const std::filesystem::path &modelRoot, int threads);
    ~VisualDecoder();
    // Updates the decoder's local key/value cache for one utterance. The
    // supplied memory is borrowed from the same ONNX run as the CTC scores.
    std::vector<int> predict(std::span<float> memory, std::span<const float> scores,
                             int width, size_t greedyLength);
};
} // namespace sl::lips
