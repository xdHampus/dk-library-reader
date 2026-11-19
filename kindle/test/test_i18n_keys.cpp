// Every string the app translates must have a Danish entry; entries nothing
// uses are reported. A key is a string literal given to tr(), trf() or N_()
// (N_ marks text translated later through a variable, see i18n.h), with
// adjacent literals joined as the compiler joins them.
#include <doctest/doctest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <string>

#include "i18n.h"

namespace fs = std::filesystem;

namespace {

// Reads one C string literal starting at s[i] == '"'; leaves i after it.
std::string literal(const std::string& s, size_t& i) {
    std::string out;
    for (++i; i < s.size() && s[i] != '"'; ++i) {
        if (s[i] != '\\') { out += s[i]; continue; }
        char c = s[++i];
        out += c == 'n' ? '\n' : c == 't' ? '\t' : c;
    }
    ++i;
    return out;
}

void skipSpaceAndComments(const std::string& s, size_t& i) {
    for (;;) {
        while (i < s.size() && isspace((unsigned char)s[i])) ++i;
        if (s.compare(i, 2, "//") == 0) { i = s.find('\n', i); if (i == std::string::npos) i = s.size(); continue; }
        if (s.compare(i, 2, "/*") == 0) { i = s.find("*/", i); i = i == std::string::npos ? s.size() : i + 2; continue; }
        return;
    }
}

// The keys a source file passes to tr(), trf() and N_().
std::set<std::string> keysIn(const std::string& src) {
    std::set<std::string> out;
    for (size_t i = 0; i < src.size(); ++i) {
        if (src.compare(i, 2, "//") == 0) { i = src.find('\n', i); if (i == std::string::npos) break; continue; }
        if (src[i] == '"') { literal(src, i); --i; continue; }   // skip, so "tr(" inside a string isn't a call
        if (src[i] == '\'') { i += src[i + 1] == '\\' ? 3 : 2; continue; }
        bool boundary = i == 0 || !(isalnum((unsigned char)src[i - 1]) || src[i - 1] == '_' || src[i - 1] == ':');
        size_t len = src.compare(i, 4, "trf(") == 0 ? 4 : src.compare(i, 3, "tr(") == 0 ? 3 : src.compare(i, 3, "N_(") == 0 ? 3 : 0;
        if (!boundary || !len) continue;
        size_t j = i + len;
        skipSpaceAndComments(src, j);
        if (j >= src.size() || src[j] != '"') continue;
        std::string key;
        while (j < src.size() && src[j] == '"') {
            key += literal(src, j);
            skipSpaceAndComments(src, j);
        }
        out.insert(key);
        i = j - 1;
    }
    return out;
}

std::set<std::string> usedKeys() {
    std::set<std::string> keys;
    for (const auto& e : fs::directory_iterator(KINDLE_SRC_DIR)) {
        auto ext = e.path().extension();
        if (ext != ".cpp" && ext != ".h") continue;
        std::ifstream f(e.path());
        std::stringstream ss;
        ss << f.rdbuf();
        for (auto& k : keysIn(ss.str())) keys.insert(k);
    }
    return keys;
}

}  // namespace

TEST_CASE("the key scanner") {
    auto k = keysIn("tr(\"A\"); trf(\"B %1\"\n  \"C\", {x}); x = \"tr(\\\"no\\\")\"; // tr(\"comment\")\n"
                    "N_(\"D\\n\"); str(\"E\"); std::tr(\"F\"); tr(name);");
    CHECK(k == std::set<std::string>{"A", "B %1C", "D\n"});
}

TEST_CASE("every translated string has Danish; unused entries are reported") {
    auto used = usedKeys();
    REQUIRE(used.size() > 100);
    std::set<std::string> table;
    for (auto& k : i18n::tableKeys()) table.insert(k);

    std::vector<std::string> missing, unused;
    for (const auto& k : used) if (!table.count(k)) missing.push_back(k);
    for (const auto& k : table) if (!used.count(k)) unused.push_back(k);
    for (const auto& k : missing) std::cerr << "no Danish for: \"" << k << "\"\n";
    for (const auto& k : unused) std::cerr << "unused translation: \"" << k << "\"\n";
    CHECK(missing.empty());
    // Report only: an unused entry costs nothing at run time.
    MESSAGE(unused.size() << " unused translation(s)");
}
