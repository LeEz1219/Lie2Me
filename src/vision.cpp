#include "vision.hpp"
#include "expression.hpp"
#include "mp_measurements.hpp"

#include <algorithm>
#include <array>
#include <bitset>
#include <chrono>
#include <cmath>
#include <deque>
#include <exception>
#include <limits>
#include <map>
#include <numbers>
#include <optional>
#include <semaphore>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <utility>

namespace sl {
namespace {
using namespace mp;
using Clock = std::chrono::steady_clock;
constexpr double MaxPoseAge = .085;

template<class Function, class... Args>
void checked(Function function, Args... args) {
    char* message = nullptr;
    int code = function(args..., &message);
    std::unique_ptr<char, decltype(&MpErrorFree)> release(message, MpErrorFree);
    if (code) {
        throw std::runtime_error(message ? std::string(message) :
                                 "MediaPipe status " + std::to_string(code));
    }
}

void validate(const Frame& f) {
    if (f.w <= 0 || f.h <= 0 || f.rgb.size() > std::numeric_limits<int>::max() ||
        f.rgb.size() != 3ULL * f.w * f.h) {
        throw std::invalid_argument("Expected a nonempty RGB24 frame");
    }
    if (!std::isfinite(f.t) || f.t < 0 || f.t >= 9e12) {
        throw std::invalid_argument("Invalid frame timestamp");
    }
}

using Image = std::unique_ptr<void, decltype(&MpImageFree)>;

Image makeImage(const Frame& f) {
    validate(f);
    void* ptr = nullptr;
    checked(MpImageCreateFromUint8Data, 1, f.w, f.h, f.rgb.data(),
            static_cast<int>(f.rgb.size()), &ptr);
    return Image(ptr, MpImageFree);
}

template<class Options, auto Create, auto Close>
struct Detector {
    void* handle = nullptr;
    explicit Detector(const std::filesystem::path& path) {
        if (!std::filesystem::is_regular_file(path)) {
            throw std::runtime_error("Missing vision model: " + path.string());
        }
        Options options{};
        const auto bytes = path.u8string();
        options.base.path = reinterpret_cast<const char*>(bytes.c_str());
        checked(Create, &options, &handle);
    }
    Detector(const Detector&) = delete;
    Detector& operator=(const Detector&) = delete;
    ~Detector() {
        if (!handle) return;
        char* message = nullptr;
        Close(handle, &message);
        if (message) MpErrorFree(message);
    }
};

// MediaPipe nested arrays must be freed even on a thrown quality check.
template<class Result, auto Release>
struct Owned {
    Result value{};
    bool filled = false;
    Owned() = default;
    Owned(const Owned&) = delete;
    Owned& operator=(const Owned&) = delete;
    ~Owned() { reset(); }
    void reset() {
        if (filled) Release(&value);
        value = {};
        filled = false;
    }
    template<class Function, class... Args>
    void detect(Function function, Args... args) {
        reset();
        checked(function, args..., &value);
        filled = true;
    }
};

// Exactly one outstanding pose inference. Semaphore handoff synchronizes
// all detector input, result and exception access. The shared RGB image
// lives until both detector calls complete, including on error paths.
class PoseWorker {
    Detector<PoseOptions, MpPoseLandmarkerCreate, MpPoseLandmarkerClose> detector;
    std::binary_semaphore ready{0}, finished{0};
    void* image = nullptr;
    std::int64_t timestamp = 0;
    std::exception_ptr failure;
    Owned<PoseResult, MpPoseLandmarkerCloseResult> result;
    std::jthread thread;

    void run() {
        for (;;) {
            ready.acquire();
            if (!image) return;
            failure = nullptr;
            try {
                result.detect(MpPoseLandmarkerDetectForVideo, detector.handle, image, nullptr, timestamp);
            } catch (...) {
                failure = std::current_exception();
            }
            finished.release();
        }
    }
public:
    explicit PoseWorker(const std::filesystem::path& file)
        : detector(file), thread([this] { run(); }) {}
    ~PoseWorker() {
        image = nullptr;
        ready.release();
        thread.join();
    }
    void submit(void* frame, std::int64_t ms) {
        image = frame;
        timestamp = ms;
        ready.release();
    }
    void wait() {
        finished.acquire();
        if (failure) std::rethrow_exception(failure);
    }
    const PoseResult& last() const { return result.value; }
};

struct Point {
    double x{}, y{};
    Point operator+(Point p) const { return {x + p.x, y + p.y}; }
    Point operator-(Point p) const { return {x - p.x, y - p.y}; }
    Point operator/(double d) const { return {x / d, y / d}; }
    bool inside(const Frame& f) const { return x >= 0 && x < f.w && y >= 0 && y < f.h; }
    Json pair() const { return Json::array({x, y}); }
};

double distance(Point a, Point b) { return std::hypot(a.x - b.x, a.y - b.y); }

template<class T>
void bounded(std::deque<T>& q, T item, std::size_t maxCount) {
    q.push_back(std::move(item));
    if (q.size() > maxCount) q.pop_front();
}
} // namespace

struct BlazeFace::Impl {
    Detector<DetectorOptions, MpFaceDetectorCreate, MpFaceDetectorClose> detector;
    explicit Impl(const std::filesystem::path& models)
        : detector(models / "vsr" / "blaze_face_short_range.tflite") {}
};

BlazeFace::BlazeFace(const std::filesystem::path& models) : impl_(std::make_unique<Impl>(models)) {}
BlazeFace::~BlazeFace() = default;

Json BlazeFace::locate(const Frame& frame) {
    auto image = makeImage(frame);
    Owned<mp::Detections, mp::MpFaceDetectorCloseResult> result;
    result.detect(mp::MpFaceDetectorDetectImage, impl_->detector.handle, image.get(), nullptr);
    if (result.value.count > 1) throw std::runtime_error("Multiple people detected");
    if (!result.value.count || !result.value.data) return nullptr;
    const auto& d = result.value.data[0];
    if (d.keypointCount < 4 || !d.keypoints) return nullptr;
    std::array<Point, 4> xy;
    for (int i = 0; i < 4; ++i) {
        xy[i] = {double(d.keypoints[i].x) * frame.w, double(d.keypoints[i].y) * frame.h};
        if (!xy[i].inside(frame)) return nullptr;
    }
    if (xy[1].x < xy[0].x) std::swap(xy[0], xy[1]);
    double eyes = distance(xy[0], xy[1]);
    Point mouth = xy[3];
    if (eyes < 16 || mouth.y <= (xy[0].y + xy[1].y) / 2 ||
        std::min({mouth.x, mouth.y, frame.w - mouth.x, frame.h - mouth.y}) < .45 * eyes)
        return nullptr;
    return Json::array({xy[0].pair(), xy[1].pair(), xy[2].pair(), xy[3].pair()});
}

struct Vision::Impl {
    Detector<mp::FaceOptions, mp::MpFaceLandmarkerCreate, mp::MpFaceLandmarkerClose> face;
    PoseWorker pose;
    std::filesystem::path poseModel;
    std::unique_ptr<PoseWorker> secondPose;
    mp::Measurements measurements;
    bool live, maySkip = false, shoulders = false;
    std::int64_t lastMs = -1;
    double previous = -1, poseTime = -1, cost = 0;
    int skips = 0, samples = 0;
    std::deque<double> intervals;

    Impl(const std::filesystem::path& models, bool realtime, bool overlay)
        : face(models / "face_landmarker.task"), pose(models / "pose_landmarker_lite.task"),
          poseModel(models / "pose_landmarker_lite.task"),
          measurements(overlay, models / "expression.onnx"), live(realtime) {}

    bool poseDue(double t) const {
        if (!live || !maySkip || samples < 4 || intervals.empty()) return true;
        // Estimate the capture budget from the lower quintile so skipped
        // frames cannot trick the controller into assuming a slower source.
        auto sorted = intervals;
        std::sort(sorted.begin(), sorted.end());
        double period = sorted[sorted.size() / 5];
        if (cost < .85 * period || skips >= (cost >= 1.3 * period ? 2 : 1)) return true;
        return t <= poseTime || t - poseTime > MaxPoseAge;
    }

    std::array<Json, 2> pair(const Frame& first, const Frame& second) {
        if (live)
            throw std::logic_error("Live tracking accepts one frame at a time.");
        if (first.t < previous || second.t < first.t)
            throw std::invalid_argument("Frames must be chronological");
        auto left = makeImage(first);
        auto right = makeImage(second);
        if (!secondPose)
            secondPose = std::make_unique<PoseWorker>(poseModel);
        const auto ms0 = std::max<std::int64_t>(lastMs + 1, std::llround(first.t * 1000));
        const auto ms1 = std::max<std::int64_t>(ms0 + 1, std::llround(second.t * 1000));
        previous = second.t;
        lastMs = ms1;

        // The two pose graphs see alternate frames. Both retain the second
        // person check. The single face graph sees every frame in order.
        Owned<mp::FaceResult, mp::MpFaceLandmarkerCloseResult> a, b;
        pose.submit(left.get(), ms0);
        secondPose->submit(right.get(), ms1);
        std::exception_ptr failure;
        try {
            a.detect(mp::MpFaceLandmarkerDetectForVideo, face.handle, left.get(), nullptr, ms0);
            b.detect(mp::MpFaceLandmarkerDetectForVideo, face.handle, right.get(), nullptr, ms1);
        } catch (...) {
            failure = std::current_exception();
        }
        // Join both borrowers before releasing either image, even on errors.
        for (auto* worker : {&pose, secondPose.get()}) {
            try {
                worker->wait();
            } catch (...) {
                if (!failure) failure = std::current_exception();
            }
        }
        if (failure) std::rethrow_exception(failure);
        return {measurements.process(first, a.value, pose.last(), 0),
                measurements.process(second, b.value, secondPose->last(), 0)};
    }

    Json process(const Frame& frame) {
        double t = frame.t;
        if (t < previous) throw std::invalid_argument("Frames must be chronological");
        auto start = Clock::now();
        auto image = makeImage(frame);
        if (previous >= 0 && t - previous > .005 && t - previous <= .25)
            bounded(intervals, t - previous, 24);
        else if (t - previous > .25)
            intervals.clear();
        previous = t;
        lastMs = std::max<std::int64_t>(lastMs + 1, std::llround(t * 1000));
        bool fresh = poseDue(t);
        maySkip = false;
        if (fresh) pose.submit(image.get(), lastMs);
        Owned<mp::FaceResult, mp::MpFaceLandmarkerCloseResult> faces;
        std::exception_ptr failure;
        try {
            faces.detect(mp::MpFaceLandmarkerDetectForVideo, face.handle, image.get(), nullptr, lastMs);
        } catch (...) {
            failure = std::current_exception();
        }
        if (fresh) {
            pose.wait();
            poseTime = t;
        }
        if (failure) std::rethrow_exception(failure);
        auto out = measurements.process(frame, faces.value, pose.last(), t - poseTime);
        if (fresh) {
            skips = 0;
            shoulders = out.at("pose").get<bool>();
            double elapsed = std::chrono::duration<double>(Clock::now() - start).count();
            cost = samples ? .8 * cost + .2 * elapsed : elapsed;
            ++samples;
        } else {
            ++skips;
        }
        maySkip = out.at("face").get<bool>() && out.at("poses") <= 1 &&
                  (shoulders || out.at("quality") == "ready") &&
                  !out.at("camera_motion").get<bool>() && !out.at("face_reset").get<bool>() &&
                  out.at("quality") != "Hand near the mouth";
        return out;
    }
};

Vision::Vision(const std::filesystem::path& models, bool live, bool overlay)
    : impl_(std::make_unique<Impl>(models, live, overlay)) {}
Vision::~Vision() = default;
fmae::Device Vision::useFmae(const std::filesystem::path& file, Processor processor) {
    return impl_->measurements.useFmae(file, impl_->live, processor);
}
void Vision::limitCpuCost() {
    if (!impl_->live) impl_->measurements.limitCpuCost();
}
Json Vision::process(const Frame& frame) { return impl_->process(frame); }
std::array<Json, 2> Vision::processPair(const Frame& a, const Frame& b) { return impl_->pair(a, b); }
} // namespace sl

namespace sl::mp {
namespace {
using Points = std::vector<Point>;
using Values = std::map<std::string, double, std::less<>>;
using History = std::deque<std::pair<double, double>>;
using Visible = std::bitset<33>;
using Features = std::array<double, 12>;

constexpr double degrees = 180. / std::numbers::pi;
double clipped(double x) { return std::clamp(x, 0., 1.); }
double rounded(double x, double scale = 1e5) { return std::nearbyint(x * scale) / scale; }
Point midpoint(Point a, Point b) { return (a + b) / 2.; }
double roll(Point a, Point b) {
    if (a.x > b.x) std::swap(a, b);
    return degrees * std::atan2(b.y - a.y, b.x - a.x);
}

Points pixels(const List<Landmarks>& lists, const Frame& frame, uint32_t minimum) {
    if (!lists.count || !lists.data) return {};
    const auto& list = lists.data[0];
    if (!list.data || list.count < minimum) return {};
    Points pts;
    pts.reserve(list.count);
    for (uint32_t i = 0; i < list.count; ++i) {
        const auto& lm = list.data[i];
        if (!std::isfinite(lm.x) || !std::isfinite(lm.y)) return {};
        pts.push_back({double(lm.x) * frame.w, double(lm.y) * frame.h});
    }
    return pts;
}

Json line(const Points& pts, const Frame& f, std::initializer_list<int> ids) {
    auto path = Json::array();
    for (int i : ids) {
        path.push_back(Json::array({rounded(clipped(pts[i].x / f.w)),
                                    rounded(clipped(pts[i].y / f.h))}));
    }
    return path;
}

std::optional<Point> headAngles(const FaceResult& faces) {
    if (!faces.matrices.count || !faces.matrices.data) return {};
    const auto& m = faces.matrices.data[0];
    if (!m.data || m.rows != 4 || m.cols != 4) return {};
    const float* p = m.data;
    if (p[10] <= 0 || !std::all_of(p, p + 16, [](float x){ return std::isfinite(x); })) return {};
    // The linear part must be a proper rotation with isotropic scale.
    auto dot = [p](int i, int j) {
        return double(p[i])*p[j] + double(p[i+1])*p[j+1] + double(p[i+2])*p[j+2];
    };
    double scale = (dot(0, 0) + dot(4, 4) + dot(8, 8)) / 3.;
    if (scale < 1e-8) return {};
    for (int i : {0, 4, 8}) for (int j : {0, 4, 8}) {
        if (std::abs(dot(i, j) / scale - double(i == j)) > .05) return {};
    }
    double det = p[0] * (p[5]*p[10] - p[6]*p[9]) - p[4] * (p[1]*p[10] - p[2]*p[9]) +
                 p[8] * (p[1]*p[6] - p[2]*p[5]);
    if (!(det > 0)) return {};
    double x = p[8], y = p[9], z = p[10];
    return Point{degrees * std::atan2(x, z), degrees * std::atan2(y, std::hypot(x, z))};
}

int green(const Frame& frame, int x, int y) {
    return frame.rgb[(std::size_t(y) * frame.w + x) * 3 + 1];
}

bool contrast(const Frame& frame, Point c, int radius, double minimum) {
    int cx = int(std::nearbyint(c.x)), cy = int(std::nearbyint(c.y));
    double sum = 0, squared = 0, n = 0;
    for (int y = std::max(0, cy-radius); y < std::min(frame.h, cy+radius); ++y) {
        for (int x = std::max(0, cx-radius); x < std::min(frame.w, cx+radius); x += 2) {
            int v = green(frame, x, y);
            sum += v;
            squared += v * v;
            ++n;
        }
    }
    return n > 0 && squared * n - sum * sum >= minimum * minimum * n * n;
}

// Cheap perimeter sampling runs on every frame. Search for an actual
// displacement only after widespread change, never on a static scene.
struct Border {
    double t;
    int w, h;
    std::array<std::vector<std::uint8_t>, 4> sides;
    explicit Border(const Frame& f) : t(f.t), w(f.w), h(f.h) {
        int dx = std::max(1, w / 96), dy = std::max(1, h / 80);
        int nx = (w - 1) / dx + 1, ny = (h - 1) / dy + 1;
        for (int i = 0; i < std::min(8, ny); ++i) for (int x = 0; x < w; x += dx) {
            sides[0].push_back(green(f, x, i * dy));
            sides[1].push_back(green(f, x, (ny - 1 - i) * dy));
        }
        for (int i = 0; i < std::min(8, nx); ++i) for (int y = 0; y < h; y += dy) {
            sides[2].push_back(green(f, i * dx, y));
            sides[3].push_back(green(f, (nx - 1 - i) * dx, y));
        }
    }

    bool changed(const Border& other) const {
        if (other.w != w || other.h != h) return true;
        int count = 0;
        for (int i = 0; i < 4; ++i) {
            const auto& a = sides[i];
            const auto& b = other.sides[i];
            std::size_t diff = 0;
            for (std::size_t j = 0; j < a.size(); ++j) diff += std::abs(a[j] - b[j]) > 16;
            count += diff * 10 > a.size() * 3;
        }
        return count >= 3;
    }
};

using Patch = std::array<std::uint8_t, 1600>;
using Corners = std::array<Patch, 4>;
void copyCorners(const Frame& f, Corners& corners) {
    for (int k = 0; k < 4; ++k) {
        int x0 = (k & 1) ? f.w - 40 : 0, y0 = (k & 2) ? f.h - 40 : 0;
        for (int y = 0; y < 40; ++y) for (int x = 0; x < 40; ++x) {
            corners[k][40*y+x] = green(f, x0+x, y0+y);
        }
    }
}

std::optional<Point> translation(const Corners& before, const Corners& after) {
    int agreement = -1;
    for (int k = 0; k < 4; ++k) {
        const auto& a = before[k];
        const auto& b = after[k];
        constexpr int center = 12 * 40 + 12;
        int gx = 0, gy = 0;
        for (int y = 0; y < 16; ++y) for (int x = 0; x < 16; ++x) {
            int i = center + y * 40 + x;
            if (x) gx += std::abs(a[i] - a[i-1]);
            if (y) gy += std::abs(a[i] - a[i-40]);
        }
        if (std::min(gx, gy) < 6 * 15 * 16) return {};
        auto error = [&](int offset, int step) {
            int e = 0;
            for (int y = 0; y < 16; y += step) for (int x = 0; x < 16; x += step) {
                int i = y * 40 + x;
                e += std::abs(a[center + i] - b[offset + i]);
            }
            return e;
        };
        int best = 10000, second = 10000, where = -1;
        for (int y = 0; y <= 24; ++y) for (int x = 0; x <= 24; ++x) {
            int i = y * 40 + x;
            int e = error(i, 3);
            if (e < best) {
                second = best;
                best = e;
                where = i;
            } else second = std::min(second, e);
        }
        if (where == center || (k && where != agreement) ||
            second < 2*best + 5*36 || error(where, 1) >= 10*256) return {};
        agreement = where;
    }
    return Point{double(agreement % 40 - 12), double(agreement / 40 - 12)};
}

struct HoldRule {
    const char* key;
    double high, low, dwell;
    const char* kind;
    const char* label;
    bool body = false;
};
constexpr HoldRule holdRules[] = {
    {"smile", .58, .30, .46, "expression", "Lip corners lifted"},
    {"frown", .55, .30, .46, "expression", "Lip corners lowered"},
    {"brow_raise", .56, .28, .46, "expression", "Brows raised"},
    {"brow_lower", .56, .28, .46, "expression", "Brows lowered"},
    {"eye_closure", .68, .32, .50, "expression", "Eyes held closed"},
    {"head_turn", .65, .32, .28, "posture", "Head turned"},
    {"hands_raised", .62, .27, .23, "posture", "Wrist above shoulder", true},
    {"shoulder_tilt", .56, .27, .40, "posture", "Shoulders tilted", true},
    {"hand_motion", .57, .22, .14, "movement", "Hand movement", true},
    {"torso_motion", .55, .17, .20, "movement", "Upper body shifted", true},
};
struct PulseRule {
    const char* key;
    double floor, dwell;
    const char* label;
};
constexpr PulseRule pulseRules[] = {
    {"eye_closure", .42, .5, "Blink-like closure"},
    {"brow_raise", .14, .46, "Quick brow raise"},
    {"brow_lower", .14, .46, "Quick brow lowering"},
    {"cheek_raise", .15, .42, "Quick cheek lift"},
    {"smile", .18, .46, "Quick lip-corner lift"},
    {"frown", .18, .46, "Quick lip-corner dip"},
};

Json event(double t, const char* kind, const char* label, double value) {
    return {{"t", rounded(t, 1e4)}, {"kind", kind}, {"label", label},
            {"value", rounded(clipped(value), 1e4)}};
}

double quantile(std::vector<double>& values, double p) {
    std::sort(values.begin(), values.end());
    double pos = p * (values.size() - 1);
    auto lo = static_cast<std::size_t>(pos);
    auto hi = std::min(lo + 1, values.size() - 1);
    return std::lerp(values[lo], values[hi], pos - lo);
}

struct Pulse {
    History history;
    bool active = false;
    int count = 0;
    double cooldown = -1, start = 0, peak = 0, peakTime = 0, base = 0, threshold = 0;
    void step(const PulseRule& rule, double t, double v, Json& events) {
        if (active) {
            if (v > peak) {
                peak = v;
                peakTime = t;
            }
            if (v <= base + .35 * threshold) {
                active = false;
                history.clear();
                cooldown = t + .15;
                if (t - start >= .045 && count >= 2) {
                    const char* kind = std::string_view(rule.key) == "eye_closure" ? "blink" : "rapid";
                    events.push_back(event(peakTime, kind, rule.label, peak - base));
                }
            } else if (t - start >= rule.dwell) {
                active = false;
                history.clear();
            } else if (v >= base + .7 * threshold) ++count;
            return;
        }
        while (!history.empty() && t - history.front().first > .55) history.pop_front();
        if (history.size() >= 3 && t - history.front().first >= .12 && t >= cooldown) {
            std::vector<double> values;
            values.reserve(history.size());
            for (auto entry : history) values.push_back(entry.second);
            base = quantile(values, .5);
            for (double& n : values) n = std::abs(n - base);
            threshold = std::max(rule.floor, 6 * quantile(values, .5));
            if (v - base >= threshold) {
                active = true;
                start = peakTime = t;
                peak = v;
                count = 1;
                return;
            }
        }
        bounded(history, std::pair{t, v}, 64);
    }
};

Values coefficients(const FaceResult& faces) {
    Values values;
    if (faces.shapes.count && faces.shapes.data) {
        auto categories = faces.shapes.data[0];
        for (uint32_t i = 0; categories.data && i < categories.count; ++i) {
            const auto& c = categories.data[i];
            if (c.name && *c.name && std::isfinite(c.score)) values[c.name] = clipped(c.score);
        }
    }
    return values;
}
bool has(const Values& v, std::initializer_list<const char*> keys) {
    return std::all_of(keys.begin(), keys.end(), [&](const char* k) { return v.contains(k); });
}
Values shapeScores(const Values& b) {
    Values out;
    auto paired = [&](const char* key, const std::string& stem) {
        auto l = b.find(stem + "Left"), r = b.find(stem + "Right");
        if (l != b.end() && r != b.end()) out[key] = .5 * (l->second + r->second);
    };
    paired("smile", "mouthSmile");
    paired("frown", "mouthFrown");
    paired("eye_closure", "eyeBlink");
    paired("cheek_raise", "cheekSquint");
    paired("brow_lower", "browDown");
    paired("lips_pressed", "mouthPress");
    if (has(b, {"browInnerUp", "browOuterUpLeft", "browOuterUpRight"})) {
        out["brow_raise"] = (b.at("browInnerUp") + b.at("browOuterUpLeft") + b.at("browOuterUpRight")) / 3;
    }
    if (b.contains("jawOpen")) out["jaw_open"] = b.at("jawOpen");
    if (b.contains("mouthPucker")) out["pucker"] = b.at("mouthPucker");
    return out;
}
bool eyeScore(const std::string& key) {
    return key == "brow_raise" || key == "brow_lower" || key == "eye_closure";
}
// Lip reading needs a frontal mouth. Expression and movement scores compare a
// person with themselves and stay as steady up to 40 degrees. Past that, the
// two eyes no longer agree.
constexpr double lipYaw = 30, cueYaw = 40, maxPitch = 25, maxRoll = 28;
constexpr auto profile = "Look toward the camera";
struct Ref { Point mid; double span, roll, lateral; };
struct Held { double start; bool fired; };
using Wrists = std::array<std::optional<Point>, 2>;
struct PoseSample { double t; Point center; double span; Wrists wrists; };
} // namespace

struct Measurements::Impl {
    bool draw = true;
    double lastTime = -1;
    std::deque<Border> borders;
    std::optional<Corners> previousCorners;
    Point pan;
    std::deque<PoseSample> bodyHistory;
    std::array<std::optional<Held>, std::size(holdRules)> held;
    std::array<Pulse, std::size(pulseRules)> pulses;
    std::optional<Ref> faceRef;
    std::deque<std::pair<double, Features>> lipHistory;
    History restHistory;
    double rest = .08;
    std::optional<double> expression, tension;
    std::unique_ptr<ExpressionModel> classifier;
    bool classified = false; // The classifier saw the current frame.

    void clearFace() {
        faceRef.reset();
        lipHistory.clear();
        restHistory.clear();
        rest = .08;
        expression.reset();
        tension.reset();
        if (classifier) classifier->reset();
        pulses = {};
        for (std::size_t i = 0; i < held.size(); ++i) if (!holdRules[i].body) held[i].reset();
    }
    void clear() {
        held = {};
        bodyHistory.clear();
        previousCorners.reset();
        pan = {};
        clearFace();
    }
    void holdEvents(double t, const Values& scores, bool fresh, Json& events) {
        for (std::size_t i = 0; i < held.size(); ++i) {
            const auto& rule = holdRules[i];
            if (rule.body && !fresh) continue;
            auto it = scores.find(rule.key);
            auto& state = held[i];
            if (it == scores.end() || it->second <= rule.low ||
                (it->second < rule.high && (!state || !state->fired))) {
                state.reset();
                continue;
            }
            if (!state) state = Held{t, false};
            if (!state->fired && t - state->start >= rule.dwell) {
                events.push_back(event(t, rule.kind, rule.label, it->second));
                state->fired = true;
            }
        }
    }

    void camera(const Frame& frame, Json& out) {
        Border current(frame);
        while (!borders.empty() && frame.t - borders.front().t > .18) borders.pop_front();
        bool moving = !borders.empty() && (current.changed(borders.back()) ||
                          (borders.size() > 1 && current.changed(borders.front())));
        std::optional<Point> shift;
        if (std::min(frame.w, frame.h) >= 128) {
            Corners next;
            copyCorners(frame, next);
            if (moving && previousCorners && borders.back().w == frame.w && borders.back().h == frame.h)
                shift = translation(*previousCorners, next);
            previousCorners = next;
        } else previousCorners.reset();
        bounded(borders, std::move(current), 48);
        out["camera_motion"] = moving;
        out["camera_compensated"] = shift.has_value();
        if (!moving) return;
        pulses = {};
        lipHistory.clear();
        if (shift) {
            pan = pan + *shift;
            for (std::size_t i = 0; i < held.size(); ++i) if (!holdRules[i].body) held[i].reset();
        } else {
            held = {};
            bodyHistory.clear();
            pan = {};
        }
    }

    void body(const Frame& frame, const Points& p, const Visible& visible, Json& out, Values& scores) {
        double t = frame.t;
        out["pose"] = true;
        out["wrist_visible"] = visible[15] || visible[16];
        out["torso_visible"] = visible[23] && visible[24];
        auto path = [&](const char* name, std::initializer_list<int> indices) {
            if (!draw) return;
            for (int i : indices) if (!visible[i]) return;
            out["overlay"][name] = line(p, frame, indices);
        };
        path("shoulders", {11, 12});
        path("left_arm", {11, 13, 15});
        path("right_arm", {12, 14, 16});
        path("torso", {11, 12, 24, 23, 11});

        double angle = roll(p[11], p[12]);
        out["angles"]["shoulder_roll"] = rounded(angle, 1e2);
        scores["shoulder_tilt"] = std::abs(angle) / 30;
        Point center = midpoint(p[11], p[12]);
        double span = distance(p[11], p[12]);
        Point axis = (p[11].x < p[12].x ? p[12] - p[11] : p[11] - p[12]) / span;
        Wrists wrists;
        for (int i : {15, 16}) {
            if (!visible[i]) continue;
            Point d = (p[i] - center) / span;
            Point hand{axis.x*d.x + axis.y*d.y, -axis.y*d.x + axis.x*d.y};
            wrists[i-15] = hand;
            scores["hands_raised"] = std::max(scores["hands_raised"], .5 - hand.y);
        }
        if (out.at("camera_motion").get<bool>() && !out.at("camera_compensated").get<bool>()) return;
        center = center - pan;
        while (!bodyHistory.empty() && t - bodyHistory.front().t > .22) bodyHistory.pop_front();
        if (!bodyHistory.empty() && t - bodyHistory.front().t >= .075) {
            const PoseSample& first = bodyHistory.front();
            double dt = t - first.t, shift = distance(center, first.center) / span;
            double scale = std::abs(1 - first.span / span);
            if (shift < .45 && scale < .35) {
                scores["torso_motion"] = (std::hypot(shift, .55 * scale) - .014) / (.85 * dt);
                for (int i : {0, 1}) {
                    if (!wrists[i] || !std::all_of(bodyHistory.begin(), bodyHistory.end(),
                                [&](const auto& row){ return row.wrists[i].has_value(); })) continue;
                    double movement = distance(*wrists[i], *first.wrists[i]);
                    scores["hand_motion"] = std::max(scores["hand_motion"], (movement - .026) / (2.7 * dt));
                }
            } else bodyHistory.clear();
        }
        bounded(bodyHistory, PoseSample{t, center, span, wrists}, 32);
    }

    void happy(double t, double dt, Values& scores) {
        if (!has(scores, {"smile", "cheek_raise", "frown"})) return;
        double value = .8*scores.at("smile") + .2*scores.at("cheek_raise") - .5*scores.at("frown");
        if (!restHistory.empty() && t - restHistory.back().first > .5) {
            restHistory.clear();
            rest = .08;
        }
        if (restHistory.empty() || std::floor(t*10) != std::floor(restHistory.back().first*10)) {
            bounded(restHistory, std::pair{t, value}, 361);
            while (t - restHistory.front().first > 36.) restHistory.pop_front();
            if (restHistory.size() >= 30 && t - restHistory.front().first >= 3.) {
                std::vector<double> history;
                for (auto entry : restHistory) history.push_back(entry.second);
                rest = std::clamp(quantile(history, .1), .08, .25);
            }
        }
        double level = clipped((value - rest) / .55);
        if (expression && dt > 0 && dt <= .25)
            level = std::lerp(*expression, level, 1. - std::exp(-dt / .25));
        expression = level;
        scores["happy"] = level;
    }

    void expressions(const Frame& frame, double dt, const std::array<Point, 2>& eyes,
                     const Points& f, Values& scores) {
        happy(frame.t, dt, scores); // Preserve the original smile-based metric for older readers.
        if (has(scores, {"brow_lower", "lips_pressed"})) {
            // Both movements must be present. Keep this separate from the
            // seven model outputs and the participant's own stress labels.
            double joint = std::sqrt(scores.at("brow_lower") * scores.at("lips_pressed"));
            if (tension && dt > 0 && dt <= .25)
                joint = std::lerp(*tension, joint, 1. - std::exp(-dt / .25));
            tension = joint;
            scores["facial_tension"] = joint;
        }
        if (!classifier) return;
        classified = true;
        auto xy = [](Point p) { return ExpressionModel::Point{p.x, p.y}; };
        ExpressionModel::Anchors points{xy(eyes[0]), xy(eyes[1]), xy(f[1]), xy(f[61]), xy(f[291])};
        if (points[3].x > points[4].x) std::swap(points[3], points[4]);
        if (auto match = classifier->process(frame, points))
            for (size_t i = 0; i < match->size(); ++i)
                scores[ExpressionModel::keys[i]] = (*match)[i];
    }

    const char* mouth(const Frame& frame, const Points& f, const std::array<Point, 2>& eyes,
                      const Points& hands, double span, const Values& raw, const Values& shapes,
                      Json& out, Values& scores) {
        for (int i : {0, 17, 13, 14, 61, 291}) if (!f[i].inside(frame)) return "Keep lips in frame";
        Point center = midpoint(f[13], f[14]);
        double width = distance(f[61], f[291]);
        if (span < 40 || distance(eyes[0], eyes[1]) < 24 || width < 24)
            return "Move closer for lip detail";
        for (Point hand : hands) if (distance(center, hand) < .55 * width) return "Hand near the mouth";
        if (!contrast(frame, center, int(std::nearbyint(.48 * width)), 5.))
            return "Insufficient lip contrast";
        if (!has(raw, {"mouthFunnel", "mouthStretchLeft", "mouthStretchRight"}) ||
            !has(shapes, {"jaw_open", "pucker", "lips_pressed", "smile"}))
            return "Missing mouth coefficients";
        bool eyeOk = out.at("eye_ok").get<bool>();
        for (const auto& [k, v] : shapes)
            if (!eyeScore(k) && (k != "cheek_raise" || eyeOk)) scores[k] = v;
        auto d = [&](int a, int b){ return distance(f[a], f[b]) / span; };
        Features features = {4*d(13,14), d(61,291), 2.2*d(0,17), d(78,308), 4*d(82,87), 4*d(312,317),
                             shapes.at("jaw_open"), raw.at("mouthFunnel"), shapes.at("pucker"),
                             shapes.at("lips_pressed"), .5*(raw.at("mouthStretchLeft") +
                             raw.at("mouthStretchRight")), shapes.at("smile")};
        for (double& n : features) n = clipped(n);
        out["lip_ok"] = true;
        out["mouth_ok"] = true;
        out["lip_features"] = features;
        out["alignment"] = Json::array({eyes[0].pair(), eyes[1].pair(), f[1].pair(),
                                         midpoint(midpoint(f[0], f[17]), center).pair()});
        double t = frame.t;
        while (!lipHistory.empty() && t - lipHistory.front().first > .155) lipHistory.pop_front();
        if (!lipHistory.empty() && t - lipHistory.front().first >= .060 &&
            !out.at("camera_motion").get<bool>()) {
            const auto& [time, prev] = lipHistory.front();
            auto diff = [&](int i){ return std::abs(features[i] - prev[i]); };
            double delta = .43*diff(0) + .15*diff(1) + .18*diff(6) + .12*diff(7) + .12*diff(8);
            scores["mouth_motion"] = (delta - .014) / (1.45 * (t - time));
        }
        bounded(lipHistory, std::pair{t, features}, 32);
        return nullptr;
    }

    void face(const Frame& frame, double dt, const Points& f, const FaceResult& faces,
              const Points& p, const Visible& visible, Json& out, Values& scores) {
        double t = frame.t;
        if (draw) {
            auto& overlay = out["overlay"];
            overlay["face"] = line(f, frame, {10,338,297,332,284,251,389,356,454,323,361,288,
                397,365,379,378,400,377,152,148,176,149,150,136,172,58,132,93,234,127,162,21,54,103,67,109,10});
            overlay["lips"] = line(f, frame, {61,185,40,39,37,0,267,269,270,409,291,375,321,405,314,17,84,181,91,146,61});
            overlay["left_eye"] = line(f, frame, {263,387,386,385,362,380,374,373,263});
            overlay["right_eye"] = line(f, frame, {33,160,159,158,133,153,145,144,33});
        }
        Point a = f[33], b = f[263];
        double span = distance(a, b);
        bool inFrame = true;
        for (int i : {33, 263, 133, 362, 1}) inFrame &= f[i].inside(frame);
        if (span < 36 || !inFrame) {
            out["quality"] = span < 36 ? "Move closer to the camera" : "Keep eyes in frame";
            clearFace();
            out["face_reset"] = true;
            return;
        }
        Point mid = midpoint(a, b), nose = f[1] - mid, axis = b - a;
        double angle = roll(a, b);
        double lateral = (nose.x * axis.x + nose.y * axis.y) / (span * span);
        auto ref = faceRef;
        if (ref && (distance(mid, ref->mid) > .36 * span || std::abs(1 - ref->span / span) > .28)) {
            clearFace();
            out["quality"] = "Reacquiring face";
            out["face_reset"] = true;
            return;
        }
        faceRef = Ref{mid, span, angle, lateral};
        out["angles"]["head_roll"] = rounded(angle, 100);
        // Without a head matrix only the coarse nose offset is left.
        bool turned = std::abs(lateral) > .24, angled = false;
        if (auto head = headAngles(faces)) {
            out["angles"]["head_yaw"] = rounded(head->x, 100);
            out["angles"]["head_pitch"] = rounded(head->y, 100);
            scores["head_turn"] = std::abs(head->x) / 40;
            turned = std::abs(head->x) > cueYaw || std::abs(head->y) > maxPitch;
            angled = std::abs(head->x) > lipYaw;
        } else scores["head_turn"] = std::abs(lateral) / .32;
        if (std::abs(angle) > maxRoll || turned) {
            out["quality"] = profile;
            return;
        }

        auto raw = coefficients(faces);
        auto shapes = shapeScores(raw);
        std::array<Point, 2> eyes{midpoint(f[33], f[133]), midpoint(f[263], f[362])};
        if (eyes[1].x < eyes[0].x) std::swap(eyes[0], eyes[1]);
        Points hands;
        for (int i = 15; i <= 22; ++i) if (visible[i]) hands.push_back(p[i]);
        bool eyeOk = shapes.contains("brow_lower") || shapes.contains("brow_raise") || shapes.contains("eye_closure");
        for (const auto& eye : eyes) {
            if (!contrast(frame, eye, std::max(9, int(std::nearbyint(.15 * span))), 4.)) eyeOk = false;
            for (Point hand : hands) if (distance(eye, hand) < .24 * span) eyeOk = false;
        }
        out["eye_ok"] = eyeOk;
        if (eyeOk) for (const auto& [k, v] : shapes) if (eyeScore(k)) scores[k] = v;
        const char* issue = mouth(frame, f, eyes, hands, span, raw, shapes, out, scores);
        out["quality"] = angled ? profile : issue ? issue : (eyeOk ? "ready" : "Check eye visibility");
        if (angled) {
            out["lip_ok"] = false;
            out["lip_features"] = Json::array();
            out.erase("alignment");
            scores.erase("mouth_motion");
        }
        if (!issue && eyeOk) {
            const bool large = classifier && classifier->usingFmae();
            expressions(frame, dt, eyes, f, scores);
            if (large && !classifier->usingFmae()) out["expression_error"] = true;
            if (large && !scores.contains("expression_joy") && classifier->waiting()) out["expression_late"] = true;
        }

        bool stable = ref && dt > 0 && dt <= .13 && span >= 68 &&
                      distance(mid, ref->mid) <= .075 * span && std::abs(1 - ref->span / span) <= .05 &&
                      std::abs(angle - ref->roll) <= 4 && std::abs(lateral - ref->lateral) <= .035;
        if (stable && !out.at("camera_motion").get<bool>() && (eyeOk || !issue)) {
            out["rapid_ok"] = true;
            for (std::size_t i = 0; i < pulses.size(); ++i) {
                const auto& rule = pulseRules[i];
                if (auto it = scores.find(rule.key); it != scores.end())
                    pulses[i].step(rule, t, it->second, out["events"]);
                else pulses[i] = {};
            }
        }
    }

    Json process(const Frame& frame, const FaceResult& faces, const PoseResult& poses, double age) {
        validate(frame);
        double t = frame.t;
        if (t < lastTime || !std::isfinite(age) || age < 0) throw std::invalid_argument("Invalid timing");
        classified = false;
        double dt = lastTime < 0 ? 0 : t - lastTime;
        bool gap = lastTime >= 0 && (dt <= 0 || dt > .25);
        if (gap) {
            clear();
            borders.clear();
        }
        lastTime = t;
        bool fresh = age == 0;
        Json out = {
            {"face",false}, {"faces",faces.faces.count}, {"pose",false}, {"poses",poses.poses.count},
            {"quality","No face in view"}, {"lip_ok",false}, {"mouth_ok",false}, {"eye_ok",false},
            {"rapid_ok",false}, {"face_reset",gap}, {"pose_fresh",fresh}, {"pose_age_s",rounded(age)},
            {"wrist_visible",false}, {"torso_visible",false}, {"lip_features",Json::array()},
            {"scores",Json::object()}, {"angles",Json::object()}, {"events",Json::array()},
            {"overlay",Json::object()}
        };
        camera(frame, out);
        if (faces.faces.count > 1 || poses.poses.count > 1) {
            clear();
            out["quality"] = "Multiple people detected";
            out["face_reset"] = true;
            return out;
        }
        auto f = pixels(faces.faces, frame, 455);
        auto p = age <= MaxPoseAge ? pixels(poses.poses, frame, 33) : Points{};
        Visible visible;
        if (!p.empty()) {
            for (int i = 0; i < 33; ++i) {
                const auto& lm = poses.poses.data[0].data[i];
                visible[i] = p[i].inside(frame) && (!lm.hasVisibility || lm.visibility >= .6f) &&
                             (!lm.hasPresence || lm.presence >= .6f);
            }
        }
        Values scores;
        if (fresh) {
            if (!f.empty() && visible[0] && distance(f[1], p[0]) > .8 * std::max(1., distance(f[33], f[263]))) {
                clear();
                out["quality"] = "Face and pose disagree";
                out["face_reset"] = true;
                return out;
            }
            if (visible[11] && visible[12] && distance(p[11], p[12]) >= 28)
                body(frame, p, visible, out, scores);
            else bodyHistory.clear();
        }
        if (!f.empty()) {
            out["face"] = true;
            face(frame, dt, f, faces, p, visible, out, scores);
        } else if (faceRef) {
            clearFace();
            out["face_reset"] = true;
        }
        if (!out.at("lip_ok").get<bool>()) lipHistory.clear();
        if (!scores.contains("happy")) expression.reset();
        if (!scores.contains("facial_tension")) tension.reset();
        if (classifier && !classified) classifier->reset();
        if (!out.at("rapid_ok").get<bool>()) pulses = {};
        holdEvents(t, scores, fresh, out["events"]);
        for (const auto& [k, v] : scores) out["scores"][k] = rounded(clipped(v));
        return out;
    }
};

Measurements::Measurements(bool overlay, const std::filesystem::path& expressionModel)
    : impl_(std::make_unique<Impl>()) {
    impl_->draw = overlay;
    if (!expressionModel.empty())
        impl_->classifier = std::make_unique<ExpressionModel>(expressionModel);
}
Measurements::~Measurements() = default;
fmae::Device Measurements::useFmae(const std::filesystem::path& file, bool realtime, Processor processor) {
    if (!impl_->classifier) throw std::runtime_error("Face tracking is unavailable.");
    return impl_->classifier->useFmae(file, realtime, processor);
}
void Measurements::limitCpuCost() {
    if (impl_->classifier) impl_->classifier->limitCpuCost();
}
Json Measurements::process(const Frame& frame, const FaceResult& faces, const PoseResult& poses,
                           double poseAge) {
    return impl_->process(frame, faces, poses, poseAge);
}
} // namespace sl::mp
