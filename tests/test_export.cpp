#include "export.hpp"
#include "util.hpp"
#include <limits>

using namespace sl;
namespace {
void require(bool ok, const char* message) {
    if (!ok) throw runtime_error(message);
}
void test(const fs::path& base) {
    auto data = Json::parse(R"json({
        "name":"../<script>private</script> & 米", "duration":19.9,
        "kinds":["audio","video"], "phase":"done", "frames":180, "input_frames":200, "face_frames":90,
        "observed_seconds":{"lip_ok":6,"camera_compensated":2},
        "models":{"vision":"ready","audio":"ready"}, "audio_seconds":18, "active_seconds":9,
        "captions":[
            {"source":"lips","start":3.8,"end":6.0,"text":"HELLO","limited_tracking":true},
            {"source":"audio","start":0.324,"end":1.167,"text":"Can you hear me?"},
            {"source":"lips","start":0,"end":1.35,"text":"CAN\n\nYOU"},
            {"source":"audio","start":1.16,"end":3,"text":"draft cue","provisional":true}
        ],
        "dropped":{"video":20}, "skip_counts":{"video · Tracking queue full":20},
        "replay":{"status":"complete","dropped":{"video":20}}, "finish_seconds":0.4,
        "timeline":[{"t":0,"level":0.45,"mouth_motion":0},{"t":3,"level":0}],
        "warnings":["<img src=x>"], "errors":["</p><script>bad()</script>"],
        "notes":[{"t":0.33,"text":"<iframe>"}], "event_counts":{"Blink":3},
        "metrics":{"pitch_hz":{"mean":105,"max":134.6,"samples":22,"seconds":2.2},
                   "happy":{"mean":0.414,"max":0.9,"samples":90},
                   "head_yaw":{"mean":-0.5,"max":7,"samples":45}},
        "reference_enabled":true,
        "reference_history":[{"t":16,"neighbors":{
            "stressed":{"status":"out_of_range","k":0},
            "scripted_false":{"status":"ready","yes":2,"k":5,"percent":40}}}],
        "caption_latency_seconds":{"audio":{"segments":2,"lag_after_end":{"p50":0.8,"p95":1.1},
                                                 "delay_from_start":{"p50":2.9}}},
        "display_latency_seconds":{"audio":{"segments":2,"lag_after_end":{"p50":0.85,"p95":1.4}}}
    })json");

    auto a = export_bundle(data, base);
    auto b = export_bundle(data, base);
    require(a != b && a.parent_path() == base, "export isolation");
    // Windows inherits the profile's ACL. POSIX mode bits apply on Ubuntu and macOS.
#ifndef _WIN32
    auto mode = [](const fs::path& p) { return fs::status(p).permissions() & fs::perms::all; };
    require(mode(a) == fs::perms::owner_all && mode(base) == fs::perms::owner_all, "directory privacy");
    for (auto& item : fs::directory_iterator(a))
        require(mode(item.path()) == (fs::perms::owner_read | fs::perms::owner_write), "file privacy");
#endif
    require(Json::parse(read(a / "report.json")) == data, "report JSON changed");
    auto html = read(a / "report.html");
    for (auto unwanted : {"<script", "<img", "<iframe", "https://", "http://", "draft cue", "lie_meter"})
        require(html.find(unwanted) == string::npos, unwanted);
    for (auto content : {"&lt;script&gt;", "&amp; 米", "2 / 5", "40%", "Scripted false statement",
                         "105.0 Hz", "-0.5°", "90 / 180", "Signal timeline", "Blink", "Skipped 20 frames",
                         "Happy-looking expression", "41%", "Live display timing", "1.40 s",
                         "Limited tracking", "File recovery complete", "Pan corrected"})
        require(html.find(content) != string::npos, content);
    require(html.find("Happy-looking expression") == html.rfind("Happy-looking expression"),
            "duplicated legacy smile score");
    require(read(a / "lips.srt") ==
        "1\n00:00:00,000 --> 00:00:01,350\nCAN YOU\n\n2\n00:00:03,800 --> 00:00:06,000\nHELLO\n\n", "lip SRT");
    require(read(a / "audio.srt") ==
        "1\n00:00:00,324 --> 00:00:01,167\nCan you hear me?\n\n", "audio SRT");
    require(read(a / "timeline.csv") == "t,level,mouth_motion\r\n0,0.45,0\r\n3,0,\r\n", "sparse CSV");

    auto empty = export_bundle(Json::object(), base);
    require(!fs::exists(empty/"lips.srt") && !fs::exists(empty/"audio.srt"), "empty caption track");
    require(read(empty / "report.html").find("Facial expressions") == string::npos,
            "empty report shows facial estimates");
    Json privateData = data;
    privateData["game"] = {{"points", 80}};
    privateData["metrics"]["lie_meter"] = 10;
    privateData["timeline"][0]["lie_meter"] = 10;
    auto safe = export_bundle(privateData, base);
    require(Json::parse(read(safe / "report.json")) == data, "game leaked into export");
    require(read(safe / "timeline.csv").find("lie_meter") == string::npos, "game leaked into CSV");
    require(privateData.contains("game"), "export changed input");

    for (auto row : {Json{{"level","=5+1"}}, Json{{"=BAD",.1}}, Json{{"level",std::numeric_limits<double>::infinity()}}}) {
        bool caught = false;
        try { (void)export_bundle(Json{{"timeline",Json::array({row})}}, base); }
        catch (const std::exception&) { caught = true; }
        require(caught, "invalid timeline accepted");
    }
    require(std::distance(fs::directory_iterator(base),fs::directory_iterator{}) == 4,
            "a failed export left a partial report");
}

void testExpressions(const fs::path& base) {
    auto data = Json::parse(R"json({
        "metrics":{
            "expression_joy":{"mean":0.36,"max":0.83,"samples":40,"seconds":2},
            "expression_sadness":{"mean":0.13,"max":0.45,"samples":40},
            "expression_anger":{"mean":0.08,"max":0.23,"samples":40},
            "expression_surprise":{"mean":0.07,"max":0.28,"samples":40},
            "expression_fear":{"mean":0.04,"max":0.1,"samples":40},
            "expression_disgust":{"mean":0,"max":0,"samples":40},
            "expression_neutral":{"mean":0.32,"max":0.74,"samples":40},
            "facial_tension":{"mean":0.28,"max":0.75,"samples":42},
            "happy":{"mean":0.43,"max":0.91,"samples":42}
        },
        "timeline":[{"t":0,"expression_joy":0.36,"facial_tension":0.28}],
        "reference_enabled":true,
        "neighbors":{"stressed":{"status":"ready","yes":3,"k":5}}
    })json");
    auto folder = export_bundle(data, base);
    auto html = read(folder / "report.html");
    for (auto expected : {"Facial expressions", "Joy</td><td>36%</td><td>83%</td><td>40</td><td>2.00 s",
                          "Sadness</td><td>13%", "Anger</td><td>8%", "Surprise</td><td>7%",
                          "Fear</td><td>4%", "Disgust</td><td>0%", "Neutral</td><td>32%",
                          "Facial tension</td><td>28%</td><td>75%", "cannot measure stress",
                          "Personal reference comparison", "Stressed</td><td>3 / 5"})
        require(html.find(expected) != string::npos, expected);
    for (auto unwanted : {"Happy-looking expression", "Measured signals", "Expression joy"})
        require(html.find(unwanted) == string::npos, unwanted);
    require(Json::parse(read(folder / "report.json")) == data, "expression JSON changed");
    require(read(folder / "timeline.csv") == "t,expression_joy,facial_tension\r\n0,0.36,0.28\r\n",
            "expression timeline");
}
} // namespace

int main() {
    auto base = fs::temp_directory_path() / ("sl-test-" + uuid());
    try {
        test(base);
        testExpressions(base);
        fs::remove_all(base);
        std::cout << "Report export checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::error_code ec;
        fs::remove_all(base, ec);
        std::cerr << "Report export test failed: " << e.what() << '\n';
        return 1;
    }
}
