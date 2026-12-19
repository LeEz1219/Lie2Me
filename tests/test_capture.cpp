#include "capture_devices.hpp"
#include <cassert>
#ifdef LIE2ME_QT
#include <QCoreApplication>
#endif

using namespace sl;
using namespace sl::capture_devices;

static bool rejects(Driver d, const Json &devices, const string &camera, const string &mic) {
    try {
        capture_devices::select(d, devices, camera, mic);
        return false;
    } catch (const runtime_error &) {
        return true;
    }
}

#ifdef LIE2ME_QT
// Verify both binary QProcess streams without opening any physical input.
static void syntheticPipe() {
    Source src;
    src.live = true;
    src.vi = src.ai = 0;
    src.camera = {"-f", "lavfi", "-i", "testsrc2=s=160x120:r=30:d=1"};
    src.mic = {"-f", "lavfi", "-i", "sine=sample_rate=16000:duration=1"};
    for (bool video : {true, false}) {
        int count = 0;
        std::atomic_bool stop{false};
        Feed feed{src, stop, now(),
                  [&](auto frame) {
                      assert(video && frame->w == 160 && frame->h == 120);
                      if (++count == 4) stop = true;
                  },
                  [&](auto audio) {
                      assert(!video && audio.pcm.size() == 1600);
                      if (++count == 4) stop = true;
                  },
                  [](auto message) { throw runtime_error(message); }};
        feed.run(video);
        assert(count == 4);
    }
}

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    syntheticPipe();
#else
int main() {
#endif
    constexpr auto win = Driver::DShow;
    auto inputs = parse(win, R"devices([dshow @ 00001] "USB: Cámara" (video)
[dshow @ 00001]   Alternative name "@device_pnp_1"
[dshow @ 00001] "USB: Cámara" (video, audio)
[dshow @ 00001]   Alternative name "@device_pnp_2"
[dshow @ 00001] "Internal microphone (USB)" (audio)
[dshow @ 00001]   Alternative name "@device_cm_3"
[dshow @ 00001] "Other" (none)
[dshow @ 00001]   Alternative name "@device_cm_4"
Error opening input file dummy.
)devices");
    assert(inputs.at("cameras").size() == 2 && inputs.at("mics").size() == 2);
    assert(inputs["cameras"][1]["name"] == "USB: Cámara (2)");
    auto src = capture_devices::select(win, inputs, "@device_pnp_2", "@device_cm_3");
    assert(src.live && src.vi == 0 && src.ai == 0);
    assert(src.camera.back() == "video=@device_pnp_2" && src.camera.back() == src.fallback.back());
    assert(src.mic.back() == "audio=@device_cm_3");
    assert(rejects(win, inputs, "USB: Cámara", ""));
    assert(rejects(win, inputs, "", "@device_pnp_1"));
    assert(rejects(win, inputs, "@device_pnp_1:audio=@device_cm_3", ""));

    constexpr auto mac = Driver::AVFoundation;
    auto apple = parse(mac, R"devices([AVFoundation indev @ 0xff] AVFoundation video devices:
[AVFoundation indev @ 0xff] [0] FaceTime HD Camera
[AVFoundation indev @ 0xff] [1] External camera  [uid:abc] [serial:xyz]
[AVFoundation indev @ 0xff] [2] Capture screen 0
[AVFoundation indev @ 0xff] AVFoundation audio devices:
[AVFoundation indev @ 0xff] [0] MacBook Microphone
[AVFoundation indev @ 0xff] [1] USB microphone  [uid:123]
)devices");
    assert(apple.at("cameras").size() == 2 && apple.at("mics").size() == 2);
    assert(apple["cameras"][1]["name"] == "External camera");
    auto automatic = capture_devices::select(mac, apple, "auto", "default");
    assert(automatic.camera.back() == "FaceTime HD Camera:none" && automatic.mic.back() == "none:default");
    auto microphone = capture_devices::select(mac, apple, "", "0:MacBook Microphone");
    assert(microphone.mic.back() == "none:0");
    auto video = capture_devices::select(mac, apple, "uid:abc", "");
    assert(video.ai < 0 && video.mic.empty());
    assert((video.fallback == vector<string>{"-f", "avfoundation", "-video_device_id", "uid:abc",
                                             "-i", "none:none"}));
    auto audio = capture_devices::select(mac, apple, "", "uid:123");
    assert(audio.vi < 0 && audio.camera.empty());
    assert((audio.mic == vector<string>{"-f", "avfoundation", "-audio_device_id", "uid:123",
                                        "-i", "none:none"}));
    assert(rejects(mac, apple, "2:Capture screen 0", ""));
    assert(rejects(mac, apple, "0:Unplugged camera", ""));
    assert(rejects(mac, parse(mac, ""), "auto", "default"));
    auto duplicate = parse(mac, "AVFoundation video devices:\n[0] USB\n[1] USB\n[2] 4K camera\n");
    assert(capture_devices::select(mac, duplicate, "1:USB", "").camera.back() == "1:none");
    assert(capture_devices::select(mac, duplicate, "2:4K camera", "").camera.back() == "2:none");
}
