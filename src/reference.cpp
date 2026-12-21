#include "reference.hpp"
#include "util.hpp"

#include <array>
#include <cctype>
#include <tuple>

namespace sl {
namespace {
constexpr std::array names{"happy", "stressed", "calm", "tired", "focused", "scripted_false",
                           "sad", "angry", "surprised", "fearful", "disgusted", "neutral"};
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
    bool permitsRank() const {
        return tp + fn >= 6 && tn + fp >= 6 && tp > fn && tn > fp;
    }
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
    Values scriptedVotes;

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
                    if (std::string_view(names[label]) == "scripted_false")
                        scriptedVotes.push_back(.5 * twice / near.indices.size());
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
            Indices selected;
            for (size_t i = 0; i < rows.size(); ++i)
                if (rows[i].labels[label].has_value()) selected.push_back(i);
            groups[std::move(selected)].push_back(label);
        }
        for (const auto& [indices, labels] : groups) fit_group(indices, labels);
        std::sort(scriptedVotes.begin(), scriptedVotes.end());
    }
};
} // namespace

struct ReferenceSnapshot::Impl {
    size_t total;
    std::map<string,size_t> sessions;
    std::map<Schema, Profile> profiles;
    std::array<bool, names.size()> known{};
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
            profiles[std::move(keys)].rows.push_back(std::move(point));
        }
        for (auto& [keys, profile] : profiles) {
            profile.floors = resolution(keys);
            profile.fit();
        }
    }

    Json status(const Schema* only = nullptr) const {
        Json metrics;
        for (size_t i = 0; i < names.size(); ++i) {
            Counts best;
            for (const auto& [keys, profile] : profiles) {
                if (only && *only != keys) continue;
                const auto& c = profile.counts[i];
                if (c.rank() > best.rank()) best = c;
            }
            metrics[names[i]] = best.status();
            if (std::string_view(names[i]) == "scripted_false")
                metrics[names[i]]["rank_available"] = best.votes.permitsRank();
        }
        return {{"total",total}, {"sessions",sessions.size()}, {"metrics",std::move(metrics)}};
    }
};

ReferenceSnapshot::ReferenceSnapshot(const Json& rows) : impl_(std::make_shared<Impl>(rows)) {}

Json ReferenceSnapshot::estimate(const Json& features, Json* scriptedRank) const {
    if (scriptedRank) *scriptedRank = nullptr;
    const auto [keys, x] = measurements(features);
    const auto it = impl_->profiles.find(keys);
    const Profile* p = it == impl_->profiles.end() ? nullptr : &it->second;
    Json entries;
    for (size_t i = 0; i < names.size(); ++i) {
        const Counts c = p ? p->counts[i] : Counts{};
        const bool incompatible = !c.yes && !c.no && impl_->known[i];
        entries[names[i]] = {{"status",incompatible ? "incompatible" : "insufficient"},
                             {"percent",nullptr}, {"yes",0}, {"k",0}, {"distance",nullptr},
                             {"limit",nullptr}, {"balanced_accuracy",c.votes.accuracy()}, {"validated",c.validated}};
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
            const double fraction = double(yes) / near.indices.size();
            result["percent"] = 100. * fraction;
            if (scriptedRank && std::string_view(names[label]) == "scripted_false") {
                const auto& v = p->counts[label].votes;
                // Rank the current vote against out-of-session practice votes.
                // Withhold even this descriptive rank if the exercise failed
                // to separate both kinds of statement in held-out sessions.
                if (!v.permitsRank())
                    continue;
                const auto& votes = p->scriptedVotes;
                const auto [lo, hi] = std::equal_range(votes.begin(), votes.end(), fraction);
                const double rank = (lo - votes.begin()) + .5 * (hi - lo);
                *scriptedRank = {{"percentile", rnd(100. * rank / p->scriptedVotes.size(), 1)},
                                 {"windows", p->scriptedVotes.size()}, {"yes", yes},
                                 {"k", near.indices.size()}, {"balanced_accuracy", v.accuracy()}};
            }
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

Json ReferenceStore::add(const Json& features, const Json& labels, const string& uid) {
    const auto keys = measurements(features).first;
    validate_labels(labels);
    const auto session = session_key(uid);
    std::lock_guard lock(mutex_);
    auto rows = rows_;
    auto old = std::find_if(rows.begin(), rows.end(), [&](const Json& row) {
        return row["session"] == session && row["features"] == features;
    });
    if (old != rows.end()) (*old)["labels"].update(labels);
    else rows.push_back({{"session",session}, {"features",features}, {"labels",labels}});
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
