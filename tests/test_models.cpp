#include "model_manager.hpp"
#include "settings.hpp"
#include "model_catalog.hpp"
#include "attention_weights.hpp"
#include "fmae_weights.hpp"
#include <cassert>
using namespace sl;

namespace {
// The cancellation test waits for the transfer to start. All other callers
// wait for the job to finish. Bound both waits independently of CTest.
Json waitForJob(ModelManager &manager, double timeoutSeconds = 30, const std::atomic_bool *downloading = nullptr) {
    const auto started = now();
    for (;;) {
        auto state = manager.action("modelStatus");
        const bool busy = state.at("busy").get<bool>();
        if (downloading ? busy && downloading->load() : !busy)
            return state;
        const auto elapsed = now() - started;
        if (!busy || elapsed >= timeoutSeconds) {
            const auto &job = state.at("job");
            const auto id = getstr(job, "id");
            std::cerr << (busy ? "Model job timed out" : "Job ended before download started")
                      << " id=" << (id.empty() ? "all" : id) << " action=" << getstr(job, "action")
                      << " elapsed=" << str(elapsed) << "s limit=" << timeoutSeconds << "s"
                      << " progress=" << job.at("progress") << "% phase="
                      << (busy ? getstr(job, "message") : "finished") << std::endl;
            throw runtime_error("Model job did not reach the expected state.");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}
struct Scratch {
    fs::path root = fs::temp_directory_path() / ("sl-test-" + uuid());
    Scratch() { fs::create_directory(root); }
    ~Scratch() { fs::remove_all(root); }
};
} // namespace

namespace {
template <typename F> void rejected(F fn) {
    bool caught = false;
    try { fn(); } catch (const std::exception &) { caught = true; }
    assert(caught);
}

void testTransfer(const fs::path &root) {
    const auto file = root / "model.part";
    // An empty hostname fails curl's URL parser locally, before any network
    // access. Exercise real child-process failure and staging file cleanup.
    const string invalid = "https://";
    auto progress = [](uint64_t) { assert(false); };
    rejected([&] { model_transfer::download("file:///local", file, 4, {}, progress); });
    rejected([&] { model_transfer::download(invalid, file, 0, {}, progress); });
    rejected([&] { model_transfer::download(invalid, file, 4, {}, progress, UINT64_MAX); });
    std::stop_source canceled;
    canceled.request_stop();
    rejected([&] { model_transfer::download(invalid, file, 4, canceled.get_token(), progress); });
    assert(!fs::exists(file));
    rejected([&] { model_transfer::download(invalid, file, 4, {}, progress, 42); });
    assert(!fs::exists(file));
    write_private(file, "original");
    rejected([&] { model_transfer::download(invalid, file, 4, {}, progress); });
    assert(read(file) == "original");
}

Json start(ModelManager &m, const string &id, const string &action) {
    return m.action("modelAction", {{"id", id}, {"action", action}});
}

Json expressionMetadata(const string &digest) {
    return {{"id", "forever208/FMAE-IAT"}, {"sha", string(40, 'a')},
            {"lastModified", "2027-01-01T00:00:00Z"},
            {"siblings", Json::array({Json{{"rfilename", "FMAE_RAFDB.pth"},
                                            {"size", fmae::sourceBytes},
                                            {"lfs", {{"sha256", digest}, {"size", fmae::sourceBytes}}}}})}};
}

void testExpressionCatalog() {
    const auto empty = Json::object();
    const auto &key = catalog::expressionWeights;
    const auto bundled = catalog::files("expression", empty).at(key);
    assert(bundled.bytes == fmae::weightBytes && bundled.sourceSha256 == fmae::sourceHash);
    assert(bundled.url == "https://huggingface.co/forever208/FMAE-IAT/resolve/"
                          "cbde05c055692d91a5155ee2007d3f104c07f4cd/FMAE_RAFDB.pth");
    auto metadata = expressionMetadata(fmae::sourceHash);
    auto latest = [&](const Json &installed) {
        return catalog::latest("expression", installed, [&](const string &url) {
            assert(url == "https://huggingface.co/api/models/forever208/FMAE-IAT?blobs=true");
            return metadata;
        });
    };
    assert(latest(empty).empty()); // A newer commit alone does not replace weights.
    const string source(64, 'c'), output(64, 'e');
    metadata = expressionMetadata(source);
    auto update = latest(empty);
    const auto asset = catalog::files("expression", update).at(key);
    assert(asset.sha256.empty() && asset.sourceSha256 == source && asset.bytes == bundled.bytes);
    assert(asset.url == "https://huggingface.co/forever208/FMAE-IAT/resolve/" + string(40, 'a') +
                            "/FMAE_RAFDB.pth");
    update[key]["sha256"] = output;
    assert(latest(update) == update);
    assert(catalog::files("expression", update).at(key).sha256 == output);
    assert(catalog::label("expression", update) == "RAF-DB · 2027-01-01");
    metadata["siblings"][0]["size"] = fmae::sourceBytes + 1;
    rejected([&] { latest(empty); });
    metadata = expressionMetadata("invalid");
    rejected([&] { latest(empty); });
    metadata = expressionMetadata(source);
    metadata["sha"] = "cbde05c055692d91a5155ee2007d3f104c07f4cd";
    rejected([&] { latest(empty); }); // A pinned revision cannot change in place.
    metadata = expressionMetadata(source);
    metadata["sha"] = "../untrusted";
    rejected([&] { latest(empty); });
    metadata = expressionMetadata(source);
    metadata["lastModified"] = "2020-01-01T00:00:00Z";
    rejected([&] { latest(empty); });
    metadata = expressionMetadata(source);
    metadata["id"] = "someone/other";
    rejected([&] { latest(empty); });
    update[key]["size"] = 10u;
    rejected([&] { catalog::files("expression", update); });
}

void testCatalog() {
    auto empty = Json::object();
    auto base = catalog::files("audio", empty);
    const auto vision = catalog::files("vision", empty);
    assert(base.size() == 6 && vision.size() == 3);
    assert(vision.at("expression.onnx").bytes == 4791892);
    // A MediaPipe update cannot replace the fixed expression classifier.
    rejected([&] {
        catalog::files("vision", {{"expression.onnx", {{"size", 4791892u}, {"generation", "1783136941468629"},
            {"date", "2026-07-04"}, {"md5", string(24, 'a')}}}});
    });
    assert(catalog::files("lips", empty).size() == 5);
    auto weights = catalog::files("lips", empty).at(catalog::lipWeights);
    string revision(40, '1'), digest(64, '2');
    Json info = {{"id", "eschmechel/auto-avsr-lrs3-vsr-int8-onnx"},
                 {"sha", revision}, {"lastModified", "2027-01-01T00:00:00Z"},
                 {"siblings", Json::array({
                     Json{{"rfilename","lipread_ctc.int8.onnx"}, {"lfs", {{"sha256",weights.sha256}}},
                          {"size", weights.bytes}},
                     Json{{"rfilename","tokens.json"}, {"blobId","d8b1a791d149559afe4b8bb5ccb68947539bbd6f"}}
                 })}};
    auto candidate = [&] {
        return catalog::latest("lips", empty, [&](const string &) { return info; });
    };
    assert(candidate().empty());
    info["siblings"][0]["lfs"]["sha256"] = digest;
    auto revised = catalog::files("lips", candidate()).at(catalog::lipWeights);
    assert(revised.sha256 == digest && revised.url.find(revision) != string::npos);
    info["sha"] = "../untrusted";
    rejected(candidate);
    info["sha"] = revision;
    info["siblings"][1]["blobId"] = string(40, '2');
    rejected(candidate);
    rejected([&] { catalog::files("audio", {{"../../file", true}}); });
}

void testProfile(const fs::path &models, const fs::path &profile) {
    auto offline = [](const auto &...) { throw runtime_error("Unexpected download"); };
    ModelManager m(models, models, profile, offline);
    auto state = m.action("modelStatus");
    assert(state.at("items").size() == 4);
    for (const auto &id : {"vision", "expression", "audio", "lips"}) {
        auto item = state.at("items").at(id);
        if (inventory(models).at(id) == false)
            continue;
        assert(item.at("ready") && item.at("enabled"));
        assert(item.at("action") == "reinstall");
        start(m, id, "reinstall");
        // Reinstalling FMAE verifies 1.21 GB and runs a full prediction. The
        // portable Windows CPU backend can need more than the usual 30s.
        auto result = waitForJob(m, std::string_view(id) == "expression" ? 150 : 30);
        if (result.at("job").at("error"))
            throw runtime_error(dump(result.at("job")));
        assert(fs::is_empty(profile / "model-packs"));
    }
    assert(!fs::exists(profile / "settings.json"));
    settings::update(profile / "settings.json", "processor", {{"processor", "integrated"}});
    Options integrated;
    m.configure(integrated);
    assert(integrated.processor == Processor::Integrated);
    settings::update(profile / "settings.json", "processor", {{"processor", "cpu"}});
    Options cpu;
    m.configure(cpu);
    assert(cpu.processor == Processor::Cpu && integrated.processor == Processor::Integrated);
    if (inventory(models).at("expression")) {
        Options initial;
        m.configure(initial);
        assert(initial.enabled.contains("vision") && initial.enabled.contains("expression"));
        m.action("modelToggle", {{"id","expression"},{"enabled",false}});
        Options fallback;
        ModelManager(models, models, profile, offline).configure(fallback);
        assert(fallback.enabled.contains("vision") && !fallback.enabled.contains("expression"));
        m.action("modelToggle", {{"id","expression"},{"enabled",true}});
    }
    m.action("modelToggle", {{"id","vision"},{"enabled",false}});
    ModelManager reopened(models, models, profile, offline);
    Options o;
    reopened.configure(o);
    assert(!o.enabled.contains("vision") && !o.enabled.contains("expression"));
    assert(o.enabled.contains("audio"));
    rejected([&] { start(reopened, "vision", "repair"); });
    rejected([&] { start(reopened, "../", "install"); });
    rejected([&] { reopened.action("modelToggle", {{"id","vision"},{"enabled",0}}); });
    start(reopened, "", "check");
    assert(waitForJob(reopened)["job"]["error"]);
    assert(!reopened.action("modelStatus")["items"]["vision"]["enabled"].get<bool>());
}

// A restart trusts files it has already read, and only as long as they have
// not been touched. Interrupted installations are removed, others are not.
void testUpkeep(const fs::path &models, const fs::path &tmp) {
    auto offline = [](const auto &...) { throw runtime_error("Unexpected download"); };
    const auto folder = tmp / "upkeep-models", profile = tmp / "upkeep";
    fs::create_directories(folder);
    for (const auto &[name, _] : catalog::files("vision", Json::object()))
        fs::copy_file(models / name, folder / name);
    auto ready = [&] {
        return ModelManager(folder, folder, profile, offline).action("modelStatus")["items"]["vision"]["ready"].get<bool>();
    };
    assert(ready());
    const auto record = Json::parse(read(profile / "model-checks.json"));
    const auto target = folder / "face_landmarker.task";
    assert(record.size() == 3 && record.contains(pathUtf8(target)) && ready());
    // Same size and same modified time, different content.
    const auto stamp = fs::last_write_time(target);
    std::fstream damage(target, std::ios::in | std::ios::out | std::ios::binary);
    damage.put('!');
    damage.close();
#ifndef _WIN32
    fs::last_write_time(target, stamp);
#endif
    assert(!ready());
    fs::remove(target);
    fs::copy_file(models / "face_landmarker.task", target);
    assert(ready());
    write_private(profile / "model-checks.json", "{damaged");
    assert(ready());

    const auto packs = profile / "model-packs";
    const auto orphan = packs / uuid(), chosen = packs / uuid(), other = packs / "my backup";
    for (const auto &dir : {orphan, chosen, other}) {
        fs::create_directories(dir);
        write_private(dir / "model.bin", "partial");
    }
    {
        // Settings are missing, so a pack without a marker could be in use.
        ModelManager m(folder, folder, profile, offline);
        m.maintain();
        assert(fs::exists(orphan) && fs::exists(chosen));
        write_private(orphan / ".unfinished", "");
        m.maintain();
        assert(!fs::exists(orphan) && fs::exists(chosen) && fs::exists(other));
    }
    fs::create_directories(orphan);
    write_private(profile / "models.json",
                  dump(Json{{"audio", {{"folder", chosen.filename().string()}, {"release", "unreadable"}}}}));
    ModelManager m(folder, folder, profile, offline);
    assert(fs::exists(orphan)); // Only the owner of the profile cleans up.
    m.maintain();
    assert(!fs::exists(orphan) && fs::exists(chosen) && fs::exists(other));
}

void testRepair(const fs::path &models, const fs::path &tmp) {
    auto offline = [](const auto &...) { throw runtime_error("Unexpected download"); };
    auto folder = tmp / "broken";
    fs::create_directories(folder);
    auto damaged = folder / "face_landmarker.task";
    fs::copy_file(models / "face_landmarker.task", damaged);
    std::fstream damage(damaged, std::ios::in | std::ios::out | std::ios::binary);
    damage.put('!');
    damage.close();
    fs::copy_file(models / "pose_landmarker_lite.task", folder / "pose_landmarker_lite.task");
    auto profile = tmp / "repair";
    ModelManager m(models, folder, profile, offline);
    auto rows = m.action("modelStatus").at("items");
    assert(rows["vision"]["action"] == "repair");
    assert(rows["audio"]["action"] == "install");
    Options before;
    m.configure(before);
    assert(!before.vadAvailable && before.enabled.empty());
    start(m, "vision", "repair");
    assert(waitForJob(m)["items"]["vision"]["ready"]);
    start(m, "audio", "install");
    assert(waitForJob(m)["items"]["audio"]["ready"]);
    Options installed;
    ModelManager restored(models, folder, profile, offline);
    restored.configure(installed);
    assert(installed.vadAvailable && installed.enabled.contains("vision"));
    assert(!installed.enabled.contains("expression")); // Legacy model directories still work.
    assert(installed.modelRoot("vision") != folder);
    assert(inventory(installed.modelRoot("vision")).at("vision"));
    assert(fs::is_regular_file(installed.modelRoot("audio") / "whisper/model.bin"));
    assert(read(damaged).front() == '!'); // User files are never overwritten.
    auto old = installed.modelRoot("vision");
    start(restored, "vision", "reinstall");
    assert(waitForJob(restored)["items"]["vision"]["ready"]);
    assert(!fs::exists(old));
}

void testLegacyVision(const fs::path &models, const fs::path &profile) {
    const auto id = uuid();
    const auto pack = profile / "model-packs" / id;
    fs::create_directories(pack);
    for (const auto name : {"face_landmarker.task", "pose_landmarker_lite.task"})
        fs::copy_file(models / name, pack / name);
    assert(!inventory(pack).at("vision").get<bool>());
    const auto saved = dump(Json{{"vision", {{"enabled", false}, {"folder", id}, {"release", Json::object()}}}});
    write_private(profile / "models.json", saved);
    auto offline = [](const auto &...) { throw runtime_error("Unexpected download"); };
    ModelManager m(models, models, profile, offline);
    const auto status = m.action("modelStatus")["items"]["vision"];
    assert(status.at("ready") && !status.at("enabled").get<bool>());
    assert(inventory(pack).at("vision") && read(profile / "models.json") == saved);
    const auto classifier = pack / "expression.onnx";
    assert(!fs::equivalent(models / "expression.onnx", classifier));
    // Never overwrite a damaged file on startup, or follow a link into a user directory.
    write_private(classifier, "damaged");
    ModelManager damaged(models, models, profile, offline);
    assert(damaged.action("modelStatus")["items"]["vision"]["action"] == "repair");
    assert(read(classifier) == "damaged");
    fs::remove(classifier);
    const auto other = profile / "other";
    fs::rename(pack, other);
#ifdef _WIN32
    std::error_code ec;
    fs::create_directory_symlink(other, pack, ec);
    if (ec.value() == 1314) {
        std::cout << "Vision symlink check skipped. Windows denied symlink creation.\n";
        return;
    }
    assert(!ec);
#else
    fs::create_directory_symlink(other, pack);
#endif
    ModelManager external(models, models, profile, offline);
    assert(external.action("modelStatus")["items"]["vision"]["action"] == "repair");
    assert(!fs::exists(other / "expression.onnx"));
}

void testDecoderRepair(const fs::path &models, const fs::path &tmp) {
    const auto app = tmp / "missing-decoder", profile = tmp / "decoder-test";
    fs::create_directories(app / "vsr");
    const auto files = catalog::files("lips", Json::object());
    const auto &decoder = files.at(lips::weights::file);
    for (const auto &[name, _] : files)
        if (name != lips::weights::file)
            fs::copy_file(models / name, app / name);
    write_private(app / lips::weights::file, "damaged");
    std::atomic_bool requested = false;
    ModelManager manager(app, app, profile,
                         [&](const string &url, const fs::path &file, uint64_t bytes, std::stop_token,
                             const auto &progress, uint64_t offset) {
                             assert(url == decoder.url && offset == lips::weights::start);
                             assert(bytes == lips::weights::length);
                             requested = true;
                             write_private(file, "incomplete");
                             progress(10);
                         });
    assert(manager.action("modelStatus")["items"]["lips"]["action"] == "repair");
    start(manager, "lips", "repair");
    auto state = waitForJob(manager);
    assert(requested && state["job"]["error"] && !state["items"]["lips"]["ready"]);
    assert(read(app / lips::weights::file) == "damaged");
    assert(fs::is_empty(profile / "model-packs") && !fs::exists(profile / "models.json"));
}

void testExpressionDownload(const fs::path &models, const fs::path &tmp) {
    const auto app = tmp / "partial-expression", profile = tmp / "expression-profile";
    fs::create_directory(app);
    const auto &key = catalog::expressionWeights;
    const auto expected = catalog::files("expression", Json::object()).at(key);
    // Real install requires enough space for both the training and inference files.
    if (fs::space(tmp).available < fmae::sourceBytes + expected.bytes + 4194304) {
        std::cout << "Expression download checks skipped. Insufficient disk space.\n";
        return;
    }
    for (const auto &[name, _] : catalog::files("vision", Json::object()))
        fs::copy_file(models / name, app / name);
    write_private(app / key, "damaged");
    std::atomic_bool requested = false;
    ModelManager broken(app, app, profile, [&](const string &url, const fs::path &file, uint64_t bytes,
                                               std::stop_token, const auto &progress, uint64_t start) {
        assert(url == expected.url && bytes == fmae::sourceBytes && start == 0);
        requested = true;
        write_private(file, "truncated checkpoint");
        progress(20);
    });
    const auto item = broken.action("modelStatus")["items"]["expression"];
    assert(item["action"] == "repair" && item["download_size"] == fmae::sourceBytes);
    start(broken, "expression", "repair");
    auto state = waitForJob(broken);
    assert(requested && state["job"]["error"] && !state["items"]["expression"]["ready"].get<bool>());
    assert(read(app / key) == "damaged" && fs::is_empty(profile / "model-packs"));
    Options fallback;
    broken.configure(fallback);
    assert(fallback.enabled.contains("vision") && !fallback.enabled.contains("expression"));
    if (!inventory(models).at("expression").get<bool>())
        return;

    // Signal a compatible-looking publisher update, then fail its source verification.
    requested = false;
    ModelManager active(models, models, profile, [&](const string &url, const fs::path &file, uint64_t bytes,
                                                    std::stop_token, const auto &, uint64_t start) {
        if (url == "https://huggingface.co/api/models/forever208/FMAE-IAT?blobs=true") {
            write_private(file, dump(expressionMetadata(string(64, 'b'))));
        } else if (url.ends_with("FMAE_RAFDB.pth")) {
            assert(url.find(string(40, 'a')) != string::npos && bytes == fmae::sourceBytes && start == 0);
            requested = true;
            write_private(file, "truncated update");
        } else {
            throw runtime_error("Other publishers offline");
        }
    });
    start(active, "", "check");
    state = waitForJob(active);
    const auto offered = state["items"]["expression"];
    assert(offered["action"] == "update" && offered["download_size"] == fmae::sourceBytes);
    start(active, "expression", "update");
    state = waitForJob(active);
    assert(requested && state["job"]["error"] && state["items"]["expression"] == offered);
    Options opts;
    active.configure(opts);
    assert(opts.enabled.contains("expression") && opts.modelRoot("expression") == models);
    assert(fs::is_empty(profile / "model-packs") && !fs::exists(profile / "models.json"));
}

void testDownload(const fs::path &models, const fs::path &tmp) {
    const auto app = tmp / "incomplete-app", profile = tmp / "downloads";
    fs::create_directory(app);
    fs::copy_file(models / "pose_landmarker_lite.task", app / "pose_landmarker_lite.task");
    enum Mode { fail, block, pass, check } mode = fail;
    std::atomic_bool downloading = false;
    ModelManager m(app, app, profile, [&](const string &url, const fs::path &file, uint64_t bytes,
                                         std::stop_token stop, const auto &progress, uint64_t offset) {
        assert(offset == 0);
        if (mode == check) {
            if (url.find("googleapis.com") == string::npos)
                throw runtime_error("Offline");
            if (url.find("pose_landmarker") != string::npos)
                write_private(file, R"({"generation":"1682624738331272"})");
            else
                write_private(file, R"({"generation":"1783136941468629","size":"3758596","updated":"2026-07-04","md5Hash":"sOcnSQehZEQE/vZrKN1thQ=="})");
            return;
        }
        if (file.filename() == "expression.onnx") {
            assert(url.starts_with("https://media.githubusercontent.com/media/opencv/opencv_zoo/") && bytes == 4791892);
            fs::copy_file(models / "expression.onnx", file);
            progress(bytes);
            return;
        }
        assert(url.starts_with("https://storage.googleapis.com/") && bytes == 3758596);
        if (mode == pass) {
            fs::copy_file(models / "face_landmarker.task", file);
            progress(bytes);
            return;
        }
        write_private(file, "truncated");
        progress(9);
        downloading = true;
        while (mode == block && !stop.stop_requested())
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
    });
    start(m, "vision", "repair");
    auto failure = waitForJob(m);
    assert(failure["job"]["error"] && !failure["items"]["vision"]["ready"].get<bool>());
    assert(fs::is_empty(profile / "model-packs"));
    downloading = false;
    mode = block;
    start(m, "vision", "repair");
    waitForJob(m, 30, &downloading);
    rejected([&] { Options opts; m.configure(opts); });
    rejected([&] { start(m, "", "check"); });
    m.action("modelCancel");
    auto canceled = waitForJob(m);
    assert(!canceled["job"]["error"].get<bool>() && !fs::exists(profile / "models.json"));
    assert(fs::is_empty(profile / "model-packs"));
    mode = pass;
    start(m, "vision", "repair");
    assert(waitForJob(m)["items"]["vision"]["ready"]);
    mode = check;
    start(m, "", "check");
    assert(waitForJob(m)["items"]["vision"]["action"] == "update");
    start(m, "vision", "update");
    auto updated = waitForJob(m);
    assert(updated["items"]["vision"]["action"] == "reinstall");
    ModelManager restarted(app, app, profile);
    auto item = restarted.action("modelStatus")["items"]["vision"];
    assert(item.at("ready") && item.at("version") == "MediaPipe + MobileFaceNet · 2026-07-04");
}
} // namespace

int main(int argc, char **argv) {
    assert(argc == 2);
    const fs::path bundled = argv[1];
    Scratch tmp;
    testTransfer(tmp.root);
    testCatalog();
    testExpressionCatalog();
    const auto inventoryState = inventory(bundled);
    for (const auto &[id, present] : inventoryState.items())
        if (!present.get<bool>())
            std::cout << "Model checks requiring " << id << " skipped. Missing assets.\n";
    if (inventoryState.at("vision")) {
        testUpkeep(bundled, tmp.root);
        testExpressionDownload(bundled, tmp.root);
        testLegacyVision(bundled, tmp.root / "legacy-vision");
    }
    if (inventoryState.at("lips"))
        testDecoderRepair(bundled, tmp.root);
    if (inventoryState.at("vision") && inventoryState.at("audio") && inventoryState.at("vad")) {
        testProfile(bundled, tmp.root / "profile");
        testRepair(bundled, tmp.root);
        testDownload(bundled, tmp.root);
    }
    std::cout << "Model management checks passed.\n";
}
