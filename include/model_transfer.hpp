#pragma once
#include "util.hpp"
#include <stop_token>

namespace sl::model_transfer {
// Create a new private staging file. The caller verifies its exact size and
// checksum before publishing. Progress counts bytes written for this file.
// A dropped connection resumes from the last byte, with a few spaced retries.
void download(const string &url, const fs::path &destination, uint64_t maxBytes, std::stop_token stop,
              const std::function<void(uint64_t)> &progress, uint64_t start = 0);
} // namespace sl::model_transfer
