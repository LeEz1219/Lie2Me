#include "cpu.hpp"
#include "audio.hpp"

#include <ctranslate2/models/whisper.h>
#include <onnxruntime_cxx_api.h>
#ifdef __linux__
#include <dlfcn.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <sstream>
#include <locale>
#include <cmath>
#include <complex>
#include <cstdlib>
#include <limits>
#include <numbers>
#include <numeric>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>
#include <thread>

namespace sl {
namespace {
using PCM = std::vector<int16_t>;
using Samples = std::span<const int16_t>;
namespace ct = ctranslate2;
constexpr size_t rate = 16000;
constexpr size_t block_samples = rate / 10;
constexpr size_t preroll = 4 * block_samples;
constexpr size_t preview_step = 32 * block_samples;
constexpr double gate_db = -52.;

double rounded(double n, double factor) { return std::round(n * factor) / factor; }

Json pitch(Samples samples) {
    if (samples.size() < 640) return nullptr;
    samples = samples.last(std::min<size_t>(1024, samples.size()));
    const double mean = std::accumulate(samples.begin(), samples.end(), 0.) / samples.size();
    std::array<double, 1024> x{};
    std::array<double, 1025> energy{};
    for (size_t i = 0; i < samples.size(); ++i) {
        x[i] = samples[i] - mean;
        energy[i+1] = energy[i] + x[i] * x[i];
    }
    if (!energy[samples.size()]) return nullptr;
    // Normalized autocorrelation on only the plausible voice period range.
    constexpr size_t first = rate / 500, last = rate / 65;
    std::array<double, last+2> corr{};
    double peak = 0;
    for (size_t lag = first - 1; lag <= last + 1; ++lag) {
        const size_t n = samples.size() - lag;
        double sum = 0;
        for (size_t i = 0; i < n; ++i) sum += x[i] * x[i+lag];
        const double denom = std::sqrt(energy[n] * (energy[samples.size()] - energy[lag]));
        corr[lag] = denom > 0 ? sum / denom : 0.;
        peak = std::max(peak, corr[lag]);
    }
    for (size_t lag = first; lag <= last; ++lag) {
        const double a = corr[lag-1], b = corr[lag], c = corr[lag+1];
        if (b < std::max(.68, .9 * peak) || b < a || b <= c) continue;
        const double hz = rate / (lag + .5 * (a-c) / (a-2*b+c));
        if (hz >= 65. && hz <= 500.) return rounded(hz, 10.);
        break;
    }
    return nullptr;
}

double power(Samples pcm) {
    double sum = 0;
    for (double x : pcm) sum += x*x;
    return sum;
}

Json measure(Samples pcm) {
    const double rms = std::sqrt(power(pcm) / pcm.size()) / 32768.;
    const double db = 20 * std::log10(std::max(1e-12, rms));
    const bool active = db >= gate_db;
    const auto clipped = std::count_if(pcm.begin(), pcm.end(), [](int x){ return std::abs(x) >= 32767; });
    return {{"rms_dbfs", rounded(std::max(-96., db), 100.)},
            {"level", rounded(std::clamp((db + 60.) / 60., 0., 1.), 10000.)},
            {"active", active}, {"clip_fraction", double(clipped)/pcm.size()},
            {"pitch_hz", active ? pitch(pcm) : Json(nullptr)}};
}

class SpeechGate {
    static constexpr size_t steps = 20, width = 512, context = 64;
    std::array<float, steps * width> history_{};
    std::array<float, steps * (width + context)> input_{};
    Ort::Env env_{ORT_LOGGING_LEVEL_ERROR, "Lie2Me voice activity"};
    Ort::Session session_{nullptr};
public:
    explicit SpeechGate(const std::filesystem::path& path) {
        Ort::SessionOptions options;
        options.SetIntraOpNumThreads(1);
        options.SetInterOpNumThreads(1);
        options.DisableCpuMemArena();
        session_ = Ort::Session(env_, path.c_str(), options);
    }
    void reset() { history_.fill(0.f); }
    bool active(Samples block) {
        // Evaluate 640 ms of context. Each 32 ms step gets the previous 64 samples.
        std::move(history_.begin()+block.size(), history_.end(), history_.begin());
        std::transform(block.begin(), block.end(), history_.end()-block.size(),
                       [](int16_t x) { return x / 32768.f; });
        for (size_t i = 0; i < steps; ++i) {
            const size_t prefix = i ? context : 0;
            std::copy_n(history_.data()+i*width-prefix, width+prefix,
                        input_.data()+i*(width+context)+context-prefix);
        }
        std::array<float, 128> h{}, c{};
        const int64_t input_shape[] = {steps, width + context};
        const int64_t state_shape[] = {1, 1, 128};
        auto cpu = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
        Ort::Value args[] = {
            Ort::Value::CreateTensor<float>(cpu, input_.data(), input_.size(), input_shape, 2),
            Ort::Value::CreateTensor<float>(cpu, h.data(), h.size(), state_shape, 3),
            Ort::Value::CreateTensor<float>(cpu, c.data(), c.size(), state_shape, 3)
        };
        const char* names[] = {"input", "h", "c"};
        auto output = session_.GetOutputNameAllocated(0, Ort::AllocatorWithDefaultOptions());
        const char* outputs[] = {output.get()};
        auto scores = session_.Run(Ort::RunOptions{nullptr}, names, args, 3, outputs, 1);
        if (scores.front().GetTensorTypeAndShapeInfo().GetElementCount() != steps)
            throw std::runtime_error("Unexpected Silero output shape");
        const auto* p = scores.front().GetTensorData<float>();
        bool voiced = false;
        for (size_t i = steps - 4; i < steps; ++i) {
            if (!std::isfinite(p[i])) throw std::runtime_error("Invalid speech detector output");
            voiced |= p[i] >= .5f;
        }
        return voiced;
    }
};
} // namespace

struct SpeechWindows::Impl {
    std::unique_ptr<SpeechGate> gate;
    bool fast = false;
    std::optional<double> expected;
    PCM pre, buf;
    double start = 0;
    size_t active = 0, quiet = 0, preview = preview_step;
    std::vector<std::pair<size_t, size_t>> voiced;

    void clear() {
        buf.clear();
        voiced.clear();
        active = quiet = 0;
        preview = preview_step;
    }

    AudioChunk chunk(size_t count, bool draft) const {
        return {start, start + double(count) / rate, PCM(buf.begin(), buf.begin()+count), draft};
    }

    void finish(std::vector<AudioChunk>& out) {
        if (active >= block_samples) out.push_back(chunk(buf.size(), false));
        clear();
    }

    void cut(std::vector<AudioChunk>& out) {
        // Choose a quiet 20 ms interval, leaving at least 210 ms for the next window.
        constexpr size_t width = rate / 50;
        size_t at = 0;
        double best = std::numeric_limits<double>::infinity();
        for (size_t i = buf.size() - rate; i < buf.size() - rate/5; i += width) {
            const double e = power(Samples(buf).subspan(i, width));
            if (e < best) { best = e; at = i + width/2; }
        }
        out.push_back(chunk(at, false));
        start = out.back().end;
        buf.erase(buf.begin(), buf.begin()+at);
        active = 0;
        preview = preview_step;
        std::erase_if(voiced, [at](const auto& v) { return v.second <= at; });
        for (auto& [a,b] : voiced) {
            a = std::max(a, at) - at;
            b -= at;
            active += b-a;
        }
        if (voiced.empty()) {
            pre.assign(buf.end()-std::min(preroll, buf.size()), buf.end());
            clear();
        } else {
            quiet = buf.size() - voiced.back().second;
        }
    }

    void append(Samples pcm, double t, bool on, std::vector<AudioChunk>& out) {
        if (buf.empty()) {
            if (!on) {
                pre.insert(pre.end(), pcm.begin(), pcm.end());
                if (pre.size() > preroll) pre.erase(pre.begin(), pre.end()-preroll);
                return;
            }
            start = std::max(0., t - double(pre.size()) / rate);
            buf.swap(pre);
        }
        if (on) {
            voiced.emplace_back(buf.size(), buf.size() + pcm.size());
            active += pcm.size();
            quiet = 0;
        } else {
            quiet += pcm.size();
        }
        buf.insert(buf.end(), pcm.begin(), pcm.end());
        if (quiet >= rate/2) finish(out);
        else if (buf.size() >= 12 * rate) cut(out);
        else if (!fast && buf.size() >= preview) {
            out.push_back(chunk(buf.size(), true));
            preview += preview_step;
        }
    }
};

SpeechWindows::SpeechWindows(const std::filesystem::path& models, bool fast, bool use_vad)
    : impl_(std::make_unique<Impl>()) {
    impl_->fast = fast;
    if (use_vad) {
        try { impl_->gate = std::make_unique<SpeechGate>(models / "silero_vad_v6.onnx"); }
        catch (const std::exception& e) { gate_error = e.what(); }
    }
}
SpeechWindows::~SpeechWindows() = default;

std::pair<Json, std::vector<AudioChunk>> SpeechWindows::push(const AudioBlock& block) {
    if (block.pcm.empty() || !std::isfinite(block.t) || block.t < 0.)
        throw std::invalid_argument("Expected timestamped nonempty mono audio");
    auto& s = *impl_;
    std::vector<AudioChunk> out;
    if (s.expected && std::abs(block.t - *s.expected) > .025) out = flush();
    double t = s.expected.value_or(block.t);
    auto metrics = measure(block.pcm);
    bool speech = false;
    Samples remaining(block.pcm);
    while (!remaining.empty()) {
        auto pcm = remaining.first(std::min(block_samples, remaining.size()));
        bool on = (pcm.size() == block.pcm.size()) ? metrics["active"].get<bool>()
            : power(pcm) >= pcm.size() * 32768. * 32768. * std::pow(10., gate_db / 10.);
        if (s.gate) {
            try { on = s.gate->active(pcm); speech |= on; }
            catch (const std::exception& e) {
                gate_error = e.what();
                s.gate.reset();
            }
        }
        s.append(pcm, t, on, out);
        t += double(pcm.size()) / rate;
        remaining = remaining.subspan(pcm.size());
    }
    if (s.gate) metrics["speech"] = speech;
    s.expected = t;
    return {std::move(metrics), std::move(out)};
}

std::vector<AudioChunk> SpeechWindows::flush() {
    std::vector<AudioChunk> out;
    impl_->finish(out);
    impl_->pre.clear();
    impl_->expected.reset();
    if (impl_->gate) impl_->gate->reset();
    return out;
}

namespace {
using Complex = std::complex<float>;
constexpr size_t fft_size = 400;
constexpr size_t hop = 160;
constexpr size_t mel_frames = 3000;
constexpr size_t bins = fft_size/2 + 1;

// 400 = 5 × 5 × 4 × 4. Reuse one twiddle table for all transform sizes.
template<size_t N>
void transform(const float* samples, size_t stride, Complex* out,
               const std::array<Complex, fft_size>& roots) {
    if constexpr (N == 1) {
        *out = *samples;
    } else {
        constexpr size_t radix = N % 5 == 0 ? 5 : 4;
        constexpr size_t part = N / radix;
        std::array<Complex, N> sub;
        for (size_t r = 0; r < radix; ++r)
            transform<part>(samples + r*stride, stride*radix, sub.data()+r*part, roots);
        for (size_t k = 0; k < N; ++k) {
            Complex sum = sub[k % part];
            for (size_t r = 1; r < radix; ++r)
                sum += sub[r*part + k%part] * roots[(r*k % N)*(fft_size/N)];
            out[k] = sum;
        }
    }
}

class LogMel {
    using Band = std::vector<std::pair<size_t, float>>;
    std::vector<Band> bands_;
    std::array<Complex, fft_size> roots_{};
    std::array<float, fft_size> hann_{};
public:
    explicit LogMel(size_t n) : bands_(n) {
        if (n != 80 && n != 128) throw std::runtime_error("Unsupported Whisper feature shape");
        for (size_t i = 0; i < fft_size; ++i) {
            const double phase = 2. * std::numbers::pi * i / fft_size;
            hann_[i] = static_cast<float>(.5 - .5*std::cos(phase));
            roots_[i] = std::polar(1.f, static_cast<float>(-phase));
        }
        // Slaney mel frequencies, area-normalized triangular filters, 0–8 kHz.
        std::vector<double> edge(n+2);
        const double step = std::log(6.4) / 27.;
        const double max_mel = 15. + std::log(8.)/step;
        for (size_t i = 0; i < edge.size(); ++i) {
            const double m = max_mel*i/(n+1);
            edge[i] = m < 15. ? m*(200./3.) : 1000.*std::exp((m-15.)*step);
        }
        for (size_t i = 0; i < n; ++i) {
            const double a = edge[i], b = edge[i+1], c = edge[i+2];
            for (size_t j = 0; j < bins; ++j) {
                const double hz = double(j*rate)/fft_size;
                const double scale = std::min((hz-a)/(b-a), (c-hz)/(c-b));
                if (scale > 0) bands_[i].emplace_back(j, float(scale*2./(c-a)));
            }
        }
    }

    ct::StorageView features(Samples samples) const {
        ct::StorageView output({1, static_cast<ct::dim_t>(bands_.size()), mel_frames}, 0.f);
        auto* dst = output.data<float>();
        const size_t frames = std::min(mel_frames, samples.size()/hop + 1);
        std::array<float, fft_size> window{};
        std::array<Complex, fft_size> coefficients{};
        std::array<float, bins> power_spectrum{};
        float peak = -10.f;
        for (size_t t = 0; t < frames; ++t) {
            for (size_t n = 0; n < fft_size; ++n) {
                // Center a 25 ms periodic Hann window on each 10 ms hop.
                const size_t pos = std::abs(int(t*hop+n) - int(fft_size/2));
                window[n] = pos < samples.size() ? samples[pos] / 32768.f * hann_[n] : 0.f;
            }
            transform<fft_size>(window.data(), 1, coefficients.data(), roots_);
            for (size_t i = 0; i < bins; ++i) power_spectrum[i] = std::norm(coefficients[i]);
            for (size_t m = 0; m < bands_.size(); ++m) {
                float sum = 0;
                for (auto [index, weight] : bands_[m]) sum += weight * power_spectrum[index];
                const float log_energy = std::log10(std::max(1e-10f, sum));
                peak = std::max(peak, log_energy);
                dst[m*mel_frames+t] = log_energy;
            }
        }
        // Clip the 80 dB range before zero-padding the unused feature columns.
        for (size_t m = 0; m < bands_.size(); ++m) {
            for (size_t t = 0; t < frames; ++t) {
                float& x = dst[m*mel_frames+t];
                x = (std::max(x, peak-8.f)+4.f) * .25f;
            }
        }
        return output;
    }
};

size_t thread_budget() {
    // A second thread takes about a third off each phrase on four cores.
    const int available = availableProcessors();
    return std::clamp(available / 3, available >= 4 ? 2 : 1, 4);
}

// Whisper's BPE vocabulary maps each possible raw byte to a printable code point.
// Invert this reversible map before interpreting the resulting UTF-8 sentence.
void append_piece(std::string& text, std::string_view token) {
    static const auto bytes = [] {
        std::array<int, 324> table{};
        table.fill(-1);
        size_t alternate = 256;
        for (int byte = 0; byte < 256; ++byte) {
            const bool plain = (byte >= 33 && byte <= 126) || (byte >= 161 && byte <= 172) || byte >= 174;
            table[plain ? static_cast<size_t>(byte) : alternate++] = byte;
        }
        return table;
    }();
    for (size_t i = 0; i < token.size();) {
        unsigned cp = static_cast<unsigned char>(token[i++]);
        if (cp >= 0x80) {
            if (cp < 0xc2 || cp > 0xdf || i == token.size()) throw std::runtime_error("Invalid Whisper token");
            unsigned next = static_cast<unsigned char>(token[i++]);
            if ((next & 0xc0) != 0x80) throw std::runtime_error("Invalid Whisper continuation byte");
            cp = ((cp & 31) << 6) | (next & 63);
        }
        if (cp >= bytes.size() || bytes[cp] < 0) throw std::runtime_error("Unsupported Whisper vocabulary");
        text.push_back(static_cast<char>(bytes[cp]));
    }
}

Json segments(const ct::models::WhisperGenerationResult& result, const AudioChunk& chunk,
              const std::string& language) {
    auto rows = Json::array();
    if (result.sequences.empty() || result.scores.empty() || result.no_speech_prob > .8f) return rows;
    const auto& tokens = result.sequences.front();
    const double score = result.scores.front() * double(tokens.size()) / (tokens.size()+1);
    if (!std::isfinite(score) || score < -1.2) return rows;
    double start = chunk.start;
    std::string text;
    auto finish = [&](double end) {
        end = std::clamp(end, start, chunk.end);
        const auto a = text.find_first_not_of(" \t\r\n");
        if (a != std::string::npos && end > start) {
            const auto last = text.find_last_not_of(" \t\r\n");
            rows.push_back({{"source","audio"}, {"language",language}, {"start",start},
                            {"end",end}, {"text", text.substr(a, last-a+1)},
                            {"provisional",chunk.provisional}});
        }
        start = end;
        text.clear();
    };
    for (const auto& token : tokens) {
        if (token.starts_with("<|") && token.ends_with("|>") && token.size() >= 4) {
            double offset = 0;
            std::istringstream stamp(token.substr(2, token.size() - 4));
            stamp.imbue(std::locale::classic());
            if ((stamp >> std::noskipws >> offset) && stamp.eof() && std::isfinite(offset))
                finish(chunk.start + offset);
        } else {
            append_piece(text, token);
        }
    }
    finish(chunk.end);
    return rows;
}

std::string model_path(const std::filesystem::path& models) {
    auto path = models / "whisper";
    if (std::filesystem::exists(path / ".incomplete")) throw std::runtime_error("Incomplete Whisper model");
    for (const char* file : {"model.bin", "config.json", "vocabulary.txt"}) {
        if (!std::filesystem::is_regular_file(path / file) || !std::filesystem::file_size(path / file))
            throw std::runtime_error(std::string("Missing Whisper asset ") + file);
    }
    return path.string();
}

#ifdef __APPLE__
constexpr auto speechGpu = ct::Device::MPS;
#else
constexpr auto speechGpu = ct::Device::CUDA;
#endif

std::optional<int> whisper_device(Processor processor) {
#ifdef __APPLE__
    if (processor != Processor::Auto && processor != Processor::Integrated) return {};
#else
    if (!allowCuda(processor)) return {};
#endif
    if (auto cpu = std::getenv("LIE2ME_WHISPER_CPU"); cpu && std::string_view(cpu) == "1")
        return {};
#ifdef __linux__
    // The bundled CTranslate2 can load the model with just the NVIDIA driver.
    // cuBLAS is loaded lazily on the first matrix multiply.
    // Keep the SONAME resident for CTranslate2's own deferred lookup. Resolve
    // the optional developer copy next to this build, never relative to cwd.
    static void* const blas = [] {
        auto lib = dlopen("$ORIGIN/../vendor/local-cuda/libcublas.so.12", RTLD_NOW | RTLD_LOCAL);
        return lib ? lib : dlopen("libcublas.so.12", RTLD_NOW | RTLD_LOCAL);
    }();
    if (!blas) return {};
#endif
    const int count = ct::get_device_count(speechGpu);
    for (int i = 0; i < count; ++i)
        if (ct::mayiuse_float16(speechGpu, i)) return i;
    return {};
}
} // namespace

struct EnglishASR::Impl {
    bool english;
    std::string directory;
    std::atomic_bool gpu{false};
    std::unique_ptr<ct::models::Whisper> model;
    LogMel mel;

    std::unique_ptr<ct::models::Whisper> load(Processor processor) {
        if (processor != Processor::Cpu) {
            try {
                if (auto device = whisper_device(processor)) {
                    auto decoder = std::make_unique<ct::models::Whisper>(
                        directory, speechGpu, ct::ComputeType::FLOAT16, std::vector<int>{*device});
                    gpu = true;
                    return decoder;
                }
            } catch (const std::exception&) {
                // GPU support is optional, including on machines with a visible GPU.
            }
        }
        auto decoder = std::make_unique<ct::models::Whisper>(
            directory, ct::Device::CPU,
            ct::mayiuse_int8(ct::Device::CPU) ? ct::ComputeType::INT8 : ct::ComputeType::FLOAT32,
            std::vector<int>{0}, false,
            ct::ReplicaPoolConfig{thread_budget()});
        gpu = false;
        return decoder;
    }

    Impl(const std::filesystem::path& path, bool en, Processor processor)
        : english(en), directory(model_path(path)), model(load(processor)), mel(model->n_mels()) {
        if (!en && !model->is_multilingual()) throw std::runtime_error("Translation requires multilingual Whisper");
    }

    Json decode(const ct::StorageView& features, const AudioChunk& chunk);
};

EnglishASR::EnglishASR(const std::filesystem::path& models, bool english, Processor processor)
    : impl_(std::make_unique<Impl>(models, english, processor)) {}
EnglishASR::~EnglishASR() = default;
bool EnglishASR::usingGpu() const { return impl_->gpu.load(); }

Json EnglishASR::transcribe(const AudioChunk& chunk) {
    if (!std::isfinite(chunk.start) || !std::isfinite(chunk.end) || chunk.end <= chunk.start
        || chunk.start < 0 || chunk.pcm.size() > rate*30)
        throw std::invalid_argument("Invalid Whisper input interval");
    if (chunk.pcm.size() < rate/10 || power(chunk.pcm) == 0) return Json::array();
    const auto features = impl_->mel.features(chunk.pcm);
    if (usingGpu()) {
        try {
            return impl_->decode(features, chunk);
        } catch (const std::exception&) {
            // Retry this window once on CPU, then keep using CPU for this worker.
            impl_->model = impl_->load(Processor::Cpu);
        }
    }
    return impl_->decode(features, chunk);
}

Json EnglishASR::Impl::decode(const ct::StorageView& features, const AudioChunk& chunk) {
    auto encoded = model->encode(features, false).get();
    std::string language = "<|en|>";
    if (!english) {
        auto detected = model->detect_language(encoded).front().get();
        if (detected.empty()) return Json::array();
        language = detected.front().first;
    }
    std::vector<std::vector<std::string>> prompt{{"<|startoftranscript|>"}};
    if (model->is_multilingual()) {
        prompt.front().push_back(language);
        prompt.front().push_back(english ? "<|transcribe|>" : "<|translate|>");
    }
    ct::models::WhisperOptions opts;
    opts.beam_size = 3;
    opts.return_scores = true;
    opts.return_no_speech_prob = true;
    auto output = model->generate(encoded, std::move(prompt), opts).front().get();
    return segments(output, chunk, language.substr(2, language.size()-4));
}
} // namespace sl
