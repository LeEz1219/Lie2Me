#include "reference.hpp"
#include "util.hpp"

#include <array>
#include <cctype>
#include <limits>
#include <string_view>
#include <tuple>

namespace sl {
namespace {
constexpr std::array names{"happy", "stressed", "calm", "tired", "focused", "scripted_false",
                           "sad", "angry", "surprised", "fearful", "disgusted", "neutral"};
constexpr std::string_view scripted = "scripted_false";
constexpr size_t neighbors = 5;
using Schema = vector<string>;
using Values = vector<double>;
using Indices = vector<size_t>;

std::pair<Schema, Values> measurements(const Json& features) {
    if (!features.is_object() || features.size() < 2 || features.size() > 256)
        throw std::invalid_argument("Use 2–256 measured features for a reference window.");
    Schema keys;
    Values values;
    // The default Json object sorts keys. All rows and queries use this same order.
    for (const auto& [key, value] : features.items()) {
        if (trim(key).empty() || key.size() > 128)
            throw std::invalid_argument("Invalid reference feature name.");
        if (!value.is_number() || !std::isfinite(value.get<double>()) || std::abs(value.get<double>()) > 1.e12)
            throw std::invalid_argument("Every reference feature must be a finite measurement.");
        keys.push_back(key);
        values.push_back(value.get<double>());
    }
    return {std::move(keys), std::move(values)};
}

// Silence in a sound-only session can leave a single cue, or none.
void validate_change(const Json& relative) {
    if (!relative.is_object() || relative.size() > 256) throw std::invalid_argument("Invalid reference change.");
    for (const auto& [key, value] : relative.items())
        if (trim(key).empty() || key.size() > 128 || !value.is_number() || !std::isfinite(value.get<double>()) ||
            std::abs(value.get<double>()) > 1.e12)
            throw std::invalid_argument("Invalid reference change.");
}

void validate_labels(const Json& labels) {
    constexpr auto message = "Supply at least one known label as true or false. Omit unknown labels.";
    if (!labels.is_object() || labels.empty()) throw std::invalid_argument(message);
    for (const auto& [name, value] : labels.items())
        if (!value.is_boolean() || std::find(names.begin(), names.end(), name) == names.end())
            throw std::invalid_argument(message);
}

string session_key(const string& uid) {
    if (trim(uid).empty()) throw std::invalid_argument("A nonempty session ID is required.");
    return hash(uid);
}

struct Observation {
    size_t session;
    Values x;
    std::array<std::optional<bool>, names.size()> labels;
};

struct Validation {
    size_t tp = 0, tn = 0, fp = 0, fn = 0, ties = 0;
    Json accuracy() const {
        if (!(tp + fn) || !(tn + fp)) return nullptr;
        return .5 * (double(tp) / (tp + fn) + double(tn) / (tn + fp));
    }
};

struct Counts {
    size_t yes = 0, no = 0, sessions = 0, validated = 0;
    Validation votes;
    Json status() const {
        const auto score = votes.accuracy();
        Json result = {{"yes",yes}, {"no",no}, {"sessions",sessions}, {"validated",validated},
                       {"ready",!score.is_null()}, {"balanced_accuracy",score},
                       {"baseline",nullptr}, {"validation",nullptr}};
        if (!score.is_null()) {
            result["baseline"] = .5;
            result["validation"] = {{"tp",votes.tp}, {"tn",votes.tn}, {"fp",votes.fp},
                                    {"fn",votes.fn}, {"ties",votes.ties}};
        }
        return result;
    }
    auto rank() const { return std::tuple(!votes.accuracy().is_null(), yes+no, sessions); }
};

// The smallest spread worth telling apart. Window features are scores from 0 to
// 1. One 100 ms pause in eight seconds of sound moves active_sd by .11 alone.
Values resolution(const Schema& keys) {
    Values floors;
    for (const auto& key : keys) floors.push_back(key == "active_sd" ? .15 : .02);
    return floors;
}

// Compute the reciprocal population variance from a training fold only.
// A change to a previously constant coordinate should increase the distance,
// but only in proportion to a difference that could matter.
Values weights(const vector<Observation>& rows, const Indices& train, const Values& floors) {
    Values mean(rows.front().x.size()), variance(mean.size());
    for (auto i : train)
        for (size_t j = 0; j < mean.size(); ++j) mean[j] += rows[i].x[j];
    for (double& x : mean) x /= train.size();
    for (auto i : train) {
        for (size_t j = 0; j < mean.size(); ++j) {
            const double delta = rows[i].x[j] - mean[j];
            variance[j] += delta*delta;
        }
    }
    for (size_t j = 0; j < mean.size(); ++j) {
        const double floor = std::max(floors[j], 1e-8 * std::abs(mean[j]));
        variance[j] = 1. / std::max(floor*floor, variance[j]/train.size());
    }
    return variance;
}

double inclusive(double radius) { return radius + 1e-10 * std::max(1., radius); }

struct Nearest {
    double radius;
    Indices indices;
    size_t yes(const vector<Observation>& rows, size_t label) const {
        return std::count_if(indices.begin(), indices.end(), [&](size_t i) {
            return *rows[i].labels[label];
        });
    }
};

Nearest nearest(const vector<Observation>& rows, const Indices& train, const Values& w,
                const Values& query, bool radius_only = false) {
    vector<std::pair<double,size_t>> distances;
    distances.reserve(train.size());
    for (auto i : train) {
        double d = 0;
        for (size_t j = 0; j < query.size(); ++j) {
            const auto delta = rows[i].x[j] - query[j];
            d += delta * delta * w[j];
        }
        distances.emplace_back(std::sqrt(d/query.size()), i);
    }
    auto kth = distances.begin() + neighbors - 1;
    std::nth_element(distances.begin(), kth, distances.end());
    Nearest result{kth->first, {}};
    if (!radius_only) {
        // Include every tie at the boundary so input order cannot change a vote.
        for (auto [distance, i] : distances)
            if (distance <= inclusive(result.radius)) result.indices.push_back(i);
    }
    return result;
}

struct Model {
    Indices train, labels;
    Values w;
    double limit;
};

struct Profile {
    vector<Observation> rows;
    Values floors;
    std::array<Counts, names.size()> counts{};
    vector<Model> models;

    void fit_group(const Indices& indices, const Indices& labels) {
        std::map<size_t, Indices> sessions;
        for (auto i : indices) sessions[rows[i].session].push_back(i);
        Indices candidates;
        for (auto label : labels) {
            auto& c = counts[label];
            std::set<size_t> yes, no;
            for (auto i : indices) {
                const bool value = *rows[i].labels[label];
                (value ? yes : no).insert(rows[i].session);
                ++(value ? c.yes : c.no);
            }
            c.sessions = sessions.size();
            if (std::min(c.yes, c.no) >= 6 && sessions.size() >= 3 && std::min(yes.size(), no.size()) >= 2)
                candidates.push_back(label);
        }
        if (candidates.empty()) return;

        const Values all_weights = weights(rows, indices, floors);
        Values radii;
        for (const auto& [session, held_out] : sessions) {
            Indices train;
            for (auto i : indices) if (rows[i].session != session) train.push_back(i);
            if (train.size() < neighbors) continue;
            const auto fold_weights = weights(rows, train, floors);
            for (auto i : held_out) {
                const auto near = nearest(rows, train, fold_weights, rows[i].x);
                for (auto label : candidates) {
                    auto& c = counts[label];
                    ++c.validated;
                    const auto twice = 2 * near.yes(rows, label);
                    auto& v = c.votes;
                    v.ties += twice == near.indices.size();
                    const bool positive = twice > near.indices.size();
                    if (*rows[i].labels[label]) ++(positive ? v.tp : v.fn);
                    else ++(positive ? v.fp : v.tn);
                }
                // Separately estimate the support radius under the full profile scale.
                radii.push_back(nearest(rows, train, all_weights, rows[i].x, true).radius);
            }
        }
        std::erase_if(candidates, [&](size_t label) { return counts[label].votes.accuracy().is_null(); });
        if (!candidates.empty())
            models.push_back({indices, std::move(candidates), all_weights, quantile(std::move(radii), .95)});
    }

    void fit() {
        // Only labels on exactly the same observations can share a neighborhood.
        std::map<Indices, Indices> groups;
        for (size_t label = 0; label < names.size(); ++label) {
            if (names[label] == scripted) continue;
            Indices selected;
            for (size_t i = 0; i < rows.size(); ++i)
                if (rows[i].labels[label].has_value()) selected.push_back(i);
            groups[std::move(selected)].push_back(label);
        }
        for (const auto& [indices, labels] : groups) fit_group(indices, labels);
    }
};

// A scripted answer is an event inside a session. It is judged by how far the
// cues move from the rest of that session, with one linear score for all cues.
// Neighbor votes on the plain features mostly compare cameras and microphones.
class Scripted {
    struct Row { size_t session; Json x; bool yes; };
    struct Linear {
        Values mean, scale, weight;
        // A missing cue counts as unchanged. One extreme cue cannot decide alone.
        double z(const Values& x, size_t j) const {
            return std::isfinite(x[j]) ? (x[j] - mean[j]) / scale[j] : 0.;
        }
        double margin(const Values& x) const {
            double sum = 0;
            for (size_t j = 0; j < weight.size(); ++j) sum += weight[j] * std::clamp(z(x, j), -3., 3.);
            return sum;
        }
        double distance(const Values& x) const {
            double sum = 0;
            for (size_t j = 0; j < weight.size(); ++j) sum += z(x, j) * z(x, j);
            return std::sqrt(sum / weight.size());
        }
    };
    vector<Row> rows;
    std::set<size_t> saved;
    Schema keys;
    Linear model;
    double slope = 0, limit = 0;
    bool separates = false;

    Values vectorize(const Json& x) const {
        Values out;
        for (const auto& key : keys) {
            const auto it = x.find(key);
            out.push_back(it == x.end() ? std::numeric_limits<double>::quiet_NaN() : it->get<double>());
        }
        return out;
    }

    // Ridge regression on the answer. Both answers get the same total weight,
    // so practicing more true than false answers does not tilt the score. The
    // penalty grows with the number of cues, which outnumber early examples.
    static Linear fit_linear(const vector<Values>& x, const vector<Row>& rows, const Indices& train) {
        const size_t p = x.front().size();
        double yes = 0;
        for (auto i : train) yes += rows[i].yes;
        const double total = double(train.size());
        auto share = [&](size_t i) { return .5 * total / (rows[i].yes ? yes : total - yes); };
        Linear f{Values(p), Values(p), Values(p)};
        for (size_t j = 0; j < p; ++j) {
            double n = 0, sum = 0, squares = 0;
            for (auto i : train)
                if (std::isfinite(x[i][j])) {
                    n += share(i);
                    sum += share(i) * x[i][j];
                    squares += share(i) * x[i][j] * x[i][j];
                }
            f.mean[j] = n > 0 ? sum / n : 0.;
            f.scale[j] = std::max(.02, n > 0 ? std::sqrt(std::max(0., squares / n - f.mean[j] * f.mean[j])) : 0.);
        }
        // Normal equations, solved in place with a Cholesky factor.
        vector<Values> a(p, Values(p));
        Values z(p), b(p);
        for (auto i : train) {
            for (size_t j = 0; j < p; ++j) z[j] = std::clamp(f.z(x[i], j), -3., 3.);
            for (size_t j = 0; j < p; ++j) {
                b[j] += (rows[i].yes ? 1 : -1) * share(i) * z[j];
                for (size_t k = 0; k <= j; ++k) a[j][k] += share(i) * z[j] * z[k];
            }
        }
        for (size_t j = 0; j < p; ++j) {
            a[j][j] += double(p);
            for (size_t k = 0; k <= j; ++k) {
                for (size_t m = 0; m < k; ++m) a[j][k] -= a[j][m] * a[k][m];
                a[j][k] = j == k ? std::sqrt(a[j][j]) : a[j][k] / a[k][k];
            }
            for (size_t k = 0; k < j; ++k) b[j] -= a[j][k] * b[k];
            b[j] /= a[j][j];
        }
        for (size_t j = p; j-- > 0;) {
            for (size_t k = j + 1; k < p; ++k) b[j] -= a[k][j] * b[k];
            b[j] /= a[j][j];
        }
        f.weight = std::move(b);
        return f;
    }

    // Turn margins into a share of false answers, assuming that both answers
    // are equally common. Only held-out margins are used. A profile that cannot
    // tell the answers apart gets a slope near zero and stays near 50%.
    static double calibrate(const vector<std::pair<double,bool>>& scores, double yes, double no) {
        auto gradient = [&](double a) {
            double sum = 0;
            for (auto [q, answer] : scores) {
                const double target = answer ? (yes + 1) / (yes + 2) : 1 / (no + 2);
                sum += q * (1 / (1 + std::exp(-a * q)) - target) / (answer ? yes : no);
            }
            return sum;
        };
        if (gradient(0) >= 0) return 0;
        double low = 0, high = 1;
        while (gradient(high) < 0 && high < 1e6) high *= 2;
        for (int i = 0; i < 50; ++i) {
            const double middle = .5 * (low + high);
            (gradient(middle) < 0 ? low : high) = middle;
        }
        return low;
    }

    // Mann-Whitney test on the held-out scores. A count of correct answers is
    // easy to pass by luck. Six and six pass a bare majority one time in eight.
    static bool beatsChance(const vector<std::pair<double,bool>>& scores, double yes, double no) {
        double wins = 0;
        for (auto [a, x] : scores) if (x)
            for (auto [b, y] : scores) if (!y) wins += a > b ? 1. : a == b ? .5 : 0.;
        return wins / (yes * no) - .5 >= 2 * std::sqrt((yes + no + 1) / (12 * yes * no));
    }

public:
    Counts counts;

    // Count every saved answer. One without any usable cue cannot be learned from.
    void add(size_t session, Json x, bool yes) {
        ++(yes ? counts.yes : counts.no);
        saved.insert(session);
        counts.sessions = saved.size();
        if (!x.empty()) rows.push_back({session, std::move(x), yes});
    }
    void fit() {
        std::map<size_t, Indices> sessions;
        std::set<size_t> yes, no;
        size_t positives = 0;
        for (size_t i = 0; i < rows.size(); ++i) {
            sessions[rows[i].session].push_back(i);
            (rows[i].yes ? yes : no).insert(rows[i].session);
            positives += rows[i].yes;
        }
        if (std::min(positives, rows.size() - positives) < 6 || sessions.size() < 3 ||
            std::min(yes.size(), no.size()) < 2) return;
        std::set<string> all;
        for (const auto& row : rows) for (const auto& [key, _] : row.x.items()) all.insert(key);
        keys.assign(all.begin(), all.end());
        if (keys.empty()) return;
        vector<Values> x;
        for (const auto& row : rows) x.push_back(vectorize(row.x));

        vector<std::pair<double,bool>> scores;
        Values distances;
        for (const auto& [session, held_out] : sessions) {
            Indices train;
            size_t positive = 0;
            for (size_t i = 0; i < rows.size(); ++i)
                if (rows[i].session != session) {
                    train.push_back(i);
                    positive += rows[i].yes;
                }
            if (positive < 2 || train.size() - positive < 2) continue;
            const auto fold = fit_linear(x, rows, train);
            for (auto i : held_out) {
                const double q = fold.margin(x[i]);
                scores.emplace_back(q, rows[i].yes);
                distances.push_back(fold.distance(x[i]));
                ++counts.validated;
                auto& v = counts.votes;
                v.ties += q == 0;
                if (rows[i].yes) ++(q > 0 ? v.tp : v.fn);
                else ++(q > 0 ? v.fp : v.tn);
            }
        }
        const auto& v = counts.votes;
        if (v.accuracy().is_null()) return;
        const double lies = double(v.tp + v.fn), truths = double(v.tn + v.fp);
        separates = lies >= 6 && truths >= 6 && v.tp > v.fn && v.tn > v.fp && beatsChance(scores, lies, truths);
        slope = calibrate(scores, lies, truths);
        limit = quantile(std::move(distances), .95);
        Indices everything(rows.size());
        for (size_t i = 0; i < rows.size(); ++i) everything[i] = i;
        model = fit_linear(x, rows, everything);
    }
    bool available() const { return separates; }
    void estimate(const Json& relative, Json& result, Json* match) const {
        result["balanced_accuracy"] = counts.votes.accuracy();
        result["validated"] = counts.validated;
        if (model.weight.empty()) return;
        if (relative.is_null()) {
            result["status"] = "warming_up"; // The session has no norm yet.
            return;
        }
        const auto x = vectorize(relative);
        const double distance = model.distance(x);
        result["distance"] = distance;
        result["limit"] = limit;
        if (distance > inclusive(limit)) {
            result["status"] = "out_of_range";
            return;
        }
        const double percent = rnd(100 / (1 + std::exp(-slope * model.margin(x))), 1);
        result["status"] = "ready";
        result["percent"] = percent;
        // Withhold the dial if held-out sessions did not separate the answers.
        if (match && separates)
            *match = {{"percent", percent}, {"windows", counts.validated},
                      {"balanced_accuracy", counts.votes.accuracy()}};
    }
};

// Sound and picture carry different cues. Compare like with like.
std::pair<bool,bool> inputs(const Json& x) {
    bool sound = false, picture = false;
    for (const auto& [key, _] : x.items()) {
        const bool heard = key.starts_with("speech_") || key.starts_with("pitch_") || key.starts_with("level_") ||
                           key.starts_with("active_");
        (heard ? sound : picture) = true;
    }
    return {sound, picture};
}
} // namespace

struct ReferenceSnapshot::Impl {
    size_t total;
    std::map<string,size_t> sessions;
    std::map<Schema, Profile> profiles;
    std::map<std::pair<bool,bool>, Scripted> scriptedModels;
    std::array<bool, names.size()> known{};
    // Examples from an earlier version, or from the start of a session, have
    // no session norm. The mean of the examples saved in the same session has
    // to do. Loudness is now measured within speech only, so leave it out.
    static Json centered(const Json& rows, const Json& row) {
        if (row.contains("relative")) return row["relative"];
        Json result = Json::object();
        for (const auto& [key, value] : row.at("features").items()) {
            if (key.starts_with("level_") || key.starts_with("active_")) continue;
            double sum = 0;
            int n = 0;
            for (const auto& other : rows)
                if (other["session"] == row["session"] && other["features"].contains(key)) {
                    sum += other["features"][key].get<double>();
                    ++n;
                }
            if (n > 1) result[key] = value.get<double>() - sum / n;
        }
        return result;
    }
    explicit Impl(const Json& rows) : total(rows.size()) {
        for (const auto& row : rows) {
            auto [keys, x] = measurements(row.at("features"));
            const auto key = row.at("session").get<string>();
            const auto session = sessions.try_emplace(key, sessions.size()).first->second;
            Observation point{session, std::move(x), {}};
            const auto& tags = row.at("labels");
            for (size_t i = 0; i < names.size(); ++i) {
                if (tags.contains(names[i])) {
                    point.labels[i] = tags[names[i]].get<bool>();
                    known[i] = true;
                }
            }
            if (const auto answer = tags.find(scripted); answer != tags.end())
                scriptedModels[inputs(row["features"])].add(session, centered(rows, row), answer->get<bool>());
            profiles[std::move(keys)].rows.push_back(std::move(point));
        }
        for (auto& [_, model] : scriptedModels) model.fit();
        for (auto& [keys, profile] : profiles) {
            profile.floors = resolution(keys);
            profile.fit();
        }
    }

    Json status(const Schema* only = nullptr) const {
        Json metrics;
        for (size_t i = 0; i < names.size(); ++i) {
            if (names[i] == scripted) continue;
            Counts best;
            for (const auto& [keys, profile] : profiles) {
                if (only && *only != keys) continue;
                const auto& c = profile.counts[i];
                if (c.rank() > best.rank()) best = c;
            }
            metrics[names[i]] = best.status();
        }
        const Scripted* best = nullptr;
        for (const auto& [_, model] : scriptedModels)
            if (!best || std::pair(model.available(), model.counts.rank()) > std::pair(best->available(), best->counts.rank()))
                best = &model;
        metrics[scripted] = (best ? best->counts : Counts{}).status();
        metrics[scripted]["match_available"] = best && best->available();
        return {{"total",total}, {"sessions",sessions.size()}, {"metrics",std::move(metrics)}};
    }
};

ReferenceSnapshot::ReferenceSnapshot(const Json& rows) : impl_(std::make_shared<Impl>(rows)) {}

Json ReferenceSnapshot::estimate(const Json& features, Json* scriptedMatch, const Json& relative) const {
    if (scriptedMatch) *scriptedMatch = nullptr;
    // The scripted comparison tolerates short gaps in the face track. The
    // other labels wait for a complete window.
    const bool steady = !features.is_null();
    const auto [keys, x] = steady ? measurements(features) : std::pair<Schema, Values>();
    const auto it = impl_->profiles.find(keys);
    const Profile* p = !steady || it == impl_->profiles.end() ? nullptr : &it->second;
    Json entries;
    for (size_t i = 0; i < names.size(); ++i) {
        const Counts c = p ? p->counts[i] : Counts{};
        const bool absent = !c.yes && !c.no && impl_->known[i];
        const char* reason = steady || names[i] == scripted ? "incompatible" : "waiting";
        entries[names[i]] = {{"status",absent ? reason : "insufficient"},
                             {"percent",nullptr}, {"yes",0}, {"k",0}, {"distance",nullptr},
                             {"limit",nullptr}, {"balanced_accuracy",c.votes.accuracy()}, {"validated",c.validated}};
    }
    {
        auto& entry = entries[scripted];
        const auto model = impl_->scriptedModels.find(inputs(steady ? features : relative));
        if (model != impl_->scriptedModels.end()) {
            entry["status"] = "insufficient";
            model->second.estimate(relative, entry, scriptedMatch);
        }
    }
    if (!p) return entries;
    for (const auto& model : p->models) {
        const auto near = nearest(p->rows, model.train, model.w, x);
        for (auto label : model.labels) {
            auto& result = entries[names[label]];
            result["distance"] = near.radius;
            result["limit"] = model.limit;
            if (near.radius > inclusive(model.limit)) {
                result["status"] = "out_of_range";
                continue;
            }
            const size_t yes = near.yes(p->rows, label);
            result["status"] = "ready";
            result["yes"] = yes;
            result["k"] = near.indices.size();
            result["percent"] = 100. * yes / near.indices.size();
        }
    }
    return entries;
}

ReferenceStore::ReferenceStore(const fs::path& filename) : file_(filename) {
    if (!fs::exists(file_)) return;
    const auto content = read(file_);
    try {
        const auto doc = Json::parse(content);
        if (doc.at("version") != 1 || !doc.at("rows").is_array()) throw std::invalid_argument("Bad version");
        for (const auto& row : doc.at("rows")) {
            auto session = row.at("session").get<string>();
            if (session.size() != 64 || session.find_first_not_of("0123456789abcdefABCDEF") != string::npos)
                throw std::invalid_argument("Bad session digest");
            for (char& c : session) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            measurements(row.at("features"));
            validate_labels(row.at("labels"));
            rows_.push_back({{"session",session}, {"features",row.at("features")}, {"labels",row.at("labels")}});
            if (row.contains("relative")) {
                validate_change(row["relative"]);
                rows_.back()["relative"] = row["relative"];
            }
        }
    } catch (const std::exception&) {
        throw std::invalid_argument("Invalid reference file. Move it aside before starting a new profile.");
    }
}

std::shared_ptr<ReferenceStore> ReferenceStore::open(const fs::path& filename, fs::path* damaged) {
    try {
        return std::make_shared<ReferenceStore>(filename);
    } catch (const std::invalid_argument&) {
        // Keep the examples. They may be repairable or belong to a newer version.
        auto aside = filename;
        aside.replace_filename(filename.stem().u8string() + u8"-damaged-" +
                               fs::path(uuid().substr(0, 8)).u8string() + filename.extension().u8string());
        fs::rename(filename, aside);
        if (damaged) *damaged = aside;
        return std::make_shared<ReferenceStore>(filename);
    }
}

const std::shared_ptr<ReferenceSnapshot>& ReferenceStore::current_locked() {
    if (!current_) current_.reset(new ReferenceSnapshot(rows_));
    return current_;
}

Json ReferenceStore::status() {
    std::lock_guard lock(mutex_);
    return current_locked()->impl_->status();
}

std::shared_ptr<ReferenceSnapshot> ReferenceStore::snapshot(const string& uid) {
    const auto exclude = uid.empty() ? string() : session_key(uid);
    Json selected = Json::array();
    {
        std::lock_guard lock(mutex_);
        if (exclude.empty() || !current_locked()->impl_->sessions.contains(exclude))
            return current_locked();
        for (const auto& row : rows_) if (row["session"] != exclude) selected.push_back(row);
    }
    return std::shared_ptr<ReferenceSnapshot>(new ReferenceSnapshot(selected));
}

Json ReferenceStore::add(const Json& features, const Json& labels, const string& uid, const Json& relative) {
    const auto keys = measurements(features).first;
    if (!relative.is_null()) validate_change(relative);
    validate_labels(labels);
    const auto session = session_key(uid);
    std::lock_guard lock(mutex_);
    auto rows = rows_;
    auto old = std::find_if(rows.begin(), rows.end(), [&](const Json& row) {
        return row["session"] == session && row["features"] == features;
    });
    if (old != rows.end()) (*old)["labels"].update(labels);
    else {
        rows.push_back({{"session",session}, {"features",features}, {"labels",labels}});
        if (!relative.is_null()) rows.back()["relative"] = relative;
    }
    // Prepare the replacement before committing. Errors leave both the profile
    // and every in-progress comparison unchanged.
    std::shared_ptr<ReferenceSnapshot> next(new ReferenceSnapshot(rows));
    auto result = next->impl_->status(&keys);
    write_private(file_, dump({{"version",1}, {"rows",rows}}));
    rows_.swap(rows);
    current_.swap(next);
    return result;
}

Json ReferenceStore::clear() {
    std::lock_guard lock(mutex_);
    if (fs::is_directory(file_)) throw runtime_error("Expected a reference file.");
    fs::remove(file_);
    rows_.clear();
    current_.reset();
    return current_locked()->impl_->status();
}
} // namespace sl
