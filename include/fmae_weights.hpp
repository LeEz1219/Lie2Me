#pragma once
#include <cstdint>
#include <filesystem>
#include <stop_token>

namespace sl::fmae {
inline constexpr std::uint64_t sourceBytes = 3644093965ULL;
inline constexpr const char* sourceHash = "353841f082ec23b6095f928da489814a1db32da36dd6d4410c70cee75a0f5677";
inline constexpr std::uint64_t weightBytes = 1213235228ULL;
// The caller verifies the entire publisher archive before conversion and
// verifies the result before activating it. No archive code is executed.
void convert(const std::filesystem::path& source, const std::filesystem::path& dest,
             std::stop_token stop = {});
} // namespace sl::fmae
