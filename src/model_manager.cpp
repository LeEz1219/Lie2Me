#include "model_manager.hpp"
#include "model_catalog.hpp"
#include "audio.hpp"
#include "attention_weights.hpp"
#include "fmae.hpp"
#include "fmae_weights.hpp"
#include "lips.hpp"
#include "vision.hpp"
#include "settings.hpp"
#include <array>
#include <cstdlib>
#include <openssl/evp.h>
#include <string_view>
#ifndef _WIN32
#include <sys/stat.h>
#endif

namespace sl {
namespace {
using catalog::Asset;
using catalog::Files;

void checkpoint(std::stop_token token) {
    if (token.stop_requested())
        throw runtime_error("Canceled.");
}

// Hash a stream without loading a whole model into memory. Google identifies
// objects by immutable generation plus MD5. Record SHA-256 locally as well.
string checksum(const fs::path &path, const Asset &file, std::stop_token stop) {
    std::error_code ec;
    if (!fs::is_regular_file(path, ec) || fs::file_size(path, ec) != file.bytes)
        return {};
    std::ifstream in(path, std::ios::binary);
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> digest(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    if (!digest || !EVP_DigestInit_ex(digest.get(), EVP_sha256(), nullptr))
        throw runtime_error("Couldn’t verify model files.");
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> md5(nullptr, EVP_MD_CTX_free);
    if (!file.md5.empty()) {
        md5.reset(EVP_MD_CTX_new());
        if (!md5 || !EVP_DigestInit_ex(md5.get(), EVP_md5(), nullptr))
            throw runtime_error("Couldn’t verify model files.");
    }
    std::array<unsigned char, 128 * 1024> buffer;
    uint64_t total = 0;
    while (in) {
        checkpoint(stop);
        in.read(reinterpret_cast<char *>(buffer.data()), buffer.size());
        total += in.gcount();
        if (total > file.bytes)
            return {};
        if (!EVP_DigestUpdate(digest.get(), buffer.data(), in.gcount()))
            throw runtime_error("Couldn’t verify model files.");
        if (md5 && !EVP_DigestUpdate(md5.get(), buffer.data(), in.gcount()))
            throw runtime_error("Couldn’t verify model files.");
    }
    if (!in.eof() || total != file.bytes)
        return {};
    if (md5) {
        unsigned size = 0;
        unsigned char expected[25]{};
        if (!EVP_DigestFinal_ex(md5.get(), buffer.data(), &size) || size != 16 ||
            EVP_EncodeBlock(expected, buffer.data(), int(size)) != 24 ||
            file.md5 != reinterpret_cast<const char *>(expected))
            return {};
    }
    std::array<unsigned char, 32> shaBytes{};
    if (!EVP_DigestFinal_ex(digest.get(), shaBytes.data(), nullptr))
        throw runtime_error("Couldn’t verify model files.");
    string sha;
    for (auto byte : shaBytes) {
        constexpr char hex[] = "0123456789abcdef";
        sha += hex[byte >> 4];
        sha += hex[byte & 15];
    }
    return sha;
}

string verified(const fs::path &path, const Asset &file, std::stop_token stop = {}) {
    if (file.sha256.empty() && file.md5.empty())
        return {};
    const auto sha = checksum(path, file, stop);
    return file.sha256.empty() || sha == file.sha256 ? sha : string{};
}

// Hashing every installed model takes seconds. Remember each result with the
// file's identity, and hash again as soon as any part of that changes.
class Checks {
    fs::path file;
    Json rows = Json::object(), used = Json::object();
    mutable std::mutex mutex;
    static constexpr double week = 7 * 86400.;

    static string identity(const fs::path &path) {
#ifdef _WIN32
        std::error_code ec;
        const auto size = fs::file_size(path, ec);
        const auto time = ec ? fs::file_time_type{} : fs::last_write_time(path, ec);
        return ec ? "" : std::to_string(size) + ":" + std::to_string(time.time_since_epoch().count());
#else
        // The change time also moves when a copy restores the modified time.
        struct stat s{};
        if (stat(path.c_str(), &s))
            return {};
#ifdef __APPLE__
        const auto m = s.st_mtimespec, c = s.st_ctimespec;
#else
        const auto m = s.st_mtim, c = s.st_ctim;
#endif
        string id;
        for (long long part : {(long long)s.st_dev, (long long)s.st_ino, (long long)s.st_size, (long long)m.tv_sec,
                               (long long)m.tv_nsec, (long long)c.tv_sec, (long long)c.tv_nsec})
            id += std::to_string(part) + ":";
        return id;
#endif
    }

  public:
    explicit Checks(fs::path path) : file(std::move(path)) {
        std::ifstream in(file);
        if (in)
            rows = Json::parse(in, nullptr, false);
        if (!rows.is_object())
            rows = Json::object();
    }
    // Hashes the file unless this exact file was hashed within the week, or
    // whenever if any earlier result will do.
    string checksum(const fs::path &path, const Asset &asset, std::stop_token stop, bool anyAge) {
        const auto key = pathUtf8(path), id = identity(path);
        {
            std::lock_guard lock(mutex);
            const auto &row = rows.contains(key) ? rows[key] : used[key];
            if (!id.empty() && getstr(row, "id") == id && getstr(row, "sha256").size() == 64) {
                const double age = epoch() - (row.contains("at") && row["at"].is_number() ? row["at"].get<double>() : 0.);
                if (anyAge || (age >= 0 && age < week)) {
                    const string sha = row["sha256"];
                    used[key] = Json(row);
                    return sha;
                }
            }
        }
        const auto sha = sl::checksum(path, asset, stop);
        std::lock_guard lock(mutex);
        rows.erase(key);
        used.erase(key);
        if (!sha.empty() && identity(path) == id)
            used[key] = {{"id", id}, {"sha256", sha}, {"at", rnd(epoch(), 0)}};
        return sha;
    }
    void save() const {
        std::lock_guard lock(mutex);
        try {
            write_private(file, dump(used));
        } catch (const std::exception &) {
            // The next start only takes longer.
        }
    }
};

struct Track {
    string id;
    fs::path root;
    string folder;
    Json installed = Json::object(), offered = Json::object();
    bool enabled = true, ready = false, partial = false, legacy = false;

    string action() const {
        if (!ready)
            return partial ? "repair" : "install";
        return legacy || installed != offered ? "update" : "reinstall";
    }
    static uint64_t total(const Files &files) {
        uint64_t bytes = 0;
        for (const auto &[_, asset] : files)
            bytes += asset.bytes;
        return bytes;
    }
    Json status() const {
        auto version = legacy ? "Whisper Base · Silero 6.0" : catalog::label(id, installed);
        Json result = {{"enabled", enabled}, {"ready", ready}, {"version", ready ? version : ""},
                       {"available", catalog::label(id, offered)}, {"action", action()},
                       {"size", total(catalog::files(id, offered))}};
        if (id == "expression" && (!ready || action() == "update"))
            result["download_size"] = fmae::sourceBytes;
        return result;
    }
    // Without earlier checks every file is read in full.
    void inspect(std::stop_token stop = {}, Checks *checks = nullptr, bool anyAge = false) {
        auto valid = [&](const fs::path &path, const Asset &file) {
            if (!checks || file.sha256.empty() || !file.md5.empty())
                return !verified(path, file, stop).empty();
            std::error_code ec;
            return fs::is_regular_file(path, ec) && fs::file_size(path, ec) == file.bytes &&
                   checks->checksum(path, file, stop, anyAge) == file.sha256;
        };
        ready = true;
        partial = legacy = false;
        std::error_code ec;
        for (auto &[path, a] : catalog::files(id, installed)) {
            checkpoint(stop);
            partial |= fs::exists(root / path, ec);
            if (valid(root / path, a))
                continue;
            // Recognize the prior release without ever treating unknown files as usable.
            if (path == "silero_vad_v6.onnx") {
                a.bytes = 1245151;
                a.sha256 = "4cbf549b8326f60f80f2536d9eefeb450a9abe83365a098031c89719f1be17d2";
                legacy = valid(root / path, a);
                if (legacy)
                    continue;
            }
            ready = false;
        }
        if (id == "audio" && fs::exists(root / "whisper/.incomplete", ec))
            ready = false;
    }
};
using Tracks = std::map<string, Track>;

// A staging directory becomes visible only when the atomic profile write
// selects it. Even a canceled transfer can never overwrite the live model.
constexpr auto unfinished = ".unfinished";
struct Stage {
    fs::path path;
    bool keep = false;
    explicit Stage(const fs::path &dir) : path(dir / uuid()) {
        fs::create_directories(dir);
        if (!fs::create_directory(path))
            throw runtime_error("Could not create space for the model.");
        std::ofstream(path / unfinished).flush(); // Lets a later start tidy up after a crash.
    }
    void complete() const {
        std::error_code ec;
        fs::remove(path / unfinished, ec);
    }
    ~Stage() {
        std::error_code ec;
        if (!keep)
            fs::remove_all(path, ec);
    }
};

// Older private vision packs only contain face and pose graphs. Add the new
// bundled classifier without replacing either update or editing its receipt.
// Only link a complete, verified copy into an otherwise valid private pack.
void completeVisionPack(const Track &track, const fs::path &bundled) {
    const auto store = track.root.parent_path();
    const auto target = track.root / "expression.onnx";
    std::error_code ec;
    if (fs::symlink_status(target, ec).type() != fs::file_type::not_found ||
        !fs::is_directory(fs::symlink_status(store, ec)) || !fs::is_directory(fs::symlink_status(track.root, ec)))
        return;
    const auto files = catalog::files(track.id, track.installed);
    for (const auto &[path, file] : files) {
        const auto source = (path == "expression.onnx" ? bundled : track.root) / path;
        if (verified(source, file).empty())
            return;
    }
    try {
        Stage stage(store);
        const auto copy = stage.path / "expression.onnx";
        fs::copy_file(bundled / "expression.onnx", copy);
        if (!verified(copy, files.at("expression.onnx")).empty())
            fs::create_hard_link(copy, target); // Fails if another instance got here first.
    } catch (const fs::filesystem_error &) {
        // The normal inspection below offers Repair for incomplete packs.
    }
}

void testModel(const string &id, const fs::path &path, const Files &files, Processor processor) {
    try {
        if (id == "vision") {
            Vision vision(path);
            vision.process(Frame{64, 64, vector<uint8_t>(64 * 64 * 3)});
        } else if (id == "expression") {
            fmae::testModel(path / catalog::expressionWeights, processor);
        } else if (id == "lips") {
            lips::VisualSpeech reader(path, files.at(catalog::lipWeights).sha256, lips::defaultWidth);
            reader.predict(vector<lips::Mouth>(18));
        } else {
            EnglishASR decoder(path, false, processor);
            SpeechWindows detector(path, false, true);
            detector.push({0, vector<int16_t>(1600)});
            if (!detector.gate_error.empty())
                throw runtime_error("Invalid speech detector");
        }
    } catch (...) {
        throw runtime_error("This model couldn’t run on this computer. The previous files are unchanged.");
    }
}
} // namespace

struct ModelManager::Impl {
    fs::path bundled, selected, store, preferences;
    Checks checks;
    Download download;
    Tracks tracks;
    std::mutex mutex;
    bool busy = false;
    Json job{{"progress", 0}, {"message", ""}, {"error", false}, {"action", ""}, {"id", ""}};
    std::jthread worker, auditor; // Stop and join before destroying any worker state.

    Impl(fs::path app, fs::path models, const fs::path &home, Download fetch)
        : bundled(std::move(app)), selected(std::move(models)), store(home / "model-packs"),
          preferences(home / "models.json"), checks(home / "model-checks.json"), download(std::move(fetch)) {
        std::ifstream in(preferences);
        Json saved = in ? Json::parse(in, nullptr, false) : Json::object();
        for (const string id : {"vision", "expression", "audio", "lips"}) {
            auto &t = tracks[id];
            t.id = id;
            t.root = selected;
            if (saved.contains(id)) {
                const auto &entry = saved.at(id);
                if (entry.contains("enabled") && entry.at("enabled").is_boolean())
                    t.enabled = entry.at("enabled");
                auto folder = getstr(entry, "folder");
                if (folder.size() == 32 && folder.find_first_not_of("0123456789abcdef") == string::npos) {
                    try {
                        auto release = entry.at("release");
                        const auto expected = catalog::files(id, release);
                        for (const auto &[_, a] : expected)
                            if (a.sha256.empty())
                                throw runtime_error("Invalid model receipt.");
                        t.installed = t.offered = release;
                        t.folder = folder;
                        t.root = store / folder;
                    } catch (const std::exception &) {
                        // An invalid receipt can never supply a URL or path.
                    }
                }
            }
            if (id == "vision" && !t.folder.empty())
                completeVisionPack(t, bundled);
            t.inspect({}, &checks, true);
        }
        checks.save();
    }

    // Read the installed files in full again once a week, behind the open
    // window. This finds disk damage that leaves a file's dates unchanged.
    void audit(std::stop_token stop) {
        Tracks copy;
        {
            std::lock_guard lock(mutex);
            copy = tracks;
        }
        try {
            for (auto &[id, t] : copy) {
                const bool before = t.ready;
                t.inspect(stop, &checks);
                std::lock_guard lock(mutex);
                auto &current = tracks.at(id);
                if (before && !t.ready && !busy && current.root == t.root && current.installed == t.installed) {
                    current = t;
                    job = {{"id", id}, {"action", "check"}, {"error", true}, {"progress", 0},
                           {"message", "A model file was damaged on disk. Choose Repair in Model setup."}};
                }
            }
            checks.save();
        } catch (const std::exception &) {
            // Stopped with the app, or unreadable. The next start checks again.
        }
    }

    // Remove what an interrupted installation left behind. Only the owner of
    // the profile may do this, since another window could be downloading.
    void tidy() const {
        std::error_code ec;
        if (!fs::is_directory(fs::symlink_status(store, ec)))
            return;
        std::ifstream in(preferences);
        const Json saved = in ? Json::parse(in, nullptr, false) : Json();
        std::set<string> selectedPacks;
        if (saved.is_object())
            for (const auto &entry : saved)
                if (entry.is_object())
                    selectedPacks.insert(getstr(entry, "folder"));
        for (const auto &entry : fs::directory_iterator(store, ec)) {
            const auto name = pathUtf8(entry.path().filename());
            if (name.size() != 32 || name.find_first_not_of("0123456789abcdef") != string::npos ||
                selectedPacks.contains(name) || !fs::is_directory(entry.symlink_status(ec)))
                continue;
            // Earlier versions left no marker. With unreadable settings, a
            // complete pack could still be the one in use.
            if (saved.is_object() || fs::exists(entry.path() / unfinished, ec) ||
                fs::exists(entry.path() / "FMAE_RAFDB.part", ec))
                fs::remove_all(entry.path(), ec);
        }
    }

    void save(const Tracks &snapshot) const {
        Json data = Json::object();
        for (const auto &[id, t] : snapshot)
            data[id] = {{"enabled", t.enabled}, {"folder", t.folder}, {"release", t.installed}};
        try {
            write_private(preferences, dump(data));
        } catch (const std::exception &) {
            throw runtime_error("Couldn’t save model settings. Check your free disk space and try again.");
        }
    }

    // Only delete known files of the replaced model, never a user-supplied directory.
    void retire(const Track &old) const {
        if (old.folder.empty())
            return;
        std::error_code ec;
        if (fs::is_symlink(old.root, ec) || fs::is_symlink(store, ec))
            return;
        for (const auto &[path, _] : catalog::files(old.id, old.installed)) {
            const auto target = old.root / path;
            if (fs::is_symlink(target.parent_path(), ec))
                continue;
            fs::remove(target, ec);
            if (target.parent_path() != old.root)
                fs::remove(target.parent_path(), ec);
        }
        fs::remove(old.root, ec);
    }

    Json status() const {
        Json rows = Json::object();
        for (const auto &[id, t] : tracks)
            rows[id] = t.status();
        return {{"items", rows}, {"busy", busy}, {"job", job}};
    }
    void progress(int value, const string &message) {
        std::lock_guard lock(mutex);
        job["progress"] = value;
        job["message"] = message;
    }
    string check(Tracks &next, std::stop_token stop) {
        Stage temp(store);
        int count = 0;
        bool failed = false, repairs = false, updates = false;
        string compatibility;
        for (auto &[id, t] : next) {
            t.inspect(stop);
            repairs |= !t.ready && (id != "expression" || t.partial || !t.folder.empty());
            try {
                t.offered = catalog::latest(id, t.installed, [&](const string &url) {
                    checkpoint(stop);
                    progress(10 + count * 20, "Checking for updates…");
                    auto metadata = temp.path / ("metadata-" + std::to_string(count++));
                    download(url, metadata, 512 * 1024, stop, {}, 0);
                    return Json::parse(read(metadata));
                });
            } catch (const catalog::RequiresAppUpdate &e) {
                t.offered = t.installed;
                compatibility = e.what();
            } catch (const std::exception &) {
                checkpoint(stop);
                failed = true;
            }
            updates |= t.action() == "update";
        }
        checkpoint(stop);
        if (!compatibility.empty() && (failed || updates || repairs))
            compatibility += " ";
        if (failed) {
            std::lock_guard lock(mutex);
            job["error"] = true;
            return compatibility + "Some updates couldn’t be checked. Your models are unchanged. Try again later.";
        }
        if (updates)
            return compatibility + "Updates are available. Choose Update next to a model.";
        if (repairs)
            return compatibility + "Some models need attention. Choose Install or Repair below.";
        return compatibility.empty() ? "Installed models are up to date." : compatibility;
    }

    void restoreExpression(const Asset &target, const fs::path &out, std::stop_token stop) {
        // The source includes optimizer state. Only keep the verified inference
        // weights after conversion. Neither the checkpoint nor its pickle is executed.
        const auto source = out.parent_path() / "FMAE_RAFDB.part";
        if (fs::space(out.parent_path()).available < fmae::sourceBytes + target.bytes + 4194304)
            throw runtime_error("There isn’t enough space for FMAE. Free some disk space and try again.");
        progress(0, "Downloading FMAE ViT-Large…");
        int reported = 0;
        download(target.url, source, fmae::sourceBytes, stop, [&](uint64_t n) {
            const int percent = int(70 * n / fmae::sourceBytes);
            if (percent != reported) {
                reported = percent;
                progress(percent, "Downloading FMAE ViT-Large…");
            }
        }, 0);
        progress(71, "Verifying the FMAE checkpoint…");
        if (verified(source, Asset{"", target.sourceSha256, "", fmae::sourceBytes, {}}, stop).empty())
            throw runtime_error("The FMAE checkpoint didn’t pass verification. Please retry the download.");
        checkpoint(stop);
        progress(75, "Preparing FMAE inference weights…");
        fmae::convert(source, out, stop);
        fs::remove(source);
        progress(85, "Verifying the prepared model…");
    }

    bool install(Tracks &next, const string &id, std::stop_token stop) {
        auto &t = next.at(id);
        const Track previous = t;
        // Repair returns a broken user update to the known working model.
        // An optional newer release can be selected again after a fresh check.
        const bool restoring = !t.ready && !t.installed.empty();
        if (!t.ready)
            t.offered = Json::object();
        auto files = catalog::files(id, t.offered);
        Stage stage(store);
        const auto total = Track::total(files);
        // Avoid duplicating the entire bundled ViT just to test a reinstall.
        const bool canTestBundle = id == "expression" && t.offered.empty() && selected == bundled;
        if (!canTestBundle && fs::space(store).available < total + 4194304)
            throw runtime_error("There isn’t enough disk space. Free some space and try again.");
        bool fromBundle = t.offered.empty() && (id != "audio" || !fs::exists(bundled / "whisper/.incomplete"));
        uint64_t done = 0;
        for (auto &[path, a] : files) {
            checkpoint(stop);
            auto out = stage.path / path;
            fs::create_directories(out.parent_path());
            progress(int(85 * done / total), "Preparing model files…");
            const auto started = now();
            if (!verified(bundled / path, a, stop).empty()) {
                if (canTestBundle) {
                    if (auto trace = std::getenv("LIE2ME_MODEL_DIAGNOSTICS"); trace && std::string_view(trace) == "1")
                        std::cerr << "FMAE bundled weights verified in " << str(now() - started) << "s\n";
                    continue;
                }
                fs::copy_file(bundled / path, out);
            } else {
                fromBundle = false;
                if (a.url == "revision") {
                    const auto &url = files.at(catalog::audioWeights).url;
                    write_private(out, "base " + url.substr(url.find("/resolve/") + 9, 40) + "\n");
                } else if (previous.root != bundled && !verified(previous.root / path, a, stop).empty()) {
                    fs::copy_file(previous.root / path, out);
                } else if (id == "expression") {
                    restoreExpression(a, out, stop);
                    // The bundled release has a known output digest. Only a fresh
                    // conversion of a verified update can establish a new digest.
                    if (a.sha256.empty()) {
                        a.sha256 = checksum(out, a, stop);
                        if (a.sha256.empty())
                            throw runtime_error("The converted FMAE weights have an unexpected size.");
                        t.offered.at(path)["sha256"] = a.sha256;
                        done += a.bytes;
                        continue;
                    }
                } else if (path == lips::weights::file) {
                    // Only reached when neither the bundle nor an installed
                    // copy has the pinned decoder. Never download the rest
                    // of the training checkpoint or execute a pickle.
                    using namespace lips::weights;
                    if (fs::space(store).available < length + total - done + 4194304)
                        throw runtime_error("There isn’t enough space to repair lip reading.");
                    const auto slice = stage.path / "decoder.part";
                    download(a.url, slice, length, stop, [&](uint64_t n) {
                        progress(int(85 * (done + a.bytes * n / length) / total), "Restoring lip reading…");
                    }, start);
                    if (verified(slice, Asset{"", digest, "", length, {}}, stop).empty())
                        throw runtime_error("The visual decoder download failed verification.");
                    convert(slice, out, stop);
                    fs::remove(slice);
                } else {
                    progress(int(85 * done / total), "Downloading model files…");
                    download(a.url, out, a.bytes, stop, [&](uint64_t bytes) {
                        progress(int(85 * (done + bytes) / total), "Downloading model files…");
                    }, 0);
                }
            }
            const string sha = verified(out, a, stop);
            if (sha.empty())
                throw runtime_error("A file didn’t pass verification. Please retry the installation.");
            if (a.sha256.empty()) {
                t.offered.at(path)["sha256"] = sha;
                a.sha256 = sha;
            }
            done += a.bytes;
        }
        checkpoint(stop);
        progress(90, "Testing the model…");
        testModel(id, canTestBundle && fromBundle ? bundled : stage.path, files,
                  settings::processor(preferences.parent_path() / "settings.json"));
        checkpoint(stop);
        // No permanent duplicate for a model already supplied by this build.
        if (fromBundle && selected == bundled) {
            t.root = bundled;
            t.folder.clear();
        } else {
            t.root = stage.path;
            t.folder = stage.path.filename().string();
        }
        t.installed = t.offered;
        t.ready = t.partial = true;
        t.legacy = false;
        stage.complete();
        save(next);
        stage.keep = !t.folder.empty();
        retire(previous);
        return restoring;
    }

    void run(Tracks next, const string &id, const string &action, std::stop_token stop) {
        try {
            string message;
            if (action == "check")
                message = check(next, stop);
            else {
                const bool restored = install(next, id, stop);
                message = restored ? "Restored the included model." : action == "update" ? "Model updated." : action == "repair" ? "Model repaired." :
                          action == "install" ? "Model installed." : "Model reinstalled.";
            }
            std::lock_guard lock(mutex);
            tracks = std::move(next);
            job["progress"] = 100;
            job["message"] = message;
            busy = false;
        } catch (const std::exception &e) {
            std::lock_guard lock(mutex);
            job["error"] = !stop.stop_requested();
            job["progress"] = 0;
            job["message"] = stop.stop_requested() ? "Canceled. Your models are unchanged." :
                              dynamic_cast<const fs::filesystem_error *>(&e)
                                  ? "Couldn’t save the model. Check your disk space and try again." : e.what();
            busy = false;
        }
    }
    Json action(const string &key, const Json &req) {
        std::lock_guard lock(mutex);
        if (key == "modelStatus")
            return status();
        if (key == "modelCancel") {
            if (busy)
                worker.request_stop();
            return status();
        }
        if (busy)
            throw runtime_error("Wait for the current model task to finish.");
        const string id = getstr(req, "id"), op = getstr(req, "action");
        if (key == "modelToggle" && tracks.contains(id) && tracks.at(id).ready &&
            req.contains("enabled") && req.at("enabled").is_boolean()) {
            auto next = tracks;
            next.at(id).enabled = req.at("enabled");
            save(next);
            tracks = std::move(next);
            job["message"] = "";
            job["error"] = false;
            return status();
        }
        if (key != "modelAction" || !(op == "check" ? id.empty() :
                                     tracks.contains(id) && tracks.at(id).action() == op))
            throw runtime_error("This model action is unavailable.");
        job = {{"id", id}, {"action", op}, {"error", false}, {"progress", 0},
               {"message", op == "check" ? "Checking for updates…" : "Preparing model files…"}};
        worker = std::jthread([this, next = tracks, id, op](std::stop_token stop) mutable {
            run(std::move(next), id, op, stop);
        });
        busy = true;
        return status();
    }
};

ModelManager::ModelManager(fs::path bundled, fs::path selected, fs::path home, Download transfer)
    : impl(std::make_unique<Impl>(std::move(bundled), std::move(selected), home, std::move(transfer))) {}
ModelManager::~ModelManager() = default;
void ModelManager::maintain() {
    impl->tidy();
    // Not through this->impl. libc++ clears that pointer before it destroys the
    // state, while the thread may still be starting.
    impl->auditor = std::jthread([state = impl.get()](std::stop_token stop) { state->audit(stop); });
}
Json ModelManager::action(const string &key, const Json &request) {
    return impl->action(key, request);
}
void ModelManager::configure(Options &options) const {
    std::lock_guard lock(impl->mutex);
    if (impl->busy)
        throw runtime_error("Finish the model task before starting a session.");
    options.processor = settings::processor(impl->preferences.parent_path() / "settings.json");
    for (const auto &[id, t] : impl->tracks) {
        if (!t.enabled || !t.ready)
            options.enabled.erase(id);
        options.modelRoots[id] = t.root;
        if (id == "audio")
            options.vadAvailable = t.ready;
        if (id == "lips" && t.ready)
            options.lipWeightsHash = catalog::files(id, t.installed).at(catalog::lipWeights).sha256;
    }
    if (!options.enabled.contains("vision"))
        options.enabled.erase("expression");
}
} // namespace sl
