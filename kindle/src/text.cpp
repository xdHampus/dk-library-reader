#include "text.h"

#include <glib.h>

#include <cctype>
#include <cstdio>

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

std::string sampleBase(const Book& b) {
    std::string n = "Sample - " + b.title;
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
