#include "media.hpp"
#include "camera.hpp"
#include <linux/videodev2.h>

using namespace sl;

namespace {
void require(bool condition, const string &message) {
    if (!condition)
        throw runtime_error(message);
}
void near(double actual, double expected, const string &what, double tolerance = .0011) {
    require(std::isfinite(actual) && std::abs(actual - expected) <= tolerance,
            what + " expected " + str(expected, 5) + ", got " + str(actual, 5));
}

struct TempFolder {
    fs::path dir = fs::temp_directory_path() / ("sl-media-" + uuid());
    TempFolder() { require(fs::create_directory(dir), "Temporary directory"); }
    ~TempFolder() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    fs::path generate(string name, vector<string> args) const {
        auto path = dir / name;
        vector<string> cmd{"ffmpeg", "-nostdin", "-hide_banner", "-loglevel", "error", "-filter_threads", "1"};
        cmd.insert(cmd.end(), args.begin(), args.end());
        cmd.insert(cmd.end(), {"-threads", "1", path.string()});
        run_command(cmd);
        return path;
    }
};

struct Capture {
    vector<std::shared_ptr<const Frame>> frames;
    vector<AudioBlock> blocks;
    vector<string> warnings;
    void run(const Source &src, bool video, size_t stopAfter = 0) {
        std::atomic_bool stop{false};
        Feed feed{src, stop, now(),
                  [&](auto f) {
                      frames.push_back(std::move(f));
                      if (frames.size() == stopAfter)
                          stop = true;
                  },
                  [&](auto block) {
                      blocks.push_back(std::move(block));
                      if (blocks.size() == stopAfter)
                          stop = true;
                  },
                  [&](auto warning) { warnings.push_back(std::move(warning)); }};
        feed.run(video);
    }
};

void cadence(const TempFolder &tmp) {
    for (int fps : {5, 60}) {
        string rate = std::to_string(fps);
        auto path = tmp.generate(rate + " fps.mkv", {"-f", "lavfi", "-i",
                                 "testsrc2=s=160x120:r=" + rate + ":d=1", "-c:v", "ffv1"});
        auto src = probe(path);
        near(src.fps, fps, "Frame rate");
        near(src.total, 1, "Recording duration");
        require(src.kinds() == Json::array({"video"}), "Video-only probe");
        Capture result;
        result.run(src, true);
        require(result.frames.size() == size_t(fps), "Changed frame count at " + rate + " fps");
        double duration = 0;
        for (int i = 0; i < fps; ++i) {
            auto &f = *result.frames[i];
            require(f.w == 160 && f.h == 120 && f.rgb.size() == 160 * 120 * 3, "RGB image dimensions");
            near(f.t, double(i) / fps, "Source timestamp");
            near(f.duration, 1. / fps, "Frame duration");
            duration += f.duration;
        }
        near(duration, 1., "Total exposure", .002);
        bool rejected = false;
        try {
            src.select(false, true);
        } catch (const runtime_error &) {
            rejected = true;
        }
        require(rejected, "Missing audio track accepted");
    }
}

void discontinuities(const TempFolder &tmp) {
    auto path = tmp.generate("gaps.mkv", {
        "-f", "lavfi", "-i", "testsrc2=s=160x120:r=25:d=1",
        "-itsoffset", "0.25", "-f", "lavfi", "-i", "sine=frequency=220:sample_rate=48000:duration=1.16",
        "-vf", "setpts='PTS+1/TB*gte(T,0.4)'", "-fps_mode", "passthrough",
        "-af", "asetnsamples=n=960,asetpts='PTS+2/TB*gte(N,25920)'", "-ac", "2",
        "-c:v", "ffv1", "-c:a", "pcm_s16le"});
    auto src = probe(path);
    require(src.vi >= 0 && src.ai >= 0, "Missing input track");
    near(src.ao, .25, "Audio offset");
    near(src.vo, 0, "Video offset");
    Capture result;
    result.run(src, true);
    require(result.frames.size() == 25, "Gap filled with invented frames");
    for (int i = 0; i < 25; ++i) {
        near(result.frames[i]->t, i / 25. + (i >= 10), "Video gap");
        near(result.frames[i]->duration, .04, "Frame stretched across gap");
    }
    src.select(false, true);
    result.run(src, false);
    auto &audio = result.blocks;
    require(audio.size() == 13, "Audio block count " + std::to_string(audio.size()));
    for (int i = 0; i < 13; ++i) {
        near(audio[i].t, i < 6 ? .25 + i * .1 : 2.79 + (i - 6) * .1, "Audio gap");
        const size_t samples = i == 5 ? 640 : i == 12 ? 320 : 1600;
        require(audio[i].pcm.size() == samples, "PCM block split or tail flush");
        require(*std::max_element(audio[i].pcm.begin(), audio[i].pcm.end()) > 500, "Muted audio");
    }
}

void rotation(const TempFolder &tmp) {
    auto path = tmp.generate("landscape.mp4", {"-f", "lavfi", "-i", "testsrc2=s=1600x900:r=10:d=0.2",
                                             "-c:v", "mpeg4"});
    auto turned = tmp.generate("portrait.mp4", {"-display_rotation:v:0", "90", "-i", path.string(),
                                               "-c", "copy"});
    Capture original, rotated;
    original.run(probe(path), true);
    rotated.run(probe(turned), true);
    require(original.frames.size() == 2 && rotated.frames.size() == 2, "MP4 frame count");
    auto &a = *original.frames.front(), &b = *rotated.frames.front();
    require(a.w == 1280 && a.h == 720 && b.w == 720 && b.h == 1280, "Bounded size after rotation");
    for (int y = 0; y < b.h; ++y)
        for (int x = 0; x < b.w; ++x) {
            const auto p = &a.rgb[3 * (x * a.w + (a.w - y - 1))];
            const auto q = &b.rgb[3 * (y * b.w + x)];
            if (!std::equal(p, p + 3, q))
                throw runtime_error("Display matrix rotation mismatch");
        }
}

// Overwrite part of the payload while leaving the container's index intact.
void damage(const fs::path &path, size_t bytes) {
    std::fstream file(path, std::ios::in | std::ios::out | std::ios::binary);
    file.seekp(std::streamoff(fs::file_size(path) * 2 / 5));
    uint32_t noise = 12345;
    for (size_t i = 0; i < bytes; ++i) {
        noise = noise * 1664525 + 1013904223;
        file.put(char(noise >> 24));
    }
    require(file.good(), "Damage a recording");
}

void damagedFiles(const TempFolder &tmp) {
    auto path = tmp.generate("damaged.mov", {"-f", "lavfi", "-i", "testsrc2=s=320x240:r=25:d=4",
                                             "-f", "lavfi", "-i", "sine=frequency=300:sample_rate=48000:duration=4",
                                             "-c:v", "png", "-c:a", "aac"});
    damage(path, 60000);
    auto src = probe(path);
    Capture video, audio;
    video.run(src, true);
    require(video.frames.size() >= 90 && video.frames.size() < 100, "Damaged pictures ended the recording");
    near(video.frames.back()->t, 3.96, "Last picture after damage");
    require(video.warnings.size() == 1 && video.warnings[0].find("damaged") != string::npos, "Unreported damage");

    path = tmp.generate("damaged.m4a", {"-f", "lavfi", "-i", "sine=frequency=300:sample_rate=48000:duration=12",
                                        "-c:a", "aac"});
    damage(path, 4096);
    audio.run(probe(path), false);
    require(!audio.blocks.empty() && audio.blocks.back().t > 11.5, "Damaged sound ended the recording");
    require(audio.warnings.size() == 1, "Unreported sound damage");
    // A file with nothing left to decode is still an error.
    path = tmp.generate("destroyed.m4a", {"-f", "lavfi", "-i", "sine=frequency=300:duration=2", "-c:a", "aac"});
    auto src2 = probe(path);
    std::ofstream(path, std::ios::binary | std::ios::trunc) << "not a recording";
    bool rejected = false;
    try {
        Capture none;
        none.run(src2, false);
    } catch (const runtime_error &) {
        rejected = true;
    }
    require(rejected, "Unreadable file accepted");
}

void colors(const TempFolder &tmp) {
    auto check = [&](const string &name, const string &size, const string &matrix, const string &range, bool tagged) {
        vector<string> args{"-f", "lavfi", "-i", "color=c=0xC86432:s=" + size + ":r=5:d=0.4,format=gbrp,"
                            "scale=out_color_matrix=" + matrix + ":out_range=" + range + ",format=yuv444p",
                            "-c:v", "ffv1", "-color_range", range};
        if (tagged)
            args.insert(args.end(), {"-colorspace", matrix == "bt601" ? "smpte170m" : matrix});
        Capture result;
        result.run(probe(tmp.generate(name + ".mkv", args)), true);
        const auto &f = *result.frames.at(0);
        const auto *p = &f.rgb[3 * (f.h / 2 * f.w + f.w / 2)];
        for (auto [actual, expected] : {std::pair{p[0], 200}, std::pair{p[1], 100}, std::pair{p[2], 50}})
            if (std::abs(int(actual) - expected) > 3)
                throw runtime_error(name + " color " + std::to_string(p[0]) + "," + std::to_string(p[1]) + "," +
                                    std::to_string(p[2]));
    };
    check("HD limited", "1280x720", "bt709", "tv", true);
    check("HD full range", "1280x720", "bt709", "pc", true);
    check("HD untagged", "1280x720", "bt709", "tv", false);
    check("SD untagged", "640x480", "bt601", "tv", false);
    check("SD tagged HD", "640x480", "bt709", "tv", true);
}

void thinning(const TempFolder &tmp) {
    for (auto [fps, stride] : {std::pair{0., 1}, std::pair{24., 1}, std::pair{30., 1}, std::pair{45., 1},
                               std::pair{47.952, 2}, std::pair{50., 2}, std::pair{59.94, 2}, std::pair{120., 4}})
        require(analysisStride(fps) == stride, "Analysis stride at " + str(fps));
    auto src = probe(tmp.generate("fast.mkv", {"-f", "lavfi", "-i", "testsrc2=s=160x120:r=60:d=1", "-c:v", "ffv1"}));
    src.stride = analysisStride(src.fps);
    Capture result;
    result.run(src, true);
    require(result.frames.size() == 30, "Kept " + std::to_string(result.frames.size()) + " of 60 frames");
    double covered = 0;
    for (int i = 0; i < 30; ++i) {
        near(result.frames[i]->t, i / 30., "Kept frame time");
        covered += result.frames[i]->duration;
    }
    near(covered, 1., "Skipped frames left a gap", .003);
}

void sharedFrames(const TempFolder &tmp) {
    auto path = tmp.generate("rgb.mov", {"-f", "lavfi", "-i", "testsrc=s=321x179:r=24:d=1",
                                         "-c:v", "rawvideo", "-pix_fmt", "rgb24"});
    auto raw = tmp.generate("frames.rgb", {"-i", path.string(), "-pix_fmt", "rgb24", "-f", "rawvideo"});
    const auto expected = read(raw);
    constexpr size_t n = 321 * 179 * 3;
    require(expected.size() == n * 24, "RGB test data");
    std::shared_ptr<const Frame> held;
    std::atomic_bool stop{false};
    int index = 0;
    auto matches = [&](const Frame &f, int i) {
        return f.rgb.size() == n && i < 24 &&
               std::equal(f.rgb.begin(), f.rgb.end(),
                          reinterpret_cast<const uint8_t *>(expected.data()) + n * i);
    };
    Feed feed{probe(path), stop, now(), [&](auto frame) {
                  if (index == 0)
                      held = frame;
                  require(matches(*frame, index++), "Raw video pixels changed");
                  require(matches(*held, 0), "Reused a frame with an active reader");
              }, [](auto) {}, [](auto warning) { throw runtime_error(warning); }};
    feed.run(true);
    require(index == 24 && matches(*held, 0), "Held frame changed after stream shutdown");
}

void simulatedLive() {
    // Both sources use deterministic filter graphs. No camera or microphone is opened.
    Source src;
    src.live = true;
    src.vi = src.ai = 0;
    src.camera = {"-f", "lavfi", "-i", R"(testsrc2=s=160x120:r=30:d=1,setpts=PTS+1/TB*gte(T\,0.5))"};
    src.mic = {"-f", "lavfi", "-i",
               R"(sine=frequency=280:duration=1:sample_rate=16000,asetnsamples=n=800,asetpts=PTS+2/TB*gte(T\,0.5))"};
    Capture video, audio;
    video.run(src, true, 30);
    audio.run(src, false, 10);
    require(video.frames.size() == 30 && audio.blocks.size() == 10, "Unexpected live count");
    near(video.frames[15]->t - video.frames.front()->t, 1.5, "Live frame timing");
    near(audio.blocks[5].t - audio.blocks.front().t, 2.5, "Live audio timing");
    for (auto &a : audio.blocks)
        near(a.duration(), .1, "Live audio block duration");
    require(video.warnings.empty() && audio.warnings.empty(), "Unexpected live capture fallback");

    // Simulate a device disappearing after it successfully delivered data.
    src.camera = {"-f", "lavfi", "-i", "testsrc2=s=160x120:r=5:d=0.4"};
    Capture interrupted;
    bool reported = false;
    try {
        interrupted.run(src, true);
    } catch (const runtime_error &e) {
        reported = string(e.what()).find("ended unexpectedly") != string::npos;
    }
    require(reported && interrupted.frames.size() == 2, "Live source loss not reported");
}

void captureFailures(const TempFolder &tmp) {
    // Substitute a short-lived fake FFmpeg for deterministic failure modes.
    // The successful fallback runs real FFmpeg with a generated color source.
    const auto exe = tmp.dir / "ffmpeg";
    std::ofstream(exe) << R"(#!/bin/sh
case "$*" in
    *fixture-busy*)
        head -c 131072 /dev/zero >&2
        echo 'private-name: Device or resource busy' >&2 ;;
    *fixture-denied*) echo 'private-name: Permission denied' >&2 ;;
    *fixture-invalid*) echo 'private-name: Invalid argument' >&2 ;;
    *fixture-stall*) exec sleep 60 ;;
    *) PATH=${PATH#*:}; export PATH; exec ffmpeg "$@" ;;
esac
exit 1
)";
    fs::permissions(exe, fs::perms::owner_all);
    struct RestorePath {
        string old = std::getenv("PATH");
        ~RestorePath() { setenv("PATH", old.c_str(), 1); }
    } path;
    require(!setenv("PATH", (tmp.dir.string() + ":" + path.old).c_str(), 1), "Set test path");
    Source src;
    src.live = true;
    src.vi = 0;
    src.fallback = {"-f", "lavfi", "-i", "color=s=64x64:r=25:d=0.2"};
    for (auto [mode, expected] : {std::pair{"fixture-busy", "Device busy"},
                                  std::pair{"fixture-denied", "Permission denied"}}) {
        src.camera = {"-i", mode};
        Capture failed;
        string error;
        try {
            failed.run(src, true, 2);
        } catch (const runtime_error &e) {
            error = e.what();
        }
        require(error.find(expected) != string::npos && error.find("private-name") == string::npos,
                "Expected a specific, sanitized device diagnostic");
        require(failed.frames.empty() && failed.warnings.empty(), "Retried a permanent device failure");
    }
    for (auto mode : {"fixture-invalid", "fixture-stall"}) {
        src.camera = {"-i", mode};
        Capture recovered;
        auto start = now();
        recovered.run(src, true, 2);
        require(recovered.frames.size() == 2 && recovered.warnings.size() == 1, "Mode fallback");
        require(now() - start < 12, "Device deadline restarted during format probing");
    }
    std::atomic_bool stop{false};
    bool retried = false;
    Feed feed{src, stop, now(), [](auto) {}, [](auto) {}, [&](auto) { retried = true; }};
    std::jthread cancel([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(150));
        stop = true;
    });
    feed.run(true);
    require(!retried && now() - feed.start < 2, "Stop blocked on a stalled camera");
}

void negotiation() {
    auto cams = camera::choices({
        {3, "USB IR camera", ":", true}, {2, "USB IR camera", ":capture:", true},
        {1, "USB camera", ":", true}, {0, "USB camera", ":capture:", true},
        {10, "External webcam", ":capture:", true}, {4, "Output only", ":output:", true},
        {8, "Webcam", ":capture:", true}, {5, "Locked camera", ":capture:", false}});
    require(cams.size() == 5, "Filter metadata and output nodes");
    require(cams[0]["id"] == "/dev/video0" && cams[1]["id"] == "/dev/video8" &&
            cams[2]["id"] == "/dev/video10" && cams[3]["id"] == "/dev/video2" &&
            cams[4]["id"] == "/dev/video5", "Accessible colour inputs first, numeric order");
    require(camera::choices({{0, "Camera", ":", true}}).empty(), "No usable capture nodes");
    require(camera::preferred({{V4L2_PIX_FMT_MJPEG, 1280, 720, 1, 5},
                               {V4L2_PIX_FMT_MJPEG, 640, 480, 1000, 30000},
                               {V4L2_PIX_FMT_YUYV, 640, 480, 1, 10}}) ==
            vector<string>{"-input_format", "mjpeg", "-framerate", "30", "-video_size", "640x480"},
            "Camera mode must favor usable cadence");
    require(camera::preferred({{V4L2_PIX_FMT_YUYV, 640, 480, 1001, 30000}}).at(3) == "30000/1001",
            "Preserve fractional camera frame rate");
    require(camera::preferred({{V4L2_PIX_FMT_MJPEG, 1280, 720, 0, 30}}).empty(),
            "Fallback to driver defaults without usable modes");
}
} // namespace

int main() {
    try {
        TempFolder tmp;
        cadence(tmp);
        discontinuities(tmp);
        rotation(tmp);
        damagedFiles(tmp);
        colors(tmp);
        thinning(tmp);
        sharedFrames(tmp);
        simulatedLive();
        captureFailures(tmp);
        negotiation();
        std::cout << "Media checks passed\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "Media check failed: " << e.what() << '\n';
        return 1;
    }
}
