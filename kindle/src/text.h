// Small text helpers with no GTK drawing in them, shared by the screens and
// the unit tests.
#pragma once
#include <string>
#include <vector>

struct Book;
struct Library;

// 30 -> "30 kr", 12.5 -> "12,50 kr" (Danish decimal comma in both languages).
std::string kroner(double amount);

// "george orwell" -> "George Orwell", UTF-8 aware; also after a hyphen.
std::string titleCase(const std::string& in);

// "Anne Jensen" -> "Anne".
std::string firstName(const std::string& name);

// The file name (without extension) a title's sample is saved under:
// "Sample - <title>", unsafe characters replaced, at most 120 bytes.
std::string sampleBase(const Book& b);
std::string sampleBase(const std::string& title);

// "E-book", "Audiobook", "Podcast", else "Other"; translated.
std::string formatName(const std::string& format);

// Libraries whose name or town contains every word of `query`, ignoring case
// and accents, with æ/ø/å matching ae/oe/aa as well as a/o ("ode" finds
// Odense, "aarhus" and "århus" both find Aarhus). Names that start a word
// with the query come first; otherwise the order is kept. All for "".
std::vector<Library> filterLibraries(const std::vector<Library>& all, const std::string& query);
