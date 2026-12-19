#pragma once
#include <cstdint>
#include <filesystem>
#include <stop_token>

namespace sl::lips::weights {
// Only a repair of the installed decoder needs this slice of the published
// checkpoint. No Python runtime, pickle reader or executable model code.
inline constexpr auto file = "vsr/attention.int8.bin";
inline constexpr std::uint64_t start = 708836480;
inline constexpr std::uint64_t length = 260415588;
inline constexpr auto digest = "910958a18085d0d64e534641bc87855e62998b302ccdd1429a95fe988c5d1473";

// The caller verifies the slice hash before calling this and the complete
// CTranslate2 model hash afterwards, before promoting the staging directory.
void convert(const std::filesystem::path &slice, const std::filesystem::path &out, std::stop_token stop = {});
} // namespace sl::lips::weights
