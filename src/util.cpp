#include "util.hpp"
#include "fmae.hpp"
#ifdef LIE2ME_QT
#include <QProcess>
#include <QSaveFile>
#else
#include <glib.h>
#endif
#include <openssl/sha.h>
#include <openssl/rand.h>
#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#endif
#include <openssl/evp.h>
#include <jpeglib.h>
extern "C" {
#include <libswscale/swscale.h>
}
namespace sl {
string hash(const string &data) {
    unsigned char h[32];
    SHA256(reinterpret_cast<const unsigned char *>(data.data()), data.size(), h);
    std::ostringstream out;
    for (auto v : h)
        out << std::setw(2) << std::setfill('0') << std::hex << (int)v;
    return out.str();
}
string uuid() {
    string bytes(16, 0);
    if (RAND_bytes((unsigned char *)bytes.data(), 16) != 1)
        throw runtime_error("No system entropy");
    return hash(bytes).substr(0, 32);
}
void write_private(const fs::path &target, const string &s) {
    auto dir = target.parent_path();
    if (!dir.empty())
        fs::create_directories(dir);
#ifdef _WIN32
    QSaveFile out(QString::fromStdWString(target.native()));
    if (!out.open(QIODevice::WriteOnly) || out.write(s.data(), qint64(s.size())) != qint64(s.size()) ||
        !out.commit())
        throw runtime_error("Cannot save " + pathUtf8(target));
#else
    auto path = dir / (".sl-" + uuid());
    int fd = open(path.c_str(), O_WRONLY | O_CLOEXEC | O_CREAT | O_EXCL, 0600);
    if (fd < 0)
        throw runtime_error("Cannot write " + target.string());
    size_t i = 0;
    while (i < s.size()) {
        auto n = write(fd, s.data() + i, s.size() - i);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            break;
        i += n;
    }
    bool ok = i == s.size() && fsync(fd) == 0;
    if (close(fd) != 0 || !ok || rename(path.c_str(), target.c_str()) != 0) {
        unlink(path.c_str());
        throw runtime_error("Cannot save " + target.string());
    }
#endif
}
string run_command(vector<string> args, bool optional) {
#ifdef LIE2ME_QT
    QProcess proc;
    QStringList arguments;
    for (size_t i = 1; i < args.size(); ++i)
        arguments << QString::fromStdString(args[i]);
    proc.start(QString::fromStdString(args.at(0)), arguments, QIODevice::ReadOnly);
    if (!proc.waitForFinished(30000) || proc.exitStatus() != QProcess::NormalExit || proc.exitCode()) {
        if (!optional)
            throw runtime_error(args.front() + " failed.");
        return "";
    }
    return trim(proc.readAllStandardOutput().toStdString());
#else
    vector<char *> argv;
    for (auto &s : args)
        argv.push_back(s.data());
    argv.push_back(nullptr);
    gchar *buf = nullptr;
    int status = 0;
    GError *err = nullptr;
    bool ok = g_spawn_sync(nullptr, argv.data(), nullptr,
                           GSpawnFlags(G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL), nullptr, nullptr,
                           &buf, nullptr, &status, &err);
    string text = buf ? buf : "";
    g_free(buf);
    if (err)
        g_error_free(err);
    if (!ok || status) {
        if (!optional)
            throw runtime_error(args.front() + " failed.");
        return "";
    }
    return trim(text);
#endif
}
string preview(const Frame &f) {
    if (f.w < 1 || f.h < 1 || f.rgb.size() != size_t(f.w) * f.h * 3)
        return "";
    // Only the display copy is reduced. The trackers consume the original.
    if (std::max(f.w, f.h) > 900) {
        double fraction = 900. / std::max(f.w, f.h);
        Frame thumb;
        thumb.w = std::max(1, int(lround(f.w * fraction)));
        thumb.h = std::max(1, int(lround(f.h * fraction)));
        thumb.rgb.resize(thumb.w * thumb.h * 3 + 64);
        auto ctx = sws_getContext(f.w, f.h, AV_PIX_FMT_RGB24, thumb.w, thumb.h, AV_PIX_FMT_RGB24,
                                  SWS_FAST_BILINEAR, nullptr, nullptr, nullptr);
        if (ctx) {
            const uint8_t *src[] = {f.rgb.data(), nullptr, nullptr, nullptr};
            int from[] = {f.w * 3, 0, 0, 0}, to[] = {thumb.w * 3, 0, 0, 0};
            uint8_t *dst[] = {thumb.rgb.data(), nullptr, nullptr, nullptr};
            int h = sws_scale(ctx, src, from, 0, f.h, dst, to);
            sws_freeContext(ctx);
            thumb.rgb.resize(thumb.w * thumb.h * 3);
            if (h == thumb.h)
                return preview(thumb);
        }
    }
    jpeg_compress_struct enc{};
    jpeg_error_mgr error{};
    enc.err = jpeg_std_error(&error);
    jpeg_create_compress(&enc);
    unsigned char *bytes = nullptr;
    unsigned long n = 0;
    jpeg_mem_dest(&enc, &bytes, &n);
    enc.image_width = f.w;
    enc.image_height = f.h;
    enc.input_components = 3;
    enc.in_color_space = JCS_RGB;
    jpeg_set_defaults(&enc);
    jpeg_set_quality(&enc, 80, TRUE);
    jpeg_start_compress(&enc, TRUE);
    while (enc.next_scanline < enc.image_height) {
        auto row = const_cast<unsigned char *>(f.rgb.data() + enc.next_scanline * f.w * 3);
        jpeg_write_scanlines(&enc, &row, 1);
    }
    jpeg_finish_compress(&enc);
    jpeg_destroy_compress(&enc);
    string result(4 * ((n + 2) / 3) + 1, '\0');
    const int size = EVP_EncodeBlock(reinterpret_cast<unsigned char *>(result.data()), bytes, int(n));
    free(bytes);
    result.resize(size);
    return result;
}
Json graphicsInventory() {
    Json graphics = Json::array();
    for (const auto &gpu : fmae::graphicsDevices())
        graphics.push_back({{"kind", processorName(gpu.processor)}, {"name", gpu.name}});
    return graphics;
}
Json inventory(const fs::path &m) {
    auto exists = [&](std::initializer_list<const char *> files) {
        for (auto f : files)
            if (!fs::is_regular_file(m / f))
                return false;
        return true;
    };
    return {{"vision", exists({"pose_landmarker_lite.task", "face_landmarker.task", "expression.onnx"})},
            {"expression", exists({"fmae-rafdb.bin"})},
            {"lips", exists({"vsr/lipread_ctc.int8.onnx", "vsr/attention.int8.bin", "vsr/blaze_face_short_range.tflite",
                             "vsr/20words_mean_face.npy", "vsr/tokens.json"})},
            {"audio", exists({"whisper/config.json", "whisper/model.bin", "whisper/vocabulary.txt",
                              "whisper/tokenizer.json"}) &&
                          !fs::exists(m / "whisper/.incomplete")},
            {"vad", exists({"silero_vad_v6.onnx"})}};
}
} // namespace sl
