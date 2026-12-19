#include "model_catalog.hpp"
#include "fmae_weights.hpp"

namespace sl::catalog {
namespace {
constexpr const char manifest[] =
#include "model_files.inc"
;
const std::map<string, Files> &included() {
    static const auto packs = [] {
        std::map<string, Files> result;
        std::istringstream lines(manifest);
        string pack;
        Asset a;
        while (lines >> pack >> a.path >> a.bytes >> a.sha256 >> a.url)
            result[pack][a.path] = a;
        return result;
    }();
    return packs;
}
const string audioRepo = "Systran/faster-whisper-base";
const string lipsRepo = "eschmechel/auto-avsr-lrs3-vsr-int8-onnx";
const string expressionRepo = "forever208/FMAE-IAT";
const string expressionCheckpoint = "FMAE_RAFDB.pth";
const string expressionBaseline = "2026-01-29";
const std::map<string, string> generations{{"face_landmarker.task", "1683136941468629"},
                                            {"pose_landmarker_lite.task", "1682624738331272"}};
void require(bool ok) {
    if (!ok)
        throw runtime_error("This model release is incompatible with this version of Lie2Me.");
}
bool hex(const string &value, size_t length) {
    return value.size() == length && value.find_first_not_of("0123456789abcdef") == string::npos;
}
bool digits(const string &value) {
    return !value.empty() && value.find_first_not_of("0123456789") == string::npos;
}
string googleMetadata(const string &name) {
    const string path = name == "face_landmarker.task" ? "face_landmarker%2Fface_landmarker"
                                                       : "pose_landmarker%2Fpose_landmarker_lite";
    return "https://storage.googleapis.com/storage/v1/b/mediapipe-models/o/" + path +
           "%2Ffloat16%2Flatest%2F" + name;
}
string date(const string &stamp) {
    require(stamp.size() >= 10 && stamp[4] == '-' && stamp[7] == '-' &&
            digits(stamp.substr(0, 4) + stamp.substr(5, 2) + stamp.substr(8, 2)));
    return stamp.substr(0, 10);
}
const Json &sibling(const Json &info, const string &file) {
    for (const auto &f : info.at("siblings"))
        if (getstr(f, "rfilename") == file)
            return f;
    throw runtime_error("The publisher changed the model format. Your installed model is unchanged.");
}
} // namespace

Files files(const string &id, const Json &release) {
    auto result = included().at(id);
    require(release.is_object());
    if (id == "expression")
        result.at(expressionWeights).sourceSha256 = fmae::sourceHash;
    for (const auto &[name, item] : release.items()) {
        auto &a = result.at(name);
        require(item.at("size").is_number_unsigned());
        const auto n = item.at("size").get<uint64_t>();
        const auto digest = getstr(item, "sha256");
        require(n > 0 && n <= a.bytes * 2 && date(getstr(item, "date")) == getstr(item, "date"));
        if (id == "expression") {
            const string revision = getstr(item, "revision");
            const string source = getstr(item, "source_sha256");
            require(name == expressionWeights && n == a.bytes && hex(revision, 40) && hex(source, 64) &&
                    source != fmae::sourceHash && getstr(item, "date") >= expressionBaseline &&
                    (digest.empty() || hex(digest, 64)));
            a.url = "https://huggingface.co/" + expressionRepo + "/resolve/" + revision +
                    "/" + expressionCheckpoint;
            a.sourceSha256 = source;
        } else if (id == "vision") {
            auto gen = getstr(item, "generation");
            // Only the two MediaPipe graphs have publisher generations.
            require(generations.contains(name) && gen.size() == 16 && digits(gen) && gen > generations.at(name));
            a.md5 = getstr(item, "md5");
            require(a.md5.size() == 24 && (digest.empty() || hex(digest, 64)));
            a.url = googleMetadata(name) + "?alt=media&generation=" + gen;
        } else {
            const bool audio = id == "audio";
            const auto revision = getstr(item, "revision");
            require(name == (audio ? audioWeights : lipWeights) && hex(revision, 40) && hex(digest, 64));
            require(n <= (audio ? 200000000u : 210000000u));
            a.url = "https://huggingface.co/" + (audio ? audioRepo : lipsRepo) +
                    "/resolve/" + revision + "/" + fs::path(name).filename().string();
            if (audio) {
                auto &record = result.at("whisper/revision.txt");
                record.sha256 = hash("base " + revision + "\n");
            }
        }
        a.bytes = n;
        a.sha256 = digest;
    }
    return result;
}

string label(const string &id, const Json &release) {
    string stamp;
    for (const auto &entry : release)
        stamp = std::max(stamp, getstr(entry, "date"));
    if (id == "vision")
        return "MediaPipe + MobileFaceNet · " + (stamp.empty() ? "v1" : stamp);
    if (id == "expression")
        return "RAF-DB · " + (stamp.empty() ? expressionBaseline : stamp);
    if (id == "audio")
        return "Whisper Base · " + (stamp.empty() ? string("Silero 6.2") : stamp);
    return "Auto-AVSR · " + (stamp.empty() ? string("2026.10") : stamp);
}

Json latest(const string &id, const Json &installed, const Fetch &metadata) {
    Json release = installed;
    if (id == "expression") {
        const auto info = metadata("https://huggingface.co/api/models/" + expressionRepo + "?blobs=true");
        require(getstr(info, "id") == expressionRepo);
        const auto &weights = sibling(info, expressionCheckpoint);
        const auto digest = getstr(weights.at("lfs"), "sha256");
        require(hex(digest, 64) && weights.at("size").is_number_unsigned());
        if (weights.at("size") != fmae::sourceBytes ||
            weights.at("lfs").value("size", fmae::sourceBytes) != fmae::sourceBytes)
            throw RequiresAppUpdate("The publisher's new FMAE model needs a compatible Lie2Me release.");
        const auto current = files(id, installed).at(expressionWeights);
        if (digest == current.sourceSha256 || digest == fmae::sourceHash)
            return installed;
        const string stamp = date(getstr(info, "lastModified"));
        const string revision = getstr(info, "sha");
        const string previous = installed.contains(expressionWeights)
                                    ? getstr(installed.at(expressionWeights), "date") : expressionBaseline;
        require(stamp >= previous && current.url.find("/resolve/" + revision + "/") == string::npos);
        // The publisher supplies the source hash. The native converter must
        // still validate the exact tensor schema before we record an output hash.
        release[expressionWeights] = {{"revision", revision}, {"source_sha256", digest},
                                      {"size", current.bytes}, {"date", stamp}};
    } else if (id == "vision") {
        for (const auto &[name, baseline] : generations) {
            const auto info = metadata(googleMetadata(name));
            const auto generation = getstr(info, "generation");
            require(generation.size() == 16 && digits(generation));
            if (generation <= (installed.contains(name) ? getstr(installed.at(name), "generation") : baseline))
                continue;
            auto size = getstr(info, "size");
            require(digits(size) && size.size() < 10);
            release[name] = {{"generation", generation}, {"size", std::stoull(size)},
                             {"date", date(getstr(info, "updated"))}, {"md5", getstr(info, "md5Hash")}};
        }
    } else {
        const bool audio = id == "audio";
        const string &repo = audio ? audioRepo : lipsRepo;
        const string &key = audio ? audioWeights : lipWeights;
        const auto info = metadata("https://huggingface.co/api/models/" + repo + "?blobs=true");
        const auto filename = fs::path(key).filename().string();
        const auto &weights = sibling(info, filename);
        const auto digest = getstr(weights.at("lfs"), "sha256");
        require(getstr(info, "id") == repo && hex(digest, 64));
        auto current = files(id, installed).at(key);
        if (digest == current.sha256)
            return installed; // Changes to documentation do not constitute an update.
        // Only a drop-in replacement is supported. An incompatible vocabulary,
        // preprocessing or decoder must be published with a new app build.
        if (audio) {
            require(getstr(sibling(info, "config.json"), "blobId") == "867cf1a0fece1394e01d55e287ba2f09a577c046");
            require(getstr(sibling(info, "tokenizer.json"), "blobId") == "7818adb6de9fa3064d3ff81226fdd675be1f6344");
            require(getstr(sibling(info, "vocabulary.txt"), "blobId") == "c9074644d9d1205686f16d411564729461324b75");
        } else {
            require(getstr(sibling(info, "tokens.json"), "blobId") == "d8b1a791d149559afe4b8bb5ccb68947539bbd6f");
        }
        const string stamp = date(getstr(info, "lastModified"));
        const string previous = installed.contains(key) ? getstr(installed.at(key), "date")
                                                       : (audio ? "2023-11-23" : "2026-10-04");
        require(stamp >= previous);
        release[key] = {{"revision", getstr(info, "sha")}, {"sha256", digest},
                        {"size", weights.at("size")}, {"date", stamp}};
    }
    files(id, release); // Validate bounds, paths and revision formats before offering an update.
    return release;
}
} // namespace sl::catalog
