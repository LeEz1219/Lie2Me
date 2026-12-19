#include "capture_devices.hpp"
#include "ffmpeg_qt.hpp"
#include <QProcess>

namespace sl {
namespace {
#ifdef Q_OS_WIN
constexpr auto driver = capture_devices::Driver::DShow;
#else
constexpr auto driver = capture_devices::Driver::AVFoundation;
#endif

string deviceListing() {
    auto program = ffmpegPath();
    if (program.isEmpty()) return {};
    const bool windows = driver == capture_devices::Driver::DShow;
    QProcess listing;
    listing.start(program, {"-nostdin", "-hide_banner", "-f", windows ? "dshow" : "avfoundation",
                            "-list_devices", "true", "-i", windows ? "dummy" : ""}, QIODevice::ReadOnly);
    // FFmpeg normally exits with a non-zero status after listing devices.
    // Missing tools or drivers should still leave file analysis available.
    if (!listing.waitForFinished(4000) && listing.state() != QProcess::NotRunning) {
        listing.kill();
        listing.waitForFinished();
        return {};
    }
    return QString::fromUtf8(listing.readAllStandardError()).toStdString();
}
} // namespace

Json devices() {
    return capture_devices::parse(driver, deviceListing());
}

Source capture(string cameraId, string mic) {
    return capture_devices::select(driver, devices(), cameraId, mic);
}
} // namespace sl
