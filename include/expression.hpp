#pragma once

#include "common.hpp"
#include "fmae.hpp"
#include <array>
#include <optional>

namespace sl {
// One chronological stream of validated, single-face frames.
class ExpressionModel {
public:
    // OpenCV Zoo MobileFaceNet logit order.
    static constexpr std::array keys{"expression_anger", "expression_disgust", "expression_fear",
                                     "expression_joy", "expression_neutral", "expression_sadness",
                                     "expression_surprise"};
    using Scores = std::array<double, keys.size()>;
    struct Point { double x, y; };
    // Image-left eye, image-right eye, nose, image-left and image-right lip corners.
    using Anchors = std::array<Point, 5>;

    explicit ExpressionModel(const std::filesystem::path& path);
    ~ExpressionModel();
    fmae::Device useFmae(const std::filesystem::path& file, bool realtime, Processor processor = Processor::Auto);
    bool usingFmae() const;
    // The last frame had a usable face but no score recent enough to show.
    bool waiting() const;
    // Let an unpaced file run space out CPU inference. No effect on a GPU.
    void limitCpuCost();
    std::optional<Scores> process(const Frame& frame, const Anchors& points);
    void reset();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace sl
