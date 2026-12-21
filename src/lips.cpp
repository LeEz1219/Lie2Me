#include "cpu.hpp"
#include "lips.hpp"
#include "vision.hpp"
#include "visual_decoder.hpp"
#include <onnxruntime_cxx_api.h>
#include <openssl/evp.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <charconv>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <limits>
#include <map>
#include <mutex>
#include <numeric>
#include <sstream>
#include <thread>
#include <utility>

namespace sl::lips {
namespace {
constexpr double fps = 25.;
constexpr double neg = -std::numeric_limits<double>::infinity();
constexpr auto lost = "Keep one face in view";
constexpr auto brief = "Need at least 0.72 s of video";
constexpr auto still = "Little visible mouth movement";

struct Asset {
    const char *name;
    const char *hash;
    uintmax_t maxBytes;
};
constexpr Asset assets[] = {
    {"attention.int8.bin", "f54472edf1466dc40c7ce3a0ff2935f5b9838b93a02cc94e477959fbd0209fa4", 65830808},
    {"blaze_face_short_range.tflite", "b4578f35940bf5a1a655214a1cce5cab13eba73c1297cd78e1a04c2380b0152f",
     300000},
    {"20words_mean_face.npy", "dbf68b2044171e1160716df7c53e8bbfaa0ee8c61fb41171d04cb6092bb81422", 4096},
    {"tokens.json", "97f0f20cfebadaf51f7cdb9e7a26835fa0fbd6a956701434e899a4f9934d979c", 100000},
    {"lipread_ctc.int8.onnx", "da02d72ee472eb3d7d50f7dd309bfe81973acb4cac8bb770dd86aa97872f195b", 210000000}};

void verify(const std::filesystem::path &root, const Asset &asset) {
    const auto path = root / asset.name;
    if (!std::filesystem::is_regular_file(path) || std::filesystem::file_size(path) > asset.maxBytes)
        throw std::runtime_error("Missing or oversized visual speech asset: " + path.string());
    std::ifstream stream(path, std::ios::binary);
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    if (!ctx || !EVP_DigestInit_ex(ctx.get(), EVP_sha256(), nullptr))
        throw std::runtime_error("Could not initialize SHA-256");
    std::array<char, 65536> bytes;
    while (stream) {
        stream.read(bytes.data(), bytes.size());
        if (!EVP_DigestUpdate(ctx.get(), bytes.data(), stream.gcount()))
            throw std::runtime_error("SHA-256 calculation failed");
    }
    std::array<unsigned char, 32> hash{};
    if (!stream.eof() || !EVP_DigestFinal_ex(ctx.get(), hash.data(), nullptr))
        throw std::runtime_error("Cannot read " + path.string());
    std::string hex;
    for (unsigned char byte : hash) {
        constexpr char digits[] = "0123456789abcdef";
        hex += digits[byte >> 4];
        hex += digits[byte & 15];
    }
    if (hex != asset.hash)
        throw std::runtime_error("SHA-256 mismatch for " + path.string());
}

Anchors meanFace(const std::filesystem::path &path) {
    // Only the pinned, little-endian float64 C-order NPY v1 template is accepted.
    std::ifstream in(path, std::ios::binary);
    unsigned char prefix[10]{};
    in.read(reinterpret_cast<char *>(prefix), sizeof(prefix));
    const int length = prefix[8] + 256 * prefix[9];
    if (!in ||
        std::string_view(reinterpret_cast<char *>(prefix), 8) != std::string_view("\x93NUMPY\x01\0", 8) ||
        length > 4096)
        throw std::runtime_error("Invalid visual alignment template");
    std::string header(length, ' ');
    in.read(header.data(), length);
    if (header.find("'<f8'") == std::string::npos || header.find("(68, 2)") == std::string::npos ||
        header.find("'fortran_order': False") == std::string::npos)
        throw std::runtime_error("Unexpected visual alignment dimensions");
    auto coordinate = [&] {
        std::array<uint8_t, 8> bytes{};
        in.read(reinterpret_cast<char *>(bytes.data()), bytes.size());
        uint64_t bits = 0;
        for (int k = 0; k < 8; ++k)
            bits |= uint64_t(bytes[k]) << (8 * k);
        double value = std::bit_cast<double>(bits);
        if (!in || !std::isfinite(value))
            throw std::runtime_error("Invalid alignment coordinate");
        return value;
    };
    std::array<Point, 68> points{};
    for (auto &p : points)
        p = Point{coordinate(), coordinate()};
    auto mean = [&](int a, int b) {
        return std::accumulate(points.begin() + a, points.begin() + b, Point{}) / double(b - a);
    };
    return {mean(36, 42), mean(42, 48), mean(31, 36), mean(48, 68)};
}

int threads() {
    return std::clamp(availableProcessors() / 3, 1, 6);
}

double quantile(std::vector<double> values, double q) {
    if (values.empty())
        throw QualityError(brief);
    std::sort(values.begin(), values.end());
    const double x = q * (values.size() - 1);
    const size_t i = static_cast<size_t>(x);
    return std::lerp(values[i], values[std::min(i + 1, values.size() - 1)], x - i);
}

Point center(const Anchors &p) { return std::accumulate(p.begin(), p.end(), Point{}) / 4.; }

double eyeGap(const Anchors &p) { return std::abs(p[0] - p[1]); }

bool changed(const Anchors &a, const Anchors &b) {
    return std::abs(center(a) - center(b)) > 1.2 * std::max(eyeGap(a), eyeGap(b));
}

void validateFrame(const Frame &f) {
    if (f.w <= 0 || f.h <= 0 || f.rgb.size() != size_t(f.w) * f.h * 3)
        throw std::invalid_argument("Expected an RGB frame");
}

std::optional<Anchors> validated(const Json &alignment, const Frame &frame) {
    if (!alignment.is_array() || alignment.size() != 4)
        return {};
    Anchors xy;
    for (size_t i = 0; i < 4; ++i) {
        const Json &p = alignment[i];
        if (!p.is_array() || p.size() != 2 || !p[0].is_number() || !p[1].is_number())
            return {};
        const double x = p[0], y = p[1];
        if (!(x >= 0 && y >= 0 && x < frame.w && y < frame.h))
            return {};
        xy[i] = {x, y};
    }
    if (xy[0].real() > xy[1].real())
        std::swap(xy[0], xy[1]);
    const double gap = eyeGap(xy);
    const double x = xy[3].real(), y = xy[3].imag();
    if (gap < 16 || y <= (xy[0].imag() + xy[1].imag()) * .5 ||
        std::min({x, y, frame.w - x, frame.h - y}) < gap * .45)
        return {};
    return xy;
}

using Prefix = std::vector<int>;
struct Ends {
    double blank = neg, label = neg;
};

double addLogs(double a, double b) {
    if (a == neg || b == neg)
        return std::max(a, b);
    return std::max(a, b) + std::log1p(std::exp(-std::abs(a - b)));
}

Prefix beam(std::span<const float> scores, int n, int width) {
    // Blank and nonblank endings are distinct so repeated labels require a blank.
    std::vector<std::pair<Prefix, Ends>> active{{{}, {0., neg}}};
    std::vector<int> indices(n);
    std::iota(indices.begin(), indices.end(), 0);
    const int k = std::min(n, std::max(12, 2 * width));
    for (size_t t = 0; t < scores.size(); t += n) {
        const float *row = scores.data() + t;
        std::partial_sort(indices.begin(), indices.begin() + k, indices.end(),
                          [=](int a, int b) { return row[a] == row[b] ? a < b : row[a] > row[b]; });
        std::map<Prefix, Ends> next;
        for (const auto &[prefix, ends] : active) {
            const double total = addLogs(ends.blank, ends.label);
            auto &same = next[prefix];
            same.blank = total + row[0];
            const int last = prefix.empty() ? -1 : prefix.back();
            if (last >= 0)
                same.label = addLogs(same.label, ends.label + row[last]);
            for (int j = 0; j < k; ++j) {
                const int id = indices[j];
                const double parent = id == last ? ends.blank : total;
                if (!id || parent == neg)
                    continue;
                Prefix more = prefix;
                more.push_back(id);
                auto &out = next[more];
                out.label = addLogs(out.label, parent + row[id]);
            }
        }
        active.assign(next.begin(), next.end());
        const auto keep = std::min(active.size(), size_t(width));
        std::partial_sort(active.begin(), active.begin() + keep, active.end(),
                          [](const auto &a, const auto &b) {
                              const double p = addLogs(a.second.blank, a.second.label);
                              const double q = addLogs(b.second.blank, b.second.label);
                              return p == q ? a.first < b.first : p > q;
                          });
        active.resize(keep);
    }
    return active.front().first;
}

void quality(std::span<const Mouth> crops) {
    if (crops.size() < 18)
        throw QualityError(brief);
    constexpr int count = 40 * 56;
    std::vector<double> deviations, movement, means;
    for (size_t i = 0; i < crops.size(); ++i) {
        double sum = 0, square = 0;
        for (int y = 24; y < 64; ++y)
            for (int x = 16; x < 72; ++x) {
                const double value = crops[i][y * 88 + x];
                sum += value;
                square += value * value;
            }
        const double mean = sum / count;
        means.push_back(mean);
        deviations.push_back(std::sqrt(std::max(0., square / count - mean * mean)));
        if (i >= 3) {
            double delta = 0;
            const double exposure = mean - means[i - 3];
            for (int y = 24; y < 64; ++y)
                for (int x = 16; x < 72; ++x) {
                    const int k = 88 * y + x;
                    delta += std::abs(crops[i][k] - crops[i - 3][k] - exposure);
                }
            movement.push_back(delta / count);
        }
    }
    if (quantile(std::move(deviations), .5) < 6.)
        throw QualityError("Insufficient mouth contrast");
    if (quantile(std::move(movement), .9) < 3.)
        throw QualityError(still);
}
} // namespace

bool installed(const std::filesystem::path &models) {
    for (auto &asset : assets)
        if (!std::filesystem::is_regular_file(models / "vsr" / asset.name))
            return false;
    return true;
}

std::vector<size_t> sampleIndices(std::span<const double> times) {
    if (times.size() < 10)
        throw QualityError("Need a longer clip");
    std::vector<double> t, gaps;
    for (double value : times) {
        if (!std::isfinite(value))
            throw std::invalid_argument("Invalid video timestamp");
        t.push_back(value - times[0]);
        if (t.size() > 1)
            gaps.push_back(t.back() - t[t.size() - 2]);
    }
    const auto [lo, hi] = std::minmax_element(gaps.begin(), gaps.end());
    if (*lo < 0 || t.back() <= 0)
        throw QualityError("Invalid frame timing");
    if (*hi > .32 || (t.size() - 1) / t.back() < 9.9)
        throw QualityError("Too few frames for lip reading");
    const double count = std::nearbyint((t.back() + quantile(std::move(gaps), .5)) * fps);
    if (count > 500)
        throw std::invalid_argument("Visual speech windows must be at most 20 seconds");
    if (count < 18)
        throw QualityError(brief);
    std::vector<size_t> ids;
    for (size_t i = 0, right = 0; i < count; ++i) {
        const double target = i / fps;
        while (right + 1 < t.size() && t[right] < target)
            ++right;
        const size_t left = right ? right - 1 : 0;
        ids.push_back(target - t[left] <= t[right] - target ? left : right);
    }
    return ids;
}

Mouth crop(const Frame &f, const Anchors &src, const Anchors &ref) {
    validateFrame(f);
    // Fit a non-reflecting similarity, then sample only the native mouth ROI.
    const Point sc = center(src), rc = center(ref);
    Point numerator{};
    double denominator = 0;
    for (size_t i = 0; i < 4; ++i) {
        numerator += std::conj(src[i] - sc) * (ref[i] - rc);
        denominator += std::norm(src[i] - sc);
    }
    const Point scale = numerator / std::max(denominator, 1e-8);
    if (!(std::abs(scale) >= 1e-6))
        throw QualityError("Cannot align this face");
    const Point inv = 1. / scale;
    const auto gray = [&](int x, int y) {
        const size_t n = (size_t(y) * f.w + x) * 3;
        return double((19595 * f.rgb[n] + 38470 * f.rgb[n + 1] + 7471 * f.rgb[n + 2] + 32768) >> 16);
    };
    Mouth output{};
    for (int y = 0; y < 88; ++y)
        for (int x = 0; x < 88; ++x) {
            const Point p = src[3] + Point(x - 44., y - 44.) * inv;
            if (p.real() < -.5 || p.imag() < -.5 || p.real() >= f.w - .5 || p.imag() >= f.h - .5)
                continue;
            const double u = std::clamp(p.real(), 0., f.w - 1.), v = std::clamp(p.imag(), 0., f.h - 1.);
            const int ix = int(u), iy = int(v), jx = std::min(ix + 1, f.w - 1),
                      jy = std::min(iy + 1, f.h - 1);
            const double a = std::lerp(gray(ix, iy), gray(jx, iy), u - ix);
            const double b = std::lerp(gray(ix, jy), gray(jx, jy), u - ix);
            output[y * 88 + x] = static_cast<uint8_t>(std::lerp(a, b, v - iy));
        }
    return output;
}

namespace {
// Compare the central mouth area over roughly 120 ms. Search one pixel
// around the previous crop to tolerate detector jitter. The standard
// deviation of the difference discards uniform exposure changes.
double activity(const Mouth &a, const Mouth &b) {
    double best = std::numeric_limits<double>::infinity();
    constexpr int count = 14 * 24;
    for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx) {
            int sum = 0, squares = 0;
            const int offset = 88 * dy + dx;
            for (int y = 30; y < 58; y += 2)
                for (int x = 20; x < 68; x += 2) {
                    const int i = 88 * y + x;
                    const int delta = a[i] - b[i + offset];
                    sum += delta;
                    squares += delta * delta;
                }
            const double mean = double(sum) / count;
            best = std::min(best, double(squares) / count - mean * mean);
        }
    return std::sqrt(std::max(0., best));
}
} // namespace

size_t quietBoundary(std::span<const PatchRef> samples, size_t deadline) {
    if (deadline >= samples.size() || !deadline)
        throw std::invalid_argument("Invalid visual phrase deadline.");
    const double t = samples[deadline]->t;
    size_t first = deadline, end = deadline + 1;
    while (first && t - samples[first - 1]->t <= 1.5)
        --first;
    while (end < samples.size() && samples[end]->t <= t + .180001)
        ++end;

    // Evaluate only this short search interval, once per hard split. Never
    // treat an interpolation or a gap in frame timestamps as a quiet mouth.
    size_t past = first;
    while (past && samples[first]->t - samples[past - 1]->t <= .145)
        --past;
    std::vector<double> energy;
    energy.reserve(end - first);
    for (size_t i = first; i < end; ++i) {
        while (past < i && samples[i]->t - samples[past]->t > .145)
            ++past;
        const auto &a = *samples[i], &b = *samples[past];
        energy.push_back(a.detected && b.detected && a.t - b.t >= .06
                             ? activity(a.pixels, b.pixels)
                             : std::numeric_limits<double>::infinity());
    }

    // Motion samples describe the interval preceding their timestamp.
    // Offset by half that lag to center the cut inside a sustained pause.
    double best = 14.;
    size_t cut = deadline;
    for (size_t i = first; i <= deadline; ++i) {
        const double until = samples[i]->t + .18;
        size_t lo = i, hi = i + 1;
        while (lo > first && samples[lo - 1]->t >= until - .23)
            --lo;
        while (hi < end && samples[hi]->t <= until)
            ++hi;
        if (hi - lo < 3 || samples[hi - 1]->t - samples[lo]->t < .17)
            continue;
        const double sum = std::accumulate(energy.begin() + (lo - first), energy.begin() + (hi - first), 0.);
        const double cost = sum / (hi - lo);
        if (cost <= best) {
            best = cost;
            cut = i;
        }
    }
    return cut ? cut : deadline;
}

namespace {
std::string render(const Prefix &ids, const std::vector<std::string> &tokens) {
    const size_t n = tokens.size();
    std::string combined;
    for (int id : ids)
        if (id > 0 && size_t(id) < n - 1)
            combined += tokens[id];
    const std::string marker = "▁";
    for (size_t i = 0; (i = combined.find(marker, i)) != std::string::npos; ++i)
        combined.replace(i, marker.size(), 1, ' ');
    std::istringstream in(combined);
    std::string text, word;
    while (in >> word) {
        if (!text.empty())
            text += ' ';
        text += word;
    }
    return text;
}

Prefix bestPath(std::span<const float> scores, size_t n) {
    Prefix ids;
    int previous = -1;
    for (size_t t = 0; t < scores.size(); t += n) {
        const float *row = scores.data() + t;
        int id = int(std::max_element(row, row + n) - row);
        if (id && id != previous && id < int(n) - 1)
            ids.push_back(id);
        previous = id;
    }
    return ids;
}

constexpr auto features = "/encoder/after_norm/LayerNormalization_output_0";

Ort::Session openEncoder(const Ort::Env &env, const std::filesystem::path &model,
                         const Ort::SessionOptions &options, bool joint) {
    if (!joint)
        return Ort::Session(env, model.c_str(), options);
    // Keep the verified file unchanged. Ask ONNX Runtime for the encoder
    // representation just before the CTC projection in the same forward pass.
    auto session = Ort::Session::CreateModelEditorSession(env, model.c_str(), options);
    Ort::Graph graph;
    std::vector<Ort::ValueInfo> outputs;
    auto shape = Ort::TensorTypeAndShapeInfo(ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, {1, -1, 768});
    auto type = Ort::TypeInfo::CreateTensorInfo(shape.GetConst());
    outputs.emplace_back("log_probs", session.GetOutputTypeInfo(0).GetConst());
    outputs.emplace_back(features, type.GetConst());
    graph.SetOutputs(outputs);
    Ort::Model additions({{"", session.GetOpset("")}});
    additions.AddGraph(graph);
    session.FinalizeModelEditorSession(additions, options);
    return session;
}
} // namespace

std::string decode(std::span<const float> scores, const std::vector<std::string> &tokens, int width) {
    const auto n = tokens.size();
    if (n < 2 || scores.size() % n ||
        !std::all_of(scores.begin(), scores.end(), [](float v) { return std::isfinite(v); }))
        throw std::invalid_argument("Invalid visual speech logits");
    if (width < 1 || width > 16)
        throw std::invalid_argument("Choose a beam width from 1 to 16");
    return render(width == 1 ? bestPath(scores, n) : beam(scores, int(n), width), tokens);
}

struct VisualSpeech::Impl {
    Anchors ref;
    int width = defaultWidth;
    std::unique_ptr<VisualDecoder> decoder;
    std::vector<float> input, logits, featuresBuffer;
    bool frameSynchronous = false;
    std::vector<std::string> tokens;
    std::unique_ptr<BlazeFace> detector;
    Ort::Env env{ORT_LOGGING_LEVEL_WARNING, "Lie2Me VSR"};
    Ort::RunOptions runOptions;
    Ort::Session session{nullptr};

    Impl(const std::filesystem::path &models, const std::string &weightsHash, std::optional<int> beamWidth) {
        const auto root = models / "vsr";
        for (auto asset : assets) {
            // A verified provider update may change the weights only. Keep the
            // crop template, detector, token set, and model size limit pinned.
            if (std::string_view(asset.name) == "lipread_ctc.int8.onnx") {
                frameSynchronous = weightsHash.empty() || weightsHash == asset.hash;
                if (!weightsHash.empty())
                    asset.hash = weightsHash.c_str();
            }
            verify(root, asset);
        }
        if (beamWidth) {
            if (*beamWidth < 1 || *beamWidth > 16)
                throw std::invalid_argument("Invalid visual speech beam width");
            width = *beamWidth;
        } else if (const char *variable = std::getenv("LIE2ME_LIP_BEAM")) {
            const std::string_view value(variable);
            const auto last = value.data() + value.size();
            auto [ptr, ec] = std::from_chars(value.data(), last, width);
            if (ec != std::errc{} || ptr != last || width < 1 || width > 16)
                throw std::invalid_argument("Set LIE2ME_LIP_BEAM to a number from 1 to 16");
        }
        std::ifstream in(root / "tokens.json");
        tokens = Json::parse(in).get<std::vector<std::string>>();
        if (tokens.size() != 5049)
            throw std::runtime_error("Incompatible visual speech vocabulary");
        ref = meanFace(root / "20words_mean_face.npy");
        Ort::SessionOptions options;
        options.SetIntraOpNumThreads(threads());
        options.SetInterOpNumThreads(1);
        // Reuse intermediate tensors within a pass. A short draft following
        // a long phrase need not retain every large temporary allocation.
        runOptions.AddConfigEntry("memory.enable_memory_arena_shrinkage", "cpu:0");
        options.AddConfigEntry("session.intra_op.spin_duration_us", "300");
        session = openEncoder(env, root / "lipread_ctc.int8.onnx", options, width > 1);
        if (width > 1)
            decoder = std::make_unique<VisualDecoder>(models, std::min(threads(), 3));
        detector = std::make_unique<BlazeFace>(models);
    }
};

VisualSpeech::VisualSpeech(const std::filesystem::path &models, const std::string &weightsHash,
                           std::optional<int> beamWidth)
    : impl_(std::make_unique<Impl>(models, weightsHash, beamWidth)) {}
VisualSpeech::~VisualSpeech() = default;
const Anchors &VisualSpeech::reference() const { return impl_->ref; }

std::optional<Anchors> VisualSpeech::locate(const Frame &f, const Json &alignment) {
    validateFrame(f);
    if (auto xy = validated(alignment, f))
        return xy;
    try {
        return validated(impl_->detector->locate(f), f);
    } catch (const std::runtime_error &e) {
        if (std::string_view(e.what()) == "Multiple people detected")
            throw QualityError("Multiple faces in view");
        throw;
    }
}

std::string VisualSpeech::predict(std::span<const Mouth> crops, int width, size_t first, size_t stop,
                                  std::string *greedyResult, std::string *ctcResult) {
    if (stop == std::dynamic_extent)
        stop = crops.size();
    if (first >= stop || stop > crops.size() || crops.size() > 500 || width < 1 || width > 16)
        throw std::invalid_argument("Invalid visual speech inference span or beam width");
    auto &input = impl_->input;
    input.resize(crops.size() * 88 * 88);
    auto cursor = input.begin();
    for (const auto &c : crops)
        for (uint8_t v : c)
            *cursor++ = (float(v) / 255.f - .421f) / .165f;
    const int64_t shape[] = {1, 1, static_cast<int64_t>(crops.size()), 88, 88};
    auto memory = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    auto tensor = Ort::Value::CreateTensor<float>(memory, input.data(), input.size(), shape, 5);
    const char *names[] = {"video"};
    const bool joint = width > 1 && impl_->decoder;
    const char *outputs[] = {"log_probs", features};
    const size_t n = impl_->tokens.size();
    std::array<Ort::Value, 2> result{Ort::Value{nullptr}, Ort::Value{nullptr}};
    if (impl_->frameSynchronous) {
        // The bundled encoder emits exactly one row per input frame. Own both
        // outputs so live tensors cannot pin large regions of temporary memory
        // when the ORT arena shrinks. Updated models use inferred dimensions.
        auto &logits = impl_->logits;
        logits.resize(crops.size() * n);
        const int64_t scoresShape[] = {shape[2], static_cast<int64_t>(n)};
        result[0] = Ort::Value::CreateTensor<float>(memory, logits.data(), logits.size(), scoresShape, 2);
        if (joint) {
            auto &encoded = impl_->featuresBuffer;
            encoded.resize(crops.size() * 768);
            const int64_t featureShape[] = {1, shape[2], 768};
            result[1] = Ort::Value::CreateTensor<float>(memory, encoded.data(), encoded.size(), featureShape, 3);
        }
    }
    impl_->session.Run(impl_->runOptions, names, &tensor, 1, outputs, result.data(), joint ? 2 : 1);
    auto info = result.front().GetTensorTypeAndShapeInfo();
    const auto dims = info.GetShape();
    if (info.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT || dims.size() != 2 ||
        dims[0] <= 0 || dims[0] > 500 || dims[1] != static_cast<int64_t>(n))
        throw std::runtime_error("Invalid visual speech logits");
    // The encoder sees overlapping context. Only the central interval emits text.
    const double stride = double(dims[0]) / crops.size();
    const size_t begin = size_t(std::nearbyint(first * stride)) * n;
    const size_t end = size_t(std::nearbyint(stop * stride)) * n;
    const std::span<const float> scores(result.front().GetTensorData<float>() + begin, end - begin);
    if (!std::all_of(scores.begin(), scores.end(), [](float v) { return std::isfinite(v); }))
        throw std::runtime_error("Non-finite visual speech scores.");
    const auto ids = bestPath(scores, n);
    const auto greedy = render(ids, impl_->tokens);
    if (greedyResult)
        *greedyResult = greedy;
    if (ctcResult)
        *ctcResult = greedy.empty() ? greedy : render(beam(scores, int(n), 4), impl_->tokens);
    if (!joint)
        return greedy;
    const auto featureInfo = result[1].GetTensorTypeAndShapeInfo();
    if (featureInfo.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT ||
        featureInfo.GetShape() != std::vector<int64_t>{1, dims[0], 768})
        throw std::runtime_error("Incompatible visual encoder features.");
    // Blank CTC input must stay blank. Validate the feature dimensions
    // even on the silent installation probe, without guessing any words.
    if (greedy.empty())
        return {};
    std::span<float> encoded(result[1].GetTensorMutableData<float>() + (begin / n) * 768,
                            ((end - begin) / n) * 768);
    return render(impl_->decoder->predict(encoded, scores, width, ids.size()), impl_->tokens);
}

std::string VisualSpeech::transcribeCrops(std::span<const PatchRef> samples, double start, double end,
                                          bool final) {
    std::vector<double> times, core;
    for (const auto &s : samples) {
        times.push_back(s->t);
        if (start <= s->t && s->t < end)
            core.push_back(s->t);
    }
    sampleIndices(core);
    const auto ids = sampleIndices(times);
    std::vector<Mouth> crops;
    crops.reserve(ids.size());
    size_t first = 0, stop = 0;
    for (size_t i = 0; i < ids.size(); ++i) {
        const double t = times.front() + i / fps + 1e-8;
        first += (t < start);
        stop += (t < end);
        crops.push_back(samples[ids[i]]->pixels);
    }
    quality(std::span(crops).subspan(first, stop - first));
    return predict(crops, final ? impl_->width : std::min(3, impl_->width), first, stop);
}

std::string VisualSpeech::transcribe(std::span<const std::shared_ptr<const Frame>> frames) {
    std::vector<double> times;
    for (const auto &frame : frames) {
        if (!frame)
            throw std::invalid_argument("Missing video frame");
        times.push_back(frame->t);
    }
    const auto ids = sampleIndices(times);
    std::vector<Anchors> track(ids.size());
    std::vector<size_t> valid;
    std::vector<double> gaps;
    std::optional<Anchors> p;
    for (size_t i = 0; i < ids.size(); ++i) {
        const auto &frame = *frames[ids[i]];
        if (frame.w != frames[0]->w || frame.h != frames[0]->h)
            throw QualityError("Video format changed");
        if (!i || ids[i] != ids[i - 1])
            p = locate(frame);
        if (!p)
            continue;
        if (!valid.empty() && changed(*p, track[valid.back()]))
            throw QualityError("Face position changed abruptly");
        if (valid.empty() ? i > 6 : i - valid.back() > 7)
            throw QualityError(lost);
        valid.push_back(i);
        gaps.push_back(eyeGap(*p));
        track[i] = *p;
    }
    if (valid.size() < ids.size() * .8 || ids.size() - valid.back() > 7)
        throw QualityError(lost);
    if (quantile(std::move(gaps), .5) < 24)
        throw QualityError("Move closer to the camera");
    std::fill(track.begin(), track.begin() + valid.front(), track[valid.front()]);
    std::fill(track.begin() + valid.back() + 1, track.end(), track[valid.back()]);
    for (size_t j = 1; j < valid.size(); ++j) {
        size_t a = valid[j - 1], b = valid[j];
        for (size_t i = a + 1; i < b; ++i)
            for (size_t k = 0; k < 4; ++k)
                track[i][k] = track[a][k] + (track[b][k] - track[a][k]) * (double(i - a) / (b - a));
    }
    std::vector<Mouth> crops;
    for (size_t i = 0; i < ids.size(); ++i) {
        const auto half = std::min({size_t(6), i, ids.size() - 1 - i});
        Anchors mean{};
        for (size_t j = i - half; j <= i + half; ++j)
            for (size_t k = 0; k < 4; ++k)
                mean[k] += track[j][k] / double(2 * half + 1);
        const auto offset = center(track[i]) - center(mean);
        for (auto &xy : mean)
            xy += offset;
        crops.push_back(crop(*frames[ids[i]], mean, impl_->ref));
    }
    quality(crops);
    return predict(crops, impl_->width);
}

} // namespace sl::lips

namespace sl {
namespace {
using lips::Anchors;
using lips::Patch;
using lips::PatchRef;
using lips::QualityError;
using Clock = std::chrono::steady_clock;
using Clip = std::vector<PatchRef>;
constexpr size_t maxBytes = 32u << 20, maxFrames = 18;
constexpr double context = .48;
constexpr auto conflict = "Need one clear, frontal face";
constexpr auto profile = "Look toward the camera";
constexpr auto overflowReason = "Visual speech input queue full";

struct Input {
    std::shared_ptr<const Frame> frame;
    Clock::time_point deadline;
    std::optional<double> overflow;
    bool annotated = false;
    std::optional<bool> usable;
    std::optional<double> motion;
    std::string rejection;
    Json alignment;
    std::optional<Anchors> xy;
    double t() const { return frame->t; }
    // Mesh anchors already track the eyes and mouth at subpixel precision.
    // Retain the longer interpolation window for missed landmarks and the
    // noisier independent face detector.
    bool precise() const { return xy && alignment.is_array() && usable.value_or(false); }
};

struct Job {
    Clip samples;
    size_t first, count;
    double end;
    bool final;
};

double clipEnd(const Clip &data) {
    const auto &last = *data.back();
    if (last.duration > 0)
        return last.t + last.duration;
    std::vector<double> gaps;
    for (size_t i = data.size() - 1; i > 0 && i + 16 > data.size(); --i)
        if (data[i]->t > data[i - 1]->t)
            gaps.push_back(data[i]->t - data[i - 1]->t);
    return last.t + (gaps.empty() ? .04 : lips::quantile(std::move(gaps), .5));
}

size_t screen(std::span<const PatchRef> core) {
    size_t detected = 0, marked = 0, good = 0, motion = 0, moving = 0;
    for (const auto &patch : core) {
        detected += patch->detected;
        marked += patch->usable.has_value();
        if (patch->usable.value_or(false)) {
            ++good;
            if (patch->motion) {
                ++motion;
                moving += *patch->motion > .10;
            }
        }
    }
    if (detected < .8 * core.size())
        throw QualityError(lips::lost);
    if (marked >= std::max(5., .3 * core.size())) {
        if (good < .78 * marked)
            throw QualityError("Too few usable mouth views");
        if (motion >= 5 && moving < std::max(2., motion * .025))
            throw QualityError(lips::still);
    }
    return marked;
}
} // namespace

struct LipStream::Impl {
    lips::VisualSpeech reader;
    const bool tracked, fast;
    const double expectedEnd;
    Publish publish;
    Skipped skipped;
    Warn warn;
    mutable std::mutex lock;
    std::condition_variable changed;
    std::once_flag finished;
    std::atomic<int> drops{0}, droppedFrames{0};
    std::atomic<bool> failed{false}, abandoned{false};
    std::string state = "Gathering video";

    // Only capture, annotation bookkeeping and job handoff take the mutex.
    // No external callbacks, alignment or inference run while it is held.
    std::deque<Input> inputs;
    std::deque<Job> jobs;
    std::deque<double> late, times;
    std::optional<double> overflow;
    size_t bytes = 0;
    bool done = false, prepared = false;
    double inputEnd = 0;
    std::thread prepWorker, decodeWorker;

    // Alignment worker state. Only the next six source frames are retained.
    std::deque<std::pair<double, Anchors>> past;
    std::deque<Input> future;
    std::deque<double> turns;
    std::optional<Anchors> prior;
    std::optional<std::pair<double, std::string>> bad;
    double last = -1, lastEnd = 0;
    int w = 0, h = 0;
    Clip clip, left;
    size_t cut = 0;
    static constexpr double firstPreview = 1.8, previewStep = 2.6;
    double preview = firstPreview;

    Impl(const std::filesystem::path &models, bool tracking, bool unpaced, Publish p, Skipped s, Warn wfn,
         const std::string &weightsHash, double end)
        : reader(models, weightsHash), tracked(tracking), fast(unpaced), expectedEnd(end),
          publish(std::move(p)), skipped(std::move(s)), warn(std::move(wfn)) {
        decodeWorker = std::thread([this] { decodeLoop(); });
        try {
            prepWorker = std::thread([this] { prepareLoop(); });
        } catch (...) {
            {
                std::lock_guard guard(lock);
                prepared = true;
            }
            changed.notify_all();
            decodeWorker.join();
            throw;
        }
    }

    void finish() {
        std::call_once(finished, [&] {
            {
                std::lock_guard guard(lock);
                done = true;
            }
            changed.notify_all();
            prepWorker.join();
            decodeWorker.join();
        });
    }

    void abandon() {
        {
            std::lock_guard guard(lock);
            abandoned = done = true;
            inputs.clear();
            bytes = 0;
        }
        changed.notify_all();
    }

    void setStatus(const std::string &value) {
        std::lock_guard guard(lock);
        state = value;
    }

    void notice(const std::string &message, bool error = false) noexcept {
        if (error)
            failed = true;
        try {
            if (warn)
                warn(message);
        } catch (...) {
            failed = true;
        }
    }

    void skip(double start, double end, const std::string &reason) {
        try {
            if (skipped && end > start)
                skipped(start, end, reason);
        } catch (const std::exception &e) {
            notice(e.what(), true);
        }
        if (reason == overflowReason)
            notice("Visual speech processing fell behind. Some frames were skipped.");
    }

    void push(std::shared_ptr<const Frame> f) {
        if (!f || !std::isfinite(f->t) || f->t < 0)
            throw std::invalid_argument("Invalid visual speech frame");
        const auto size = f->rgb.size();
        std::unique_lock guard(lock);
        if (done)
            return;
        times.push_back(f->t);
        if (times.size() > 16)
            times.pop_front();
        inputEnd = f->duration > 0 ? f->t + f->duration : 0.;
        while (inputs.size() >= maxFrames || size > maxBytes - bytes) {
            if (!fast || size > maxBytes) {
                if (!overflow) {
                    overflow = f->t;
                    ++drops;
                }
                ++droppedFrames;
                return;
            }
            changed.wait(guard);
            if (done)
                return;
        }
        Input &item = inputs.emplace_back();
        item.frame = std::move(f);
        if (tracked && !fast)
            item.deadline = Clock::now() + std::chrono::milliseconds(240);
        item.overflow = std::exchange(overflow, std::nullopt);
        bytes += size;
        changed.notify_all();
    }

    void mark(double t, const Json &result) {
        if (!tracked)
            return;
        const bool available = result.is_object();
        const std::string issue = available ? result.value("quality", "") : "";
        const bool veto =
            available && (result.value("faces", 0) > 1 || result.value("poses", 0) > 1 ||
                          issue == "Face and pose disagree" || issue == "Multiple people detected");
        std::lock_guard guard(lock);
        // Repeated timestamps can occur at media discontinuities. Pair each
        // annotation with the next waiting frame, preserving capture order.
        auto it = std::find_if(inputs.begin(), inputs.end(),
                               [t](const Input &f) { return !f.annotated && f.t() == t; });
        if (it == inputs.end()) {
            if (veto) {
                late.push_back(t);
                if (late.size() > 4096)
                    late.pop_front();
            }
            return;
        }
        if (available) {
            if (veto)
                it->rejection = conflict;
            else if (issue == "Reacquiring face" || issue == "Hand near the mouth" || issue == profile)
                it->rejection = issue;
            it->usable = result.value("lip_ok", false);
            if (result.contains("scores")) {
                const auto &scores = result["scores"];
                if (scores.contains("mouth_motion") && scores["mouth_motion"].is_number())
                    it->motion = scores["mouth_motion"].get<double>();
            }
            if (*it->usable && result.contains("alignment"))
                it->alignment = result["alignment"];
        }
        it->annotated = true;
        changed.notify_all();
    }

    std::optional<Input> next() {
        std::unique_lock guard(lock);
        changed.wait(guard, [&] { return done || !inputs.empty(); });
        if (inputs.empty())
            return {};
        if (tracked) {
            // Offline tracking reports a result (including an explicit
            // missing result) for every frame. A wall-clock timeout here
            // made crop selection depend on unrelated background work.
            const auto ready = [&] { return done || inputs.front().annotated; };
            if (fast)
                changed.wait(guard, ready);
            else
                changed.wait_until(guard, inputs.front().deadline, ready);
        }
        auto item = std::move(inputs.front());
        inputs.pop_front();
        bytes -= item.frame->rgb.size();
        changed.notify_all();
        return item;
    }

    bool conflicted(const Clip &samples) {
        std::lock_guard guard(lock);
        return std::any_of(late.begin(), late.end(),
                           [&](double t) { return t >= samples.front()->t && t <= samples.back()->t; });
    }

    void submit(const size_t count, double end, bool final) {
        Job job{left, left.size(), count, end, final};
        job.samples.insert(job.samples.end(), clip.begin(), clip.begin() + count);
        for (size_t i = count; i < clip.size() && clip[i]->t < end + context; ++i)
            job.samples.push_back(clip[i]);
        std::unique_lock guard(lock);
        // A stop can arrive while the alignment worker drains its last
        // frames. At that point only the completed transcript is useful.
        if (!final && (done || !jobs.empty()))
            return;
        // An unstarted draft from this phrase would immediately be
        // superseded by its final result. Never discard a final job.
        if (final && !jobs.empty() && !jobs.back().final &&
            jobs.back().samples[jobs.back().first]->t == clip.front()->t)
            jobs.pop_back();
        changed.wait(guard, [&] { return jobs.size() < 2; });
        jobs.push_back(std::move(job));
        changed.notify_all();
    }

    void commit(std::optional<double> end = {}, size_t split = 0) {
        if (clip.empty())
            return;
        const double stop = end ? *end : clipEnd(clip);
        submit(split ? split : clip.size(), stop, true);
        left.clear();
        if (split) {
            for (size_t i = 0; i < split; ++i)
                if (clip[i]->t >= stop - context)
                    left.push_back(clip[i]);
            clip.erase(clip.begin(), clip.begin() + split);
        } else
            clip.clear();
        cut = 0;
        preview = firstPreview;
    }

    void closeGap(double t) {
        if (bad) {
            skip(bad->first, t, bad->second);
            bad.reset();
        }
    }

    void gap(double t, const std::string &reason) {
        commit(t);
        left.clear();
        if (!bad || bad->second != reason) {
            closeGap(t);
            bad = std::make_pair(t, reason);
            setStatus(reason);
        }
    }

    bool paused(double t) const {
        size_t measured = 0;
        double oldest = t;
        for (size_t i = 0; i < std::min(clip.size(), size_t(60)); ++i) {
            const auto &patch = *clip[clip.size() - 1 - i];
            if (t - patch.t > .35)
                break;
            if (!patch.motion)
                continue;
            if (!patch.usable.value_or(false) || *patch.motion >= .07)
                return false;
            oldest = patch.t;
            ++measured;
        }
        return measured >= 5 && t - oldest >= .16;
    }

    void store(const Input &item, lips::Mouth pixels) {
        const double t = item.t();
        closeGap(t);
        clip.push_back(std::make_shared<Patch>(Patch{t, item.frame->duration, item.xy.has_value(),
                                                     item.usable, item.motion, std::move(pixels)}));
        if (clip.size() >= 1000) {
            commit();
            return;
        }
        const double age = t - clip.front()->t;
        if (!cut && age >= 3.5 && (age >= 8 || paused(t)))
            cut = clip.size() - 1;
        if (cut && t - clip[cut]->t >= 1.) {
            // Without a mesh there are no mouth-motion annotations. Use
            // existing lookahead to find a pause before the eight-second cut.
            const size_t split = tracked ? cut : lips::quietBoundary(clip, cut);
            commit(clip[split]->t, split);
        } else if (!fast && !cut && age >= preview) {
            // Keep the first draft on short clips. The aligned patch is
            // behind playback by the lookahead plus any queued input. Count
            // that time before spending the last 650 ms on another revision.
            // Resume if the stream runs beyond its advertised duration.
            if (preview > firstPreview && expectedEnd > 0 && t <= expectedEnd) {
                std::lock_guard guard(lock);
                if (expectedEnd - std::max({lastEnd, inputEnd, times.back()}) <= .65)
                    return;
            }
            submit(clip.size(), clipEnd(clip), false);
            preview += previewStep;
        }
    }

    Anchors anchor() const {
        // Stabilize shape without smoothing the speaker's head translation.
        const auto &current = future.front();
        const double t = current.t();
        const double radius = current.precise() ? .081 : .241;
        Anchors mean{};
        size_t n = 0;
        auto sum = [&](const Anchors &xy) {
            for (size_t i = 0; i < 4; ++i)
                mean[i] += xy[i];
            ++n;
        };
        for (const auto &[time, xy] : past)
            if (t - time <= radius)
                sum(xy);
        const Input *after = nullptr;
        for (const Input &item : future) {
            if (item.xy && item.t() - t <= radius) {
                if (!after)
                    after = &item;
                sum(*item.xy);
            }
        }
        lips::Point position;
        if (current.xy)
            position = lips::center(*current.xy);
        else {
            if (past.empty() || !after || t - past.back().first > .241 ||
                after->t() - past.back().first > .281 || after->t() <= past.back().first)
                throw QualityError(lips::lost);
            const auto &[a, xy] = past.back();
            const auto before = lips::center(xy);
            position = before + (lips::center(*after->xy) - before) * ((t - a) / (after->t() - a));
        }
        for (auto &p : mean)
            p /= double(n);
        const auto delta = position - lips::center(mean);
        for (auto &p : mean)
            p += delta;
        return mean;
    }

    void alignOne() {
        auto &item = future.front();
        try {
            auto pixels = lips::crop(*item.frame, anchor(), reader.reference());
            if (item.xy) {
                past.emplace_back(item.t(), *item.xy);
                if (past.size() > 6)
                    past.pop_front();
            }
            store(item, std::move(pixels));
        } catch (const QualityError &e) {
            gap(item.t(), e.what());
            past.clear();
        } catch (const std::exception &e) {
            notice("Visual speech alignment failed. " + std::string(e.what()), true);
            gap(item.t(), "Visual speech alignment failed");
            past.clear();
        }
        future.pop_front();
    }

    void clearAnchors() {
        while (!future.empty())
            alignOne();
        past.clear();
        prior.reset();
    }

    void reject(double t, const std::string &reason) {
        clearAnchors();
        gap(t, reason);
    }

    void flush(std::optional<double> end = {}) {
        turns.clear();
        clearAnchors();
        commit(end);
        left.clear();
        if (bad) {
            if (end)
                closeGap(*end);
            else if (inputEnd > 0)
                closeGap(inputEnd);
            else {
                std::vector<double> gaps;
                for (size_t i = 1; i < times.size(); ++i)
                    if (times[i] > times[i - 1])
                        gaps.push_back(times[i] - times[i - 1]);
                closeGap(times.back() + (gaps.empty() ? .04 : lips::quantile(std::move(gaps), .5)));
            }
        }
    }

    void accept(Input item) {
        const double t = item.t();
        if (item.rejection == profile) {
            turns.push_back(t);
            if (turns.size() > 3)
                turns.pop_front();
        } else if (item.usable.has_value()) {
            turns.clear();
            if (!item.rejection.empty()) {
                reject(t, item.rejection);
                return;
            }
        }
        if (turns.size() == 3 && turns.back() - turns.front() <= .32 && t - turns.back() <= .12) {
            reject(t, profile);
            return;
        }
        item.xy = reader.locate(*item.frame, item.alignment);
        if (item.xy) {
            if (lips::eyeGap(*item.xy) < 24)
                throw QualityError("Move closer to the camera");
            if (prior && lips::changed(*item.xy, *prior))
                flush(t);
            prior = item.xy;
        } else if (!prior)
            throw QualityError(lips::lost);
        future.push_back(std::move(item));
        while (!future.empty()) {
            const bool mesh = future.front().precise();
            if (future.size() <= (mesh ? 2u : 6u) && t - future.front().t() <= (mesh ? .08 : .24))
                break;
            alignOne();
        }
    }

    void prepareLoop() {
        try {
            while (auto item = next()) {
                const double t = item->t();
                if (item->overflow) {
                    flush(*item->overflow);
                    skip(*item->overflow, t, overflowReason);
                } else if (last >= 0 && t - last > .32) {
                    const double end = std::min(t, lastEnd);
                    flush(end);
                    skip(end, t, "Video timing gap");
                } else if (w && (w != item->frame->w || h != item->frame->h))
                    flush(t);
                w = item->frame->w;
                h = item->frame->h;
                last = t;
                lastEnd = t + (item->frame->duration > 0 ? item->frame->duration : .04);
                try {
                    accept(std::move(*item));
                } catch (const QualityError &e) {
                    reject(t, e.what());
                } catch (const std::exception &e) {
                    notice("Visual speech preprocessing failed. " + std::string(e.what()), true);
                    reject(t, "Visual speech preprocessing failed");
                }
            }
            if (overflow) {
                flush(*overflow);
                skip(*overflow, inputEnd > 0 ? inputEnd : times.back() + .04, overflowReason);
            } else
                flush();
        } catch (const std::exception &e) {
            notice("Visual speech worker failed. " + std::string(e.what()), true);
        }
        {
            std::lock_guard guard(lock);
            done = true;
            prepared = true;
        }
        changed.notify_all();
    }

    void processJob(const Job &job) {
        const auto core = std::span(job.samples).subspan(job.first, job.count);
        const double start = core.front()->t;
        if (abandoned) {
            if (job.final)
                skip(start, job.end, "Stopped before decoding");
            return;
        }
        std::string reason, text;
        size_t marked = 0;
        try {
            if (conflicted(job.samples))
                throw QualityError(conflict);
            marked = screen(core);
            text = reader.transcribeCrops(job.samples, start, job.end, job.final);
            if (conflicted(job.samples))
                throw QualityError(conflict);
            reason = text.empty() ? "No visual speech decoded" : "Decoded";
        } catch (const QualityError &e) {
            reason = e.what();
            text.clear();
        } catch (const std::exception &e) {
            reason = "Visual speech decoding failed";
            notice(reason + ". " + e.what(), true);
            text.clear();
        }
        setStatus(reason);
        Json rows = Json::array();
        if (!text.empty()) {
            Json row = {{"start", start},   {"end", job.end},   {"text", text},
                        {"language", "en"}, {"source", "lips"}, {"provisional", !job.final}};
            if (tracked) {
                row["tracking_coverage"] = std::nearbyint(10000. * marked / job.count) / 10000.;
                if (marked < std::max(5., .3 * job.count))
                    row["limited_tracking"] = true;
            }
            rows.push_back(std::move(row));
        }
        if (publish && (!rows.empty() || job.final || reason == conflict))
            publish(std::move(rows), start);
        if (job.final && text.empty())
            skip(start, job.end, reason);
    }

    void decodeLoop() {
        for (;;) {
            std::unique_lock guard(lock);
            changed.wait(guard, [&] { return prepared || !jobs.empty(); });
            if (jobs.empty())
                return;
            Job job = std::move(jobs.front());
            jobs.pop_front();
            guard.unlock();
            changed.notify_all();
            try {
                processJob(job);
            } catch (const std::exception &e) {
                notice("Visual speech publication failed. " + std::string(e.what()), true);
            } catch (...) {
                notice("Visual speech publication failed", true);
            }
        }
    }
};

LipStream::LipStream(const std::filesystem::path &models, bool tracked, bool fast, Publish publish,
                     Skipped skipped, Warn warn, const std::string &weightsHash, double expectedEnd)
    : impl_(std::make_unique<Impl>(models, tracked, fast, std::move(publish), std::move(skipped),
                                   std::move(warn), weightsHash, expectedEnd)) {}
LipStream::~LipStream() { finish(); }
void LipStream::push(std::shared_ptr<const Frame> f) { impl_->push(std::move(f)); }
void LipStream::mark(double t, const Json &result) { impl_->mark(t, result); }
void LipStream::finish() { impl_->finish(); }
void LipStream::abandon() { impl_->abandon(); }
std::string LipStream::status() const {
    std::lock_guard guard(impl_->lock);
    return impl_->state;
}
int LipStream::dropped() const { return impl_->drops.load(); }
int LipStream::dropped_frames() const { return impl_->droppedFrames.load(); }
bool LipStream::failed() const { return impl_->failed.load(); }
} // namespace sl
