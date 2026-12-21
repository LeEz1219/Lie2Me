#include "reference.hpp"
#include "util.hpp"
#include <limits>

using namespace sl;
namespace {
void require(bool ok, const char* message) {
    if (!ok) throw runtime_error(message);
}

template<class F> void expect_error(F fn) {
    try { fn(); }
    catch (const std::exception&) { return; }
    throw runtime_error("Expected an exception");
}

struct Scratch {
    fs::path dir = fs::temp_directory_path() / ("sl-practice-" + uuid());
    fs::path file = dir / "private" / "examples.json";
    ~Scratch() { std::error_code ec; fs::remove_all(dir, ec); }
};

const Json query = {{"b",.9}, {"a",.9}};
const Json remote = {{"a",100}, {"b",-90}};

void collect(ReferenceStore& store, int session) {
    for (int j : {0,1}) {
        for (bool positive : {false,true}) {
            const double shift = session*.01 + j*.005;
            const double value = positive ? .9 : .1;
            store.add({{"a",value+shift}, {"b",value-shift}},
                      {{"happy",positive}, {"scripted_false",!positive}},
                      "test-session-" + std::to_string(session));
        }
    }
}

void test_profile() {
    Scratch tmp;
    ReferenceStore store(tmp.file);
    auto empty = store.snapshot()->estimate(query);
    require(empty.size() == 12 && !fs::exists(tmp.file), "Empty profile");
    for (const auto& entry : empty)
        require(entry["status"] == "insufficient" && entry["percent"].is_null(), "Empty result");

    for (int s = 0; s < 3; ++s) collect(store,s);
    require(store.snapshot("another")->estimate(query)["happy"]["status"] == "ready", "Ready profile");
    auto excluded = store.snapshot("test-session-2");
    require(excluded->estimate(query)["happy"]["status"] == "insufficient", "Capture leakage");
    collect(store,3);
    auto old = store.snapshot();
    Json rank;
    auto result = old->estimate(query, &rank);
    require(rank["windows"] == 16 && rank["percentile"] == 25., "Scripted vote midrank");
    require(!result.at("scripted_false").contains("percentile"), "Rank escaped the live meter");
    old->estimate({{"a",.1},{"b",.1}}, &rank);
    require(rank["percentile"] == 75., "High similarity ranked below low similarity");
    require(rank["k"] >= 5 && rank["yes"] == rank["k"], "Missing scripted match context");
    old->estimate(remote, &rank);
    require(rank.is_null(), "Out of range produced a scripted rank");
    excluded->estimate(query, &rank);
    require(rank.is_null(), "Scripted rank used the present recording");
    require(result["happy"]["yes"] == 5 && result["happy"]["k"] == 5, "Wrong neighbors");
    require(result["happy"]["percent"] == 100 && result["scripted_false"]["percent"] == 0, "Votes");
    require(result["calm"]["percent"].is_null(), "Omitted label produced a result");
    require(old->estimate({{"a",.9}, {"c",.9}})["happy"]["status"] == "incompatible", "Mixed schema");
    auto outside = old->estimate(remote)["happy"];
    require(outside["status"] == "out_of_range" && outside["percent"].is_null()
            && outside["distance"] > outside["limit"], "Support radius");
    auto status = store.status();
    const Json perfect = {{"tp",8}, {"tn",8}, {"fp",0}, {"fn",0}, {"ties",0}};
    require(status["total"] == 16 && status["sessions"] == 4, "Wrong totals");
    require(status["metrics"]["scripted_false"]["rank_available"] == true, "Practice eligibility missing");
    auto happy = status["metrics"]["happy"];
    require(happy["ready"] == true && happy["balanced_accuracy"] == 1 && happy["baseline"] == .5
            && happy["validated"] == 16 && happy["validation"] == perfect, "Validation");
    require(status["metrics"]["calm"]["validation"].is_null() && status["metrics"]["calm"]["no"] == 0,
            "Missing label counted as negative");

    store.add({{"a",.1}, {"b",.1}}, {{"scripted_false",false}}, "test-session-0");
    const Json changed = {{"tp",7}, {"tn",8}, {"fp",1}, {"fn",0}, {"ties",0}};
    status = store.status();
    const auto script = status["metrics"]["scripted_false"];
    require(status["total"] == 16 && status["metrics"]["happy"]["validation"] == perfect
            && script["validation"] == changed, "Relabel changed other labels");
    require(std::abs(script["balanced_accuracy"].get<double>() - .5*(1. + 8./9)) < 1e-12, "Wrong score");
    store.add(query, {{"calm",true}}, "test-session-0");
    store.add({{"a",.93}, {"b",.99}}, {{"calm",false}}, "test-session-5");
    auto partial = store.snapshot()->estimate(query);
    require(partial["calm"]["status"] == "insufficient" && partial["happy"]["validated"] == 16
            && partial["scripted_false"]["validated"] == 16, "Partial labels not independent");
    auto added = store.add({{"a",1}, {"z",0}}, {{"happy",true}}, "other-schema");
    require(added["metrics"]["happy"]["ready"] == false &&
            store.status()["metrics"]["happy"]["ready"] == true, "Mixed schema totals");
    store.add(remote, {{"scripted_false",true}}, "outlier");
    require(store.status()["metrics"]["scripted_false"]["validated"] == 17, "Validation excluded outlier");
    require(store.snapshot("outlier")->estimate(remote)["scripted_false"]["status"] == "out_of_range",
            "Included current session outlier");
    require(store.clear()["total"] == 0 && !fs::exists(tmp.file), "Delete");
    require(store.clear()["total"] == 0, "Repeated delete");
    require(old->estimate(query) == result && excluded->estimate(query)["happy"]["status"] == "insufficient",
            "A profile edit changed a running session");
}

void test_ties() {
    Scratch tmp;
    ReferenceStore store(tmp.file);
    for (int i = 0; i < 4; ++i)
        for (int x : {0,1,100,101})
            store.add({{"x",x}, {"y",0}}, {{"scripted_false",x%2==0}}, std::to_string(i));
    auto stats = store.status()["metrics"]["scripted_false"];
    Json votes = {{"tp",0}, {"tn",8}, {"fp",0}, {"fn",8}, {"ties",16}};
    require(stats["rank_available"] == false, "Practice eligibility differs from the live rank");
    require(stats["balanced_accuracy"] == .5 && stats["validation"] == votes, "Tied validation");
    Json rank=42;
    store.snapshot()->estimate({{"x",0},{"y",0}}, &rank);
    require(rank.is_null(), "A chance-only classification still ranked a scripted match");
    store.clear();
    for (int i = 0; i < 12; ++i)
        store.add(query, {{"calm",i%2==0}}, std::to_string(i));
    const auto match = store.snapshot()->estimate(query)["calm"];
    require(match["percent"] == 50 && match["k"] == 12 && match["yes"] == 6, "Tied comparison");
    require(store.status()["metrics"]["calm"]["balanced_accuracy"] == 0, "Self comparison");
    require(store.snapshot()->estimate({{"a",.9}, {"b",1.}})["calm"]["percent"].is_null(),
            "A previously constant feature changed");
    store.clear();
    for (int i = 0; i < 12; ++i)
        store.add({{"x",i}, {"y",0}}, {{"focused",i<6}}, std::to_string(i<6 ? 0 : i));
    stats = store.status()["metrics"]["focused"];
    require(stats["ready"] == false && stats["validation"].is_null(), "Class confounded with session");
}

void test_persistence() {
    Scratch tmp;
    const Json labels = {{"calm",true}, {"sad",false}, {"angry",false}, {"surprised",true},
                         {"fearful",false}, {"disgusted",false}, {"neutral",false}, {"stressed",true}};
    ReferenceStore store(tmp.file);
    expect_error([&] { store.add({},labels,"id"); });
    expect_error([&] { store.add({{"a",true}, {"b",2}},labels,"id"); });
    expect_error([&] { store.add({{"a",std::numeric_limits<double>::quiet_NaN()}, {"b",2}},labels,"id"); });
    expect_error([&] { store.add(query,{},"id"); });
    expect_error([&] { store.add(query,{{"happy","false"}},"id"); });
    expect_error([&] { store.add(query,{{"other",true}},"id"); });
    expect_error([&] { store.add(query,labels," "); });
    require(!fs::exists(tmp.file), "Invalid label wrote file");
    store.add(query,labels,"private-session-name");
#ifndef _WIN32
    const auto permissions = fs::status(tmp.file).permissions() & fs::perms::all;
    require(permissions == (fs::perms::owner_read | fs::perms::owner_write), "Profile permissions");
#endif
    require(read(tmp.file).find("private-session-name") == string::npos, "Plain session ID");
    require(ReferenceStore(tmp.file).status() == store.status(), "Load profile");
    const auto saved = store.status()["metrics"];
    require(saved["stressed"]["yes"] == 1 && saved["surprised"]["yes"] == 1 &&
            saved["sad"]["no"] == 1 && saved["happy"]["no"] == 0, "Independent practice labels");
    const auto backup = tmp.dir / "backup";
    fs::rename(tmp.file,backup);
    fs::create_directory(tmp.file);
    expect_error([&] { store.add(remote,labels,"id"); });
    require(store.status()["total"] == 1 && ReferenceStore(backup).status() == store.status(),
            "Failed write changed profile");
    fs::remove(tmp.file);
    write_private(tmp.file,R"({"version":42})");
    expect_error([&] { ReferenceStore invalid(tmp.file); });
    write_private(tmp.file,R"({"version":1,"rows":[{"session":"bad","features":{},"labels":{}}]})");
    expect_error([&] { ReferenceStore invalid(tmp.file); });
}

void test_damaged() {
    Scratch tmp;
    ReferenceStore(tmp.file).add(query,{{"calm",true}},"id");
    fs::path aside;
    require(ReferenceStore::open(tmp.file,&aside)->status()["total"] == 1 && aside.empty(), "Healthy profile moved");
    const auto broken = read(tmp.file).substr(0,30);
    write_private(tmp.file,broken);
    auto store = ReferenceStore::open(tmp.file,&aside);
    require(store->status()["total"] == 0 && !fs::exists(tmp.file), "Damaged profile kept in place");
    require(aside.parent_path() == tmp.file.parent_path() && read(aside) == broken, "Damaged profile lost");
    store->add(query,{{"calm",true}},"id");
    require(ReferenceStore::open(tmp.file,&aside)->status()["total"] == 1 && read(aside) == broken, "New profile");
}

void test_brief_pause() {
    // Every example was unbroken speech, so "active" never varied.
    auto window = [](double level, double pauses) {
        const double active = 1 - pauses/80;
        return Json{{"active_mean",active}, {"active_sd",std::sqrt(active*(1-active))},
                    {"level_mean",level}, {"level_sd",.1}};
    };
    Scratch tmp;
    ReferenceStore store(tmp.file);
    for (int i = 0; i < 24; ++i)
        store.add(window((i%2 ? .7 : .3)+.01*(i%5),0), {{"calm",i%2==0}}, std::to_string(i%4));
    const auto profile = store.snapshot();
    require(profile->estimate(window(.31,0))["calm"]["status"] == "ready", "Familiar window");
    const auto pause = profile->estimate(window(.31,1))["calm"];
    require(pause["distance"] < 1, "One 100 ms pause dominated the distance");
    require(profile->estimate(window(.31,40))["calm"]["status"] == "out_of_range", "Half silence accepted");
}
} // namespace

int main() {
    try {
        test_profile();
        test_ties();
        test_persistence();
        test_damaged();
        test_brief_pause();
        std::cout << "Reference tests passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
