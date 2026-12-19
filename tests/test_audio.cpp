#include "audio.hpp"
#ifdef LIE2ME_QT
#include "ffmpeg_qt.hpp"
#include <QProcess>
#include <cstring>
#endif
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <numbers>
#include <stdexcept>
#include <string_view>

using namespace sl;
namespace {
using PCM = std::vector<int16_t>;
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

PCM tone(double hz = 220.) {
    PCM result(1600);
    for (size_t i = 0; i < result.size(); ++i)
        result[i] = static_cast<int16_t>(std::lround(16384 * std::sin(2 * std::numbers::pi * hz * i/16000.)));
    return result;
}

void test_measurements() {
    SpeechWindows s({}, true, false);
    for (double hz : {87., 130., 220., 255., 363., 440.}) {
        auto [m, _] = s.push({0, tone(hz)});
        require(std::abs(m["pitch_hz"].get<double>() - hz) < .5, "Wrong tone frequency");
        require(std::abs(m["rms_dbfs"].get<double>() + 9.03) < .2, "Wrong sound level");
        s.flush();
    }
    auto [quiet, q] = s.push({0, PCM(1600)});
    require(quiet["rms_dbfs"] == -96 && quiet["pitch_hz"].is_null() && q.empty(), "Silence");
    auto [rails, r] = s.push({.1, {0, 32767, 0, -32768}});
    require(rails["clip_fraction"] == .5, "Clipping");
    bool caught = false;
    try { s.push({-1, tone()}); } catch (const std::invalid_argument&) { caught = true; }
    require(caught, "Invalid timestamp accepted");
}

void test_segmenter() {
    const PCM signal = tone();
    for (bool fast : {true, false}) {
        SpeechWindows s({}, fast, false);
        std::vector<AudioChunk> chunks;
        for (int i = 0; i < 246; ++i) {
            auto [m, ready] = s.push({3.+i/10., signal});
            chunks.insert(chunks.end(), ready.begin(), ready.end());
        }
        for (auto& c : s.flush()) chunks.push_back(c);
        double start = 3.;
        size_t count = 0, drafts = 0;
        PCM joined;
        for (const auto& c : chunks) {
            require(std::abs(c.start - start) < 1e-7, "Discontinuous audio window");
            if (c.provisional) { ++drafts; continue; }
            ++count;
            start = c.end;
            joined.insert(joined.end(), c.pcm.begin(), c.pcm.end());
        }
        require(count == 3 && drafts == (fast ? 0 : 6), "Wrong draft or final count");
        require(joined.size() == 246*1600 && std::abs(start-27.6) < 1e-7, "Lost audio");
        for (size_t i = 0; i < joined.size(); ++i)
            require(joined[i] == signal[i % signal.size()], "Wrong sample order");
        require(s.flush().empty(), "Repeated flush");
    }
    SpeechWindows s({}, true, false);
    for (int i = 0; i < 120; ++i) {
        auto [m, out] = s.push({i/10., i < 116 ? signal : PCM(1600)});
        if (i == 119) require(out.size() == 1 && std::abs(out[0].end-11.61)<1e-7, "Quiet cut");
    }
    require(s.flush().empty(), "Sent silence as a second utterance");
    for (int i = 0; i < 7; ++i) s.push({i/10., PCM(1600)});
    s.push({.7, signal});
    auto gap = s.push({3., signal}).second;
    require(gap.size() == 1 && std::abs(gap[0].start-.3)<1e-7 && std::abs(gap[0].end-.8)<1e-7,
            "Audio crossed a gap");
    auto final = s.flush();
    require(final.size() == 1 && final.front().start == 3., "Lost post-gap audio");
    SpeechWindows missing("no-such-models", true, true);
    require(!missing.gate_error.empty(), "Missing VAD went unreported");
    auto [metrics, _] = missing.push({1., signal});
    require(!metrics.contains("speech") && missing.flush().size() == 1, "Level fallback");
}

PCM fixture() {
#ifdef LIE2ME_QT
    QProcess ffmpeg;
    ffmpeg.start(ffmpegPath(), {"-nostdin", "-v", "error", "-f", "lavfi", "-i",
                 "flite=text='The quick brown fox jumps over the lazy dog':voice=slt",
                 "-af", "apad=pad_dur=0.6", "-ac", "1", "-ar", "16000", "-f", "s16le", "pipe:1"},
                 QIODevice::ReadOnly);
    require(ffmpeg.waitForFinished(15000), "Failed to run FFmpeg");
    auto error = ffmpeg.readAllStandardError();
    if (ffmpeg.exitCode() && error.contains("No such filter") && error.contains("flite")) {
        std::cout << "Synthetic speech check skipped. FFmpeg lacks the optional flite filter.\n";
        return {};
    }
    auto bytes = ffmpeg.readAllStandardOutput();
    require(ffmpeg.exitStatus() == QProcess::NormalExit && ffmpeg.exitCode() == 0 &&
            !bytes.isEmpty() && bytes.size() % sizeof(int16_t) == 0, "Failed to synthesize test speech");
    PCM pcm(bytes.size() / sizeof(int16_t));
    std::memcpy(pcm.data(), bytes.constData(), bytes.size());
#else
    FILE* f = popen("ffmpeg -nostdin -v error -f lavfi -i \"flite=text='The quick brown fox jumps over the lazy dog':voice=slt\" "
                    "-af apad=pad_dur=0.6 -ac 1 -ar 16000 -f s16le pipe:1", "r");
    require(f != nullptr, "Failed to start FFmpeg");
    PCM pcm;
    std::array<int16_t, 4096> data;
    while (auto n = fread(data.data(), sizeof(int16_t), data.size(), f))
        pcm.insert(pcm.end(), data.begin(), data.begin()+n);
    require(pclose(f) == 0 && !pcm.empty(), "Needs FFmpeg with flite");
#endif
    return pcm;
}

void test_models(const std::filesystem::path& models) {
    SpeechWindows s(models, false, true);
    if (!s.gate_error.empty()) throw std::runtime_error(s.gate_error);
    for (int i = 0; i < 20; ++i) {
        auto [m, out] = s.push({i/10., tone()});
        require(m["speech"] == false && out.empty(), "Silero emitted a steady tone");
    }
    require(s.flush().empty(), "Tone tail");
    // Exercise processor choice even on FFmpeg builds without speech synthesis.
    for (auto processor : {Processor::Cpu, Processor::Integrated}) {
        EnglishASR decoder(models, true, processor);
#ifdef __APPLE__
        if (processor == Processor::Cpu)
#endif
            require(!decoder.usingGpu(), "Whisper ignored the processor selection");
        require(decoder.transcribe({0, 1, PCM(16000), false}).empty(), "Silence caption");
    }
    auto speech = fixture();
    if (speech.empty()) return;
    auto [m, chunks] = s.push({2., std::move(speech)});
    for (auto& c : s.flush()) chunks.push_back(c);
    require(m["speech"] == true && !chunks.empty() && !chunks.back().provisional, "No final speech");
    require(s.gate_error.empty(), "Silero runtime failure");
    for (bool english : {true, false}) {
        EnglishASR decoder(models, english);
        if (const char* cpu = std::getenv("LIE2ME_WHISPER_CPU"); cpu && std::string_view(cpu) == "1")
            require(!decoder.usingGpu(), "Whisper ignored the CPU override");
        std::string final_text;
        for (const auto& chunk : chunks) {
            if (!english && chunk.provisional) continue;
            const bool was_gpu = decoder.usingGpu();
            const auto rows = decoder.transcribe(chunk);
            require(was_gpu || !decoder.usingGpu(), "Whisper switched back to GPU after CPU selection");
            for (const auto& row : rows) {
                require(row["language"] == "en" && row["source"] == "audio", "Unexpected language");
                require(row["start"] >= chunk.start && row["end"] <= chunk.end, "Caption timing");
                require(row["provisional"] == chunk.provisional, "Draft status mismatch");
                if (!chunk.provisional) final_text += row["text"].get<std::string>();
            }
        }
        std::cout << (english ? "English" : "Auto translation")
                  << (decoder.usingGpu() ? " (GPU FP16)" : " (CPU INT8)") << " — " << final_text << '\n';
        int matched = 0;
        for (auto word : {"quick", "brown", "fox", "lazy", "dog"})
            matched += final_text.find(word) != std::string::npos;
        require(matched >= 3, "Synthetic English smoke test failed");
        require(decoder.transcribe({0, 1, PCM(16000), false}).empty(), "Silence caption");
    }
}
} // namespace

int main(int argc, char** argv) {
#ifdef LIE2ME_QT
    QCoreApplication app(argc, argv);
#endif
    try {
        test_measurements();
        test_segmenter();
#ifdef LIE2ME_QT
        const std::filesystem::path models(app.arguments().value(1, "models").toStdU16String());
#else
        const std::filesystem::path models = argc > 1 ? argv[1] : "models";
#endif
        if (argc > 1 || std::filesystem::exists(models / "whisper")) test_models(models);
        else std::cout << "Model checks skipped. Supply a model directory to test inference.\n";
        std::cout << "Audio tests passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
