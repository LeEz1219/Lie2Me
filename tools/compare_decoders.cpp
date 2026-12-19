#include "audio.hpp"
#include "cpu.hpp"
#include "lips.hpp"
#include "lips_benchmark.hpp"

#include <charconv>
#include <cstdlib>
#include <gio/gio.h>

namespace {
using namespace sl;
using namespace sl::bench;

using Process = std::unique_ptr<GSubprocess, decltype(&g_object_unref)>;
[[noreturn]] void fail(GError *error) {
    string msg = error ? error->message : "Decoder diagnostic failed.";
    if (error)
        g_error_free(error);
    throw runtime_error(msg);
}

Process child(const vector<string> &args) {
    vector<const char *> argv;
    for (const auto &item : args)
        argv.push_back(item.c_str());
    argv.push_back(nullptr);
    GError *error = nullptr;
    Process proc(g_subprocess_newv(argv.data(), G_SUBPROCESS_FLAGS_STDOUT_PIPE, &error), g_object_unref);
    if (!proc)
        fail(error);
    return proc;
}

Json audio(const fs::path &models) {
    const string phrases[] = {
        "Please remember to bring a notebook and a pencil to the meeting on Wednesday morning because we "
        "will need to write down the new delivery schedule.",
        "Yesterday I went to the grocery store to buy some bread and milk before I picked up my daughter "
        "from school.",
        "I will be leaving the office shortly after lunch today and I really hope everyone in the "
        "engineering department remembers to send me their notes before the evening train leaves.",
        "The quick brown fox jumped over the lazy dog and then ran around the corner of the old farmhouse "
        "before disappearing into a field of yellow flowers."};
    EnglishASR decoder(models, false);
    size_t references = 0, edits = 0;
    for (const auto &phrase : phrases) {
        auto proc = child({"ffmpeg", "-nostdin", "-v", "error", "-f", "lavfi", "-i",
                           "flite=text='" + phrase + "':voice=slt", "-af", "apad=pad_dur=0.6", "-ac", "1",
                           "-ar", "16000", "-f", "s16le", "-"});
        GError *error = nullptr;
        GBytes *output = nullptr;
        if (!g_subprocess_communicate(proc.get(), nullptr, nullptr, &output, nullptr, &error))
            fail(error);
        std::unique_ptr<GBytes, decltype(&g_bytes_unref)> raw(output, g_bytes_unref);
        size_t n = 0;
        auto bytes = static_cast<const uint8_t *>(g_bytes_get_data(raw.get(), &n));
        if (!g_subprocess_get_successful(proc.get()) || !n || n % 2)
            throw runtime_error("Expected PCM audio from FFmpeg with the flite filter.");

        SpeechWindows stream(models, true, true);
        string hypothesis;
        auto transcribe = [&](const vector<AudioChunk> &chunks) {
            for (const auto &chunk : chunks)
                for (const auto &row : decoder.transcribe(chunk))
                    hypothesis += " " + row.at("text").get<string>();
        };
        for (size_t i = 0; i < n; i += 3200) {
            AudioBlock block;
            block.t = i / 32000.;
            for (size_t j = i; j < std::min(n, i + 3200); j += 2)
                block.pcm.push_back(int16_t(bytes[j] | (bytes[j + 1] << 8)));
            transcribe(stream.push(block).second);
        }
        transcribe(stream.flush());
        if (!stream.gate_error.empty())
            throw runtime_error(stream.gate_error);
        const auto reference = words(phrase);
        references += reference.size();
        edits += distance(reference, words(hypothesis));
    }
    return {{"phrases", std::size(phrases)},
            {"reference_words", references},
            {"edits", edits},
            {"wer", double(edits) / references}};
}

constexpr const char *invalid = "Expected labeled LRS3 sequences of 1–500 aligned 96×96 grayscale frames.";

// DuckDB emits one clip per line. Parse nested lists directly into centered
// patches instead of building a JSON tree with millions of individual pixels.
vector<lips::Mouth> frames(std::string_view data) {
    auto eat = [&](char c) {
        while (!data.empty() && data.front() == ' ')
            data.remove_prefix(1);
        if (data.empty() || data.front() != c)
            return false;
        data.remove_prefix(1);
        return true;
    };
    auto require = [&](char c) {
        if (!eat(c))
            throw runtime_error(invalid);
    };
    vector<lips::Mouth> result;
    require('[');
    do {
        if (result.size() == 500)
            throw runtime_error(invalid);
        auto &patch = result.emplace_back();
        require('[');
        for (int row = 0; row < 96; ++row) {
            if (row)
                require(',');
            require('[');
            for (int col = 0; col < 96; ++col) {
                if (col)
                    require(',');
                while (!data.empty() && data.front() == ' ')
                    data.remove_prefix(1);
                unsigned v;
                auto [end, ec] = std::from_chars(data.data(), data.data() + data.size(), v);
                if (ec != std::errc{} || v > 255)
                    throw runtime_error(invalid);
                data.remove_prefix(end - data.data());
                if (row >= 4 && col >= 4 && row < 92 && col < 92)
                    patch[(row - 4) * 88 + col - 4] = uint8_t(v);
            }
            require(']');
        }
        require(']');
    } while (eat(','));
    require(']');
    if (!data.empty())
        throw runtime_error(invalid);
    return result;
}

Words label(std::string_view hex) {
    if (hex.size() % 2)
        throw runtime_error(invalid);
    string text;
    for (size_t i = 0; i < hex.size(); i += 2) {
        int a = g_ascii_xdigit_value(hex[i]), b = g_ascii_xdigit_value(hex[i + 1]);
        if (a < 0 || b < 0)
            throw runtime_error(invalid);
        text += char(16 * a + b);
    }
    auto result = words(text);
    if (result.empty())
        throw runtime_error(invalid);
    return result;
}

Json visual(const fs::path &models, const fs::path &path, int limit, int offset) {
    if (!fs::is_regular_file(path))
        throw runtime_error("Expected a local Parquet file.");
    string file;
    for (char c : fs::canonical(path).string()) {
        if (c == '*' || c == '?' || c == '[' || c == ']')
            throw runtime_error("Choose a file path without glob characters.");
        if (c == '\'')
            file += c;
        file += c;
    }
    lips::VisualSpeech decoder(models, {}, lips::defaultWidth);
    string sql = "SET threads=1; SELECT hex(encode(label)), CAST(video AS VARCHAR) FROM read_parquet('" +
                 file + "') LIMIT " + std::to_string(limit) + " OFFSET " + std::to_string(offset);
    auto proc = child(
        {"duckdb", "-init", "/dev/null", "-noheader", "-list", "-separator", "|", ":memory:", "-c", sql});
    std::unique_ptr<GDataInputStream, decltype(&g_object_unref)> lines(
        g_data_input_stream_new(g_subprocess_get_stdout_pipe(proc.get())), g_object_unref);
    int clips = 0, better = 0, worse = 0, wins = 0, losses = 0, matched = 0, oldMatched = 0;
    size_t totalFrames = 0, references = 0, greedyEdits = 0, beamEdits = 0, jointEdits = 0;
    GError *error = nullptr;
    try {
        while (true) {
            size_t n = 0;
            std::unique_ptr<gchar, decltype(&g_free)> line(
                g_data_input_stream_read_line(lines.get(), &n, nullptr, &error), g_free);
            if (error)
                fail(error);
            if (!line)
                break;
            std::string_view data(line.get(), n);
            const auto sep = data.find('|');
            if (sep == data.npos || clips >= limit)
                throw runtime_error(invalid);
            const auto reference = label(data.substr(0, sep));
            const auto crops = frames(data.substr(sep + 1));
            string greedy, beam;
            const auto joint = decoder.predict(crops, lips::defaultWidth, 0, std::dynamic_extent, &greedy, &beam);
            const auto a = distance(reference, words(greedy)), b = distance(reference, words(beam));
            const auto c = distance(reference, words(joint));
            jointEdits += c;
            wins += c < b;
            losses += c > b;
            matched += c == 0;
            oldMatched += b == 0;
            ++clips;
            totalFrames += crops.size();
            references += reference.size();
            greedyEdits += a;
            beamEdits += b;
            better += b < a;
            worse += b > a;
        }
    } catch (...) {
        g_subprocess_force_exit(proc.get());
        g_subprocess_wait(proc.get(), nullptr, nullptr);
        throw;
    }
    if (!g_subprocess_wait_check(proc.get(), nullptr, &error))
        fail(error);
    if (clips != limit)
        throw runtime_error("Fewer clips than requested.");
    return {{"clips", clips},
            {"frames", totalFrames},
            {"reference_words", references},
            {"joint_width", lips::defaultWidth},
            {"offset", offset},
            {"joint_edits", jointEdits},
            {"joint_wer", double(jointEdits) / references},
            {"joint_better_than_beam4", wins},
            {"joint_worse_than_beam4", losses},
            {"joint_exact", matched},
            {"beam4_exact", oldMatched},
            {"greedy_edits", greedyEdits},
            {"beam4_edits", beamEdits},
            {"beam4_better", better},
            {"beam4_worse", worse},
            {"equal_edits", clips - better - worse},
            {"greedy_wer", double(greedyEdits) / references},
            {"beam4_wer", double(beamEdits) / references}};
}
} // namespace

int main(int argc, char **argv) try {
    sl::configureInferenceMemory();
    const char *root = std::getenv("LIE2ME_MODELS");
    fs::path models = root ? root : "models", crops;
    bool useAudio = false;
    int limit = 100, offset = 0;
    for (int i = 1; i < argc; ++i) {
        string arg = argv[i];
        if (arg == "--audio")
            useAudio = true;
        else if (arg == "--models")
            models = argument(i, argc, argv);
        else if (arg == "--crops")
            crops = argument(i, argc, argv);
        else if (arg == "--offset") {
            const auto value = argument(i, argc, argv);
            auto [end, ec] = std::from_chars(value.data(), value.data() + value.size(), offset);
            if (ec != std::errc{} || end != value.data() + value.size() || offset < 0)
                throw runtime_error("Expected a nonnegative integer for --offset.");
        } else if (arg == "--limit") {
            auto value = argument(i, argc, argv);
            auto [end, ec] = std::from_chars(value.data(), value.data() + value.size(), limit);
            if (ec != std::errc{} || end != value.data() + value.size() || limit < 1)
                throw runtime_error("Expected a positive integer for --limit.");
        } else if (arg == "--help" || arg == "-h") {
            std::cout << "compare_decoders [--models DIR] [--audio] [--crops FILE.parquet] [--offset N] [--limit N]\n"
                      << "Use FFmpeg with flite for four synthetic sentences or DuckDB CLI for labeled LRS3 "
                         "clips.\n";
            return 0;
        } else
            throw runtime_error("Unknown argument " + arg);
    }
    if (!useAudio && crops.empty())
        throw runtime_error("Choose --audio or --crops.");
    Json result;
    if (useAudio)
        result["synthetic_audio"] = audio(models);
    if (!crops.empty())
        result["aligned_visual_only"] = visual(models, crops, limit, offset);
    std::cout << dump(result, 2) << '\n';
    return 0;
} catch (const std::exception &e) {
    std::cerr << "compare_decoders: " << e.what() << '\n';
    return 2;
}
