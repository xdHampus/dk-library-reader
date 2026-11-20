// The raw API -> normalized shapes layer (src/normalize.cpp).
#include "../src/normalize.h"
#include "support.h"

using namespace biblo::detail;

TEST_CASE("parseTime: offsets, fractions, dates") {
    CHECK(parseTime("2026-11-18T10:00:00Z") == 1794996000);
    CHECK(parseTime("2026-11-18T10:00:00.123Z") == 1794996000);
    CHECK(parseTime("2026-11-18T12:00:00+02:00") == 1794996000);
    CHECK(parseTime("2026-11-18T12:00:00.5+0200") == 1794996000);
    CHECK(parseTime("2026-11-18T12:00:00+02") == 1794996000);
    CHECK(parseTime("2026-11-18T05:30:00-04:30") == 1794996000);
    CHECK(parseTime("2026-11-18T10:00:00") == 1794996000);  // no zone: UTC
    CHECK(parseTime("2026-11-18") == 1794960000);
    CHECK(parseTime("") == 0);
    CHECK(parseTime("soon") == 0);
    CHECK(isoTime(1794996000) == "2026-11-18T10:00:00Z");
    CHECK(parseTime(isoTime(1794996000)) == 1794996000);
}

TEST_CASE("cleanName and formatOf") {
    CHECK(cleanName("Anne Sofie Hammer (f. 1972-02-05)") == "Anne Sofie Hammer");
    CHECK(cleanName("George Orwell") == "George Orwell");
    CHECK(cleanName("Prince (musician") == "Prince (musician");
    CHECK(cleanName("") == "");
    CHECK(formatOf({{"category", "EBOOKS"}}) == "ebook");
    CHECK(formatOf({{"category", "AUDIO_BOOKS_ONLINE"}}) == "audiobook");
    CHECK(formatOf({{"category", "AUDIO_BOOKS"}}) == "audiobook");
    CHECK(formatOf({{"category", "PODCASTS"}}) == "podcast");
    CHECK(formatOf({{"category", "BOOKS"}}) == "other");
    CHECK(formatOf(json()) == "other");
    CHECK(formatOf(json::array()) == "other");
}

TEST_CASE("safe accessors") {
    json j{{"s", "x"}, {"n", 3}, {"f", 2.5}, {"ns", "42"}, {"b", true}, {"o", {{"k", 1}}}, {"a", {1}}, {"z", nullptr}};
    CHECK(str(j, "s") == "x");
    CHECK(str(j, "n") == "");
    CHECK(str(json::array(), "s") == "");
    CHECK(num(j, "n", 0) == 3);
    CHECK(num(j, "f", 0) == 2);
    CHECK(num(j, "ns", 0) == 42);
    CHECK(num(j, "s", 7) == 7);
    CHECK(num(j, "missing", 7) == 7);
    CHECK(real(j, "f", 0) == 2.5);
    CHECK(real(j, "ns", 0) == 42.0);
    CHECK(flag(j, "b"));
    CHECK_FALSE(flag(j, "s"));
    CHECK(flagOr(j, "z", true));
    CHECK(obj(j, "o").size() == 1);
    CHECK(obj(j, "a").empty());
    CHECK(arr(j, "a").size() == 1);
    CHECK(arr(j, "o").empty());
    CHECK(field(j, "z").is_null());
    CHECK(field(json("x"), "s").is_null());
}

TEST_CASE("workLight and works tolerate junk") {
    json w{{"id", "w1"},
           {"title", "T"},
           {"creators", {"A (f. 1900)", 5, "B"}},
           {"materialTypes", {{{"category", "AUDIO_BOOKS"}}, {{"category", "EBOOKS"}}}},
           {"workYear", "1999"},
           {"hasRecordWithBlueTitle", true},
           {"series", {{{"title", "S"}, {"numberInSeries", "2"}}}}};
    json out = workLight(w);
    CHECK(out["creators"] == json({"A", "B"}));
    CHECK(out["creator"] == "A, B");
    CHECK(out["formats"] == json({"ebook", "audiobook"}));  // ebook first
    CHECK(out["format"] == "ebook");
    CHECK(out["year"] == "1999");
    CHECK(out["blue"] == true);
    CHECK(out["series"] == json({{"title", "S"}, {"number", "2"}}));
    json list = works(json::array({w, 7, "x", nullptr}));
    CHECK(list.size() == 4);
    CHECK(list[1]["id"] == "");
    CHECK(list[1]["format"] == "other");
    CHECK(works(json::object()).empty());
}

TEST_CASE("workFull: records, ebook choice, availability") {
    json w{{"id", "w1"},
           {"title", "T"},
           {"abstract", "About"},
           {"details", {{"year", "2001"}, {"languages", {"dansk", "engelsk"}},
                        {"shelfmark", {{"number", "83"}, {"name", "Hansen"}}}}},
           {"variations",
            {{{"recordId", "r-audio"}, {"materialType", {{"category", "AUDIO_BOOKS"}}}, {"coverUrl", "c1"},
              {"contributors", {{{"name", "Reader (f. 1970)"}, {"roles", {"indlæser"}}}, "junk"}}},
             {{"recordId", "r-ebook"}, {"materialType", {{"category", "EBOOKS"}}}, {"isbn", "978"},
              {"blueTitle", true}, {"numberOfPages", 120}, {"publisher", {"P1", "P2"}}}}},
           {"related", {{{"type", "AUTHOR"}, {"title", "A"}, {"url", "/v1/x"}}, {{"type", "NARRATOR"}}}}};
    json status = {{{"source", "digital"}, {"materialType", {{"category", "EBOOKS"}}}, {"available", true}},
                   {{"source", "physical"}, {"materialType", {{"category", "BOOKS"}}}, {"available", true}}};
    json out = workFull(w, status);
    CHECK(out["description"] == "About");
    CHECK(out["year"] == "2001");
    CHECK(out["language"] == "dansk, engelsk");
    CHECK(out["shelfmark"] == "83 Hansen");
    CHECK(out["materialId"] == "r-ebook");  // the e-book, though listed second
    CHECK(out["isbn"] == "978");
    CHECK(out["blue"] == true);
    CHECK(out["cover"] == "c1");
    CHECK(out["records"].size() == 2);
    CHECK(out["records"][0]["contributors"] == json({"Reader (indlæser)", ""}));
    CHECK(out["records"][1]["pages"] == 120);
    CHECK(out["records"][1]["publisher"] == "P1, P2");
    CHECK(out["related"].size() == 1);  // narrators dropped
    REQUIRE(out["availability"].size() == 1);  // physical dropped
    CHECK(out["availability"][0]["available"] == true);
    // Nothing at all.
    json empty = workFull(json::object(), json());
    CHECK(empty["records"].empty());
    CHECK_FALSE(empty.contains("materialId"));
}

TEST_CASE("loan and reservation states") {
    json l{{"id", "L1"}, {"loanDate", "2026-11-01T00:00:00Z"}, {"dueDate", "2026-12-01T00:00:00Z"},
           {"isRenewable", true},
           {"record", {{"recordId", "r"}, {"workId", "w"}, {"title", "T"}, {"author", "A (f. 1)"},
                       {"materialType", {{"category", "EBOOKS"}}}}}};
    json out = loan(l);
    CHECK(out["loanId"] == "L1");
    CHECK(out["creator"] == "A");
    CHECK(out["format"] == "ebook");
    CHECK(out["renewable"] == true);
    CHECK(out["dueDate"] == parseTime("2026-12-01T00:00:00Z"));
    CHECK(loan(json("junk"))["loanId"] == "");

    json waiting{{"id", "R1"}, {"state", "RESERVED"}, {"details", {{"workId", "w"}}},
                 {"digital", {{"loanDate", "2026-12-24T00:00:00Z"}}}, {"physical", {{"numberInQueue", 3}}}};
    json r = reservation(waiting);
    CHECK(r["status"] == "waiting");
    CHECK(r["queuePosition"] == 3);
    CHECK(r["expectedDate"] == parseTime("2026-12-24T00:00:00Z"));
    CHECK_FALSE(r.contains("claimId"));

    json ready{{"id", "R2"}, {"state", "READY_FOR_PICKUP"},
               {"claim", {{"id", "C1"}, {"availableUntil", "2026-11-21T00:00:00Z"}}},
               {"physical", {{"numberInQueue", "first"}}}};
    r = reservation(ready);
    CHECK(r["status"] == "ready");
    CHECK(r["claimId"] == "C1");
    CHECK(r["readyUntil"] == parseTime("2026-11-21T00:00:00Z"));
    CHECK_FALSE(r.contains("queuePosition"));  // not a number

    CHECK(agency({{"id", "1"}, {"name", "N"}, {"address", {{"city", "Odense"}}}})["city"] == "Odense");
    CHECK_FALSE(agency({{"id", "1"}, {"address", "x"}}).contains("city"));
}

TEST_CASE("workFull: an eReolen Global e-book is online only") {
    // As "The apothecary diaries. Volume 15" comes from the API (trimmed).
    json w = json::parse(R"({"workId": "w", "titles": {"full": ["Volume 15"]},
        "variations": [{"recordId": "150061-ebog:ODN0012025980", "materialType": {"category": "EBOOKS"},
            "source": ["eReolen Global"],
            "webAccess": {"hasAccess": true, "externalAccess": {"origin": "link.overdrive.com",
                "url": "http://link.overdrive.com/?websiteID=100515&titleID=12025980"}}}]})");
    json web = json::parse(R"([{"materialType": {"category": "EBOOKS"}, "available": true,
        "reservable": false, "source": "web"}])");
    json out = workFull(w, web);
    REQUIRE(out.contains("online"));
    CHECK(out["online"]["url"] == "http://link.overdrive.com/?websiteID=100515&titleID=12025980");
    CHECK(out["online"]["source"] == "eReolen Global");
    CHECK(out["records"][0]["source"] == "eReolen Global");
    CHECK(out["availability"][0]["online"] == true);

    // Biblo's own e-book ("digital"), even with a web link on the record: not online only.
    json digital = json::parse(R"([{"materialType": {"category": "EBOOKS"}, "available": true,
        "reservable": true, "source": "digital"}])");
    CHECK_FALSE(workFull(w, digital).contains("online"));
    // Web only, but no link to send the patron to: nothing to offer.
    json noLink = w;
    noLink["variations"][0].erase("webAccess");
    CHECK_FALSE(workFull(noLink, web).contains("online"));
}
