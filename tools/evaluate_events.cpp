// Score complete exported reports against participant-authorized annotations.
#include "util.hpp"

using namespace sl;

namespace {
using Times = vector<double>;
using Group = std::map<string, Times>;
using Score = std::pair<size_t, double>;

double seconds(const Json &v) {
    if (!v.is_number() || !std::isfinite(v.get<double>()) || v < 0)
        throw runtime_error("All times must be finite nonnegative seconds.");
    return v.get<double>();
}

string label(const Json &v) {
    if (!v.is_string() || trim(v.get<string>()).empty())
        throw runtime_error("Each event needs a nonempty label.");
    return trim(v.get<string>());
}

Group group(const Json &rows, double duration) {
    if (!rows.is_array())
        throw runtime_error("Expected an events array.");
    Group result;
    for (const auto &row : rows) {
        double t = seconds(row.at("t"));
        if (t > duration + 1e-6)
            throw runtime_error("An event timestamp exceeds the report duration.");
        result[label(row.at("label"))].push_back(t);
    }
    for (auto &[_, times] : result)
        std::sort(times.begin(), times.end());
    return result;
}

Score match(const Times &predictions, const Times &annotations, double tolerance) {
    // Sorted absolute-error matching has a non-crossing optimum. A Fenwick
    // tree stores the maximum count, then the least error, over each prefix.
    vector<Score> tree(predictions.size() + 1);
    auto best = [&](size_t prefix) {
        Score score{};
        while (prefix) {
            score = std::max(score, tree[prefix]);
            prefix -= prefix & -prefix;
        }
        return score;
    };
    for (double t : annotations) {
        const auto start = std::lower_bound(predictions.begin(), predictions.end(), t - tolerance - 1e-9);
        auto stop = std::upper_bound(predictions.begin(), predictions.end(), t + tolerance + 1e-9);
        // Reverse updates prevent assigning the same annotation twice.
        while (stop != start) {
            --stop;
            size_t j = stop - predictions.begin();
            auto [count, cost] = best(j);
            Score score{count + 1, cost - std::abs(*stop - t)};
            for (size_t index = j + 1; index < tree.size(); index += index & -index)
                tree[index] = std::max(tree[index], score);
        }
    }
    auto [count, cost] = best(predictions.size());
    return {count, -cost};
}

Json metrics(size_t predicted, size_t annotated, size_t matches, double error, double duration) {
    const size_t extra = predicted - matches;
    auto ratio = [](double n, size_t d) { return d ? Json(n / d) : Json(nullptr); };
    return {{"annotated", annotated},
            {"predicted", predicted},
            {"true_positives", matches},
            {"false_positives", extra},
            {"false_negatives", annotated - matches},
            {"precision", ratio(matches, predicted)},
            {"recall", ratio(matches, annotated)},
            {"f1", ratio(2. * matches, predicted + annotated)},
            {"mean_absolute_time_error_s", ratio(error, matches)},
            {"false_positives_per_minute", 60. * extra / duration}};
}

Json evaluate(const Json &report, const Json &annotations, double tolerance) {
    const auto duration = seconds(report.at("duration"));
    const auto models = report.value("models", Json::object());
    if (!duration || report.value("frames", 1) == 0 || !models.is_object() ||
        models.value("vision", "ready") != "ready")
        throw runtime_error("Use a report with positive duration and active vision tracking.");
    auto predicted = group(report.at("events"), duration);
    if (report.contains("event_counts")) {
        Json counts = Json::object();
        for (const auto &[name, ts] : predicted)
            counts[name] = ts.size();
        if (counts != report["event_counts"])
            throw runtime_error("Event counts do not match. Use the full report.json.");
    }
    auto expected = group(annotations.is_array() ? annotations : annotations.at("events"), duration);
    std::set<string> labels;
    if (annotations.contains("labels")) {
        const auto &selected = annotations.at("labels");
        if (!selected.is_array() || selected.empty())
            throw runtime_error("Provide a nonempty array of evaluated labels.");
        for (auto &k : selected)
            labels.insert(label(k));
        for (auto &[name, _] : expected)
            if (!labels.contains(name))
                throw runtime_error("An annotation falls outside the selected labels.");
    } else {
        for (auto &[name, _] : predicted)
            labels.insert(name);
        for (auto &[name, _] : expected)
            labels.insert(name);
    }
    Json detail = Json::object();
    size_t p = 0, a = 0, m = 0;
    double total = 0;
    for (auto &name : labels) {
        auto &actual = predicted[name];
        auto &truth = expected[name];
        auto [count, cost] = match(actual, truth, tolerance);
        detail[name] = metrics(actual.size(), truth.size(), count, cost, duration);
        p += actual.size();
        a += truth.size();
        m += count;
        total += cost;
    }
    return {{"duration_s", duration},
            {"tolerance_s", tolerance},
            {"overall", metrics(p, a, m, total, duration)},
            {"by_label", std::move(detail)}};
}
} // namespace

int main(int argc, char **argv) {
    try {
        vector<string> files;
        double tolerance = .2;
        for (int i = 1; i < argc; ++i) {
            string arg = argv[i];
            if (arg == "--help" || arg == "-h") {
                std::cout << "evaluate_events REPORT.json ANNOTATIONS.json [--tolerance SECONDS]\n";
                return 0;
            }
            if (arg == "--tolerance" && i + 1 < argc) {
                string value = argv[++i];
                size_t n = 0;
                tolerance = seconds(std::stod(value, &n));
                if (n != value.size())
                    throw runtime_error("Invalid tolerance.");
            } else if (!arg.starts_with("-"))
                files.push_back(arg);
            else
                throw runtime_error("Invalid option. Run evaluate_events --help.");
        }
        if (files.size() != 2)
            throw runtime_error("Select a complete report and an annotation file.");
        auto result = evaluate(Json::parse(read(files[0])), Json::parse(read(files[1])), tolerance);
        std::cout << dump(result, 2) << '\n';
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "evaluate_events: " << e.what() << '\n';
        return 2;
    }
}
