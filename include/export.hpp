#pragma once

#include "common.hpp"
#include <filesystem>

namespace sl {
std::filesystem::path export_bundle(const Json& data, const std::filesystem::path& directory);
}
