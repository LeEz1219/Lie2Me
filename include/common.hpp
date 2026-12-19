#pragma once
#include <nlohmann/json.hpp>
#include <filesystem>
#include <vector>
#include <cstdint>
#include <memory>
#include <string>
#include <functional>
namespace sl {
using Json = nlohmann::json;
struct Frame {
    int w=0, h=0;
    std::vector<uint8_t> rgb;
    double t=0, duration=0;
};
struct AudioBlock {
    double t=0;
    std::vector<int16_t> pcm;
    double duration() const { return pcm.size()/16000.; }
};
}
