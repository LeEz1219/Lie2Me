#include "export.hpp"
#include "util.hpp"
#include <array>
#include <cctype>
#include <ctime>
#include <iomanip>
#include <sys/stat.h>
#include <string_view>

namespace sl {
namespace {
using Row = vector<string>;
using Rows = vector<Row>;

constexpr const char* style = R"css(
*{box-sizing:border-box}body{margin:0;background:#f1f6f6;color:#142535;font:15px/1.5 system-ui,sans-serif;
font-variant-numeric:tabular-nums}main{background:white;max-width:1050px;margin:28px auto;padding:4.5%;border-radius:18px}
header,footer{display:flex;align-items:center;justify-content:space-between;gap:16px;color:#536c7c;font-size:13px}
header{border-bottom:1px solid #dbe6e9;padding-bottom:18px}header b{font-size:20px;color:#077d76}
h1{font-size:30px;letter-spacing:-.8px;line-height:1.2;margin:24px 0 6px}h2{font-size:19px;
letter-spacing:-.25px;margin:26px 0 8px;break-after:avoid}p{color:#536c7c;margin:5px 0 12px;font-size:14px}
small{font-weight:600;letter-spacing:.2px;color:#536c7c}strong{font-size:22px;display:block;line-height:1.45}
.stats{display:grid;grid-template-columns:repeat(4,1fr);border-radius:12px;background:#eff8f6;
padding:16px;gap:12px;margin:20px 0 12px;break-inside:avoid}.stats div:nth-child(1){color:#077d76}
.stats div:last-child{color:#7562be}table{width:100%;border-collapse:collapse;font-size:14px;line-height:1.4}
th,td{padding:8px 9px;text-align:left;vertical-align:top;border-bottom:1px solid #e3ebee}
th{font-size:12px;background:#f1f6f6;color:#4e6677;letter-spacing:.3px}td:first-child{font-weight:600}
td,li,h1,p{overflow-wrap:anywhere}tr,.together,aside{break-inside:avoid}thead{display:table-header-group}
aside{border-left:3px solid #b96b21;margin:18px 0;padding:8px 15px;background:#fff7ed}
aside p{margin:3px 0;color:#82440d}svg{width:100%;display:block;font-size:15px;font-weight:600}
footer{margin-top:30px;border-top:1px solid #dbe6e9;padding-top:12px}footer b{color:#7562be}
@media(max-width:650px){.stats{grid-template-columns:repeat(2,1fr)}main{margin:0}td,th{padding:6px 3px;font-size:12px}}
@page{margin:16mm}@media print{body{background:white;font-size:10pt;print-color-adjust:exact}main{margin:0;
max-width:none;padding:0}table,p,footer{font-size:9.5pt}h1{font-size:20pt}h2{font-size:14pt}strong{font-size:15pt}}
)css";

const Json& field(const Json& data, std::string_view name) {
    static const Json empty;
    auto it = data.find(name);
    return it != data.end() ? *it : empty;
}
double number(const Json& data, const string& name, double fallback = 0.) {
    const auto& item = field(data, name);
    return item.is_number() ? item.get<double>() : fallback;
}
bool flag(const Json& data, const string& name) { return field(data, name) == true; }

string escape(const string& value) {
    string s;
    for (char c : value) {
        switch (c) {
            case '&': s += "&amp;"; break;
            case '<': s += "&lt;"; break;
            case '>': s += "&gt;"; break;
            case '"': s += "&quot;"; break;
            case '\'': s += "&#39;"; break;
            default: s += c;
        }
    }
    return s;
}

string name(string key) {
    static const std::map<string, string> names = {
        {"level", "Audio level"}, {"rms_dbfs", "RMS level"}, {"pitch_hz", "Pitch estimate"},
        {"active", "Sound activity"}, {"clip_fraction", "Clipped samples"},
        {"scripted_false", "Scripted false statement"}, {"scene_change", "Frame change"},
        {"lip_ok", "Usable mouth"}, {"eye_ok", "Usable eyes"}, {"rapid_ok", "Rapid motion assessable"},
        {"pose_fresh", "Fresh pose check"}, {"camera_compensated", "Pan corrected"},
        {"speech", "Speech activity"}
    };
    if (auto it = names.find(key); it != names.end()) return it->second;
    std::replace(key.begin(), key.end(), '_', ' ');
    if (!key.empty()) key[0] = char(std::toupper(static_cast<unsigned char>(key[0])));
    return key;
}

string track(const string& key) { return key == "lips" ? "Lip reading" : "Audio"; }
string pct(double n, int precision = 1) { return str(100 * n, precision) + "%"; }
string seconds(double n) { return str(n) + " s"; }
string metric(const string& key, double value) {
    if (key == "pitch_hz") return str(value, 1) + " Hz";
    if (key == "rms_dbfs") return str(value, 1) + " dBFS";
    if (key == "head_roll" || key == "head_pitch" || key == "head_yaw" || key == "shoulder_roll")
        return str(value, 1) + "°";
    return pct(value);
}

std::int64_t millis(double time) {
    if (!std::isfinite(time) || std::abs(time) > 9e12) throw runtime_error("Invalid time in report");
    return std::max<std::int64_t>(0, std::llround(time * 1000));
}
string clockText(std::int64_t ms, bool srt = false) {
    std::ostringstream ss;
    ss << std::setfill('0');
    auto s = ms / 1000;
    if (srt || s >= 3600) ss << std::setw(2) << s / 3600 << ':';
    ss << std::setw(2) << s / 60 % 60 << ':' << std::setw(2) << s % 60;
    if (srt) ss << ',' << std::setw(3) << ms % 1000;
    else ss << '.' << ms / 100 % 10;
    return ss.str();
}
string at(double t) { return clockText(millis(t)); }
string count(const Json& d, const string& k) { return str(number(d, k), 0); }

string table(const Row& header, const Rows& rows) {
    std::ostringstream out;
    out << "<table><thead><tr>";
    for (const auto& h : header) out << "<th>" << escape(h) << "</th>";
    out << "</tr></thead><tbody>";
    for (const auto& row : rows) {
        out << "<tr>";
        for (const auto& val : row) out << "<td>" << escape(val) << "</td>";
        out << "</tr>";
    }
    out << "</tbody></table>";
    return out.str();
}

// Only ASCII identifiers and numeric cells enter a timeline. Missing values
// are empty, so spreadsheets can distinguish sensor loss from measured zero.
string csv(const Json& rows) {
    std::set<string> keys;
    if (!rows.is_null() && !rows.is_array()) throw runtime_error("Expected an array of timeline rows");
    for (const auto& row : rows) {
        if (!row.is_object()) throw runtime_error("Invalid timeline row");
        for (const auto& [k, value] : row.items()) {
            if (k.empty() || !std::isalpha(static_cast<unsigned char>(k.front())) ||
                !std::all_of(k.begin(), k.end(), [](unsigned char c) {
                    return c < 128 && (std::isalnum(c) || c == '_');
                })) throw runtime_error("Invalid timeline field name");
            if (!value.is_null() && !value.is_number()) throw runtime_error("Timeline cells must be numeric");
            if (k != "t") keys.insert(k);
        }
    }
    std::ostringstream out;
    out << 't';
    for (auto& k : keys) out << ',' << k;
    out << "\r\n";
    for (const auto& row : rows) {
        if (field(row, "t").is_number()) out << field(row, "t").dump();
        for (const auto& k : keys) {
            out << ',';
            const auto& cell = field(row, k);
            if (!cell.is_null()) out << cell.dump();
        }
        out << "\r\n";
    }
    return out.str();
}

using Cues = vector<const Json*>;
Cues finalCues(const Json& data) {
    Cues rows;
    for (const auto& c : field(data, "captions")) {
        const auto source = getstr(c, "source");
        if ((source == "audio" || source == "lips") && !flag(c, "provisional") &&
            !trim(getstr(c, "text")).empty()) rows.push_back(&c);
    }
    std::stable_sort(rows.begin(), rows.end(), [](const Json* a, const Json* b) {
        return number(*a, "start") < number(*b, "start");
    });
    return rows;
}

string subtitles(const Cues& rows, const string& source) {
    std::ostringstream out;
    int index = 0;
    for (const Json* row : rows) {
        if (getstr(*row, "source") != source) continue;
        auto start = millis(number(*row, "start"));
        auto end = std::max(start + 1, millis(number(*row, "end")));
        out << ++index << '\n' << clockText(start, true) << " --> " << clockText(end, true) << '\n';
        std::istringstream words(getstr(*row, "text"));
        bool first = true;
        for (string word; words >> word;) {
            if (!first) out << ' ';
            first = false;
            for (auto c : word) {
                if (c == '<') out << "‹";
                else if (c == '>') out << "›";
                else out << c;
            }
        }
        out << "\n\n";
    }
    return out.str();
}

string chart(const Json& rows, double duration) {
    if (rows.empty()) return "";
    double span = std::max(1., std::ceil(duration));
    for (const auto& row : rows)
        span = std::max(span, 1. + std::floor(number(row, "t")));
    double width = std::ceil(span / 240.), step = 780. * width / span;
    int tracks = 0;
    std::ostringstream body;
    const std::pair<string, string> palette[] = {
        {"mouth_motion", "#077d76"}, {"level", "#7562be"},
        {"torso_motion", "#34577f"}, {"scene_change", "#a6611b"}
    };
    for (const auto& [key, color] : palette) {
        std::map<int, std::pair<double, int>> buckets;
        for (const auto& row : rows) {
            if (!field(row, key).is_number()) continue;
            int bucket = static_cast<int>(std::max(0., number(row, "t")) / width);
            auto& [sum, n] = buckets[bucket];
            sum += number(row, key);
            ++n;
        }
        if (buckets.empty()) continue;
        int y = 12 + 70 * tracks++;
        body << "<text x='0' y='" << y+22 << "' fill='" << color << "'>" << name(key) << "</text>"
             << "<text x='0' y='" << y+41 << "' font-size='12' fill='#5c7080'>0 – 100%</text>"
             << "<path d='M150 " << y << "h780 M150 " << y+25 << "h780 M150 " << y+50
             << "h780' stroke='#dbe6e9'/>";
        for (auto [idx, bucket] : buckets) {
            double x = idx * step, h = 50 * std::clamp(bucket.first / bucket.second, 0., 1.);
            body << "<rect x='" << str(150+x) << "' y='" << str(y+50-h)
                 << "' width='" << str(std::min(step, 780-x)) << "' height='" << str(std::max(.9, h))
                 << "' fill='" << color << "'/>";
        }
    }
    if (!tracks) return "";
    int h = 70 * tracks + 30;
    std::ostringstream out;
    out << "<section class='together'><h2>Signal timeline</h2>"
        << "<svg role='img' aria-label='Session movement and audio levels' viewBox='0 0 995 " << h << "'>"
        << body.str();
    for (int i = 0; i <= 4; ++i) {
        out << "<text x='" << 150+195*i << "' y='" << h-8
            << "' text-anchor='middle' font-size='13' fill='#536c7c'>" << at(span*i/4) << "</text>";
    }
    out << "</svg><p>Each bar averages available observations in a " << str(width, 0)
        << "-second interval. Gaps indicate no samples. Levels use separate scales.</p></section>";
    return out.str();
}

constexpr std::pair<std::string_view, const char*> expressions[] = {
    {"expression_joy", "Joy"}, {"expression_sadness", "Sadness"},
    {"expression_anger", "Anger"}, {"expression_surprise", "Surprise"},
    {"expression_fear", "Fear"}, {"expression_disgust", "Disgust"},
    {"expression_neutral", "Neutral"}
};

string expressionSummary(const Json& metrics) {
    Rows rows;
    auto add = [&](const char* label, const Json& m) {
        if (m.empty()) return;
        rows.push_back({label, pct(number(m, "mean"), 0), pct(number(m, "max"), 0),
                        count(m, "samples"), field(m, "seconds").is_number()
                        ? seconds(number(m, "seconds")) : "—"});
    };
    for (const auto& [key, label] : expressions) add(label, field(metrics, key));
    const bool classified = !rows.empty();
    if (!classified) add("Happy-looking expression", field(metrics, "happy"));

    std::ostringstream out;
    if (!rows.empty()) {
        out << "<h2>Facial expressions</h2><p>"
            << (classified ? "Scores show how closely the visible expression matches each category."
                           : "The score reflects visible smiling.")
            << " Facial movements cannot establish how someone feels.</p>"
            << table({"Expression", "Session mean", "Peak", "Samples", "Observed time"}, rows);
    }
    if (const auto& tension = field(metrics, "facial_tension"); !tension.empty()) {
        rows.clear();
        add("Facial tension", tension);
        out << "<h2>Facial tension</h2><p>Lowered brows and pressed lips can have many causes. "
               "This score cannot measure stress.</p>"
            << table({"Movement", "Session mean", "Peak", "Samples", "Observed time"}, rows);
    }
    return out.str();
}

string comparison(const Json& d) {
    if (!flag(d, "reference_enabled")) return "";
    const auto& history = field(d, "reference_history");
    const auto& recent = history.empty() ? d : history.back();
    Rows rows;
    for (const auto& [k, v] : field(recent, "neighbors").items()) {
        // The scripted label has one combined score in place of votes.
        const bool votes = number(v, "k") > 0, score = field(v, "percent").is_number();
        if (getstr(v, "status") != "ready" || !(votes || score)) continue;
        rows.push_back({name(k), votes ? count(v, "yes") + " / " + count(v, "k") : "Combined cues",
                        pct(votes ? number(v, "yes") / number(v, "k") : number(v, "percent") / 100, 0),
                        field(v, "balanced_accuracy").is_number() ? pct(number(v,"balanced_accuracy"), 0) : "—"});
    }
    string text = "<h2>Personal reference comparison</h2><p>Practice match counts labels on similar "
                  "windows recorded by this participant. It cannot assess honesty or diagnose a condition.</p>";
    if (rows.empty()) return text + "<p>No comparable window had sufficient labeled examples.</p>";
    return text + "<p>Most recent comparable eight-second window ending at " +
           at(number(recent, "t", number(d, "duration"))) +
           ". Each share counts nearby examples marked yes. Labels can overlap.</p>" +
           table({"Practice label","Yes / nearby examples","Share labeled yes","Held-out balanced accuracy"}, rows);
}

string timing(const Json& d, bool display) {
    const Json& lag = field(d, display ? "display_latency_seconds" : "caption_latency_seconds");
    if (lag.empty()) return "";
    Row headings = {"Track", display ? "Observed" : "Segments", "Median after end", "95th %ile after end"};
    if (!display) headings.push_back("Median from start");
    Rows rows;
    for (const auto& [key, v] : lag.items()) {
        const auto& after = field(v, "lag_after_end");
        Row row{track(key), count(v, "segments"), seconds(number(after, "p50")), seconds(number(after, "p95"))};
        if (!display) row.push_back(seconds(number(field(v, "delay_from_start"), "p50")));
        rows.push_back(std::move(row));
    }
    string text = display ? "<h2>Live display timing</h2><p>Includes drafts and only observed screen updates.</p>"
                          : "<h2>Caption timing</h2><p>Delay to decoder output includes buffering and inference. "
                            "Display refresh adds time.</p>";
    return text + table(headings, rows);
}

string countsTable(const Json& counts, const string& label) {
    Rows rows;
    for (const auto& [k, v] : counts.items()) rows.push_back({k, dump(v)});
    return table({label, "Count"}, rows);
}

string report(const Json& d, const string& stamp, const Cues& cues) {
    double duration = number(d, "duration"), frames = number(d, "frames");
    double audio = number(d, "audio_seconds"), active = number(d, "active_seconds");
    const auto& metrics = field(d, "metrics");
    const auto& models = field(d, "models");
    const auto& dropped = field(d, "dropped");
    const auto& observations = field(d, "observed_seconds");
    string vision = getstr(models, "vision");
    bool tracked = vision == "ready" || vision == "error";
    string title = getstr(d, "name"), kinds;
    for (const auto& k : field(d, "kinds")) {
        if (!kinds.empty()) kinds += " + ";
        kinds += name(k.get<string>());
    }
    string phase = flag(d,"stopped") && !flag(d,"live") ? "Stopped early" : name(getstr(d, "phase"));
    const auto version = getstr(d, "version");
    const auto product = version.empty() ? "Lie2Me" : "Lie2Me v" + escape(version);
    std::ostringstream out;
    out << R"html(<!doctype html><html lang="en"><meta charset="utf-8">
<meta http-equiv="Content-Security-Policy" content="default-src 'none'; style-src 'unsafe-inline'">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>)html" << product << " · Session report</title><style>" << style << "</style><body><main>"
        << "<header><b>" << product << "</b><span>Session report &nbsp; · &nbsp; " << escape(stamp)
        << "</span></header><h1>" << escape(title.empty() ? "Untitled session" : title)
        << "</h1><p>" << escape(kinds) << " &nbsp; · &nbsp; " << escape(phase) << "</p>"
        << "<div class='stats'>";
    auto box = [&](const char* label, const string& value) {
        out << "<div><small>" << label << "</small><strong>" << value << "</strong></div>";
    };
    box("Duration", at(duration));
    box("Analyzed frames", frames ? str(frames, 0) : "—");
    box("Sound activity", audio ? pct(active / audio) : "—");
    box("Caption segments", std::to_string(cues.size()));
    out << "</div><p>Movement scores describe visible changes. Sound activity measures time above "
           "the level threshold. Neither signal establishes mental state, intent or truthfulness.</p>";
    for (string kind : {"errors", "warnings"}) {
        if (field(d, kind).empty()) continue;
        out << "<aside>";
        for (const auto& item : d.at(kind))
            out << "<p><b>" << (kind == "errors" ? "Error" : "Warning") << "</b> &nbsp; "
                << escape(item.get<string>()) << "</p>";
        out << "</aside>";
    }
    out << expressionSummary(metrics);
    out << chart(field(d, "timeline"), duration) << "<h2>Input coverage</h2>";
    if (frames) {
        Rows rows;
        auto add = [&](const string& label, double n, double total) {
            rows.push_back({label, str(n, 0) + " / " + str(total, 0), total ? pct(n/total) : "—"});
        };
        add("Frames analyzed", frames, number(d, "input_frames", frames));
        if (tracked) {
            add("Single face", number(d, "face_frames"), frames);
            add("Body pose", number(d, "pose_frames"), frames);
            add("Usable mouth view", number(d, "lip_frames"), frames);
            add("Stable for rapid tracking", number(d, "rapid_frames"), frames);
        }
        out << table({"Measure", "Count", "Share"}, rows)
            << "<p>Tracking coverage uses analyzed frames at their original observation times. "
               "Skipped pose checks count as unobserved.</p>";
        if (tracked && duration && !observations.empty()) {
            rows.clear();
            for (const auto& [k, sec] : observations.items()) {
                double s = sec.get<double>();
                rows.push_back({name(k), seconds(s), pct(s / duration)});
            }
            out << table({"Region / check", "Observed", "Share of session"}, rows);
        }
    }
    if (audio) {
        out << "<p>Audio captured for " << seconds(audio) << ". Sound exceeded the activity threshold for "
            << seconds(active) << ". Clipped samples accounted for " << pct(number(d, "clipped_seconds") / audio, 2)
            << " of the audio.</p>";
    }
    if (!models.empty()) {
        out << "<p>";
        for (const auto& [k, v] : models.items())
            out << "<b>" << escape(name(k)) << "</b> " << escape(v.get<string>()) << " &nbsp; ";
        out << "</p>";
    }
    if (number(dropped, "video") || number(dropped, "audio") || number(dropped, "lips")) {
        out << "<p>Skipped " << count(dropped, "video") << " frames, " << count(dropped, "audio")
            << " audio segments and " << count(dropped, "lips") << " visual overflow periods.</p>";
    }
    if (const auto& replay = field(d, "replay"); !replay.empty()) {
        out << "<p>File recovery " << escape(getstr(replay, "status")) << ". The initial pass skipped "
            << count(field(replay, "dropped"), "video") << " tracking frames. Live timings describe that first pass.</p>";
    }
    if (const auto& skipped = field(d, "skip_counts"); !skipped.empty()) {
        out << "<h2>Gaps and rejected input</h2>" << countsTable(skipped, "Track and reason")
            << "<p>See report.json for time intervals.</p>";
    }
    if (field(d, "finish_seconds").is_number())
        out << "<p>Finalization took " << seconds(number(d, "finish_seconds")) << ".</p>";
    out << "<h2>English captions</h2><p>Audio and lip-reading tracks are independent estimates. "
           "Time ranges can overlap. Check the source before quoting either track.</p>";
    if (cues.empty()) out << "<p>No captions were produced.</p>";
    else {
        Rows rows;
        for (auto* c : cues) {
            string label = track(getstr(*c, "source"));
            if (flag(*c, "limited_tracking")) label += " · Limited tracking";
            rows.push_back({at(number(*c, "start")) + " – " + at(number(*c, "end")),
                            label, getstr(*c, "text")});
        }
        out << table({"Time range", "Track", "English hypothesis"}, rows);
    }
    out << timing(d, false) << timing(d, true);
    if (const auto& notes = field(d, "notes"); !notes.empty()) {
        Rows rows;
        for (const auto& n : notes) rows.push_back({at(number(n,"t")), getstr(n,"text")});
        out << "<h2>Session notes</h2>" << table({"Time", "Note"}, rows);
    }
    out << comparison(d);
    if (!metrics.empty()) {
        Rows rows;
        for (const auto& [key, m] : metrics.items()) {
            if (key == "happy" || key == "facial_tension" ||
                std::any_of(std::begin(expressions), std::end(expressions),
                            [&](const auto& entry) { return key == entry.first; })) continue;
            rows.push_back({name(key),
                            metric(key, number(m, "mean")), metric(key, number(m, "max")),
                            count(m, "samples"), field(m, "seconds").is_number()
                            ? seconds(number(m, "seconds")) : "—"});
        }
        if (!rows.empty())
            out << "<h2>Measured signals</h2><p>Means are weighted by observed time. Peaks use valid samples. "
                   "Movement percentages describe relative intensity on each signal’s own scale.</p>"
                << table({"Signal", "Mean", "Maximum", "Samples", "Observed time"}, rows);
    }
    if (const auto& counts = field(d, "event_counts"); !counts.empty()) {
        out << "<h2>Detected events</h2><p>Event timestamps and individual observations are included "
               "in report.json.</p>" << countsTable(counts, "Observation");
    }
    out << "<footer><b>" << product
        << "</b><span>Local export &nbsp; · &nbsp; No source media embedded</span></footer></main></body></html>\n";
    return out.str();
}

void prepare(Json& j) {
    if (j.is_object()) {
        for (const char* key : {"game", "game_enabled", "lie", "lie_meter", "image", "alignment", "lip_features"})
            j.erase(key);
    }
    if (j.is_structured()) {
        for (auto& v : j) prepare(v);
    } else if (j.is_number_float() && !std::isfinite(j.get<double>())) {
        throw runtime_error("Non-finite value in report");
    }
}
} // namespace

fs::path export_bundle(const Json& data, const fs::path& directory) {
    if (!data.is_object()) throw runtime_error("Expected a session report object");
    Json d = data;
    prepare(d);
    auto base = fs::absolute(directory);
    fs::create_directories(base.parent_path());
    auto createPrivate = [](const fs::path& dir) {
#ifdef _WIN32
        // Inherit the user profile directory's ACL.
        return fs::create_directory(dir);
#else
        return ::mkdir(dir.c_str(), 0700) == 0;
#endif
    };
    if (!createPrivate(base) && !fs::is_directory(base))
        throw runtime_error("Cannot create report directory");
    auto now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    if (localtime_s(&local, &now)) throw runtime_error("Cannot determine local time");
#else
    if (!localtime_r(&now, &local)) throw runtime_error("Cannot determine local time");
#endif
    char prefix[64]{}, date[128]{};
    std::strftime(prefix, sizeof(prefix), "Lie2Me-%Y%m%d-%H%M%S-", &local);
    std::strftime(date, sizeof(date), "%d %b %Y · %H:%M %Z", &local);
    auto root = base / (string(prefix) + uuid());
    if (!createPrivate(root)) throw runtime_error("Cannot create private export");
    try {
        auto cues = finalCues(d);
        write_private(root / "report.json", dump(d, 2) + "\n");
        write_private(root / "timeline.csv", csv(field(d, "timeline")));
        for (string source : {"lips", "audio"}) {
            string text = subtitles(cues, source);
            if (!text.empty()) write_private(root / (source + ".srt"), text);
        }
        write_private(root / "report.html", report(d, date, cues));
    } catch (...) {
        std::error_code ec;
        fs::remove_all(root, ec);
        throw;
    }
    return root;
}
} // namespace sl
