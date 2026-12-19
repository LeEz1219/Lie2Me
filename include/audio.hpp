#pragma once
#include "common.hpp"
#include "processor.hpp"
#include <utility>

namespace sl {

struct AudioChunk {
    double start = 0, end = 0;
    std::vector<int16_t> pcm;
    bool provisional = false;
};

// One stream per capture producer. Inputs are mono signed 16-bit PCM at 16 kHz.
class SpeechWindows {
public:
    SpeechWindows(const std::filesystem::path& models, bool fast, bool use_vad);
    ~SpeechWindows();
    std::pair<Json, std::vector<AudioChunk>> push(const AudioBlock& block);
    std::vector<AudioChunk> flush();
    std::string gate_error; // Nonempty when using level gating after VAD failure.

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// One local decoder per inference worker. No network access or recording storage.
class EnglishASR {
public:
    EnglishASR(const std::filesystem::path& models, bool english, Processor processor = Processor::Auto);
    ~EnglishASR();
    bool usingGpu() const;
    Json transcribe(const AudioChunk& chunk);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace sl
