#include "expression.hpp"
#include "cpu.hpp"
#include "fmae.hpp"
#include <condition_variable>
#include <thread>
#include <chrono>
#ifdef __linux__
#include <sys/resource.h>
#include <unistd.h>
#endif
#include <onnxruntime_cxx_api.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace sl {
namespace {
constexpr int side = 112, plane = side * side;
// Reference coordinates from OpenCV Zoo's facial_expression_recognition
// preprocessing. Fit the inverse similarity directly so each target pixel
// can be sampled from the original RGB frame, without a second resize.
constexpr ExpressionModel::Anchors target{{
    {38.2946, 51.6963}, {73.5318, 51.5014}, {56.0252, 71.7366},
    {41.5493, 92.3655}, {70.7299, 92.2041}
}};
using Anchors = ExpressionModel::Anchors;
using Point = ExpressionModel::Point;
Point center(const Anchors& points) {
    Point m{};
    for (auto p : points) {
        m.x += p.x;
        m.y += p.y;
    }
    return {m.x / points.size(), m.y / points.size()};
}

template<bool large = false>
bool alignFace(const Frame& f, const Anchors& points, float* rgb) {
    constexpr int side = large ? 224 : 112, plane = side*side;
    constexpr Anchors raf{{{71.68, 85.12}, {152.32, 85.12}, {112., 125.44},
                           {79.52, 164.64}, {144.48, 164.64}}};
    constexpr auto destination = large ? raf : target;
    const auto src = center(points), ref = center(destination);
    double a = 0, b = 0, norm = 0;
    for (size_t i = 0; i < destination.size(); ++i) {
        double x = destination[i].x - ref.x, y = destination[i].y - ref.y;
        double u = points[i].x - src.x, v = points[i].y - src.y;
        a += x*u + y*v;
        b += x*v - y*u;
        norm += x*x + y*y;
    }
    a /= norm;
    b /= norm;
    if (a <= 0 || std::hypot(a, b)*side < 56) return false;
    int covered = 0;
    for (int y = 0; y < side; ++y) {
        double u = src.x - a*ref.x - b*(y - ref.y);
        double v = src.y - b*ref.x + a*(y - ref.y);
        for (int x = 0; x < side; ++x, u += a, v += b) {
            // Emit ViT patches directly without an intermediate full-image tensor.
            const int index = large ? ((y/16)*14 + x/16)*768 + (y%16)*16 + x%16 : y*side + x;
            constexpr int stride = large ? 256 : plane;
            constexpr float mean[]{.485f, .456f, .406f}, sd[]{.229f, .224f, .225f};
            if (u < 0 || v < 0 || u >= f.w - 1 || v >= f.h - 1) {
                for (int c = 0; c < 3; ++c) rgb[index + c*stride] = large ? -mean[c]/sd[c] : -1.f;
                continue;
            }
            ++covered;
            int ix = int(u), iy = int(v);
            float dx = float(u - ix), dy = float(v - iy);
            const auto* top = f.rgb.data() + 3*(size_t(iy)*f.w + ix);
            const auto* bottom = top + 3*f.w;
            for (int c = 0; c < 3; ++c) {
                float p = top[c] + dx*(top[c+3] - top[c]);
                float q = bottom[c] + dx*(bottom[c+3] - bottom[c]);
                const float value = p + dy*(q - p);
                rgb[index + c*stride] = large ? (value/255.f - mean[c])/sd[c] : value/127.5f - 1.f;
            }
        }
    }
    return covered >= .8*plane;
}


using Scores = ExpressionModel::Scores;
Scores probabilities(const fmae::Logits& logits) {
    Scores result{};
    const double peak = *std::max_element(logits.begin(), logits.end());
    double sum = 0;
    for (size_t i = 0; i < logits.size(); ++i) {
        result[i] = std::exp(logits[i] - peak);
        sum += result[i];
    }
    if (!(sum > 0) || !std::isfinite(sum))
        throw std::runtime_error("Invalid facial expression model output");
    for (double& value : result) value /= sum;
    return result;
}

void smooth(Scores& scores, double& last, const Scores& fresh, double time) {
    const double dt = time - last;
    const double alpha = last < 0 || dt <= 0 || dt > .25 ? 1. : 1. - std::exp(-dt / .18);
    for (size_t i = 0; i < fresh.size(); ++i)
        scores[i] = std::lerp(scores[i], fresh[i], alpha);
    last = time;
}

class LargeExpression {
    fmae::Model model;
    std::mutex mutex;
    std::condition_variable_any cv;
    std::vector<float> input = std::vector<float>(fmae::inputSize);
    std::exception_ptr failure;
    double submitted = -1, completed = -1, seen = -1;
    Scores latest{};
    uint64_t generation = 0;
    bool pending = false, late = false;
    double interval = .12;
    std::jthread worker;

    Scores infer(const std::vector<float>& data) {
        // RAF-DB labels are Surprise, Fear, Disgust, Happy, Sad, Anger, Neutral.
        const auto raw = model.predict(data);
        return probabilities({raw[5], raw[2], raw[1], raw[3], raw[6], raw[4], raw[0]});
    }
    void run(std::stop_token stop) {
#ifdef __linux__
        // On a CPU this fills every core for most of a second, while tracking
        // has a deadline for each frame. The inference threads that ggml
        // starts from here inherit the lower priority.
        if (device().processor == Processor::Cpu)
            setpriority(PRIO_PROCESS, id_t(gettid()), 10);
#endif
        std::vector<float> data(fmae::inputSize);
        std::unique_lock lock(mutex);
        while (cv.wait(lock, stop, [&] { return pending; }) && !stop.stop_requested()) {
            const double time = submitted;
            const auto id = generation;
            data.swap(input);
            pending = false;
            lock.unlock();
            try {
                auto scores = infer(data);
                lock.lock();
                if (generation == id) smooth(latest, completed, scores, time);
            } catch (...) {
                if (!lock.owns_lock()) lock.lock();
                failure = std::current_exception();
                break;
            }
        }
    }
    void invalidate() {
        ++generation;
        pending = late = false;
        submitted = completed = seen = -1;
    }
public:
    LargeExpression(const std::filesystem::path& file, bool realtime, Processor processor) : model(file, processor) {
        // Compile and exercise the graph before starting the media clock.
        infer(input);
        if (realtime) worker = std::jthread([this](std::stop_token stop) { run(stop); });
    }
    fmae::Device device() const { return model.device(); }
    void limitCpuCost() {
        if (worker.joinable() || device().processor != Processor::Cpu)
            return;
        std::lock_guard lock(mutex);
        const auto started = std::chrono::steady_clock::now();
        infer(input);
        interval = fmae::cpuInterval(std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count());
    }
    void reset() {
        std::lock_guard lock(mutex);
        invalidate();
    }
    std::optional<Scores> process(const Frame& frame, const Anchors& points) {
        std::lock_guard lock(mutex);
        late = false;
        if (failure) std::rethrow_exception(failure);
        if (seen >= 0 && (frame.t <= seen || frame.t - seen > .25)) invalidate();
        seen = frame.t;
        if (submitted < 0 || frame.t - submitted + 1e-6 >= interval) {
            if (!alignFace<true>(frame, points, input.data())) {
                invalidate();
                return {};
            }
            submitted = frame.t;
            if (worker.joinable()) {
                // A single replaceable pending crop keeps latency bounded.
                pending = true;
                cv.notify_one();
            } else {
                smooth(latest, completed, infer(input), submitted);
            }
        }
        late = completed < 0 || frame.t - completed > 1.5;
        if (late) return {};
        return latest;
    }
    bool waiting() const { return late; } // Same thread as process().
};
Ort::SessionOptions options() {
    Ort::SessionOptions opts;
    opts.SetIntraOpNumThreads(availableProcessors() >= 8 ? 2 : 1);
    opts.SetInterOpNumThreads(1);
    opts.AddConfigEntry("session.intra_op.allow_spinning", "0");
    opts.SetLogSeverityLevel(3);
    return opts;
}
} // namespace

struct ExpressionModel::Impl {
    std::unique_ptr<LargeExpression> large;
    Ort::Env env{ORT_LOGGING_LEVEL_WARNING, "Lie2Me expressions"};
    Ort::Session session;
    Ort::RunOptions run;
    Ort::MemoryInfo cpu = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    std::array<float, 3*plane> rgb{};
    std::array<float, keys.size()> logits{};
    static constexpr int64_t shape[] = {1, 3, side, side}, outputShape[] = {1, keys.size()};
    Ort::Value input = Ort::Value::CreateTensor<float>(cpu, rgb.data(), rgb.size(), shape, 4);
    Ort::Value output = Ort::Value::CreateTensor<float>(cpu, logits.data(), logits.size(), outputShape, 2);
    double last = -1;
    Scores smoothed{};

    explicit Impl(const std::filesystem::path& path) : session(env, path.c_str(), options()) {
        // Exercise the graph even when the model manager's test image has no face.
        infer();
    }
    Scores infer() {
        static constexpr const char* inputs[] = {"data"};
        static constexpr const char* outputs[] = {"label"};
        session.Run(run, inputs, &input, 1, outputs, &output, 1);
        return probabilities(logits);
    }
};

ExpressionModel::ExpressionModel(const std::filesystem::path& path)
    : impl_(std::make_unique<Impl>(path)) {}
ExpressionModel::~ExpressionModel() = default;
fmae::Device ExpressionModel::useFmae(const std::filesystem::path& file, bool realtime, Processor processor) {
    impl_->large = std::make_unique<LargeExpression>(file, realtime, processor);
    return impl_->large->device();
}
void ExpressionModel::limitCpuCost() {
    if (impl_->large) impl_->large->limitCpuCost();
}
bool ExpressionModel::usingFmae() const { return bool(impl_->large); }
bool ExpressionModel::waiting() const { return impl_->large && impl_->large->waiting(); }
void ExpressionModel::reset() {
    impl_->last = -1;
    if (impl_->large) impl_->large->reset();
}

std::optional<ExpressionModel::Scores> ExpressionModel::process(const Frame& frame, const Anchors& points) {
    auto& s = *impl_;
    if (frame.w < 2 || frame.h < 2 || frame.rgb.size() != 3ULL*frame.w*frame.h ||
        !std::isfinite(frame.t) || frame.t < 0 ||
        !std::all_of(points.begin(), points.end(), [&](Point p) {
            return p.x >= 0 && p.y >= 0 && p.x < frame.w && p.y < frame.h;
        }) || points[1].x <= points[0].x || points[4].x <= points[3].x) {
        reset();
        return {};
    }
    if (s.large) {
        try {
            return s.large->process(frame, points);
        } catch (const std::exception&) {
            s.large.reset();
            reset();
        }
    }
    // Run on the media clock, including during unpaced file analysis. The
    // caller checks face quality on every frame and resets on tracking loss.
    const double dt = frame.t - s.last;
    if (s.last >= 0 && dt > 0 && dt + 1e-6 < .12) return s.smoothed;
    if (!alignFace(frame, points, s.rgb.data())) {
        reset();
        return {};
    }
    smooth(s.smoothed, s.last, s.infer(), frame.t);
    return s.smoothed;
}
} // namespace sl
