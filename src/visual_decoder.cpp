#include "visual_decoder.hpp"
#include "attention_weights.hpp"

#include <ctranslate2/layers/transformer.h>
#include <ctranslate2/utils.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace sl::lips {
namespace {
namespace ct = ctranslate2;
using Tensor = ct::StorageView;
constexpr int vocabulary = 5049, eos = 5048, depth = 768;
constexpr double none = -std::numeric_limits<double>::infinity();

double logSum(double a, double b) {
    if (a == none || b == none)
        return std::max(a, b);
    const double difference = std::abs(a - b);
    if (difference > 18)
        return std::max(a, b);
    return std::max(a, b) + std::log1p(std::exp(-difference));
}

// Use the pinned visual token table for both decoders. No second vocabulary
// or user-supplied model configuration is needed.
class Reader final : public ct::models::ModelReader {
    std::filesystem::path root;

  public:
    explicit Reader(const std::filesystem::path &path) : root(path) {}
    std::string get_model_id() const override { return (root / weights::file).string(); }
    std::unique_ptr<std::istream> get_file(const std::string &name, bool) override {
        if (name == "model.bin")
            return std::make_unique<std::ifstream>(root / weights::file, std::ios::binary);
        if (name == "shared_vocabulary.json")
            return std::make_unique<std::ifstream>(root / "vsr/tokens.json");
        if (name == "config.json")
            return std::make_unique<std::istringstream>(
                R"({"layer_norm_epsilon":1e-12,"bos_token":"<eos>","eos_token":"<eos>","unk_token":"<unk>"})");
        return {};
    }
};

struct Hypothesis {
    std::vector<int> tokens;
    double attention;
    PrefixEvidence prefix;
};

struct Choice {
    int token, parent;
    double attention, score;
    bool operator<(const Choice &other) const {
        if (score != other.score)
            return score > other.score;
        return parent != other.parent ? parent < other.parent : token < other.token;
    }
};

double joint(double attention, double ctc) {
    // Both heads share the same visual encoder. A weighted sum in
    // log space lets CTC constrain the timing without multiplying confidences.
    return .75 * attention + .25 * ctc;
}

void expand(const float *row, std::span<const float> scores, int width, int index,
            const Hypothesis &h, std::vector<Choice> &next, double &best, std::vector<int> &answer) {
    const float peak = *std::max_element(row, row + vocabulary);
    double sum = 0.;
    for (int i = 0; i < vocabulary; ++i)
        sum += std::exp(row[i] - peak);
    if (!std::isfinite(sum))
        throw std::runtime_error("Invalid visual decoder scores.");
    const double base = h.attention - (peak + std::log(sum));
    const double finished = joint(base + row[eos], h.prefix.complete());
    if (finished > best) {
        best = finished;
        answer = h.tokens;
    }

    // Score only likely attention candidates against all video frames.
    // Blank and unknown symbols cannot become words.
    const int limit = std::max(8, 2 * width);
    int shortlist[32];
    int used = 0;
    float threshold = peak - 15.f;
    for (int id = 2; id < eos; ++id) {
        if (row[id] <= threshold)
            continue;
        int pos = std::min(used, limit - 1);
        while (pos && row[shortlist[pos - 1]] < row[id]) {
            shortlist[pos] = shortlist[pos - 1];
            --pos;
        }
        shortlist[pos] = id;
        used = std::min(limit, used + 1);
        if (used == limit)
            threshold = row[shortlist[used - 1]];
    }
    for (int i = 0; i < used; ++i) {
        const int id = shortlist[i];
        const double att = base + row[id];
        const double score = joint(att, h.prefix.extension(scores, vocabulary, id));
        if (score > best)
            next.push_back({id, index, att, score});
    }
}
} // namespace

PrefixEvidence::PrefixEvidence(std::span<const float> scores, int n) {
    if (n < 2 || scores.empty() || scores.size() % n)
        throw std::invalid_argument("Invalid CTC input dimensions.");
    path.reserve(scores.size() / n);
    double blank = 0;
    for (size_t i = 0; i < scores.size(); i += n) {
        blank += scores[i];
        path.push_back({blank, none, blank});
    }
}

double PrefixEvidence::before(size_t t, int token) const {
    if (t == 0)
        return length == 0 ? 0. : none;
    return token == last ? path[t - 1].blank : path[t - 1].total;
}

double PrefixEvidence::extension(std::span<const float> scores, int n, int token) const {
    if (token <= 0 || token >= n || scores.size() != path.size() * n)
        throw std::invalid_argument("Invalid CTC extension.");
    double total = none;
    for (size_t t = length; t < path.size(); ++t)
        total = logSum(total, before(t, token) + scores[t * n + token]);
    return total;
}

double PrefixEvidence::complete() const { return path.back().total; }

PrefixEvidence PrefixEvidence::extend(std::span<const float> scores, int n, int token) const {
    if (token <= 0 || token >= n || scores.size() != path.size() * n)
        throw std::invalid_argument("Invalid CTC extension.");
    PrefixEvidence next;
    next.length = length + 1;
    next.last = token;
    Endings prev{none, none, none};
    next.path.resize(path.size(), prev);
    for (size_t t = length; t < path.size(); ++t) {
        // A parent total is shared across the candidate tokens of this
        // prefix. Compute it once per frame, outside the shortlist search.
        const double blank = prev.total + scores[t * n];
        const double label = logSum(prev.label, before(t, token)) + scores[t * n + token];
        next.path[t] = {blank, label, logSum(blank, label)};
        prev = next.path[t];
    }
    return next;
}

struct VisualDecoder::Impl {
    int threads;
    Reader reader;
    std::shared_ptr<const ct::models::Model> model;
    ct::layers::TransformerDecoder decoder;

    Impl(const std::filesystem::path &root, int count)
        : threads(count), reader(root), model(ct::models::Model::load(reader)), decoder(*model, "decoder") {}
};

VisualDecoder::VisualDecoder(const std::filesystem::path &root, int threads) {
    ct::set_num_threads(threads);
    impl_ = std::make_unique<Impl>(root, threads);
}
VisualDecoder::~VisualDecoder() = default;

std::vector<int> VisualDecoder::predict(std::span<float> memory, std::span<const float> scores,
                                        int width, size_t greedyLength) {
    const int frames = int(memory.size() / depth);
    if (frames < 1 || frames > 500 || memory.size() % depth || scores.size() != size_t(frames * vocabulary) ||
        width < 2 || width > 16 || greedyLength > size_t(frames) ||
        !std::all_of(memory.begin(), memory.end(), [](float x) { return std::isfinite(x); }))
        throw std::invalid_argument("Unexpected visual encoder output.");
    if (greedyLength == 0)
        return {};
    // Construction and prediction can run on different worker threads.
    ct::set_num_threads(impl_->threads);
    auto &decoder = impl_->decoder;
    auto state = decoder.initial_state();
    state.emplace("memory", Tensor({1, frames, depth}, memory.data()));
    std::vector<Hypothesis> active;
    active.push_back({{}, 0., PrefixEvidence(scores, vocabulary)});
    std::vector<int> answer;
    double best = none;
    // Limit pathological repetition on ambiguous mouth motion. Each token
    // consumes at least one frame. The position table has 256 entries.
    const int limit = std::min({frames, 240, int(1.75 * greedyLength + 6)});
    std::vector<Choice> choices;
    std::vector<int> ids, parents;
    choices.reserve(width * std::max(8, 2 * width));
    for (int step = 0; step <= limit; ++step) {
        const int count = int(active.size());
        ids.clear();
        for (const auto &h : active)
            ids.push_back(step ? h.tokens.back() : eos);
        Tensor logits;
        decoder(step, Tensor({count}, ids), state, &logits);
        if (logits.dtype() != ct::DataType::FLOAT32 || logits.size() != count * vocabulary)
            throw std::runtime_error("Unexpected visual decoder output.");
        choices.clear();
        for (int i = 0; i < count; ++i)
            expand(logits.data<float>() + i * vocabulary, scores, width, i, active[i], choices, best, answer);
        if (step == limit || choices.empty())
            break;
        const int keep = std::min(width, int(choices.size()));
        std::partial_sort(choices.begin(), choices.begin() + keep, choices.end());
        // Both log terms are non-increasing along a path. Once every live
        // prefix trails a completed sentence, additional steps cannot win.
        if (choices.front().score <= best)
            break;
        std::vector<Hypothesis> selected;
        selected.reserve(keep);
        parents.clear();
        for (int i = 0; i < keep; ++i) {
            const auto &c = choices[i];
            if (c.score < choices.front().score - 5. || c.score <= best)
                break;
            const auto &parent = active[c.parent];
            selected.push_back({parent.tokens, c.attention, parent.prefix.extend(scores, vocabulary, c.token)});
            selected.back().tokens.push_back(c.token);
            parents.push_back(c.parent);
        }
        if (count > 1 || parents.size() > 1)
            decoder.update_state(state, Tensor({int(parents.size())}, parents), parents.size());
        active.swap(selected);
    }
    return answer;
}
} // namespace sl::lips
