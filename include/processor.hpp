#pragma once

#include <array>
#include <optional>
#include <span>
#include <string_view>

namespace sl {
// Persist a class, never a driver ordinal. PRIME and driver updates may reorder devices.
enum class Processor { Auto, Integrated, Discrete, Cpu };

constexpr std::string_view processorName(Processor p) {
    switch (p) {
    case Processor::Auto: return "auto";
    case Processor::Integrated: return "integrated";
    case Processor::Discrete: return "discrete";
    case Processor::Cpu: return "cpu";
    }
    return {};
}
constexpr std::optional<Processor> parseProcessor(std::string_view name) {
    for (auto p : {Processor::Auto, Processor::Integrated, Processor::Discrete, Processor::Cpu})
        if (processorName(p) == name) return p;
    return {};
}

constexpr bool allowCuda(Processor p) {
    return p == Processor::Auto || p == Processor::Discrete;
}

// Only automatic mode may try the other class of GPU.
inline std::span<const Processor> gpuOrder(Processor p) {
    static constexpr std::array order{Processor::Discrete, Processor::Integrated};
    switch (p) {
    case Processor::Auto: return order;
    case Processor::Discrete: return std::span(order).first(1);
    case Processor::Integrated: return std::span(order).last(1);
    case Processor::Cpu: return {};
    }
    return {};
}
} // namespace sl
