#pragma once
#include "media.hpp"

// FFmpeg's device listing is diagnostic text, even on a successful enumeration.
// Keep parsing and selection independent of Qt so both drivers can be tested
// without opening a camera or microphone.
namespace sl::capture_devices {
enum class Driver { DShow, AVFoundation };

inline Json parse(Driver driver, const string &listing) {
    Json result{{"cameras", Json::array()}, {"mics", Json::array()}};
    auto add = [&](const char *kind, const string &name, const string &id) {
        auto &items = result[kind];
        if (name.empty() || id.empty()) return;
        for (const auto &item : items)
            if (item.at("id") == id) return;
        items.push_back({{"id", id}, {"name", name}});
    };
    std::istringstream lines(listing);
    string label, types;
    const char *section = nullptr;
    for (string line; std::getline(lines, line);) {
        // Strip the FFmpeg logger prefix, preserving AVFoundation's [index].
        if (auto closing = line.find(']'); line.starts_with('[') && closing != string::npos &&
            line.find(" @ ") < closing)
            line.erase(0, closing + 1);
        line = trim(line);
        if (driver == Driver::DShow) {
            auto end = line.rfind("\" (");
            if (line.starts_with('"') && end != string::npos && line.ends_with(')')) {
                label = line.substr(1, end - 1);
                types = line.substr(end + 3);
            } else if (line.starts_with("Alternative name \"") && line.ends_with('"')) {
                // The alternative name is the unique DirectShow moniker. Friendly
                // names can be identical and may contain a stream separator.
                const auto first = line.find('"') + 1;
                auto id = line.substr(first, line.size() - first - 1);
                if (id.find(':') == string::npos) {
                    if (types.find("video") != string::npos) add("cameras", label, id);
                    if (types.find("audio") != string::npos) add("mics", label, id);
                }
                types.clear();
            }
            continue;
        }
        if (line == "AVFoundation video devices:") section = "cameras";
        else if (line == "AVFoundation audio devices:") section = "mics";
        else if (section && line.starts_with('[')) {
            const auto end = line.find("] ");
            if (end == string::npos || end <= 1 || line.find_first_not_of("0123456789", 1) != end)
                continue;
            auto name = line.substr(end + 2);
            if (name.starts_with("Capture screen ")) continue;
            // Newer FFmpeg reports stable IDs. With an older FFmpeg, also bind
            // the numeric index to its name so a detached device can't be
            // silently replaced by a different one when starting a session.
            string id = line.substr(1, end - 1) + ":" + name;
            const auto uid = name.rfind("  [uid:");
            if (uid != string::npos) {
                auto close = name.find(']', uid);
                if (close == string::npos || close <= uid + 7) continue;
                id = name.substr(uid + 3, close - uid - 3);
                name.resize(uid);
            }
            add(section, name, id);
        }
    }
    for (auto &items : result) {
        std::map<string, int> seen;
        for (auto &item : items) {
            auto label = getstr(item, "name");
            if (int n = ++seen[label]; n > 1)
                item["name"] = label + " (" + std::to_string(n) + ")";
        }
    }
    return result;
}

inline Source select(Driver driver, const Json &list, const string &camera, const string &mic) {
    auto input = [&](bool video, string id) -> vector<string> {
        const auto &items = list.at(video ? "cameras" : "mics");
        if (driver == Driver::AVFoundation && !video && id == "default" && !items.empty())
            return {"-f", "avfoundation", "-i", "none:default"};
        if (!items.empty() && id == (video ? "auto" : "default"))
            id = getstr(items.front(), "id");
        if (std::none_of(items.begin(), items.end(), [&](const Json &item) { return item.at("id") == id; }))
            throw runtime_error(video ? "Camera unavailable. Refresh the device list."
                                      : "Microphone unavailable. Refresh the device list.");
        if (driver == Driver::DShow)
            return {"-f", "dshow", "-rtbufsize", "32M", "-i", (video ? "video=" : "audio=") + id};
        if (id.starts_with("uid:"))
            return {"-f", "avfoundation", video ? "-video_device_id" : "-audio_device_id", id,
                    "-i", "none:none"};
        auto selector = id.substr(0, id.find(':'));
        const auto name = id.substr(selector.size() + 1);
        // Older AVFoundation inputs number displays after cameras. Prefer
        // a name on hot-pluggable systems so a camera removed between listing
        // and open cannot leave a display at the same index. FFmpeg treats a
        // numeric prefix as an index and matches other names by prefix.
        if (video && name.find(':') == string::npos && name.find_first_of("+-0123456789") != 0 &&
            !name.starts_with("none") && !name.starts_with("default") &&
            std::count_if(items.begin(), items.end(), [&](const Json &item) {
                return getstr(item, "name").starts_with(name);
            }) == 1)
            selector = name;
        return {"-f", "avfoundation", "-i", video ? selector + ":none" : "none:" + selector};
    };
    Source src;
    src.live = true;
    if (!camera.empty()) {
        src.vi = 0;
        src.fallback = input(true, camera);
        src.camera = src.fallback;
        src.camera.insert(src.camera.begin() + 2, {"-framerate", "30"});
        if (driver == Driver::DShow)
            src.camera.insert(src.camera.begin() + 2, {"-video_size", "1280x720"});
    }
    if (!mic.empty()) {
        src.ai = 0;
        src.mic = input(false, mic);
    }
    src.select(true, true);
    src.title = camera.empty() ? "Microphone" : mic.empty() ? "Camera" : "Camera + microphone";
    return src;
}
} // namespace sl::capture_devices
