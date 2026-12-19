#pragma once
#include "processor.hpp"
#include <array>
#include <vector>
#include <filesystem>
#include <memory>
#include <span>
#include <string>

namespace sl::fmae {
inline constexpr int inputSize = 196 * 768;
using Logits = std::array<float, 7>;
struct Device {
    std::string type, name;
    Processor processor = Processor::Cpu;
};
std::vector<Device> graphicsDevices();
bool cpuOverride();

// 224x224 RGB, ImageNet-normalized, 14x14 row-major patches in CHW order.
// One owner runs inference, with a persistent single-image compute graph.
class Model {
public:
    explicit Model(const std::filesystem::path& file, Processor processor = Processor::Auto);
    ~Model();
    Device device() const;
    Logits predict(std::span<const float> patches);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
void testModel(const std::filesystem::path& file, Processor processor = Processor::Auto);
} // namespace sl::fmae
