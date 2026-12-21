#include "media.hpp"
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/display.h>
#include <libswscale/swscale.h>
#include <libswresample/swresample.h>
}
#ifdef LIE2ME_QT
#include "ffmpeg_qt.hpp"
#include <QProcess>
#else
#include <spawn.h>
#include <unistd.h>
#include <poll.h>
#include <sys/wait.h>
#include <fcntl.h>
#endif
#include <array>
#include <cctype>
#include <cstring>
#include <mutex>
namespace sl {
namespace {
constexpr const char *formats =
    "mov,mp4,m4a,3gp,3g2,mj2,matroska,webm,avi,asf,flv,mpeg,mpegts,wav,mp3,flac,ogg,aac,aiff,opus,ac3";
void check(int code, string what) {
    if (code < 0) {
        char msg[256]{};
        av_strerror(code, msg, sizeof msg);
        throw runtime_error(what + " (" + msg + ")");
    }
}
// Keep the device pipe interruptible even while a camera or microphone is stalled.
struct Input {
    AVFormatContext *fmt = nullptr;
    AVIOContext *io = nullptr;
    std::atomic_bool *stop = nullptr;
#ifdef LIE2ME_QT
    std::optional<QProcess> child;
#else
    pid_t pid = -1;
    int fd = -1, errors = -1;
#endif
    double deadline = 0;
    bool timedOut = false;
    std::array<char, 4096> tail{};
    size_t used = 0;
    ~Input() {
        avformat_close_input(&fmt);
        if (io) {
            av_freep(&io->buffer);
            avio_context_free(&io);
        }
#ifdef LIE2ME_QT
        if (child && child->state() != QProcess::NotRunning) {
            child->kill();
            child->waitForFinished();
        }
#else
        if (fd >= 0)
            close(fd);
        if (errors >= 0)
            close(errors);
        if (pid > 0) {
            kill(pid, SIGKILL);
            while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {
            }
        }
#endif
    }
    // Drain diagnostics alongside media so a full stderr pipe cannot block
    // FFmpeg. Keep only a bounded tail, never raw device names in the report.
    void remember(const char *block, size_t n) noexcept {
        if (!n) return;
        if (n > tail.size()) {
            block += n - tail.size();
            n = tail.size();
        }
        auto keep = std::min(used, tail.size() - n);
        std::memmove(tail.data(), tail.data() + used - keep, keep);
        std::memcpy(tail.data() + keep, block, n);
        used = keep + n;
    }
    void drain() noexcept {
#ifdef LIE2ME_QT
        auto text = child->readAllStandardError();
        remember(text.constData(), text.size());
#else
        char block[4096];
        for (int i = 0; errors >= 0 && i < 16; ++i) {
            auto n = ::read(errors, block, sizeof block);
            if (n < 0 && errno == EINTR)
                continue;
            if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
                return;
            if (n <= 0) {
                close(errors);
                errors = -1;
                return;
            }
            remember(block, n);
        }
#endif
    }
    string diagnosis(bool received, bool &retry) {
        drain();
        string text(tail.data(), used);
        for (char &c : text)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        auto has = [&](const char *what) { return text.find(what) != string::npos; };
        retry = false;
        if (has("permission denied") || has("operation not permitted") || has("access is denied") ||
            has("not authorized") || has("0x80070005"))
            return "Permission denied. Check access to the selected device.";
        if (has("device or resource busy") || has("device busy"))
            return "Device busy. Close other applications using it and retry.";
        if (has("no such device") || has("no such file or directory") || has("device not found") ||
            has("invalid device index") || has("among source devices"))
            return "Device unavailable. Reconnect it and refresh the device list.";
        if (has("not a video capture device") || has("inappropriate ioctl"))
            return "This device cannot capture video. Select another camera input.";
        if (has("connection refused") || has("connection terminated"))
            return "Cannot connect to the audio service. Check the selected microphone.";
        if (has("unknown input format"))
            return "FFmpeg lacks the required input driver.";
        retry = true;
        if (timedOut)
            return received ? "Capture stalled. No new samples for 6 seconds."
                            : "Device timed out before delivering its first sample.";
        if (has("no space left on device"))
            return "Insufficient device bandwidth. Try a different USB port or camera mode.";
        if (has("input/output error"))
            return "Device I/O error. Check the connection and retry.";
        if (has("invalid argument") || has("not supported") || has("pixel format"))
            return "Unsupported capture mode. Try a different device or resolution.";
        return received ? "" : "FFmpeg could not start capture. Check the selected device and its format.";
    }
    void progress() {
        if (deadline)
            deadline = now() + 6.;
    }
    static int interrupted(void *ptr) {
        auto self = (Input *)ptr;
        if (self->stop && self->stop->load())
            return true;
        if (self->deadline && now() >= self->deadline)
            self->timedOut = true;
        return self->timedOut;
    }
    static int pull(void *ptr, uint8_t *p, int n) {
        auto self = (Input *)ptr;
        while (!interrupted(ptr)) {
#ifdef LIE2ME_QT
            // Synchronous reads work in the decoder thread without a Qt event loop.
            // Short waits keep cancellation responsive even on a stalled input.
            auto &child = *self->child;
            if (!child.bytesAvailable() && child.state() != QProcess::NotRunning)
                child.waitForReadyRead(75);
            self->drain();
            if (child.bytesAvailable()) {
                auto r = child.read(reinterpret_cast<char *>(p), n);
                return r > 0 ? int(r) : AVERROR(EIO);
            }
            if (child.state() == QProcess::NotRunning)
                return AVERROR_EOF;
#else
            pollfd events[] = {{self->fd, POLLIN, 0}, {self->errors, POLLIN, 0}};
            int a = poll(events, 2, 75);
            if (!a || (a < 0 && errno == EINTR))
                continue;
            if (a < 0)
                return AVERROR(errno);
            if (events[1].revents)
                self->drain();
            if (!events[0].revents)
                continue;
            int r = ::read(self->fd, p, n);
            if (r < 0 && errno == EINTR)
                continue;
            return r < 0 ? AVERROR(errno) : r == 0 ? AVERROR_EOF : r;
#endif
        }
        return self->timedOut ? AVERROR(ETIMEDOUT) : AVERROR_EXIT;
    }
    void open(const string &path, vector<string> args = {}) {
        fmt = avformat_alloc_context();
        if (!fmt)
            throw std::bad_alloc();
        fmt->interrupt_callback = {interrupted, this};
        AVDictionary *opts = nullptr;
        bool dev = !args.empty();
        if (dev) {
#ifdef LIE2ME_QT
            auto program = ffmpegPath();
            if (program.isEmpty())
                throw runtime_error("FFmpeg capture unavailable.");
            QStringList params;
            for (size_t i = 1; i < args.size(); ++i)
                params << QString::fromStdString(args[i]);
            child.emplace();
            child->start(program, params, QIODevice::ReadOnly);
            if (!child->waitForStarted(3000))
                throw runtime_error("FFmpeg capture unavailable.");
#else
            vector<char *> argv;
            for (auto &s : args)
                argv.push_back(s.data());
            argv.push_back(nullptr);
            int stream[2], diagnostics[2];
            if (pipe2(stream, O_CLOEXEC))
                throw runtime_error("Device pipe unavailable");
            fd = stream[0];
            if (pipe2(diagnostics, O_CLOEXEC)) {
                close(stream[1]);
                throw runtime_error("Device error pipe unavailable");
            }
            errors = diagnostics[0];
            posix_spawn_file_actions_t act;
            int rc = posix_spawn_file_actions_init(&act);
            if (!rc) {
                if (fcntl(errors, F_SETFL, O_NONBLOCK) < 0)
                    rc = errno;
                if (!rc)
                    rc = posix_spawn_file_actions_adddup2(&act, stream[1], STDOUT_FILENO);
                if (!rc)
                    rc = posix_spawn_file_actions_adddup2(&act, diagnostics[1], STDERR_FILENO);
                if (!rc)
                    rc = posix_spawn_file_actions_addopen(&act, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
                if (!rc)
                    rc = posix_spawnp(&pid, "ffmpeg", &act, nullptr, argv.data(), environ);
                posix_spawn_file_actions_destroy(&act);
            }
            close(stream[1]);
            close(diagnostics[1]);
            if (rc) {
                pid = -1;
                throw runtime_error("FFmpeg capture unavailable");
            }
#endif
            deadline = now() + 6.;
            auto data = (uint8_t *)av_malloc(32768);
            if (!data)
                throw std::bad_alloc();
            io = avio_alloc_context(data, 32768, 0, this, pull, nullptr, nullptr);
            if (!io) {
                av_free(data);
                throw std::bad_alloc();
            }
            fmt->pb = io;
            fmt->flags |= AVFMT_FLAG_CUSTOM_IO;
            av_dict_set(&opts, "probesize", "32", 0);
            av_dict_set(&opts, "analyzeduration", "1", 0);
            av_dict_set(&opts, "fpsprobesize", "0", 0);
        }
        av_dict_set(&opts, "protocol_whitelist", dev ? "pipe" : "file", 0);
        av_dict_set(&opts, "format_whitelist", dev ? "nut" : formats, 0);
        int res = avformat_open_input(&fmt, dev ? nullptr : path.c_str(),
                                      dev ? av_find_input_format("nut") : nullptr, &opts);
        av_dict_free(&opts);
        check(res, "Cannot open media");
        if (!dev || !fmt->nb_streams)
            check(avformat_find_stream_info(fmt, nullptr), "Cannot find input tracks");
    }
};
double rate(AVStream *s) {
    double v = av_q2d(s->avg_frame_rate);
    return v > 0 && std::isfinite(v) ? v : 0;
}
// Release callbacks can run on the UI, tracker or lip worker. A frame
// becomes reusable only after its last reader lets go. Keep at most three
// spare buffers, all local to this one input and never shared across sessions.
struct FramePool {
    std::mutex mutex;
    std::array<std::unique_ptr<Frame>, 3> free;
    size_t count = 0;

    static std::shared_ptr<Frame> acquire(const std::shared_ptr<FramePool> &owner) {
        std::unique_ptr<Frame> frame;
        {
            std::lock_guard lock(owner->mutex);
            if (owner->count)
                frame = std::move(owner->free[--owner->count]);
        }
        if (!frame)
            frame = std::make_unique<Frame>();
        return {frame.release(), [weak = std::weak_ptr(owner)](Frame *p) {
                    std::unique_ptr<Frame> finished(p);
                    if (auto pool = weak.lock()) {
                        std::lock_guard lock(pool->mutex);
                        if (pool->count < pool->free.size() && p->rgb.capacity() <= (4u << 20))
                            pool->free[pool->count++] = std::move(finished);
                    }
                }};
    }
};

struct Decoder {
    std::shared_ptr<FramePool> pool = std::make_shared<FramePool>();
    vector<uint8_t> rotation;
    AVCodecContext *ctx = nullptr;
    AVFrame *raw = av_frame_alloc();
    AVPacket *pkt = av_packet_alloc();
    SwsContext *scale = nullptr;
    // Geometry, pixel format, matrix and range that the scaler was built for.
    std::array<int, 7> scaleKey{};
    SwrContext *convert = nullptr;
    ~Decoder() {
        sws_freeContext(scale);
        swr_free(&convert);
        avcodec_free_context(&ctx);
        av_frame_free(&raw);
        av_packet_free(&pkt);
    }
    void init(AVStream *s) {
        auto codec = avcodec_find_decoder(s->codecpar->codec_id);
        if (!codec)
            throw runtime_error("Unsupported codec");
        ctx = avcodec_alloc_context3(codec);
        if (!ctx || !raw || !pkt)
            throw std::bad_alloc();
        check(avcodec_parameters_to_context(ctx, s->codecpar), "Codec parameters");
        ctx->thread_count = 2;
        ctx->pkt_timebase = s->time_base;
        ctx->max_pixels = 34000000;
        check(avcodec_open2(ctx, codec, nullptr), "Codec unavailable");
    }
    // swscale assumes BT.601 limited range unless told otherwise. Follow the
    // stream's own tags, and use the usual HD convention for untagged video.
    void prepareScale(int width, int height, int w, int h) {
        auto format = AVPixelFormat(raw->format);
        bool full = raw->color_range == AVCOL_RANGE_JPEG;
        // The J formats only add a full range flag to the matching planar ones.
        for (auto [jpeg, plain] : {std::pair{AV_PIX_FMT_YUVJ420P, AV_PIX_FMT_YUV420P},
                                   std::pair{AV_PIX_FMT_YUVJ422P, AV_PIX_FMT_YUV422P},
                                   std::pair{AV_PIX_FMT_YUVJ444P, AV_PIX_FMT_YUV444P},
                                   std::pair{AV_PIX_FMT_YUVJ440P, AV_PIX_FMT_YUV440P},
                                   std::pair{AV_PIX_FMT_YUVJ411P, AV_PIX_FMT_YUV411P}})
            if (format == jpeg) {
                format = plain;
                full = true;
            }
        int matrix = SWS_CS_ITU601;
        switch (raw->colorspace) {
        case AVCOL_SPC_BT709:
            matrix = SWS_CS_ITU709;
            break;
        case AVCOL_SPC_BT2020_NCL:
        case AVCOL_SPC_BT2020_CL:
            matrix = SWS_CS_BT2020;
            break;
        case AVCOL_SPC_SMPTE240M:
            matrix = SWS_CS_SMPTE240M;
            break;
        case AVCOL_SPC_FCC:
            matrix = SWS_CS_FCC;
            break;
        case AVCOL_SPC_UNSPECIFIED:
            if (width >= 1280 || height > 576)
                matrix = SWS_CS_ITU709;
            break;
        default:
            break;
        }
        const std::array<int, 7> key{width, height, int(format), w, h, matrix, int(full)};
        if (scale && key == scaleKey)
            return;
        sws_freeContext(scale);
        scale = sws_getContext(width, height, format, w, h, AV_PIX_FMT_RGB24, SWS_BILINEAR, nullptr, nullptr, nullptr);
        if (!scale)
            throw runtime_error("Unsupported color format");
        // Has no effect for RGB input, which swscale reports as unsupported.
        sws_setColorspaceDetails(scale, sws_getCoefficients(matrix), full, sws_getCoefficients(matrix), 1, 0,
                                 1 << 16, 1 << 16);
        scaleKey = key;
    }
    std::shared_ptr<Frame> image(double t, double n, int turn) {
        auto f = FramePool::acquire(pool);
        f->t = t;
        f->duration = n;
        int width = raw->width, height = raw->height;
        if (width <= 0 || height <= 0 || int64_t(width) * height > 34000000)
            throw runtime_error("Unsupported image dimensions");
        auto ratio = std::min({1., 1280. / std::max(width, height), 720. / std::min(width, height)});
        int w = std::max(1, (int)lround(width * ratio)), h = std::max(1, (int)lround(height * ratio));
        f->w = turn % 2 ? h : w;
        f->h = turn % 2 ? w : h;
        auto &pixels = turn ? rotation : f->rgb;
        const size_t bytes = size_t(w) * h * 3;
        pixels.resize(bytes + 64);
        if (raw->format == AV_PIX_FMT_RGB24 && width == w && height == h) {
            // Camera input is already RGB24. Padding and negative strides
            // must stay out of the contiguous image consumed by the models.
            if (raw->linesize[0] == 3 * w)
                std::memcpy(pixels.data(), raw->data[0], bytes);
            else
                for (int y = 0; y < h; ++y)
                    std::memcpy(pixels.data() + y * w * 3,
                                raw->data[0] + std::ptrdiff_t(y) * raw->linesize[0], 3 * w);
        } else {
            prepareScale(width, height, w, h);
            uint8_t *dst[] = {pixels.data(), nullptr, nullptr, nullptr};
            int stride[] = {3 * w, 0, 0, 0};
            const int rows = sws_scale(scale, raw->data, raw->linesize, 0, height, dst, stride);
            check(rows, "Scale video");
            if (rows != h)
                throw runtime_error("Incomplete video frame");
        }
        f->rgb.resize(bytes);
        if (turn) {
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    int d = turn == 1   ? (w - 1 - x) * h + y
                            : turn == 2 ? w * h - 1 - y * w - x
                                        : x * h + h - 1 - y;
                    std::copy_n(&rotation[(y * w + x) * 3], 3, &f->rgb[d * 3]);
                }
        }
        return f;
    }
};
vector<string> command(vector<string> input, bool video) {
    vector<string> args = {"ffmpeg",   "-nostdin", "-hide_banner",    "-loglevel", "error",
                           "-threads", "2",        "-filter_threads", "1",         "-copyts"};
    args.insert(args.end(), input.begin(), input.end());
    if (video)
        args.insert(args.end(),
                    {"-an", "-vf",
                     "scale='min(iw,1280)':'min(ih,720)':force_original_aspect_ratio=decrease:flags=bilinear",
                     "-vsync", "0", "-threads", "1", "-vcodec", "rawvideo", "-pix_fmt", "rgb24",
                     "-enc_time_base", "1:1000000"});
    else
        args.insert(args.end(), {"-vn", "-ar", "16000", "-ac", "1", "-acodec", "pcm_s16le"});
    args.insert(args.end(), {"-flush_packets", "1", "-write_index", "0", "-f", "nut", "pipe:1"});
    return args;
}
} // namespace
Source probe(const fs::path &file) {
    if (!fs::is_regular_file(file))
        throw runtime_error("Choose a local recording.");
    Source src;
    src.file = fs::canonical(file);
    src.title = pathUtf8(file.filename());
    Input in;
    in.open(pathUtf8(src.file));
    auto fmt = in.fmt;
    src.total = fmt->duration > 0 ? fmt->duration / 1e6 : 0;
    double first = 1e100;
    for (unsigned i = 0; i < fmt->nb_streams; i++) {
        auto s = fmt->streams[i];
        auto p = s->codecpar;
        if ((s->disposition & AV_DISPOSITION_ATTACHED_PIC) || !avcodec_find_decoder(p->codec_id))
            continue;
        double offset = s->start_time != AV_NOPTS_VALUE     ? s->start_time * av_q2d(s->time_base)
                        : fmt->start_time == AV_NOPTS_VALUE ? 0
                                                            : fmt->start_time / 1e6;
        if (p->codec_type == AVMEDIA_TYPE_VIDEO && src.vi < 0) {
            if (int64_t(p->width) * p->height > 34000000)
                throw runtime_error("Video exceeds 34 megapixels.");
            src.vi = i;
            src.fps = rate(s);
            src.vo = offset;
        } else if (p->codec_type == AVMEDIA_TYPE_AUDIO && src.ai < 0) {
            src.ai = i;
            src.ao = offset;
        } else
            continue;
        first = std::min(first, offset);
    }
    src.select(true, true);
    src.origin = first;
    src.vo -= first;
    src.ao -= first;
    return src;
}
void Feed::run(bool isVideo) {
    bool received = false;
    auto consume = [&](Input &in, vector<string> args) {
        in.stop = &stop;
        in.open(pathUtf8(src.file), src.live ? command(std::move(args), isVideo) : vector<string>{});
        auto fmt = in.fmt;
        unsigned stream = src.live ? 0 : isVideo ? src.vi : src.ai;
        if (stream >= fmt->nb_streams)
            throw runtime_error("Media changed since opening.");
        auto track = fmt->streams[stream];
        auto p = track->codecpar;
        if (p->codec_type != (isVideo ? AVMEDIA_TYPE_VIDEO : AVMEDIA_TYPE_AUDIO))
            throw runtime_error("Media stream type changed.");
        Decoder d;
        d.init(track);
        const double tick = av_q2d(track->time_base);
        int turn = 0;
        if (auto rot =
                av_packet_side_data_get(p->coded_side_data, p->nb_coded_side_data, AV_PKT_DATA_DISPLAYMATRIX);
            rot && rot->size >= 9 * sizeof(int32_t)) {
            double deg = av_display_rotation_get((int32_t *)rot->data);
            if (std::isfinite(deg))
                turn = ((int)lround(deg / 90) + 4) % 4;
        }
        bool originReady = !src.live;
        double origin = src.origin, expected = isVideo ? src.vo : src.ao;
        double lastFrame = -1., lastKept = -1.;
        // Damaged packets lose their own samples only, not the rest of a file.
        // A device stream has no damage to skip, so its errors stay fatal.
        int damaged = 0;
        double damagedAt = 0;
        auto recoverable = [&](int code) {
            if (src.live || code >= 0 || code == AVERROR(ENOMEM) || code == AVERROR_EXIT)
                return false;
            if (!damaged++)
                damagedAt = expected;
            return true;
        };
        double pcmstart = 0;
        int64_t sent = 0;
        int rate = 0, channels = 0, format = -1;
        vector<int16_t> pending;
        std::shared_ptr<Frame> prev;
        auto deliver = [&](bool final) {
            size_t pos = 0;
            while (!stop && (pending.size() - pos >= 1600 || (final && pos < pending.size()))) {
                auto n = std::min<size_t>(1600, pending.size() - pos);
                audio({pcmstart + sent / 16000., {pending.begin() + pos, pending.begin() + pos + n}});
                in.progress();
                sent += n;
                pos += n;
                received = true;
            }
            pending.erase(pending.begin(), pending.begin() + pos);
        };
        auto resample = [&](AVFrame *frame) {
            if (!d.convert)
                return;
            auto capacity = std::max(64, swr_get_out_samples(d.convert, frame ? frame->nb_samples : 0));
            auto off = pending.size();
            pending.resize(off + capacity);
            uint8_t *dst = (uint8_t *)(pending.data() + off);
            int n =
                swr_convert(d.convert, &dst, capacity, frame ? (const uint8_t **)frame->extended_data : nullptr,
                            frame ? frame->nb_samples : 0);
            check(n, "Resample audio");
            pending.resize(off + n);
            deliver(frame == nullptr);
        };
        auto process = [&]() {
            auto f = d.raw;
            double duration = isVideo
                                  ? (f->duration > 0 ? f->duration * tick : 1. / (src.fps > 0 ? src.fps : 25.))
                                  : double(f->nb_samples) / std::max(1, f->sample_rate);
            auto pts = f->best_effort_timestamp == AV_NOPTS_VALUE ? f->pts : f->best_effort_timestamp;
            double t = expected;
            if (pts != AV_NOPTS_VALUE) {
                double stamp = pts * tick;
                if (!originReady) {
                    const double clock = now(), wall = epoch();
                    origin = std::abs(stamp - wall) < 30 ? std::min(stamp, wall - clock + start)
                             : std::abs(stamp - clock) < 30
                                 ? std::min(stamp, start)
                                 : stamp - std::max(0., clock - start - (isVideo ? 0 : duration));
                    originReady = true;
                }
                t = std::max(0., stamp - origin);
            }
            if (isVideo) {
                if (t <= lastFrame)
                    return;
                lastFrame = t;
                // Spread high frame rate files evenly over the frames that are
                // kept. Each of those also stands for the time until the next.
                if (prev && src.stride > 1 && src.fps > 0 && t - lastKept < (src.stride - .5) / src.fps) {
                    prev->duration = t + duration - prev->t;
                    expected = t + duration;
                    return;
                }
                if (prev) {
                    if (std::abs(t - prev->t - prev->duration) <= tick + 1e-8)
                        prev->duration = t - prev->t;
                    video(std::move(prev));
                    received = true;
                    if (stop)
                        return;
                }
                lastKept = t;
                auto image = d.image(t, duration, turn);
                if (src.live) {
                    video(image);
                    in.progress();
                    received = true;
                } else
                    prev = std::move(image);
                expected = t + duration;
            } else {
                if (!d.convert || f->sample_rate != rate || f->format != format ||
                    f->ch_layout.nb_channels != channels ||
                    std::abs(t - expected) > std::max(src.live ? .025 : .002, tick * 1.5)) {
                    resample(nullptr);
                    swr_free(&d.convert);
                    rate = f->sample_rate;
                    format = f->format;
                    channels = f->ch_layout.nb_channels;
                    AVChannelLayout mono = AV_CHANNEL_LAYOUT_MONO;
                    check(swr_alloc_set_opts2(&d.convert, &mono, AV_SAMPLE_FMT_S16, 16000, &f->ch_layout,
                                              (AVSampleFormat)format, rate, 0, nullptr),
                          "Audio parameters");
                    check(swr_init(d.convert), "Resampler init");
                    pcmstart = t;
                    sent = 0;
                    expected = t;
                }
                expected += duration;
                resample(f);
            }
        };
        int rc;
        while (!stop) {
            if (Input::interrupted(&in))
                break;
            rc = av_read_frame(fmt, d.pkt);
            if (rc == AVERROR(EAGAIN))
                continue;
            bool eof = rc == AVERROR_EOF;
            if (!eof) {
                check(rc, "Read input");
                if (d.pkt->stream_index != (int)stream) {
                    av_packet_unref(d.pkt);
                    continue;
                }
            }
            rc = avcodec_send_packet(d.ctx, eof ? nullptr : d.pkt);
            av_packet_unref(d.pkt);
            if (!recoverable(rc))
                check(rc, "Send packet");
            // A threaded decoder can report an error for one frame and still
            // hold good ones. Bound the retries in case it never recovers.
            for (int failures = 0; !stop;) {
                rc = avcodec_receive_frame(d.ctx, d.raw);
                if (rc >= 0) {
                    process();
                    av_frame_unref(d.raw);
                    failures = 0;
                } else if (rc == AVERROR(EAGAIN) || rc == AVERROR_EOF)
                    break;
                else if (!recoverable(rc))
                    check(rc, "Decode");
                else if (++failures >= 16)
                    break;
            }
            if (eof)
                break;
        }
        if (!stop) {
            if (prev) {
                video(prev);
                received = true;
            }
            if (!isVideo)
                resample(nullptr);
        }
        if (!received && !stop)
            throw runtime_error("No input samples could be decoded.");
        if (damaged && warning)
            warning(string(isVideo ? "Video" : "Audio") + " is damaged from " + str(damagedAt, 1) + " s. Skipped " +
                    std::to_string(damaged) + (damaged == 1 ? " unreadable section" : " unreadable sections") +
                    " and analyzed the rest.");
        if (src.live && !stop)
            throw runtime_error("Capture ended unexpectedly.");
    };
    for (int attempt = 0; attempt < 2 && !stop; ++attempt) {
        Input in;
        try {
            consume(in, attempt ? src.fallback : isVideo ? src.camera : src.mic);
            return;
        } catch (const runtime_error &) {
            if (stop)
                return;
            if (!src.live || !in.deadline)
                throw;
            bool retry = false;
            const auto why = in.diagnosis(received, retry);
            if (attempt || !retry || received || !isVideo || src.fallback.empty()) {
                if (!why.empty())
                    throw runtime_error(why);
                throw;
            }
            warning(why + " Retrying the default camera mode.");
        }
        // Reap the first process before reopening the same camera.
    }
}
} // namespace sl
