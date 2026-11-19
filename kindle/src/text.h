// Small text helpers with no GTK drawing in them, shared by the screens and
// the unit tests.
#pragma once
#include <string>

struct Book;

// 30 -> "30 kr", 12.5 -> "12,50 kr" (Danish decimal comma in both languages).
std::string kroner(double amount);

// "george orwell" -> "George Orwell", UTF-8 aware; also after a hyphen.
std::string titleCase(const std::string& in);

// "Anne Jensen" -> "Anne".
std::string firstName(const std::string& name);

// The file name (without extension) a title's sample is saved under:
// "Sample - <title>", unsafe characters replaced, at most 120 bytes.
std::string sampleBase(const Book& b);

// "E-book", "Audiobook", "Podcast", else "Other"; translated.
std::string formatName(const std::string& format);
