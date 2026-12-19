#pragma once
#include "util.hpp"
#include "processor.hpp"

namespace sl::settings {
inline bool validLayout(const Json &layout) {
    if (layout.is_null())
        return true; // Use the built-in layout.
    if (!layout.is_object() || layout.size() != 4)
        return false;
    std::set<string> cards{"feed", "captions", "game", "estimates", "movement", "events", "matches", "details"};
    std::set<string> tiles{"duration", "frames", "lips", "sound"};
    for (const string section : {"left", "right", "bottom", "summary"}) {
        const auto items = layout.find(section);
        if (items == layout.end() || !items->is_array())
            return false;
        auto &remaining = section == "summary" ? tiles : cards;
        for (const auto &id : *items)
            if (!id.is_string() || !remaining.erase(id.get_ref<const string &>()))
                return false;
    }
    return cards.empty() && tiles.empty();
}

inline bool validTheme(const Json &value) {
    return value == "auto" || value == "light" || value == "dark";
}

inline Json load(const fs::path &path) {
    Json settings{{"theme", "auto"}, {"layout", nullptr}, {"processor", "auto"}};
    std::ifstream file(path);
    if (!file)
        return settings;
    const auto saved = Json::parse(file, nullptr, false);
    if (saved.contains("theme") && validTheme(saved.at("theme")))
        settings["theme"] = saved.at("theme");
    if (saved.contains("layout") && validLayout(saved.at("layout")))
        settings["layout"] = saved.at("layout");
    if (parseProcessor(getstr(saved, "processor")))
        settings["processor"] = saved.at("processor");
    return settings;
}

inline Processor processor(const fs::path &path) {
    return parseProcessor(getstr(load(path), "processor")).value_or(Processor::Auto);
}

// Desktop requests are serialized. Read the current settings before each save
// so changing one preference preserves the others.
inline Json update(const fs::path &path, const string &key, const Json &request) {
    if (!request.contains(key) || request.size() != 1 || (key != "theme" && key != "layout" && key != "processor"))
        throw runtime_error("Invalid settings request.");
    const auto &value = request.at(key);
    if (key == "theme" && !validTheme(value))
        throw runtime_error("Invalid appearance.");
    if (key == "layout" && !validLayout(value))
        throw runtime_error("Invalid card layout.");
    if (key == "processor" && !parseProcessor(getstr(request, key)))
        throw runtime_error("Invalid graphics processor.");
    auto settings = load(path);
    settings[key] = value;
    write_private(path, dump(settings));
    return {{key, value}};
}
} // namespace sl::settings
