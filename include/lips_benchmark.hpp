#pragma once
#include "util.hpp"
#ifdef LIE2ME_QT
#include <QByteArrayView>
#include <QString>
#else
#include <glib.h>
#endif
#include <numeric>
#include <utility>

namespace sl::bench {

using Words = vector<string>;

inline Words words(const string &text) {
#ifdef LIE2ME_QT
    if (!QByteArrayView(text).isValidUtf8() || text.find('\0') != string::npos)
        throw runtime_error("Expected a UTF-8 transcript.");
    auto folded = QString::fromStdString(text).normalized(QString::NormalizationForm_KC).toCaseFolded();
    Words result;
    QString word;
    for (char32_t ch : folded.toStdU32String()) {
        if (ch == 39 || ch == 0x2019 || ch == 0x2018)
            continue;
        if (QChar::isLetterOrNumber(ch))
            word.append(QChar::fromUcs4(ch));
        else if (!word.isEmpty()) {
            result.push_back(word.toStdString());
            word.clear();
        }
    }
    if (!word.isEmpty())
        result.push_back(word.toStdString());
#else
    if (!g_utf8_validate(text.data(), text.size(), nullptr))
        throw runtime_error("Expected a UTF-8 transcript.");
    using Utf8 = std::unique_ptr<gchar, decltype(&g_free)>;
    const Utf8 normalized(g_utf8_normalize(text.data(), text.size(), G_NORMALIZE_NFKC), g_free);
    const Utf8 folded(g_utf8_casefold(normalized.get(), -1), g_free);
    Words result;
    string word;
    for (const char *p = folded.get(); *p; p = g_utf8_next_char(p)) {
        const auto ch = g_utf8_get_char(p);
        if (ch == 39 || ch == 0x2019 || ch == 0x2018)
            continue;
        if (g_unichar_isalnum(ch))
            word.append(p, g_utf8_next_char(p) - p);
        else if (!word.empty())
            result.push_back(std::exchange(word, {}));
    }
    if (!word.empty())
        result.push_back(word);
#endif
    return result;
}

inline size_t distance(const Words &a, const Words &b) {
    if (a.size() < b.size())
        return distance(b, a);
    vector<size_t> row(b.size() + 1);
    std::iota(row.begin(), row.end(), 0);
    for (size_t i = 1; i <= a.size(); ++i) {
        auto diagonal = row[0];
        row[0] = i;
        for (size_t j = 1; j <= b.size(); ++j) {
            const size_t updated = std::min({row[j] + 1, row[j - 1] + 1, diagonal + (a[i - 1] != b[j - 1])});
            diagonal = std::exchange(row[j], updated);
        }
    }
    return row.back();
}

inline string argument(int &i, int argc, char **argv) {
    if (++i == argc)
        throw runtime_error("Missing option value.");
    return argv[i];
}

} // namespace sl::bench
