#pragma once
#include "common.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <atomic>
#include <mutex>
#include <deque>
#include <thread>
#include <condition_variable>
#include <optional>
#include <map>
#include <iostream>
namespace sl {
namespace fs = std::filesystem;
using std::deque;
using std::runtime_error;
using std::string;
using std::vector;
inline string pathUtf8(const fs::path &path) {
    const auto bytes = path.u8string();
    return {bytes.begin(), bytes.end()};
}
inline fs::path utf8Path(const string &text) {
    return fs::path(std::u8string(text.begin(), text.end()));
}
inline double now() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
inline double epoch() {
    return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
}
inline double rnd(double v, int d = 4) {
    auto scale = std::pow(10., d);
    return std::round(v * scale) / scale;
}
inline string str(double v, int d = 2) {
    std::ostringstream s;
    s << std::fixed << std::setprecision(d) << v;
    return s.str();
}
inline double quantile(vector<double> a, double p) {
    if (a.empty())
        return 0;
    std::sort(a.begin(), a.end());
    double x = (a.size() - 1) * p;
    return a[size_t(x)] + (a[size_t(std::ceil(x))] - a[size_t(x)]) * (x - std::floor(x));
}
inline Json tail(const Json &rows, size_t count) {
    return Json(rows.end() - std::min(count, rows.size()), rows.end());
}
inline string trim(string s) {
    auto a = s.find_first_not_of(" \r\t\n");
    return a == string::npos ? "" : s.substr(a, s.find_last_not_of(" \r\t\n") - a + 1);
}
inline string getstr(const Json &j, string key) {
    return j.contains(key) && j[key].is_string() ? j[key].get<string>() : "";
}
inline bool has(const Json &a, const string &s) { return std::find(a.begin(), a.end(), s) != a.end(); }
inline string dump(const Json &j, int indent = -1) {
    return j.dump(indent, ' ', false, Json::error_handler_t::replace);
}
inline string read(const fs::path &p) {
    std::ifstream f(p, std::ios::binary);
    if (!f)
        throw runtime_error("Cannot read " + p.string());
    return {std::istreambuf_iterator<char>(f), {}};
}
string hash(const string &data);
string uuid();
void write_private(const fs::path &, const string &);
string run_command(vector<string> args, bool optional = false);
string preview(const Frame &f);
Json inventory(const fs::path &);
Json graphicsInventory();
} // namespace sl
