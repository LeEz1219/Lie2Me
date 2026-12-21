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
using Clock = std::chrono::steady_clock;

auto elapsedMs(Clock::time_point start) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
}

void reference(const fs::path& path, Processor preference) {
    std::cout << "FMAE loading preference=" << processorName(preference) << std::endl;
    const auto start = Clock::now();
    fmae::Model model(path, preference);
    const auto device = model.device();
    std::cout << "FMAE actual=" << processorName(device.processor) << " device=" << device.name
              << " load_ms=" << elapsedMs(start) << std::endl;
    assert(device.processor == Processor::Cpu || preference == Processor::Auto || device.processor == preference);
    assert((device.type == "CPU") == (device.processor == Processor::Cpu));
    assert((device.type == "GPU" || device.type == "CPU") && !device.name.empty());
    if (const char* cpu = std::getenv("LIE2ME_FMAE_CPU"); cpu && std::string_view(cpu) == "1")
        assert(device.type == "CPU");
    bool rejected = false;
    try { model.predict({}); }
    catch (const std::invalid_argument&) { rejected = true; }
    assert(rejected);
    // Independent FP32 OpenBLAS implementation reading the RAF-DB checkpoint.
    // Allow for differences in Vulkan matrix operations and reductions.
    std::vector<float> pixels(fmae::inputSize);
    auto compare = [&](std::string_view input, const fmae::Logits& expected) {
        const auto started = Clock::now();
        const auto actual = model.predict(pixels);
        std::cout << "FMAE input=" << input << " predict_ms=" << elapsedMs(started) << std::endl;
        const float tolerance = device.type == "GPU" ? .02f : .001f;
        for (size_t i = 0; i < actual.size(); ++i)
            assert(std::abs(actual[i] - expected[i]) < tolerance);
    };
    compare("zero", {-.419090f,-1.881297f,-.790565f,.895158f,-.156708f,-1.089603f,.502840f});
    for (size_t i = 0; i < pixels.size(); ++i) pixels[i] = float(std::sin(double(i) * .001));
    compare("sine", {-.265253f,-.813856f,-.754621f,1.247154f,-.604984f,-1.283044f,.198563f});
}

void realtime(const fs::path& root) {
    std::cout << "FMAE loading asynchronous classifier" << std::endl;
    const auto start = Clock::now();
    ExpressionModel classifier(root / "expression.onnx");
    const auto device = classifier.useFmae(root / "fmae-rafdb.bin", true);
    std::cout << "FMAE async actual=" << processorName(device.processor) << " device=" << device.name
              << " setup_and_warmup_ms=" << elapsedMs(start) << std::endl;
    Frame frame{256, 256, std::vector<uint8_t>(256 * 256 * 3, 112), 0., .04};
    ExpressionModel::Anchors points{{{88, 101}, {168, 101}, {128, 141}, {96, 181}, {160, 181}}};
    auto checkDelivery = [&](int track) {
        assert(!classifier.process(frame, points) && classifier.waiting());
        std::optional<ExpressionModel::Scores> scores;
        const auto submitted = Clock::now();
        constexpr auto timeout = std::chrono::seconds(120);
        // Poll one crop without crossing the 120 ms media re-submission interval.
        while (!scores && Clock::now() - submitted < timeout) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            frame.t += .000001;
            scores = classifier.process(frame, points);
        }
        std::cout << "FMAE async track=" << track << " wait_ms=" << elapsedMs(submitted)
                  << " timeout_s=" << timeout.count() << " delivered=" << bool(scores)
                  << " using_fmae=" << classifier.usingFmae() << std::endl;
        assert(classifier.usingFmae() && scores && !classifier.waiting());
        assert(std::abs(std::accumulate(scores->begin(), scores->end(), 0.) - 1.) < 1e-6);
    };
    // Reset a known result. Otherwise the first crop can still be running
    // after reset and consume part of the next track's delivery deadline.
    checkDelivery(1);
    classifier.reset();
    frame.t = .04;
    checkDelivery(2);
    frame.t += .5;
    assert(!classifier.process(frame, points));
    points.front().x = -1;
    // A face that cannot be scored is not one that is waiting for a score.
    assert(!classifier.process(frame, points) && !classifier.waiting());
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
    assert(fmae::cpuInterval(.02) == .12 && fmae::cpuInterval(.2) == .24);
    assert(fmae::cpuInterval(.5) == .96 && fmae::cpuInterval(30.) == .96);
    if (argc < 2) {
        std::cout << "FMAE routing policy only. Skipping inference without model fixtures.\n";
        return 0;
    }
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
