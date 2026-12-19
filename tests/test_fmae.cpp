#include "expression.hpp"
#include "fmae.hpp"
#include "fmae_weights.hpp"
#include <algorithm>
#include <cassert>
#include <cstdlib>
#include <string_view>
#include <chrono>
#include <cmath>
#include <iostream>
#include <numeric>
#include <thread>

using namespace sl;
namespace fs = std::filesystem;

namespace {
void reference(const fs::path& path, Processor preference) {
    fmae::Model model(path, preference);
    const auto device = model.device();
    assert(device.processor == Processor::Cpu || preference == Processor::Auto || device.processor == preference);
    assert((device.type == "CPU") == (device.processor == Processor::Cpu));
    std::cout << processorName(preference) << " -> " << device.type << " " << device.name << std::endl;
    assert((device.type == "GPU" || device.type == "CPU") && !device.name.empty());
    if (const char* cpu = std::getenv("LIE2ME_FMAE_CPU"); cpu && std::string_view(cpu) == "1")
        assert(device.type == "CPU");
    bool rejected = false;
    try { model.predict({}); }
    catch (const std::invalid_argument&) { rejected = true; }
    assert(rejected);
    // Independent FP32 OpenBLAS implementation reading the RAF-DB checkpoint.
    // Allow for differences in Vulkan matrix operations and reductions.
    auto compare = [&](const fmae::Logits& actual, const fmae::Logits& expected) {
        const float tolerance = device.type == "GPU" ? .02f : .001f;
        for (size_t i = 0; i < actual.size(); ++i)
            assert(std::abs(actual[i] - expected[i]) < tolerance);
    };
    std::vector<float> pixels(fmae::inputSize);
    compare(model.predict(pixels), {-.419090f,-1.881297f,-.790565f,.895158f,-.156708f,-1.089603f,.502840f});
    for (size_t i = 0; i < pixels.size(); ++i) pixels[i] = float(std::sin(double(i) * .001));
    compare(model.predict(pixels), {-.265253f,-.813856f,-.754621f,1.247154f,-.604984f,-1.283044f,.198563f});
}

void realtime(const fs::path& root) {
    ExpressionModel classifier(root / "expression.onnx");
    classifier.useFmae(root / "fmae-rafdb.bin", true);
    Frame frame{256, 256, std::vector<uint8_t>(256 * 256 * 3, 112), 0., .04};
    ExpressionModel::Anchors points{{{88, 101}, {168, 101}, {128, 141}, {96, 181}, {160, 181}}};
    assert(!classifier.process(frame, points));
    classifier.reset();
    // A result from the invalidated track cannot be returned on a new face.
    frame.t = .04;
    assert(!classifier.process(frame, points));
    std::optional<ExpressionModel::Scores> scores;
    // Decouple media timestamps from wall time on slow CPU-only runners.
    // Poll one crop without crossing the 120 ms re-submission interval.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(120);
    while (!scores && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        frame.t += .000001;
        scores = classifier.process(frame, points);
    }
    assert(classifier.usingFmae() && scores);
    assert(std::abs(std::accumulate(scores->begin(), scores->end(), 0.) - 1.) < 1e-6);
    frame.t += .5;
    assert(!classifier.process(frame, points));
    points.front().x = -1;
    assert(!classifier.process(frame, points));
}
} // namespace

int main(int argc, char** argv) {
    const auto automatic = gpuOrder(Processor::Auto);
    assert(automatic.size() == 2 && automatic[0] == Processor::Discrete && automatic[1] == Processor::Integrated);
    assert(gpuOrder(Processor::Cpu).empty());
    for (const auto p : {Processor::Integrated, Processor::Discrete}) {
        assert(gpuOrder(p).size() == 1 && gpuOrder(p).front() == p);
        assert(parseProcessor(processorName(p)) == p);
    }
    assert(!allowCuda(Processor::Cpu) && !allowCuda(Processor::Integrated));
    assert(allowCuda(Processor::Auto) && allowCuda(Processor::Discrete));
    if (argc < 2) return 0;
    const fs::path root = argv[1];
    const auto weights = root / "fmae-rafdb.bin";
    assert(fs::file_size(weights) == fmae::weightBytes);
    bool rejected = false;
    try { fmae::Model invalid(root / "expression.onnx"); }
    catch (const std::runtime_error&) { rejected = true; }
    assert(rejected);
    for (const auto mode : {Processor::Auto, Processor::Integrated, Processor::Discrete, Processor::Cpu})
        reference(weights, mode);
    realtime(root);
}
