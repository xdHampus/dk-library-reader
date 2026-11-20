-- Unit tests for bibloutil and bibloi18n's dates.

local Stubs = require("stubs")
local T = require("testlib")
local test, eq, ok = T.test, T.eq, T.ok

local Util = require("bibloutil")
local I18n = require("bibloi18n")

local function lang(l) Stubs.settings.biblo_language = l end
local function at(y, m, d, h, min) return os.time{ year = y, month = m, day = d, hour = h, min = min or 0 } end

test("formatKroner", function()
    lang("en")
    eq(Util.formatKroner(30), "30 kr")
    eq(Util.formatKroner(12.5), "12,50 kr")
    eq(Util.formatKroner(nil), "0 kr")
end)

test("daysLeft counts calendar days, not 24-hour spans", function()
    local now = at(2026, 11, 19, 0, 1)
    eq(Util.daysLeft(at(2026, 11, 19, 23, 59), now), 0, "later today")
    eq(Util.daysLeft(at(2026, 11, 20, 23, 59), now), 1, "late tomorrow")
    eq(Util.daysLeft(at(2026, 11, 20, 0, 30), at(2026, 11, 19, 23, 0)), 1, "just after midnight")
    eq(Util.daysLeft(at(2026, 11, 18, 23, 0), now), -1, "yesterday")
    eq(Util.daysLeft(at(2026, 12, 1, 12), now), 12, "next month")
    eq(Util.daysLeft(nil, now), nil)
    eq(Util.daysLeft(0, now), nil)
end)

test("daysLeft across daylight saving time", function()
    -- Copenhagen: 23-hour day on 29 March, 25-hour day on 25 October 2026.
    eq(Util.daysLeft(at(2026, 3, 30, 0, 30), at(2026, 3, 28, 23, 30)), 2, "spring")
    eq(Util.daysLeft(at(2026, 10, 26, 23, 30), at(2026, 10, 25, 0, 30)), 1, "autumn")
end)

test("urgency", function()
    lang("en")
    local now = at(2026, 11, 19, 10)
    eq(Util.urgency(at(2026, 11, 18, 10), now), "Expired")
    eq(Util.urgency(at(2026, 11, 19, 23), now), "Expires today")
    eq(Util.urgency(at(2026, 11, 20, 1), now), "Expires tomorrow")
    eq(Util.urgency(at(2026, 11, 26, 9), now), "Expires in 7 days")
    eq(Util.urgency(at(2026, 12, 7, 9), now), "Expires 7 Dec")
    eq(Util.urgency(nil, now), "")
    lang("da")
    eq(Util.urgency(at(2026, 11, 22, 9), now), "Udløber om 3 dage")
    eq(Util.urgency(at(2026, 12, 7, 9), now), "Udløber 7. dec.")
end)

test("shortDate", function()
    lang("en")
    local now = at(2026, 11, 19, 10)
    eq(Util.shortDate(at(2026, 11, 19, 8), now), "Today")
    eq(Util.shortDate(at(2026, 11, 18, 23), now), "18 Nov")
end)

test("I18n.date", function()
    local t = at(2026, 11, 4, 12)
    lang("en")
    eq(I18n.date(t), "4 Nov")
    eq(I18n.date(t, true), "4 Nov 2026")
    lang("da")
    eq(I18n.date(t), "4. nov.")
    eq(I18n.date(t, true), "4. nov. 2026")
    eq(Util.formatDate(nil), "ukendt")
end)

test("I18n.language follows the setting, then KOReader's language", function()
    lang("auto")
    Stubs.settings.language = "da_DK"
    eq(I18n.language(), "da")
    Stubs.settings.language = "de"
    eq(I18n.language(), "en")
    lang("da")
    eq(I18n.language(), "da")
    Stubs.settings.language = nil
end)

test("titleCase and sentenceCase", function()
    eq(Util.titleCase("george orwell"), "George Orwell")
    eq(Util.titleCase("øjvind  åberg"), "Øjvind  Åberg")
    eq(Util.sentenceCase("dyrefortællinger om dyr"), "Dyrefortællinger om dyr")
    eq(Util.sentenceCase(""), "")
end)

test("errorText", function()
    lang("en")
    eq(Util.errorText("quota", "Quota exceeded for card"), "Quota exceeded for card", "library's own text")
    eq(Util.errorText("quota", ""), "Your loan quota is used up. One frees up when a loan ends.")
    eq(Util.errorText("mystery", "Odd thing"), "Odd thing")
    eq(Util.errorText(nil, nil), "Something went wrong.")
    lang("da")
    eq(Util.errorText("quota", "Quota exceeded for card"),
        "Din lånekvote er opbrugt. Der bliver plads, når et lån udløber.", "translated by code")
    eq(Util.errorText("mystery", "Odd thing"), "Odd thing")
end)

local FACETS = {
    { id = "subjects", name = "Emner", values = { { key = "krig", term = "krig" } } },
    { id = "canAlwaysBeLoaned", name = "Kan altid lånes", values = { { key = "true", term = "" }, { key = "false" } } },
    { id = "age", name = "Alder", values = {
        { key = "for 10 år", term = "for 10 år" }, { key = "for 9 år", term = "for 9 år" } } },
    { id = "fictionNonfiction", name = "Fiktion", values = {
        { key = "FICTION", term = "fiktion" }, { key = "NOT_SPECIFIED", term = "ikke angivet" } } },
    { id = "creators", name = "Ophav", values = {
        { key = "george orwell", term = "george orwell" }, { key = "George Orwell", term = "George Orwell" } } },
    { id = "unlisted", name = "Andet", values = { { key = "x", term = "x" } } },
    { id = "genreAndForm", name = "Genre", values = {} },
}

test("filterSections in English", function()
    lang("en")
    local s = Util.filterSections(FACETS)
    eq(#s, 5, "sections")
    ok(s[1].toggle, "always available is a toggle")
    eq(s[1].key, "true")
    eq(s[2].label, "Fiction or non-fiction")
    eq(#s[2].chips, 1, "NOT_SPECIFIED left out")
    eq(s[2].chips[1].label, "Fiction")
    eq(s[3].label, "Age")
    eq(s[3].chips[1].label, "Age 9", "sorted by number")
    eq(s[3].chips[2].label, "Age 10")
    eq(s[4].label, "Author")
    eq(#s[4].chips, 1, "case-insensitive duplicates")
    eq(s[4].chips[1].label, "George Orwell")
    eq(s[5].label, "Subjects")
    eq(s[5].chips[1].label, "Krig")
end)

test("filterSections in Danish keeps the catalogue's words", function()
    lang("da")
    local s = Util.filterSections(FACETS)
    eq(s[3].label, "Alder")
    eq(s[3].chips[1].label, "For 9 år")
    eq(s[2].chips[1].label, "Fiktion")
end)

test("filterSections caps the chips", function()
    local values = {}
    for i = 1, 12 do values[i] = { key = "k" .. i, term = "term " .. i } end
    local s = Util.filterSections{ { id = "subjects", values = values } }
    eq(#s[1].chips, 8)
end)

test("activeFilters and filterCount", function()
    local chosen = { subjects = { krig = true, fred = nil }, age = { ["for 9 år"] = true, ["for 10 år"] = true } }
    local f = Util.activeFilters(chosen, false)
    eq(#f.subjects, 1)
    eq(#f.age, 2)
    eq(f.materialTypesGeneral, nil)
    eq(Util.filterCount(chosen), 3)
    f = Util.activeFilters(chosen, true)
    eq(f.materialTypesGeneral[1], "e-bøger")
    f = Util.activeFilters({ materialTypesGeneral = { ["e-bøger"] = true } }, true)
    eq(#f.materialTypesGeneral, 1, "e-books not added twice")
    eq(Util.filterCount({}), 0)
    eq(next(Util.activeFilters({ year = { ["2020"] = false } }, false)), nil, "nothing chosen")
end)

test("pageSlice", function()
    local from, to = Util.pageSlice(1, 4, 10)
    eq(from, 1) eq(to, 4)
    from, to = Util.pageSlice(3, 4, 10)
    eq(from, 9) eq(to, 10)
    from, to = Util.pageSlice(1, 4, 0)
    ok(to < from, "empty")
end)

test("pageStarts keeps a header with the row after it", function()
    -- Heights 10 (header) or 30 (row), 100 of room.
    local kinds = { "h", "r", "r", "h", "r", "r" }
    local function height(i) return kinds[i] == "h" and 10 or 30 end
    local function need(i) return kinds[i] == "h" and kinds[i + 1] and 40 or height(i) end
    local starts = Util.pageStarts(#kinds, 0, 100, height, need)
    -- 10 + 30 + 30 = 70; the header at 70 needs 40 more, so it starts page 2.
    eq(#starts, 2) eq(starts[2], 4)
    local from, to = Util.pageRange(starts, 1, #kinds)
    eq(from, 1) eq(to, 3)
    from, to = Util.pageRange(starts, 2, #kinds)
    eq(from, 4) eq(to, 6)
    eq(#Util.pageStarts(0, 0, 100, height), 1, "one empty page")
    eq(#Util.pageStarts(1, 0, 10, function() return 50 end), 1, "an oversized item still gets a page")
end)

test("cachePath", function()
    local p = Util.cachePath("/c", "https://example.org/cover.jpg")
    ok(p:match("^/c/%x%x%x%x%x%x%x%x%-29$"), p)
    eq(p, Util.cachePath("/c", "https://example.org/cover.jpg"), "stable")
    ok(p ~= Util.cachePath("/c", "https://example.org/cover.jpeg"), "differs")
end)

test("work helpers", function()
    lang("en")
    local w = { year = 1949, formats = { "ebook", "audiobook", "vinyl" }, blue = true }
    eq(Util.formatList(w), "E-book · Audiobook")
    eq(Util.searchDetail(w), "1949 · E-book · Audiobook · Always available")
    eq(Util.searchDetail{ format = "podcast" }, "Podcast")
    ok(Util.hasEbook{ records = { { format = "ebook" } } }, "e-book edition")
    ok(not Util.hasEbook{ format = "audiobook" }, "audiobook only")
    eq(Util.ebookAvailability{ availability = { { format = "audiobook" }, { format = "ebook", available = true } } }.available, true)
end)

test("owners and the queue", function()
    lang("en")
    local item = { account = { name = "Anne Jensen" } }
    eq(Util.ownerName(item), "Anne")
    eq(Util.ownerPrefix(item, true), "Anne · ")
    eq(Util.ownerPrefix(item, false), "")
    eq(Util.ownerPrefix({}, true), "")
    eq(Util.queueText{ queuePosition = 3 }, "3 ahead of you in the queue")
    eq(Util.queueText{ expectedDate = at(2026, 12, 7, 12) }, "Expected around 7 Dec")
    eq(Util.queueText{}, nil)
end)

test("fold: case, Danish letters and their spelled-out forms", function()
    eq(Util.fold("Høje-Taastrup"), "hoje tastrup")
    eq(Util.fold("hoeje taastrup"), "hoje tastrup")
    eq(Util.fold("ÆRØ"), "aero")
    eq(Util.fold("  Køge, Bibliotekerne "), "koge bibliotekerne")
    eq(Util.fold(nil), "")
end)

local AGENCIES = {
    { id = "1", name = "Aalborg Bibliotekerne", city = "Aalborg" },
    { id = "2", name = "Faaborg-Midtfyn Bibliotekerne", city = "Ringe" },
    { id = "3", name = "Københavns Biblioteker", city = "København K" },
    { id = "4", name = "Lyngby-Taarbæk Bibliotekerne", city = "Kongens Lyngby" },
    { id = "5", name = "Nordfyns Bibliotek", city = "Bogense" },
    { id = "6", name = "Odder Bibliotek", city = "Odder" },
    { id = "7", name = "Odense Bibliotekerne", city = "Odense C" },
    { id = "8", name = "Ærø Folkebibliotek", city = "Ærøskøbing" },
}

local function ids(list)
    local out = {}
    for _i, a in ipairs(list) do table.insert(out, a.id) end
    return table.concat(out, ",")
end

test("filterAgencies: by name or town, start of the name first", function()
    eq(ids(Util.filterAgencies(AGENCIES, "ode")), "7", "ode")
    eq(ids(Util.filterAgencies(AGENCIES, "Od")), "6,7", "od")
    eq(ids(Util.filterAgencies(AGENCIES, "københavn")), "3", "with ø")
    eq(ids(Util.filterAgencies(AGENCIES, "kobenhavn")), "3", "without ø")
    eq(ids(Util.filterAgencies(AGENCIES, "KØBENH")), "3", "capitals")
    eq(ids(Util.filterAgencies(AGENCIES, "aero")), "8", "æ as ae")
    eq(ids(Util.filterAgencies(AGENCIES, "lyngby tarb")), "4", "two words, aa as a")
    eq(ids(Util.filterAgencies(AGENCIES, "bogense")), "5", "town")
    eq(ids(Util.filterAgencies(AGENCIES, "borg")), "1,2", "inside a word")
    eq(ids(Util.filterAgencies(AGENCIES, "zz")), "", "nothing")
    eq(#Util.filterAgencies(AGENCIES, " - "), #AGENCIES, "nothing typed: all")
end)

test("download state: fraction, steps and labels", function()
    lang("en")
    local st = { status = "downloading", done = 0, total = -1 }
    eq(Util.downloadFraction(st), nil, "unknown total")
    eq(Util.downloadLabel(st), "Downloading…")
    ok(Util.downloadStep(st, 0, -1), "first report shows")
    ok(not Util.downloadStep(st, 500, -1), "still unknown")
    ok(Util.downloadStep(st, 10, 1000), "total known")
    ok(not Util.downloadStep(st, 40, 1000), "under 5 %")
    ok(Util.downloadStep(st, 60, 1000), "5 %")
    ok(not Util.downloadStep(st, 99, 1000), "still 5 %")
    ok(Util.downloadStep(st, 600, 1000), "60 %")
    eq(Util.downloadLabel(st), "Downloading 60%")
    ok(Util.downloadStep(st, 1000, 1000), "the end")
    ok(not Util.downloadStep(st, 1000, 1000), "the end once")
    eq(Util.downloadFraction({ status = "done" }), 1)
    eq(Util.downloadFraction(Util.DOWNLOAD_IDLE), nil)
    eq(Util.downloadKey("sample", "w1"), "sample:w1")
    lang("da")
    eq(Util.downloadLabel({ status = "downloading", done = 1, total = 4 }), "Henter 25 %")
end)

test("formatSize", function()
    lang("en")
    eq(Util.formatSize(1227), "1 KB")
    eq(Util.formatSize(340400), "340 KB")
    eq(Util.formatSize(1234567), "1.2 MB")
    eq(Util.formatSize(0), "1 KB")
    lang("da")
    eq(Util.formatSize(1234567), "1,2 MB")
end)

test("fixed-layout EPUBs are recognised from their package document", function()
    eq(Util.opfPath([[<container><rootfiles><rootfile full-path="EPUB/9788727024790.opf" media-type="application/oebps-package+xml"/></rootfiles></container>]]),
        "EPUB/9788727024790.opf")
    eq(Util.opfPath("<container/>"), nil)
    -- The manga sample that rendered blank in crengine.
    ok(Util.isFixedLayout([[<metadata><meta property="rendition:layout">pre-paginated</meta></metadata>]]), "EPUB 3")
    ok(Util.isFixedLayout([[<meta name="fixed-layout" content="true"/>]]), "Kindle/iBooks")
    ok(not Util.isFixedLayout([[<meta property="rendition:layout">reflowable</meta>]]), "reflowable")
    ok(not Util.isFixedLayout([[<meta name="fixed-layout" content="false"/>]]), "explicitly not")
    ok(not Util.isFixedLayout(nil), "nothing")
end)
