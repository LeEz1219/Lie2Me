#include "attention_weights.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <fstream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

namespace sl::lips::weights {
namespace {
// Pinned LRS3_V_WER19.1 checkpoint. Storage records 604 through 764
// comprise the embedding, six Transformer blocks, final norm and projection.
// All shapes and offsets are fixed here. Never interpret archive metadata.
constexpr int depth = 768, vocabulary = 5049;
using Floats = std::vector<float>;

class Converter {
    std::ifstream input;
    std::ofstream output;
    std::stop_token stop;
    int record = 604;
    std::uint32_t tensors = 0;

    template<typename T> void number(T value) {
        output.write(reinterpret_cast<const char *>(&value), sizeof(value));
    }

    void name(const std::string &s) {
        number<std::uint16_t>(s.size() + 1);
        output.write(s.c_str(), s.size() + 1);
    }

    template<typename T> void tensor(const std::string &key, const std::vector<T> &v,
                                     std::initializer_list<int> shape) {
        ++tensors;
        name("decoder/" + key);
        number<std::uint8_t>(shape.size());
        size_t n = 1;
        for (int dim : shape) {
            number<std::uint32_t>(dim);
            n *= dim;
        }
        if (n != v.size())
            throw std::logic_error("Invalid visual decoder tensor shape.");
        // Binary format v6 data type tags for float32, int8, int32.
        number<std::uint8_t>(std::is_same_v<T, float> ? 0 : std::is_same_v<T, std::int8_t> ? 1 : 3);
        number<std::uint32_t>(n * sizeof(T));
        output.write(reinterpret_cast<const char *>(v.data()), n * sizeof(T));
    }

    void append(Floats &v, size_t count) {
        if (stop.stop_requested())
            throw std::runtime_error("Canceled.");
        // ZIP members are ordered lexicographically. Skip intervening
        // encoder tensors at each multiple of ten. Inside each group the
        // fixed-size descriptors plus alignment padding occupy 128 bytes.
        static constexpr std::array<std::uint32_t, 17> group = {
            0, 22596480, 34410752, 53321344, 65135616, 91113856, 95989504, 107803776,
            129070592, 138528640, 157421184, 169252864, 183425408, 207048448, 214150272,
            225964544, 244875136};
        if (record == 604 || record % 10 == 0)
            input.seekg(group.at(record / 10 - 60));
        else
            input.seekg(128, std::ios::cur);
        ++record;
        const auto first = v.size();
        v.resize(first + count);
        input.read(reinterpret_cast<char *>(v.data() + first), count * sizeof(float));
        for (size_t i = first; i < v.size(); ++i)
            if (!std::isfinite(v[i]) || std::abs(v[i]) > 500)
                throw std::runtime_error("Invalid visual decoder weight.");
    }

    void linear(const std::string &key, int rows = depth, int columns = depth, int parts = 1) {
        const int n = rows * parts;
        Floats w, bias, scale(n);
        w.reserve(size_t(n) * columns);
        for (int i = 0; i < parts; ++i) {
            append(w, rows * columns);
            if (key != "embeddings")
                append(bias, rows);
        }
        // Per-output-channel symmetric quantization. CTranslate2 stores
        // the multiplier used when mapping float values to signed bytes.
        std::vector<std::int8_t> quantized(w.size());
        for (int i = 0; i < n; ++i) {
            float peak = 0;
            const int end = (i + 1) * columns;
            for (int j = i * columns; j < end; ++j)
                peak = std::max(peak, std::abs(w[j]));
            scale[i] = peak > 0 ? 127.f / peak : 1.f;
            for (int j = i * columns; j < end; ++j)
                quantized[j] = std::int8_t(std::round(w[j] * scale[i]));
        }
        tensor(key + "/weight", quantized, {n, columns});
        tensor(key + "/weight_scale", scale, {n});
        if (!bias.empty())
            tensor(key + "/bias", bias, {n});
    }

    void norm(const std::string &key) {
        Floats gamma, beta;
        append(gamma, depth);
        append(beta, depth);
        tensor(key + "/gamma", gamma, {depth});
        tensor(key + "/beta", beta, {depth});
    }

    void positions() {
        // ESPnet interleaves sin/cos and starts at zero. Round before the
        // float cast so libm implementation noise does not change file hashes.
        Floats encodings(256 * depth);
        auto fixed = [](double v) { return float(std::lround(v * 1000000.) / 1000000.); };
        for (int i = 0; i < 256; ++i)
            for (int j = 0; j < depth; j += 2) {
                const double a = i * std::exp(-std::log(10000.) * j / depth);
                encodings[i * depth + j] = fixed(std::sin(a));
                encodings[i * depth + j + 1] = fixed(std::cos(a));
            }
        tensor("position_encodings/encodings", encodings, {256, depth});
    }

  public:
    Converter(const std::filesystem::path &slice, const std::filesystem::path &out, std::stop_token token)
        : input(slice, std::ios::binary), output(out, std::ios::binary), stop(token) {
        input.exceptions(std::ios::badbit | std::ios::failbit);
        output.exceptions(std::ios::badbit | std::ios::failbit);
    }

    void run() {
        number<std::uint32_t>(6);
        name("TransformerSpec");
        number<std::uint32_t>(7);
        const auto count = output.tellp();
        number<std::uint32_t>(0);
        tensor<std::int32_t>("num_heads", {12}, {});
        linear("embeddings", vocabulary);
        positions();
        for (int i = 0; i < 6; ++i) {
            auto prefix = "layer_" + std::to_string(i) + "/";
            linear(prefix + "self_attention/linear_0", depth, depth, 3);
            linear(prefix + "self_attention/linear_1");
            linear(prefix + "attention/linear_0");
            linear(prefix + "attention/linear_1", depth, depth, 2);
            linear(prefix + "attention/linear_2");
            linear(prefix + "ffn/linear_0", 4 * depth, depth);
            linear(prefix + "ffn/linear_1", depth, 4 * depth);
            norm(prefix + "self_attention/layer_norm");
            norm(prefix + "attention/layer_norm");
            norm(prefix + "ffn/layer_norm");
        }
        norm("layer_norm");
        linear("projection", vocabulary);
        if (record != 765 || input.tellg() != std::streamoff(length) || tensors != 171)
            throw std::logic_error("Unexpected visual decoder layout.");
        number<std::uint32_t>(0); // No aliases
        output.seekp(count);
        number(tensors);
        output.close();
    }
};
} // namespace

void convert(const std::filesystem::path &slice, const std::filesystem::path &out, std::stop_token stop) {
    if (std::endian::native != std::endian::little || sizeof(float) != 4 ||
        std::filesystem::file_size(slice) != length)
        throw std::runtime_error("Unsupported visual decoder data.");
    Converter(slice, out, stop).run();
}
} // namespace sl::lips::weights
