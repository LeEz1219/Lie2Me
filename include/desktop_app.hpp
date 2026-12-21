#pragma once
#include "lie2me_version.hpp"
#include "desktop.hpp"
#include "export.hpp"
#include "fmae.hpp"
#include "settings.hpp"
#include "model_manager.hpp"
#include "instance_lock.hpp"

namespace sl {
// Each native host serializes these actions on one worker.
struct DesktopApp {
    fs::path home, file, exported;
    InstanceLock lock; // Taken before anything in the profile is read.
    Options defaults;
    ModelManager manager;
    fs::path damagedPractice;
    std::shared_ptr<ReferenceStore> refs;
    std::shared_ptr<Session> session;
    std::jthread runner;
    bool smoke = false;
    // Read by the window's own thread when the user closes it.
    std::atomic_bool unsaved{false};
    ~DesktopApp() {
        if (session)
            session->cancel(true);
    }
    DesktopApp(const fs::path &root, fs::path h, fs::path f, Options o, bool test)
        : home(std::move(h)), file(std::move(f)), lock(home / "instance.lock"), defaults(std::move(o)),
          manager(root / "models", defaults.models, home),
          refs(ReferenceStore::open(home / "practice.json", &damagedPractice)), smoke(test) {
        if (lock.held())
            manager.maintain();
    }
    static void showFolder(const fs::path &path);
    Json fileinfo() {
        if (file.empty())
            return nullptr;
        auto src = probe(file);
        return {{"name", src.title}, {"tracks", src.kinds()}, {"total", src.total}};
    }
    // Only the native file picker may supply a local path. Never use a
    // selection supplied by page JavaScript, even for malformed requests.
    Json action(string key, const Json &req, const fs::path &selected = {}) {
        if (smoke && key == "smokeReport") {
            // The Windows GUI process may have no console. Only the test
            // harness can opt in to a report in its temporary profile.
            if (const auto flag = std::getenv("LIE2ME_SMOKE_REPORT"); flag && std::string_view(flag) == "1")
                write_private(home / "smoke.json", dump(req));
            return Json::object();
        }
        if (key == "init") {
            const auto preferences = settings::load(home / "settings.json");
            const auto damaged = std::exchange(damagedPractice, {});
            return {{"appName", appName},
                    {"processor", preferences.at("processor")},
                    {"graphics", graphicsInventory()},
                    {"forceCpu", fmae::cpuOverride()},
                    {"theme", preferences.at("theme")},
                    {"layout", preferences.at("layout")},
                    {"modelState", manager.action("modelStatus")},
                    {"devices", smoke ? Json{{"cameras", Json::array()}, {"mics", Json::array()}} : devices()},
                    {"file", fileinfo()},
                    {"damagedPractice", damaged.empty() ? Json() : Json(pathUtf8(damaged.filename()))},
                    {"practice", refs->status()},
                    {"reports", pathUtf8(home / "reports")},
                    {"smoke", smoke}};
        }
        if (key == "processor") {
            if (session && !session->done())
                throw runtime_error("End your session before changing the graphics processor.");
            if (manager.action("modelStatus").at("busy"))
                throw runtime_error("Wait for the current model task to finish.");
            const auto kind = parseProcessor(getstr(req, key));
            if (kind == Processor::Integrated || kind == Processor::Discrete) {
                const auto available = fmae::graphicsDevices();
                if (std::none_of(available.begin(), available.end(), [&](auto &d) { return d.processor == kind; }))
                    throw runtime_error("This GPU is unavailable. Choose another processor.");
            }
        }
        if (key == "theme" || key == "layout" || key == "processor")
            return settings::update(home / "settings.json", key, req);
        if (key == "modelStatus" || key == "modelAction" || key == "modelToggle" || key == "modelCancel") {
            if (session && !session->done() && key != "modelStatus")
                throw runtime_error("End your session before changing models.");
            return manager.action(key, req);
        }
        if (key == "devices")
            return devices();
        if (key == "refs")
            return refs->status();
        if (key == "poll")
            return session ? session->state(false, req) : Json{{"phase", "idle"}};
        if (session && !session->done() &&
            (key == "erase" || key == "file" || key == "start" || key == "reset" || key == "export"))
            throw runtime_error("Finish the current session first.");
        if (key == "file") {
            if (selected.empty())
                return nullptr;
            auto path = probe(selected);
            file = path.file;
            return {{"name", path.title}, {"tracks", path.kinds()}, {"total", path.total}};
        }
        if (key == "reset") {
            if (runner.joinable())
                runner.join();
            session.reset();
            unsaved = false;
            exported.clear();
            return Json::object();
        }
        if (key == "erase")
            return refs->clear();
        if (key == "start") {
            Options cfg = defaults;
            cfg.game = req.value("game", false);
            cfg.english = req.value("english", false);
            cfg.repair = req.value("repair", true);
            cfg.preview = true;
            if (req.value("practice", false))
                cfg.refs = refs;
            if (req.contains("enabled"))
                cfg.enabled = req.at("enabled").get<std::set<string>>();
            manager.configure(cfg);
            Source source;
            if (getstr(req, "mode") == "file") {
                source = probe(file);
                auto tracks = req.value("tracks", Json::array({"audio", "video"}));
                source.select(has(tracks, "video"), has(tracks, "audio"));
            } else {
                if (smoke)
                    throw runtime_error("No device access in smoke tests.");
                source = capture(getstr(req, "camera"), getstr(req, "mic"));
            }
            exported.clear();
            session = std::make_shared<Session>(source, cfg);
            unsaved = true;
            runner = std::jthread([s = session] { s->run(); });
            return {{"ok", true}};
        }
        if (!session)
            throw runtime_error("Start a session first.");
        if (key == "export") {
            exported = export_bundle(session->state(true), home / "reports");
            unsaved = false;
            return {{"folder", pathUtf8(exported)}};
        }
        if (key == "show" && !exported.empty()) {
            showFolder(exported);
            return Json::object();
        }
        auto result = session->action(key, req);
        if (key == "note")
            unsaved = true;
        return result;
    }
};
} // namespace sl
