// Danish and English for the Kindle app.
//
// The English text is the key: tr("Search") is "Søg" in Danish. trf() fills
// %1, %2, ... placeholders after translating. Wording follows Biblo's own
// Danish app where it has a term for the thing (Lån, Reservér, Huskeliste,
// Udgaver, Emnetal, "Sådan fungerer lån", ...).
//
// The language is chosen by, in order: BIBLO_LANG (da|en), the choice saved
// in Settings (<data>/language: auto|da|en), and for "auto" the Kindle's
// locale (LC_ALL / LC_MESSAGES / LANG starting with "da").
#pragma once
#include <cstdint>
#include <initializer_list>
#include <string>
#include <vector>

// Marks English text that is translated later, through a variable, so the
// key check (test/test_i18n_keys.cpp) still sees it.
#define N_(text) text

namespace i18n {

void init(const std::string& dataDir);
bool danish();
std::string choice();                    // "auto", "da" or "en": what Settings shows
void setChoice(const std::string& c);    // saves it; takes effect at once
bool forcedByEnv();                      // BIBLO_LANG is set, so Settings can't change it
std::vector<std::string> tableKeys();    // the English keys with a Danish entry

}  // namespace i18n

std::string tr(const char* en);
std::string trf(const char* en, std::initializer_list<std::string> args);
std::string trf(const char* en, std::initializer_list<long long> args);

// A libbiblo error code as a message in the current language; `fallback` is
// the library's own (English) text, used for English and for unknown codes.
std::string trError(const std::string& code, const std::string& fallback);

// "Anne's" / "Annes".
std::string possessive(const std::string& name);
