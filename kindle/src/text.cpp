#include "text.h"

#include <glib.h>

#include <cctype>
#include <algorithm>
#include <cstdio>
#include <sstream>

#include "core.h"
#include "i18n.h"

std::string kroner(double amount) {
    char buf[32];
    if (amount == (long)amount) snprintf(buf, sizeof buf, "%ld kr", (long)amount);
    else snprintf(buf, sizeof buf, "%.2f kr", amount);
    std::string s = buf;
    auto dot = s.find('.');
    if (dot != std::string::npos) s[dot] = ',';
    return s;
}

std::string titleCase(const std::string& in) {
    std::string out;
    bool start = true;
    for (const char* p = in.c_str(); *p; p = g_utf8_next_char(p)) {
        gunichar c = g_utf8_get_char(p);
        if (start) c = g_unichar_totitle(c);
        char buf[8];
        out.append(buf, g_unichar_to_utf8(c, buf));
        start = g_unichar_isspace(c) || c == '-';
    }
    return out;
}

std::string firstName(const std::string& name) {
    auto sp = name.find(' ');
    return sp == std::string::npos ? name : name.substr(0, sp);
}

std::string sampleBase(const Book& b) { return sampleBase(b.title); }

std::string sampleBase(const std::string& title) {
    std::string n = "Sample - " + title;
    // Bytes >= 0x80 are kept so Danish titles stay readable; the cut at 120
    // can split a UTF-8 sequence, which file systems accept.
    for (auto& c : n)
        if (!(isalnum((unsigned char)c) || c == ' ' || c == '-' || (unsigned char)c >= 0x80)) c = '_';
    return n.substr(0, 120);
}

std::string formatName(const std::string& f) {
    if (f == "ebook") return tr("E-book");
    if (f == "audiobook") return tr("Audiobook");
    if (f == "podcast") return tr("Podcast");
    return tr("Other");
}

namespace {

// Lower case without accents, æ ø å spelled out (ae oe aa) or, with
// `loose`, reduced to their letter (ae o a).
std::string fold(const std::string& in, bool loose) {
    gchar* lower = g_utf8_casefold(in.c_str(), -1);
    std::string spelled;
    for (const char* p = lower; *p; p = g_utf8_next_char(p)) {
        gunichar c = g_utf8_get_char(p);
        if (c == 0xE6) spelled += "ae";
        else if (c == 0xF8) spelled += loose ? "o" : "oe";
        else if (c == 0xE5) spelled += loose ? "a" : "aa";
        else { char buf[8]; spelled.append(buf, g_unichar_to_utf8(c, buf)); }
    }
    g_free(lower);
    gchar* nfd = g_utf8_normalize(spelled.c_str(), -1, G_NORMALIZE_NFD);
    std::string out;
    for (const char* p = nfd; p && *p; p = g_utf8_next_char(p)) {
        gunichar c = g_utf8_get_char(p);
        if (g_unichar_type(c) == G_UNICODE_NON_SPACING_MARK) continue;
        char buf[8];
        out.append(buf, g_unichar_to_utf8(c, buf));
    }
    g_free(nfd);
    return out;
}

// Where `word` occurs in `text` under either folding: 0 at the start of a
// word, 1 inside one, 2 not at all.
int place(const std::string& text, const std::string& word) {
    int best = 2;
    for (bool loose : {false, true}) {
        std::string t = fold(text, loose), w = fold(word, loose);
        for (size_t at = t.find(w); at != std::string::npos; at = t.find(w, at + 1)) {
            bool start = at == 0 || !isalnum((unsigned char)t[at - 1]);
            best = std::min(best, start ? 0 : 1);
        }
    }
    return best;
}

}  // namespace

std::vector<Library> filterLibraries(const std::vector<Library>& all, const std::string& query) {
    std::vector<std::string> words;
    std::istringstream in(query);
    for (std::string w; in >> w;) words.push_back(w);
    if (words.empty()) return all;
    // Rank: 0 every word starts a word of the name, 1 of the name or town, 2 anywhere.
    std::vector<std::pair<int, size_t>> hits;
    for (size_t i = 0; i < all.size(); ++i) {
        int rank = 0;
        for (const auto& w : words) {
            int inName = place(all[i].name, w), inCity = place(all[i].city, w);
            if (inName == 2 && inCity == 2) { rank = 3; break; }
            int r = inName == 0 ? 0 : inCity == 0 ? 1 : 2;
            rank = std::max(rank, r);
        }
        if (rank < 3) hits.push_back({rank, i});
    }
    std::stable_sort(hits.begin(), hits.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<Library> out;
    for (const auto& h : hits) out.push_back(all[h.second]);
    return out;
}
