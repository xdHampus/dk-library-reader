--[[--
Pure helpers: text, dates, filters and paging.

Nothing here draws or talks to libbiblo, so koreader/test runs it under plain
LuaJIT. Functions that depend on the clock take `now` (unix seconds; default
the current time).
]]

local Utf8Proc = require("ffi/utf8proc")
local I18n = require("bibloi18n")
local T = require("ffi/util").template
local _ = I18n

local Util = {}

---------------------------------------------------------------------- text

--- Capitals that know æ, ø and å.
function Util.upper(s) return Utf8Proc.uppercase_dumb(s or "") end

-- One UTF-8 character, then the rest.
local FIRST_CHAR = "^([%z\1-\127\194-\244][\128-\191]*)(.*)$"

--- "george orwell" -> "George Orwell".
function Util.titleCase(str)
    return (str:gsub("(%S+)", function(word)
        local first, rest = word:match(FIRST_CHAR)
        return first and (Util.upper(first) .. rest) or word
    end))
end

--- "dyrefortællinger" -> "Dyrefortællinger".
function Util.sentenceCase(str)
    local first, rest = str:match(FIRST_CHAR)
    return first and (Util.upper(first) .. rest) or str
end

--- "30 kr", "12,50 kr".
function Util.formatKroner(amount)
    amount = amount or 0
    if amount == math.floor(amount) then return string.format("%d kr", amount) end
    return (string.format("%.2f kr", amount):gsub("%.", ","))
end

--- First name: "Anne" for "Anne Jensen".
function Util.firstName(name)
    return name and (name:match("^(%S+)") or name) or ""
end

--- First name of the person a loan or reservation belongs to, or nil.
function Util.ownerName(item)
    local acc = item and item.account
    if not acc or not acc.name or acc.name == "" then return nil end
    return Util.firstName(acc.name)
end

--- "Anne · " on a shared device, so lists say whose is whose; else "".
function Util.ownerPrefix(item, shared)
    local o = shared and Util.ownerName(item)
    return o and (o .. " · ") or ""
end

---------------------------------------------------------------------- works

--- "E-book", "Audiobook", "Podcast"; nil for other formats.
function Util.formatLabel(f)
    if f == "ebook" then return _("E-book") end
    if f == "audiobook" then return _("Audiobook") end
    if f == "podcast" then return _("Podcast") end
    return nil
end

--- A work's formats: "E-book · Audiobook".
function Util.formatList(w)
    local out = {}
    for _i, f in ipairs(w.formats or { w.format }) do
        local l = Util.formatLabel(f)
        if l then table.insert(out, l) end
    end
    return table.concat(out, " · ")
end

function Util.hasEbook(w)
    for _i, f in ipairs(w.formats or {}) do if f == "ebook" then return true end end
    for _i, r in ipairs(w.records or {}) do if r.format == "ebook" then return true end end
    return w.format == "ebook"
end

--- The e-book's entry in a work's availability, or nil.
function Util.ebookAvailability(w)
    for _i, a in ipairs(w.availability or {}) do
        if a.format == "ebook" then return a end
    end
    return nil
end

--- A search result's detail line: "1949 · E-book · Audiobook".
function Util.searchDetail(w)
    local bits = {}
    if w.year and w.year ~= "" then table.insert(bits, tostring(w.year)) end
    local f = Util.formatList(w)
    if f ~= "" then table.insert(bits, f) end
    if w.blue then table.insert(bits, _("Always available")) end
    return table.concat(bits, " · ")
end

---------------------------------------------------------------------- dates

--- "24 Aug" for unix seconds; "unknown" without a date.
function Util.formatDate(timestamp, with_year)
    if not timestamp or timestamp <= 0 then return _("unknown") end
    return I18n.date(timestamp, with_year)
end

--- Calendar days from `now` to `timestamp`, in local time: 0 is today,
-- 1 tomorrow, -1 yesterday. nil without a date.
function Util.daysLeft(timestamp, now)
    if not timestamp or timestamp <= 0 then return nil end
    -- Noon of each day, so a 23- or 25-hour DST day still rounds to one.
    local function noon(t)
        local d = os.date("*t", t)
        return os.time{ year = d.year, month = d.month, day = d.day, hour = 12 }
    end
    return math.floor((noon(timestamp) - noon(now or os.time())) / 86400 + 0.5)
end

--- Biblo's loan urgency: "Expires today", "Expires in 3 days", "Expires 7 Dec".
function Util.urgency(due, now)
    local days = Util.daysLeft(due, now)
    if not days then return "" end
    if days < 0 then return _("Expired") end
    if days == 0 then return _("Expires today") end
    if days == 1 then return _("Expires tomorrow") end
    if days <= 7 then return T(_("Expires in %1 days"), days) end
    return T(_("Expires %1"), Util.formatDate(due))
end

--- "Today", or the date.
function Util.shortDate(timestamp, now)
    if Util.daysLeft(timestamp, now) == 0 then return _("Today") end
    return Util.formatDate(timestamp)
end

--- Where a waiting reservation stands: "3 ahead of you in the queue" or
-- "Expected around 7 Dec"; nil when Biblo says neither.
function Util.queueText(r)
    if r.queuePosition then return T(_("%1 ahead of you in the queue"), r.queuePosition) end
    if r.expectedDate and r.expectedDate > 0 then
        return T(_("Expected around %1"), Util.formatDate(r.expectedDate))
    end
    return nil
end

---------------------------------------------------------------------- errors

-- libbiblo's error codes, in words.
local ERRORS = { -- i18n
    wrong_credentials = "Wrong card number or PIN.",
    network = "No connection to the library. Check the Wi-Fi and try again.",
    unauthorized = "Your session has ended. Sign in again on the Account tab.",
    unsupported = "This isn't available from KOReader yet. Use the Biblo app for it.",
    quota = "Your loan quota is used up. One frees up when a loan ends.",
    already_loaned = "You already have this on loan.",
    already_reserved = "You have already reserved this.",
    not_found = "The library couldn't find it.",
    no_sample = "This title has no sample.",
    online_only = "This e-book is borrowed and read in the Libby app (eReolen Global), not in Biblo.",
    offline = "That isn't in the offline sample data.",
    rejected = "The library didn't accept that. Check what you entered.",
    not_renewable = "This loan can't be renewed.",
    available = "It's available now. Borrow it instead.",
    no_library = "Choose your library first.",
    login_failed = "Signing in failed. Try again in a moment.",
    reader_expired = "This reading session has ended",
    forbidden = "Your library doesn't allow this.",
    server = "The library's service has a problem. Try again later.",
}

--- A libbiblo error for the user. In English the library's own message is
-- usually the most specific; in Danish it has to be translated, so the code
-- decides. Unknown codes fall back to the library's text.
function Util.errorText(code, message)
    local known = code and ERRORS[code]
    if I18n.language() == "da" and known then return _(known) end
    if message and message ~= "" then return message end
    return known and _(known) or _("Something went wrong.")
end

---------------------------------------------------------------------- filters

Util.EBOOK_FACET, Util.EBOOK_VALUE = "materialTypesGeneral", "e-bøger"

-- The catalogue names facets in Danish; in English the common ones get
-- English labels, in Danish the catalogue's own names stand.
local FACET_NAMES = { -- i18n
    canAlwaysBeLoaned = "Always available", childrenOrAdults = "Children or adults",
    creators = "Author", fictionNonfiction = "Fiction or non-fiction", genreAndForm = "Genre",
    mainLanguages = "Language", subjects = "Subjects", year = "Year published", age = "Age",
}
local FACET_TERMS = { -- i18n
    FICTION = "Fiction", NONFICTION = "Non-fiction", ["til voksne"] = "For adults", ["til børn"] = "For children",
}
-- The app's order; facets not listed here are left out.
local FACET_ORDER = { "canAlwaysBeLoaned", "childrenOrAdults", "fictionNonfiction", "age", "genreAndForm",
                      "mainLanguages", "creators", "subjects", "year" }
local MAX_CHIPS = 8

--- One facet's values as chips: deduplicated, at most MAX_CHIPS, labelled.
local function chipsOf(id, values)
    if id == "age" then  -- "for 9 år" before "for 10 år"
        local sorted = {}
        for _i, val in ipairs(values) do table.insert(sorted, val) end
        table.sort(sorted, function(p, q)
            return (tonumber((p.key or ""):match("%d+")) or 0) < (tonumber((q.key or ""):match("%d+")) or 0)
        end)
        values = sorted
    end
    local chips, seen = {}, {}
    for _i, val in ipairs(values) do
        local key, term = val.key, (val.term ~= "" and val.term or val.key)
        local dup = (term or ""):lower()
        if key ~= "NOT_SPECIFIED" and not seen[dup] and #chips < MAX_CHIPS then
            seen[dup] = true
            if FACET_TERMS[key] then term = _(FACET_TERMS[key])
            elseif id == "age" and I18n.language() ~= "da" then
                term = term:gsub("^for (%d+) år$", "Age %1")
            elseif id == "creators" then term = Util.titleCase(term)
            else term = Util.sentenceCase(term) end
            table.insert(chips, { label = term, key = key })
        end
    end
    return chips
end

--- The catalogue's facets as the Filters page's sections: a toggle for
-- "always available", { label, id, chips = { {label, key}, ... } } for the rest.
function Util.filterSections(facets)
    local by_id = {}
    for _i, f in ipairs(facets or {}) do by_id[f.id] = f end
    local sections = {}
    for _i, id in ipairs(FACET_ORDER) do
        local f = by_id[id]
        if f and #(f.values or {}) > 0 then
            if id == "canAlwaysBeLoaned" then
                for _j, val in ipairs(f.values) do
                    if val.key == "true" then
                        table.insert(sections, { toggle = true, label = _("Only titles that are always available"),
                                                 id = id, key = val.key })
                    end
                end
            else
                local chips = chipsOf(id, f.values)
                local name = FACET_NAMES[id] and _(FACET_NAMES[id]) or f.name
                if #chips > 0 then table.insert(sections, { label = name, id = id, chips = chips }) end
            end
        end
    end
    return sections
end

--- The chosen filters ({ facet = { key = true } }) as libbiblo takes them
-- ({ facet = { key, ... } }), with the e-book filter when `ebooks_only`.
function Util.activeFilters(chosen, ebooks_only)
    local filters = {}
    for id, keys in pairs(chosen or {}) do
        local list = {}
        for key, on in pairs(keys) do if on then table.insert(list, key) end end
        if #list > 0 then
            table.sort(list)
            filters[id] = list
        end
    end
    if ebooks_only then
        local list = filters[Util.EBOOK_FACET] or {}
        filters[Util.EBOOK_FACET] = list
        local present = false
        for _i, k in ipairs(list) do if k == Util.EBOOK_VALUE then present = true end end
        if not present then table.insert(list, Util.EBOOK_VALUE) end
    end
    return filters
end

--- How many filters are chosen.
function Util.filterCount(chosen)
    local n = 0
    for _id, keys in pairs(chosen or {}) do
        for _k, on in pairs(keys) do if on then n = n + 1 end end
    end
    return n
end

---------------------------------------------------------------------- libraries

local FOLD_UPPER = { ["Æ"] = "æ", ["Ø"] = "ø", ["Å"] = "å", ["É"] = "é", ["Ü"] = "ü", ["Ö"] = "ö", ["Ä"] = "ä" }
local FOLD = { ["æ"] = "ae", ["ø"] = "o", ["å"] = "a", ["é"] = "e", ["ü"] = "u", ["ö"] = "o", ["ä"] = "ae",
               ["ð"] = "d", ["ý"] = "y", ["ó"] = "o", ["í"] = "i", ["á"] = "a", ["ú"] = "u" }

--- Text for loose matching: lower case, Danish letters spelled out the ways
-- people type them without the keys ("Høje-Taastrup", "hoje taastrup" and
-- "hoeje tastrup" all give "hoje tastrup"), punctuation as spaces.
function Util.fold(s)
    s = (s or ""):gsub("[\195][\128-\191]", function(c) return FOLD_UPPER[c] or c end):lower()
    s = s:gsub("[\195][\128-\191]", function(c) return FOLD[c] or c end)
    s = s:gsub("aa", "a"):gsub("oe", "o")
    return (s:gsub("[%p%s]+", " "):gsub("^ ", ""):gsub(" $", ""))
end

--- The libraries (`agencies`: { id, name, city? }) that match what was typed,
-- by name or town. Every word typed must start a word of the name or town,
-- or failing that occur inside one; matches at the start of the name come
-- first, then other word starts, then the rest, each in the list's order.
function Util.filterAgencies(list, query)
    local words = {}
    for word in Util.fold(query):gmatch("%S+") do table.insert(words, word) end
    if #words == 0 then return list end
    local ranked = {}
    for i, a in ipairs(list or {}) do
        local hay = " " .. Util.fold(a.name) .. " " .. Util.fold(a.city) .. " "
        local rank = 0
        for _j, word in ipairs(words) do
            local r
            if hay:find(" " .. word, 1, true) then r = 1
            elseif hay:find(word, 1, true) then r = 2 end
            if not r then rank = nil break end
            rank = math.max(rank, r)
        end
        if rank then
            if rank == 1 and (" " .. Util.fold(a.name)):find(" " .. words[1], 1, true) == 1 then rank = 0 end
            table.insert(ranked, { a = a, rank = rank, i = i })
        end
    end
    table.sort(ranked, function(p, q)
        if p.rank ~= q.rank then return p.rank < q.rank end
        return p.i < q.i
    end)
    local out = {}
    for _i, r in ipairs(ranked) do table.insert(out, r.a) end
    return out
end

---------------------------------------------------------------------- downloads

--[[ A download's state, one per kind and work, kept by the app:
  { status = "idle" }
  { status = "downloading", done = bytes, total = bytes or -1 (unknown) }
  { status = "done", path, size }
  { status = "error", error = message }
]]
Util.DOWNLOAD_IDLE = { status = "idle" }

function Util.downloadKey(kind, id) return tostring(kind) .. ":" .. tostring(id) end

--- How far a download is, 0..1; nil while the total is unknown.
function Util.downloadFraction(st)
    if not st or st.status ~= "downloading" then return st and st.status == "done" and 1 or nil end
    if not st.total or st.total <= 0 then return nil end
    return math.max(0, math.min(1, (st.done or 0) / st.total))
end

--- Records progress in `st`; true when the screen should show it: the first
-- report, the total becoming known, the end, and every `step` (default 5 %)
-- in between, so an e-ink screen is not refreshed for every packet.
function Util.downloadStep(st, done, total, step)
    step = step or 0.05
    local before = st.shown
    st.done, st.total = done, total
    local f = Util.downloadFraction(st)
    local now = f and math.floor(f / step) or -1
    if f == 1 then now = math.huge end
    if before == now then return false end
    st.shown = now
    return true
end

--- "Downloading 60%" / "Henter 60 %", or "Downloading…" while the size is unknown.
function Util.downloadLabel(st)
    local f = Util.downloadFraction(st)
    if not f then return _("Downloading…") end
    return T(_("Downloading %1%"), math.floor(f * 100))
end

--- "340 KB", "1.2 MB" ("1,2 MB" in Danish).
function Util.formatSize(bytes)
    bytes = bytes or 0
    local s
    if bytes < 1000 * 1000 then s = string.format("%d KB", math.max(1, math.floor(bytes / 1000 + 0.5)))
    else s = string.format("%.1f MB", bytes / (1000 * 1000)) end
    if I18n.language() == "da" then s = s:gsub("%.", ",") end
    return s
end

---------------------------------------------------------------------- paging

--- The items page `page` shows when `per` fit on a page: from, to (to < from
-- when there are none).
function Util.pageSlice(page, per, n)
    return (page - 1) * per + 1, math.min(n, page * per)
end

--- Splits items 1..n of differing heights into pages that fit between `top`
-- and `bottom`. height(i) is the room item i takes; need(i), when given, the
-- room it must find on a page (more than its own, to keep a header with what
-- follows it). Returns the first index of each page.
function Util.pageStarts(n, top, bottom, height, need)
    local starts, y = { 1 }, top
    for i = 1, n do
        local h = height(i)
        if y + (need and need(i) or h) > bottom and i > starts[#starts] then
            table.insert(starts, i)
            y = top
        end
        y = y + h
    end
    return starts
end

--- The range one page of pageStarts covers: from, to.
function Util.pageRange(starts, page, n)
    return starts[page], starts[page + 1] and (starts[page + 1] - 1) or n
end

---------------------------------------------------------------------- files

--- The plugin's directory, absolute: the mock data and icons are found
-- relative to it.
function Util.pluginDir()
    local source = debug.getinfo(1, "S").source
    local dir = source:match("^@(.*)/[^/]*$") or "."
    if dir:sub(1, 1) ~= "/" then dir = require("libs/libkoreader-lfs").currentdir() .. "/" .. dir end
    return dir
end

--- Where the cover at `url` is cached inside `dir`.
function Util.cachePath(dir, url)
    -- djb2 over the URL. Collisions would only mean a wrong cover, and the
    -- length guard makes them vanishingly unlikely in a 400-file directory.
    local hash = 5381
    for i = 1, #url do
        hash = (hash * 33 + url:byte(i)) % 0x7FFFFFFF
    end
    return string.format("%s/%08x-%d", dir, hash, #url)
end

--- The package document's path inside an EPUB, from META-INF/container.xml.
function Util.opfPath(container)
    return container and container:match('<rootfile[^>]-full%-path%s*=%s*["\']([^"\']+)["\']') or nil
end

--- True when an EPUB's package document says its pages are fixed layout:
--- comics, manga and picture books, pages of absolutely positioned images.
--- EPUB 3's rendition:layout, or the older Kindle/iBooks "fixed-layout".
function Util.isFixedLayout(opf)
    if not opf then return false end
    if opf:match('property%s*=%s*["\']rendition:layout["\']%s*>%s*pre%-paginated%s*<') then return true end
    for tag in opf:gmatch("<meta[^>]*>") do
        if tag:match('name%s*=%s*["\']fixed%-layout["\']') and tag:match('content%s*=%s*["\']true["\']') then
            return true
        end
    end
    return false
end

--- True when the EPUB at `path` says it is fixed layout.
function Util.epubIsFixedLayout(path)
    if not path:lower():match("%.epub$") then return false end
    local ok, Archiver = pcall(require, "ffi/archiver")
    if not ok then return false end
    local reader = Archiver.Reader:new()
    if not reader:open(path) then return false end
    -- The reader learns entry names as it walks the archive; walk it once.
    for _entry in reader:iterate() do end
    local opf_path = Util.opfPath(reader:extractToMemory("META-INF/container.xml"))
    local opf = opf_path and reader:extractToMemory(opf_path)
    reader:close()
    return Util.isFixedLayout(opf)
end

--- Disable absolute image positioning in crengine, which does not support it.
-- Callers decide whether these settings belong to the book or just this session.
function Util.applyFixedLayoutSettings(settings)
    settings:saveSetting("copt_embedded_css", 0)
    settings:saveSetting("book_style_tweak", '*[type~="pagebreak"] { display: none !important; }')
    settings:saveSetting("book_style_tweak_enabled", true)
end

return Util
