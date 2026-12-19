#include "fmae_weights.hpp"
#include <algorithm>
#include <openssl/evp.h>
#include <array>
#include <bit>
#include <cmath>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace sl::fmae {
namespace {
static_assert(std::endian::native == std::endian::little && sizeof(float) == 4);
void check(bool ok) {
    if (!ok) throw std::runtime_error("Incompatible FMAE ViT-Large checkpoint.");
}
using Bytes = std::vector<unsigned char>;
unsigned u16(const Bytes& v, size_t i) { return v.at(i) | (unsigned(v.at(i+1)) << 8); }
unsigned u32(const Bytes& v, size_t i) { return u16(v,i) | (u16(v,i+2) << 16); }

// Only accept the layout used by the official RAF-DB release. Match the
// serialized metadata as opaque bytes. It defines all tensor names, shapes,
// strides and storage IDs. Never unpickle or extract archive paths.
constexpr char metadataHash[] = "a95bd6b6e8f4b7eeaa8acbe85b991541d249cbdad94137cdba6b520bded8aaa8";
constexpr size_t directory = 3644038674ULL;
constexpr size_t count = 298;
constexpr size_t elements(size_t id) {
    constexpr size_t d = 1024;
    constexpr size_t first[]{d, 197*d, d*768, d};
    constexpr size_t block[]{d, d, 3*d*d, 3*d, d*d, d, d, d, 4*d*d, 4*d, 4*d*d, d};
    constexpr size_t last[]{0, 0, d, d, 7*d, 7};
    if (id < 4) return first[id];
    if (id < 292) return block[(id-4)%12];
    return last[id-292]; // Omit the unused ImageNet head.
}

std::array<uint64_t, count> positions(std::ifstream& in) {
    auto read = [&](uint64_t at, size_t n) {
        Bytes bytes(n);
        in.seekg(at);
        in.read(reinterpret_cast<char*>(bytes.data()), n);
        return bytes;
    };
    const auto meta = read(64, 119577);
    unsigned char hash[32];
    check(EVP_Digest(meta.data(), meta.size(), hash, nullptr, EVP_sha256(), nullptr) == 1);
    std::string digest;
    for (auto byte : hash) {
        constexpr char hex[] = "0123456789abcdef";
        digest += hex[byte >> 4];
        digest += hex[byte & 15];
    }
    check(digest == metadataHash);
    const auto entries = read(directory, 55193);
    std::array<uint64_t, count> locations{};
    for (size_t p = 0; p < entries.size();) {
        check(u32(entries,p) == 0x02014b50);
        const size_t length = u16(entries,p+28);
        const size_t next = p+46+length+u16(entries,p+30)+u16(entries,p+32);
        check(next <= entries.size());
        std::string name(reinterpret_cast<const char*>(&entries[p+46]),length);
        if (name.starts_with("archive/data/")) {
            auto key = name.substr(13);
            check(!key.empty() && key.size() <= 3 && key.find_first_not_of("0123456789") == std::string::npos);
            const size_t id = std::stoul(key);
            if (id < count && elements(id)) {
                const size_t bytes = elements(id)*sizeof(float);
                check(!locations[id] && !u16(entries,p+10) && u32(entries,p+20) == bytes &&
                      u32(entries,p+24) == bytes);
                const uint64_t at = u32(entries,p+42);
                check(at > meta.size() && at+30+length+bytes <= directory);
                const auto local = read(at,30+length);
                check(u32(local,0) == 0x04034b50 && u16(local,26) == length && !u16(local,8) &&
                      std::equal(name.begin(),name.end(),local.begin()+30));
                locations[id] = at+30+length+u16(local,28);
                check(locations[id]+bytes <= directory);
            }
        }
        p = next;
    }
    return locations;
}
} // namespace

void convert(const std::filesystem::path& source, const std::filesystem::path& dest,
             std::stop_token stop) {
    check(std::filesystem::file_size(source) == sourceBytes);
    std::ifstream in(source, std::ios::binary);
    in.exceptions(std::ios::badbit | std::ios::failbit);
    const auto offsets = positions(in);
    std::ofstream out(dest, std::ios::binary);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    std::vector<float> chunk(256*1024);
    for (size_t i = 0; i < offsets.size(); ++i) {
        auto remaining = elements(i);
        if (!remaining) continue;
        check(offsets[i] != 0);
        in.seekg(offsets[i]);
        while (remaining) {
            if (stop.stop_requested()) throw std::runtime_error("Canceled.");
            const size_t n = std::min(remaining, chunk.size());
            in.read(reinterpret_cast<char*>(chunk.data()), n*sizeof(float));
            for (size_t j = 0; j < n; ++j)
                check(std::isfinite(chunk[j]) && std::abs(chunk[j]) < 10000);
            out.write(reinterpret_cast<const char*>(chunk.data()), n*sizeof(float));
            remaining -= n;
        }
    }
    check(out.tellp() == std::streampos(weightBytes));
    out.close();
}
} // namespace sl::fmae
