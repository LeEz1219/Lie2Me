#include "vision.hpp"
#include "expression.hpp"
#include "mp_measurements.hpp"
#include <array>
#include <cmath>
#include <iostream>
#include <random>
#include <stdexcept>

using namespace sl;
using namespace sl::mp;

namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

constexpr int W = 640, H = 360;
Landmark point(double x, double y, float visibility = 1.f) {
    return {float(x/W), float(y/H), 0.f, true, visibility, true, 1.f, nullptr};
}

struct Fixture {
    Frame frame{W, H, std::vector<std::uint8_t>(W*H*3), 0, .04};
    std::array<Landmark, 478> f{};
    std::array<Landmark, 33> p{};
    Landmarks fp{f.data(), 478}, pp{p.data(), 33};
    std::vector<Category> values;
    Categories categories{};
    FaceResult face{{&fp, 1}, {&categories, 1}, {}};
    PoseResult body{{}, {&pp, 1}, {}};
    Measurements measurements;

    Fixture() {
        for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x)
            frame.rgb[3*(y*W+x)+1] = x % 256;
        for (auto name : {"mouthSmileLeft", "mouthSmileRight", "mouthFrownLeft", "mouthFrownRight",
                          "mouthPressLeft", "mouthPressRight", "mouthStretchLeft", "mouthStretchRight",
                          "eyeBlinkLeft", "eyeBlinkRight", "cheekSquintLeft", "cheekSquintRight",
                          "browDownLeft", "browDownRight", "browInnerUp", "browOuterUpLeft",
                          "browOuterUpRight", "jawOpen", "mouthPucker", "mouthFunnel"}) {
            values.push_back({0, .01f, name, nullptr});
        }
        categories = {values.data(), static_cast<uint32_t>(values.size())};
        position(0);
    }

    void position(int dx) {
        f.fill(point(320 + dx, 140));
        f[33] = point(265+dx, 100);
        f[263] = point(375+dx, 100);
        f[61] = point(283+dx, 172);
        f[291] = point(357+dx, 172);
        f[13] = f[14] = point(320+dx, 172);
        f[0] = point(320+dx, 162);
        f[17] = point(320+dx, 182);
        p.fill(point(10, 10, .1f));
        p[0] = f[1];
        p[11] = point(435+dx, 260);
        p[12] = point(205+dx, 260);
        p[13] = point(455+dx, 282);
        p[15] = point(475+dx, 310);
    }
    void score(std::string_view key, float value) {
        for (auto& c : values) if (std::string_view(c.name).starts_with(key)) c.score = value;
    }
    Json run(double t, double age = 0) {
        frame.t = t;
        return measurements.process(frame, face, body, age);
    }
};

void checkMeasurements() {
    Fixture x;
    x.score("mouthSmile", .6f);
    x.score("browDown", .25f);
    x.score("mouthPress", 1.f);
    auto r = x.run(0);
    require(r.at("quality") == "ready" && r.at("lip_ok") == true, "face quality");
    require(r.at("scores").at("smile") == .6, "bilateral expression intensity");
    require(r.at("scores").at("facial_tension") == .5 && !r.at("scores").contains("stressed"),
            "joint brow and lip movement");
    require(r.at("lip_features").size() == 12 && r.at("alignment").size() == 4, "lip features");
    require(r["alignment"][0][0] < r["alignment"][1][0], "eye ordering");
    require(r["overlay"].contains("left_arm") && !r["overlay"].contains("right_arm"), "visible joints");
    x.f[14] = point(320, 190);
    x.p[15] = point(565, 180);
    r = x.run(.1);
    require(r["scores"].at("hand_motion") > .5 && r["scores"].at("mouth_motion") > .5, "motion");
    require(r["rapid_ok"] == true, "steady head");
    r = x.run(.14, .04);
    require(!r["scores"].contains("hands_raised") && r["pose_fresh"] == false, "pose freshness");
    r = x.run(.8);
    require(r["face_reset"] == true && !r["scores"].contains("mouth_motion"), "reset after gap");
    x.face.faces.count = 2;
    require(x.run(.9).at("scores").empty(), "two faces");
    x.face.faces.count = 1;
    x.body.poses.count = 2;
    require(x.run(1.).at("scores").empty(), "two poses");
    x.body.poses.count = 1;
    x.p[0] = point(65, 140);
    require(x.run(1.1).at("quality") == "Face and pose disagree", "nose disagreement");
    bool rejected = false;
    try { (void)x.run(.5); } catch (const std::invalid_argument&) { rejected = true; }
    require(rejected, "decreasing time accepted");
}

void checkTracking() {
    Fixture x;
    x.score("mouthSmile", 1.f);
    for (int i = 0; i < 12; ++i) x.run(i/25.);
    x.position(50);
    auto r = x.run(.48);
    require(r["face_reset"] == true && r["events"].empty() && !r["scores"].contains("happy"),
            "reacquisition held an old gesture");
    x.position(0);
    x.p[15] = point(320, 170);
    int blinks = 0;
    for (int i = 0; i < 50; ++i) {
        x.score("eyeBlink", i >= 10 && i < 13 ? .92f : .01f);
        r = x.run(1. + i/25.);
        for (auto& e : r["events"]) blinks += e["kind"] == "blink";
        require(r["eye_ok"] == true && r["lip_ok"] == false &&
                !r["scores"].contains("happy") && !r["scores"].contains("facial_tension")
                && !r.contains("alignment"), "mouth obstruction");
    }
    require(blinks == 1, "lost visible blink during mouth obstruction");
    x.p[15] = point(293, 120);
    r = x.run(3.);
    require(r["lip_ok"] == true && r["eye_ok"] == false &&
            !r["scores"].contains("eye_closure") && !r["scores"].contains("facial_tension"), "eye obstruction");
    std::fill(x.frame.rgb.begin(), x.frame.rgb.end(), 0);
    require(x.run(3.1).at("lip_ok") == false, "flat image");
}

void checkPoseCoverage() {
    Fixture x;
    x.p[23] = point(370, 350);
    x.p[24] = point(270, 350);
    x.p[15] = point(475, 150);
    int raised = 0;
    for (int i = 0; i < 20; ++i) {
        double age = (i % 3) / 25.;
        auto r = x.run(i/25., age);
        require(r["pose_age_s"] == age && r["pose_fresh"] == (age == 0), "pose age");
        require(r["wrist_visible"] == (age == 0) && r["torso_visible"] == (age == 0),
                "stale pose coverage");
        require(r["overlay"].contains("torso") == (age == 0), "stale overlay");
        for (const auto& e : r["events"]) {
            if (e["label"] == "Wrist above shoulder") {
                require(age == 0, "stale pose event");
                ++raised;
            }
        }
    }
    require(raised == 1, "wrist dwell across skipped pose updates");
    x.p[24].presence = .4f;
    x.p[15].visibility = .4f;
    auto r = x.run(.8);
    require(r["pose"] == true && r["torso_visible"] == false && r["wrist_visible"] == false,
            "low confidence wrist or hip");
    require(!r["scores"].contains("hands_raised"), "hidden wrist scored as lowered");
    x.p[15] = point(320, 170);
    require(x.run(.84).at("lip_ok") == false, "hand failed to veto lips");
    require(x.run(.92, .08).at("lip_ok") == false, "lost recent hand veto");
    require(x.run(.96, .12).at("lip_ok") == true, "expired hand kept vetoing");
}

void checkSignals() {
    for (int n : {1, 3, 11, 12, 13, 14, 15}) {
        Fixture x;
        std::vector<std::string> kinds;
        for (int i = 0; i < 35; ++i) {
            x.score("eyeBlink", i >= 10 && i < 10+n ? .9f : .01f);
            auto result = x.run(i/25.);
            for (auto& e : result["events"]) kinds.push_back(e["kind"].get<std::string>());
        }
        if (n == 1) require(kinds.empty(), "single-sample spike");
        else require(kinds.size() == 1 && kinds[0] == (n <= 13 ? "blink" : "expression"),
                     "blink and hold duration boundary");
    }
    Fixture x;
    x.score("mouthSmile", .3f);
    for (int i = 0; i < 100; ++i) {
        auto r = x.run(i/25.);
        if (i == 50) require(r["scores"].at("happy") > .2, "premature baseline");
        if (i == 99) require(r["scores"].at("happy") < .02, "resting baseline");
    }
    std::array<float,16> m{.8660254f,0,-.5f,0, 0,1,0,0, .5f,0,.8660254f,0, 0,0,-40,1};
    Matrix matrix{4, 4, m.data()};
    x.face.matrices = {&matrix, 1};
    require(x.run(4.).at("angles").at("head_yaw") == 30., "column-major transformation");
    m.fill(0);
    require(!x.run(4.1).at("angles").contains("head_yaw"), "invalid transform");
}

// A face turned past 30 degrees is no use for lip reading, but it can still be
// compared with itself.
void checkTurnedFace() {
    std::array<float,16> m{};
    Matrix matrix{4, 4, m.data()};
    auto turn = [&](double yaw, double pitch = 0) {
        const float cy = std::cos(yaw/57.29578), sy = std::sin(yaw/57.29578), cp = std::cos(pitch/57.29578), sp = std::sin(pitch/57.29578);
        m = {cy,0,-sy,0, -sy*sp,cp,-cy*sp,0, sy*cp,sp,cy*cp,0, 0,0,-40,1};
    };
    Fixture x;
    x.face.matrices = {&matrix, 1};
    x.score("mouthPressLeft", .4f);
    x.score("mouthPressRight", .4f);
    double t = 0;
    for (double yaw : {0., 29., -29.}) {
        turn(yaw);
        auto r = x.run(t += .04);
        require(r["quality"] == "ready" && r["lip_ok"] == true && r.contains("alignment"), "frontal face");
    }
    for (double yaw : {31., -35., 39.}) {
        turn(yaw);
        x.run(t += .04);
        auto r = x.run(t += .1);
        require(r["quality"] == "Look toward the camera" && r["lip_ok"] == false && r["lip_features"].empty() &&
                !r.contains("alignment") && !r["scores"].contains("mouth_motion"), "lip reading from the side");
        require(r["eye_ok"] == true && r["mouth_ok"] == true && r["rapid_ok"] == true &&
                r["scores"].at("lips_pressed") > .3 && r["scores"].contains("brow_lower"), "lost a turned face");
    }
    for (auto [yaw, pitch] : {std::pair{41., 0.}, {-60., 0.}, {0., 26.}, {35., -26.}}) {
        turn(yaw, pitch);
        auto r = x.run(t += .04);
        require(r["quality"] == "Look toward the camera" && r["eye_ok"] == false && r["mouth_ok"] == false &&
                !r["scores"].contains("lips_pressed") && r["angles"].contains("head_pitch"), "face turned too far");
    }
}

void checkPan() {
    std::mt19937 rng(10);
    std::vector<uint8_t> texture(W*H);
    for (auto& v : texture) v = uint8_t(rng());
    for (int step : {0, 7}) {
        Fixture x;
        int events = 0;
        for (int i = 0; i < 12; ++i) {
            int dx = -6*i;
            x.position(dx + step*i);
            for (int y = 0; y < H; ++y) for (int u = 0; u < W; ++u)
                x.frame.rgb[3*(y*W+u)+1] = texture[y*W+(u-dx)%W];
            auto r = x.run(i/25.);
            for (auto& e : r["events"]) events += e["label"] == "Upper body shifted";
            if (i) require(r["camera_compensated"] == true && r["rapid_ok"] == false, "camera correction");
        }
        require(events == (step ? 1 : 0), "camera motion and independent subject motion");
    }
    // When opposite corners shift in different directions there is no
    // reliable whole-frame translation. Suppress movement measurements.
    Fixture x;
    for (int i = 0; i < 12; ++i) {
        x.position(i * 7);
        for (int y = 0; y < H; ++y) for (int u = 0; u < W; ++u) {
            int dx = (u < W / 2 ? -6 : 6) * i;
            x.frame.rgb[3*(y*W+u)+1] = texture[y*W+(u-dx+W)%W];
        }
        auto r = x.run(i/25.);
        if (!i) continue;
        require(r["camera_motion"] == true && r["camera_compensated"] == false, "ambiguous shift");
        require(!r["scores"].contains("torso_motion") && !r["scores"].contains("hand_motion") &&
                r["rapid_ok"] == false && r["events"].empty(), "unreliable camera correction");
    }
}

void checkExpressions(const std::filesystem::path& models) {
    Fixture x;
    Measurements measured(false, models / "expression.onnx");
    auto step = [&](double t) {
        x.frame.t = t;
        auto result = measured.process(x.frame, x.face, x.body);
        require(result.at("overlay").empty(), "classification depends on preview");
        Json matches = Json::object();
        double total = 0;
        for (auto key : ExpressionModel::keys) {
            if (!result.at("scores").contains(key)) continue;
            double n = result.at("scores").at(key);
            require(n >= 0 && n <= 1, "expression bounds");
            matches[key] = n;
            total += n;
        }
        require(matches.empty() || (matches.size() == 7 && std::abs(1 - total) < .00005),
                "incomplete or unnormalized expression scores");
        return matches;
    };
    // Synthetic pixels exercise the actual ONNX model and tracking lifecycle.
    // No expression label is presumed correct for the fixture.
    const auto a = step(0);
    require(a.size() == 7, "missing model output");
    for (size_t i = 0; i < x.frame.rgb.size(); i += 3) x.frame.rgb[i] = 255;
    require(step(.04) == a, "classification ran above the media clock limit");
    x.p[15] = point(320, 170);
    require(step(.06).empty(), "retained scores on hidden mouth");
    x.position(0);
    const auto b = step(.08);
    require(!b.empty() && b != a, "did not reclassify after occlusion");
    x.p[15] = point(293, 120);
    require(step(.10).empty(), "retained scores on hidden eye");
    x.position(0);
    require(step(.12) == b, "old output influenced new face");
    x.face.faces.count = 2;
    require(step(.14).empty(), "retained scores on ambiguous faces");
    x.face.faces.count = 1;
    require(step(.16) == b, "lost new track");
    x.face.faces.count = 0;
    require(step(.20).empty(), "retained scores on lost face");
    x.face.faces.count = 1;
    require(step(.24) == b, "failed to recover after face loss");
    x.position(60);
    require(step(.28).empty(), "retained scores during face jump");
}

void checkModels(const std::filesystem::path& models) {
    checkExpressions(models);
    Vision vision(models, false);
    std::unique_ptr<BlazeFace> detector;
    if (std::filesystem::exists(models / "vsr/blaze_face_short_range.tflite"))
        detector = std::make_unique<BlazeFace>(models);
    Frame f{320, 180, std::vector<uint8_t>(320*180*3), 0, .04};
    for (double t : {0., .0001, .04}) {
        f.t = t;
        auto r = vision.process(f);
        require(r.at("faces") == 0 && r.at("poses") == 0, "unexpected person on blank frame");
        require(r.at("scores").empty(), "blank scores");
        if (detector) require(detector->locate(f).is_null(), "unexpected BlazeFace detection");
    }
    Frame later = f;
    later.t = .08;
    auto paired = vision.processPair(f, later);
    for (auto& row : paired)
        require(row.at("poses") == 0 && row.at("faces") == 0 && row.at("pose_fresh").get<bool>(),
                "missing full tracking on one side of a pair");
    bool reversed = false;
    try { (void)vision.processPair(later, f); } catch (const std::invalid_argument&) { reversed = true; }
    require(reversed, "out-of-order batch accepted");
    f.t = .12;
    require(vision.process(f).at("pose_fresh").get<bool>(), "missing final unpaired pose");
    f.rgb.pop_back();
    bool rejected = false;
    try { (void)vision.process(f); } catch (const std::invalid_argument&) { rejected = true; }
    require(rejected, "invalid frame size accepted");
}
} // namespace

int main(int argc, char** argv) {
    try {
        checkMeasurements();
        checkTracking();
        checkPoseCoverage();
        checkSignals();
        checkTurnedFace();
        checkPan();
        if (argc > 1) checkModels(argv[1]);
        std::cout << "Vision checks passed" << (argc > 1 ? " with MediaPipe" : "") << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Vision check failed: " << e.what() << '\n';
        return 1;
    }
}
