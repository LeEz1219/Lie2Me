#pragma once
#include "util.hpp"

namespace sl::catalog {
// Paths, auxiliary files, URLs and accepted model families come from the build.
// A provider can replace only the weights of a compatible model.
struct Asset {
    string path, sha256, url;
    uint64_t bytes{};
    string md5; // Additional transport checksum supplied by Google Cloud Storage.
    string sourceSha256{}; // Full training checkpoint, before native conversion.
};
using Files = std::map<string, Asset>;
using Fetch = std::function<Json(const string &)>;
inline const string lipWeights = "vsr/lipread_ctc.int8.onnx";
inline const string audioWeights = "whisper/model.bin";
inline const string expressionWeights = "fmae-rafdb.bin";

// An upstream change can require new conversion code before it is installable.
struct RequiresAppUpdate : std::runtime_error {
    using std::runtime_error::runtime_error;
};

Files files(const string &id, const Json &release);
string label(const string &id, const Json &release);
Json latest(const string &id, const Json &installed, const Fetch &metadata);
} // namespace sl::catalog
