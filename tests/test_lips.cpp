#include "lips.hpp"
#include "lips_benchmark.hpp"
#include "visual_decoder.hpp"

#include <cassert>
#include <chrono>
#include <thread>
#include <cmath>
#include <iostream>
#include <limits>
#include <mutex>

using namespace sl;
using namespace sl::lips;

template <class E, class F> void expect(F fn) {
    try {
        fn();
    } catch (const E &) {
        return;
    }
    throw std::runtime_error("Expected an exception");
}

static Frame image() {
    Frame f;
    f.w = f.h = 180;
    f.duration = .04;
    f.rgb.resize(180 * 180 * 3);
    for (int ch = 0; ch < 3; ++ch)
        f.rgb[(110 * 180 + 90) * 3 + ch] = 255;
    return f;
}

static void prefixProbabilities() {
    // Exhaustively enumerate all 81 raw alignments of four frames. Compare
    // exact and prefix probabilities, including AA (blank between repeats).
    std::vector<float> x{.3f,.5f,.2f, .5f,.3f,.2f, .2f,.7f,.1f, .6f,.1f,.3f};
    for (auto &p : x)
        p = std::log(p);
    PrefixEvidence empty(x, 3);
    for (const std::vector<int> &query : std::vector<std::vector<int>>{{1}, {2}, {1,1}, {1,2}, {2,1,1}, {1,1,1}}) {
        double complete = 0., prefix = 0.;
        for (int i = 0; i < 81; ++i) {
            std::vector<int> result;
            int prev = -1, raw = i;
            double p = 1;
            for (int j = 0; j < 4; ++j) {
                const int id = raw % 3;
                raw /= 3;
                if (id && id != prev)
                    result.push_back(id);
                prev = id;
                p *= std::exp(x[3*j + id]);
            }
            if (query == result)
                complete += p;
            if (result.size() >= query.size() && std::equal(query.begin(), query.end(), result.begin()))
                prefix += p;
        }
        auto state = empty;
        double prob = 0.;
        for (int id : query) {
            prob = std::exp(state.extension(x, 3, id));
            state = state.extend(x, 3, id);
        }
        assert(std::abs(prob - prefix) < 1.e-6);
        assert(std::abs(std::exp(state.complete()) - complete) < 1.e-6);
    }
    expect<std::invalid_argument>([&] { empty.extend(x, 3, 3); });
    expect<std::invalid_argument>([&] { empty.extension(x, 3, 0); });
}

static void phraseBoundary() {
    std::vector<PatchRef> frames;
    uint32_t state = 44;
    for (int i = 0; i < 225; ++i) {
        auto p = std::make_shared<Patch>();
        p->t = i / 25.;
        p->detected = true;
        for (auto &x : p->pixels) {
            state = state * 1664525u + 1013904223u;
            x = uint8_t((state >> 25) + 32);
        }
        frames.push_back(p);
    }
    expect<std::invalid_argument>([&] { quietBoundary(frames, 225); });
    assert(quietBoundary(frames, 200) == 200); // continuous motion
    const auto still = frames[170]->pixels;
    for (int i = 170; i < 186; ++i) {
        auto p = std::make_shared<Patch>(*frames[i]);
        // Constant shape with a pixel of jitter and an exposure change.
        for (int j = 0; j < 7743; ++j)
            p->pixels[j] = uint8_t(still[j + i % 2] + (i % 3) * 28);
        frames[i] = p;
    }
    auto cut = quietBoundary(frames, 200);
    assert(cut >= 174 && cut <= 182);
    for (int i = 170; i < 186; ++i) {
        auto missing = std::make_shared<Patch>(*frames[i]);
        missing->detected = false;
        frames[i] = missing;
    }
    assert(quietBoundary(frames, 200) == 200);
}

static void mechanics() {
    prefixProbabilities();
    phraseBoundary();
    assert(bench::words("ＦＬＯＷ，  We’re here!") == (bench::Words{"flow", "were", "here"}));
    assert(bench::distance({"one", "two", "three"}, {"one", "tree"}) == 2);
    assert(bench::distance({}, {"one", "two"}) == 2);
    const std::vector<std::string> tokens = {"<blank>", "▁GO", "ING", "<eos>"};
    std::vector<float> model;
    for (int id : {0, 1, 1, 2, 3, 0, 1, 2})
        for (int i = 0; i < 4; ++i)
            model.push_back(id == i ? 0.f : -30.f);
    assert(decode(model, tokens) == "GOING GOING");
    assert(decode(model, tokens, 4) == "GOING GOING");
    model[0] = std::numeric_limits<float>::quiet_NaN();
    expect<std::invalid_argument>([&] { decode(model, tokens); });
    const std::vector<float> logits = {-.59784f, -.82098f, -4.6052f, -.59784f, -.82098f, -4.6052f};
    assert(decode(logits, {"_", "▁GO", "end"}).empty());
    assert(decode(logits, {"_", "▁GO", "end"}, 4) == "GO");
    expect<std::invalid_argument>([&] { decode(logits, {"a", "b"}, 0); });

    for (int fps : {15, 25, 30, 60}) {
        std::vector<double> times;
        for (int i = 0; i < 4 * fps; ++i)
            times.push_back(1000 + i / double(fps));
        const auto ids = sampleIndices(times);
        assert(ids.size() == 100);
        for (size_t i = 0; i < ids.size(); ++i)
            assert(std::abs(times[ids[i]] - 1000 - i / 25.) <= .501 / fps);
    }
    std::vector<double> t;
    for (int i = 0; i < 17; ++i)
        t.push_back(i / 25.);
    expect<QualityError>([&] { sampleIndices(t); });
    t.push_back(17. / 25);
    assert(sampleIndices(t).size() == 18);
    t.back() += .5;
    expect<QualityError>([&] { sampleIndices(t); });
    for (size_t i = 0; i < t.size(); ++i)
        t[i] = i / 5.;
    expect<QualityError>([&] { sampleIndices(t); });

    const Anchors xy = {Point(60, 50), Point(120, 50), Point(90, 82), Point(90, 110)};
    Frame f = image();
    const auto mouth = crop(f, xy, xy);
    assert(mouth[44 * 88 + 44] == 255);
    Frame rotated = f;
    for (int i = 0; i < 180; ++i)
        for (int j = 0; j < 180; ++j)
            for (int k = 0; k < 3; ++k)
                rotated.rgb[((179 - j) * 180 + i) * 3 + k] = f.rgb[(i * 180 + j) * 3 + k];
    Anchors turned = xy;
    for (auto &p : turned)
        p = {p.imag(), 179 - p.real()};
    assert(crop(rotated, turned, xy) == mouth);
    expect<QualityError>([&] { crop(f, Anchors{}, xy); });
}

static void realModels(const std::filesystem::path &path) {
    assert(installed(path));
    {
        VisualDecoder decoder(path, 2);
        std::vector<float> memory(6 * 768);
        std::vector<float> scores(6 * 5049, -20.f);
        for (int i = 0; i < 6; ++i)
            scores[i * 5049] = 0.f;
        assert(decoder.predict(memory, scores, 4, 0).empty());
        assert(decoder.predict(memory, scores, 4, 1).empty());
        expect<std::invalid_argument>([&] { decoder.predict(memory, scores, 17, 1); });
        scores.pop_back();
        expect<std::invalid_argument>([&] { decoder.predict(memory, scores, 4, 1); });
    }
    const Json xy = {{60, 50}, {120, 50}, {90, 82}, {90, 110}};
    {
        VisualSpeech engine(path, {}, defaultWidth);
        assert(!engine.locate(image()));
        assert(engine.locate(image(), xy));
        assert(std::abs(engine.reference()[0].real() - 102.073943) < 1e-5);
        std::vector<Mouth> neutral(50);
        for (auto &m : neutral)
            m.fill(108);
        std::string greedy = "old result", ctc = "old beam";
        assert(engine.predict(neutral, defaultWidth, 0, std::dynamic_extent, &greedy, &ctc).empty());
        assert(greedy.empty() && ctc.empty());
        // Alternate draft/final sizes and both output counts on one session.
        // Reused logits must have the current length after a larger pass.
        const auto shortClip = std::span(neutral).first(22);
        assert(engine.predict(shortClip, 1).empty());
        assert(engine.predict(shortClip, 3).empty());
        assert(engine.predict(neutral, defaultWidth).empty());
        expect<std::invalid_argument>([&] { engine.predict(neutral, 4, 8, 8); });
        std::vector<PatchRef> samples;
        for (int i = 0; i < 25; ++i) {
            auto p = std::make_shared<Patch>();
            p->t = i / 25.;
            p->pixels.fill(uint8_t(100 + i % 2 * 20));
            for (int j = 40; j < 47; ++j)
                for (int k = 20; k < 67; ++k)
                    p->pixels[j * 88 + k] -= 90;
            samples.push_back(p);
        }
        expect<QualityError>([&] { engine.transcribeCrops(samples, 0, 1, true); });
    }
    std::mutex mutex;
    std::vector<std::string> reasons, warnings;
    std::vector<double> starts;
    auto publish = [&](Json rows, double replace) {
        std::lock_guard guard(mutex);
        assert(rows.empty());
        starts.push_back(replace);
    };
    auto skipped = [&](double start, double end, std::string reason) {
        std::lock_guard guard(mutex);
        assert(end > start);
        reasons.push_back(reason);
    };
    auto warn = [&](std::string text) {
        std::lock_guard guard(mutex);
        warnings.push_back(text);
    };
    LipStream s(path, true, true, publish, skipped, warn);
    // The active interval splits at eight seconds, then retains the tail
    // even though neither interval passes the image motion test.
    for (int i = 0; i < 230; ++i) {
        auto f = std::make_shared<Frame>(image());
        f->t = i / 25.;
        s.push(f);
        s.mark(f->t, {{"lip_ok", true}, {"alignment", xy}, {"faces", 1}, {"scores", {{"mouth_motion", .5}}}});
    }
    for (int i = 230; i < 246; ++i) {
        auto f = std::make_shared<Frame>(image());
        f->t = i / 25.;
        s.push(f);
        if (i == 230) {
            // Simulate an overloaded tracker. A conflict that arrives beyond
            // the former two-second timeout must still split offline video.
            std::this_thread::sleep_for(std::chrono::milliseconds(2150));
            s.mark(f->t, {{"poses", 2}});
        } else if (i < 245)
            s.mark(f->t, nullptr);
        // Leave the last frame pending to exercise shutdown while waiting.
    }
    s.finish();
    s.finish();
    assert(!s.failed() && s.dropped() == 0 && s.dropped_frames() == 0 && warnings.empty());
    assert(starts.size() == 2 && starts[0] == 0 && starts[1] == 8);
    assert(std::find(reasons.begin(), reasons.end(), "Need one clear, frontal face") != reasons.end());
    assert(std::find(reasons.begin(), reasons.end(), "Keep one face in view") != reasons.end());
}

int main(int argc, char **argv) {
    mechanics();
    if (argc > 1)
        realModels(argv[1]);
    std::cout << "Visual speech checks passed\n";
}
