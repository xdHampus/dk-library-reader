--[[--
A title: its page (cover, formats, status, actions, facts and blurb), its
second page (details and related lists), the editions and one edition.
]]

local _ = require("bibloi18n")
local T = require("ffi/util").template

local BibloApi = require("bibloapi")
local Kit = require("biblokit")
local Util = require("bibloutil")
local px = Kit.px

local V = {}

local RELATED = {
    AUTHOR = function(t) return T(_("More by %1"), t) end,
    SERIES = function(t) return T(_("The series: %1"), t) end,
    RECOMMENDATION = function() return _("Readers also borrowed") end,
}

--- The title page's status line: bold state on the left, a grey detail on
--- the right, and an optional note under it.
local function statusLine(w, shared)
    if w.external and not w.loan then return _("Not offered in your municipality"), nil end
    if w.loan then
        local owner = shared and Util.ownerName(w.loan)
        return owner and T(_("On loan to %1"), owner) or _("On loan"),
            Util.urgency(w.loan.dueDate), _("Read it in the Biblo app for now.")
    end
    if w.reservation then
        local r = w.reservation
        if r.status == "ready" then
            return _("Ready to borrow"), (r.readyUntil and r.readyUntil > 0) and T(_("Borrow by %1"), Util.formatDate(r.readyUntil)) or nil
        end
        local owner = shared and Util.ownerName(r)
        return owner and T(_("Reserved by %1"), owner) or _("Reserved"), Util.queueText(r)
    end
    local ebook = Util.ebookAvailability(w)
    if not ebook then
        if w.format == "audiobook" then return _("Audiobook only"), nil end
        if w.format == "podcast" then return _("Podcast"), nil end
        return _("Not available as an e-book"), nil
    end
    if w.blue then return _("Available to borrow"), _("Doesn't count toward your loans") end
    if ebook.available then return _("Available to borrow"), _("Uses one of your e-book loans") end
    if ebook.reservable then return _("All copies are out"), _("Reserve it and wait your turn") end
    return _("Not available right now"), nil
end

--- Year, language, length and audience, for the row of facts with icons.
local function factsOf(w)
    local facts = {}
    if w.year and w.year ~= "" then table.insert(facts, { "calendar", tostring(w.year) }) end
    if w.language and w.language ~= "" then table.insert(facts, { "globe", w.language }) end
    local extent = w.extent
    for _i, r in ipairs(w.records or {}) do
        if r.format == "ebook" and r.extent and r.extent ~= "" then extent = r.extent break end
    end
    if extent and extent ~= "" then table.insert(facts, { "clock", extent }) end
    if w.audience and w.audience ~= "" then table.insert(facts, { "people", w.audience }) end
    while #facts > 4 do table.remove(facts) end
    return facts
end

V.title = {
    load = function(app, v)
        local w, err = BibloApi:call("work", { id = v.id })
        if not w then v.error = err return end
        -- A work's own cover is whichever edition the catalogue picked, often
        -- the square audiobook one; on an e-reader the e-book's fits.
        for _i, rec in ipairs(w.records or {}) do
            if rec.format == "ebook" and rec.cover then w.cover = rec.cover break end
        end
        v.work = w
        v.shared = BibloApi:shared()
        local s = BibloApi:session()
        v.canBorrow, v.canReturn = s.canBorrow, s.canReturn
    end,
    draw = function(app, c, v)
        app:header(c, "")
        local x, bw = px(Kit.MARGIN), Kit.W - 2 * px(Kit.MARGIN)
        if v.loading and not v.work then
            -- The seed (from the list) shows straight away.
            local ch = px(440)
            if v.seed then c:cover(v.seed, math.floor((Kit.W - px(300)) / 2), Kit.contentTop() + px(30), px(300), ch) end
            return c:text(x, Kit.contentTop() + px(30) + ch + px(40), _("Loading…"), 30, false, 0.35, bw, 1, "center")
        end
        if v.error then return c:centerMessage(v.error) end
        local w = v.work

        -- Want to read: the heart in the header.
        if BibloApi:signedIn() then
            local hx, hy = Kit.W - px(100), math.floor(px(Kit.HEADER) / 2 - px(28))
            c:icon(w.favorite and "heart-filled" or "heart", hx, hy, px(56))
            c:hit(Kit.W - px(150), 0, px(150), px(Kit.HEADER), function() app:toggleFavorite(w) end)
        end

        -- The actions: the main one filled, then one more (usually the sample).
        local sample = Util.hasEbook(w) and { _("Read a sample"), function() app:readSample(w) end } or nil
        local ebook = Util.ebookAvailability(w)
        local primary, second
        if w.loan then
            local ret = v.canReturn and { _("Return"), function() app:returnLoan(w.title, w.loan) end } or nil
            if w.loan.renewable then primary, second = { _("Renew"), function() app:renew({ w.loan }) end }, ret or sample
            elseif ret then primary, second = ret, sample
            else second = sample end
        elseif w.reservation and w.reservation.status == "ready" then
            primary = { _("Borrow"), v.canBorrow and function() app:convertReservation(w.reservation, w.title) end or nil }
            second = { _("Cancel reservation"), function() app:cancelReservation(w.title, w.reservation) end }
        elseif w.reservation then
            primary = { _("Cancel reservation"), function() app:cancelReservation(w.title, w.reservation) end }
            second = sample
        elseif ebook and ebook.reservable and not ebook.available and not w.blue and not w.external then
            primary, second = { _("Reserve"), function() app:reserve(w) end }, sample
        else
            local can = ebook and (ebook.available or w.blue) and not w.external and v.canBorrow
            if ebook then primary = { _("Borrow"), can and function() app:borrow(w) end or nil } end
            second = sample
        end
        local sample_shown = second == sample or primary == sample

        -- Page 2 holds the rest: the whole blurb, details and related lists.
        local links = {}
        local function link(label, fn) table.insert(links, { label, fn }) end
        if sample and not sample_shown then link(_("Read a sample"), sample[2]) end
        if w.records and #w.records > 0 then
            link(T(_("Editions (%1)"), #w.records), function() app:show("editions", { work = w }) end)
        end
        for _i, r in ipairs(w.related or {}) do
            local label = RELATED[r.type]
            if label then
                -- "Kristian Leth (f. 1980)": the catalogue's disambiguation, not a name.
                local name = (r.title or ""):gsub("%s*%b()%s*$", "")
                local list_title = r.type == "RECOMMENDATION" and _("Readers also borrowed") or name
                link(label(name), function() app:show("related", { title = list_title, url = r.url }) end)
            end
        end
        if w.subjects and #w.subjects > 0 then
            link(T(_("Subjects: %1"), table.concat(w.subjects, ", ")), function()
                app:openPanel{ title = _("Subjects"), body = table.concat(w.subjects, "\n"), buttons = { { label = _("OK") } } }
            end)
        end
        if w.cover then link(_("View cover full size"), function() app:showCover(w) end) end
        local details = {}
        if w.publisher and w.publisher ~= "" then table.insert(details, { _("Publisher"), w.publisher }) end
        if w.series and w.series.title then
            table.insert(details, { _("Series"), w.series.number and T(_("%1, book %2"), w.series.title, w.series.number) or w.series.title })
        end
        if w.originalTitle and w.originalTitle ~= "" and w.originalTitle ~= w.title then
            table.insert(details, { _("Original title"), w.originalTitle })
        end
        if w.shelfmark and w.shelfmark ~= "" then table.insert(details, { _("Classification"), w.shelfmark }) end
        local has_more = #links > 0 or #details > 0
        app:clampPage(v, has_more and 2 or 1)

        if v.page == 2 then
            local y = Kit.contentTop() + px(30)
            y = y + c:text(x, y, w.title, 40, true, 0, bw, 2) + px(24)
            if w.description and w.description ~= "" then
                local room = Kit.contentBottom() - y - (#details * px(84)) - math.min(#links, 4) * px(92) - px(40)
                local lines = math.max(3, math.floor(room / px(39)))
                y = y + c:text(x, y, w.description, 30, false, 0.1, bw, lines) + px(30)
            end
            for _i, f in ipairs(details) do
                c:text(x, y + px(24), f[1], 30, true, 0, math.floor(bw * 0.4), 1)
                local vw = math.min(math.floor(bw * 0.58), c:textWidth(f[2], 30, false))
                c:text(x + bw - vw, y + px(24), f[2], 30, false, 0.25, vw, 1)
                y = y + px(84)
                c:rule(x, y - px(2), bw, 0.88)
            end
            y = y + px(20)
            for _i, l in ipairs(links) do
                if y + px(92) > Kit.contentBottom() then break end
                c:text(x, y + px(24), l[1], 32, false, 0, bw - px(80), 1)
                c:icon("next", x + bw - px(48), y + px(22), px(44))
                c:hit(x, y, bw, px(92), l[2])
                y = y + px(92)
                c:rule(x, y - px(2), bw, 0.88)
            end
            return app:pager(c, v)
        end

        -- Page 1: the cover, centred at its own shape.
        local y = Kit.contentTop() + px(30)
        local ch = px(440)
        local cw = math.floor(ch * 2 / 3)
        local thumb = w.cover and Kit.coverSize and Kit.coverSize(w.cover, math.floor(ch * 1.5), ch)
        if thumb then cw = thumb end
        local cx = math.floor((Kit.W - cw) / 2)
        c:cover(w, cx, y, cw, ch)
        c:hit(cx, y, cw, ch, function() if w.cover then app:showCover(w) end end)
        y = y + ch + px(24)
        y = y + c:text(x, y, w.title, 40, true, 0, bw, 2, "center") + px(4)
        if w.creator and w.creator ~= "" then y = y + c:text(x, y, w.creator, 30, false, 0.35, bw, 1, "center") end
        y = y + px(28)

        -- Formats as chips; the e-book is the one these buttons act on.
        local chx = x
        local function chip(label, selected)
            local cwid = c:textWidth(label, 28, selected) + px(56)
            if selected then c:strokeRound(chx, y, cwid, px(64), px(32), px(3), 0)
            else c:strokeRound(chx, y, cwid, px(64), px(32), px(2), 0.6) end
            c:text(chx + px(28), y + px(13), label, 28, selected, selected and 0 or 0.45)
            chx = chx + cwid + px(16)
        end
        for _i, f in ipairs(w.formats or { w.format }) do
            local l = Util.formatLabel(f)
            if l then chip(l, f == "ebook") end
        end
        if w.blue then chip(_("Always available"), false) end
        if chx > x then y = y + px(64) + px(28) end

        -- Where you stand: bold on the left, the detail on the right.
        local left, right, note = statusLine(w, v.shared)
        local lw = math.min(bw, c:textWidth(left, 34, true))
        c:text(x, y, left, 34, true, 0, bw, 1)
        if right and bw - lw > px(120) then
            local rw = math.min(bw - lw - px(40), c:textWidth(right, 30, false))
            c:text(x + bw - rw, y + px(4), right, 30, false, 0.35, rw, 1)
        end
        y = y + px(50)
        if note then y = y + c:text(x, y, note, 26, false, 0.4, bw, 1) + px(4) end
        y = y + px(18)

        -- One or two buttons side by side, the main one filled.
        local bh = px(100)
        local btns = {}
        if primary then table.insert(btns, { primary, true }) end
        if second then table.insert(btns, { second, primary == nil }) end
        if #btns > 0 then
            local gap = px(20)
            local each = math.floor((bw - (#btns - 1) * gap) / #btns)
            for i, b in ipairs(btns) do
                c:button(x + (i - 1) * (each + gap), y, each, bh, b[1][1], b[2], b[1][2])
            end
            y = y + bh + px(30)
        end

        -- Year, language, length, audience.
        local facts = factsOf(w)
        if #facts > 0 then
            c:rule(0, y, Kit.W, 0.85)
            local colw = math.floor(bw / #facts)
            for i, f in ipairs(facts) do
                local fx = x + (i - 1) * colw
                c:icon(f[1], fx + math.floor((colw - px(44)) / 2), y + px(22), px(44))
                c:text(fx + px(8), y + px(78), f[2], 28, false, 0.2, colw - px(16), 2, "center")
            end
            y = y + px(150)
            c:rule(0, y, Kit.W, 0.85)
            y = y + px(24)
        end

        -- The blurb in what is left, and the way to the rest.
        local bottom = Kit.contentBottom() - (has_more and px(80) or 0)
        -- With room for a few lines the heading comes too; otherwise just the
        -- opening lines of the blurb, cut with an ellipsis.
        if w.description and w.description ~= "" and bottom - y >= px(37 * 2) then
            if bottom - y >= px(50 + 37 * 3) then
                c:text(x, y, _("About this book"), 30, true, 0, bw, 1)
                y = y + px(50)
            end
            local lines = math.floor((bottom - y) / px(37))
            y = y + c:text(x, y, w.description, 28, false, 0.1, bw, lines)
        end
        if has_more then
            local ly = Kit.contentBottom() - px(70)
            local label = _("More about this book")
            c:text(x, ly + px(14), label, 30, true, 0, bw - px(60), 1)
            c:icon("next", x + bw - px(44), ly + px(12), px(40))
            c:hit(x, ly, bw, px(70), function() app:turnPage(1) end)
        end
        app:pager(c, v)
    end,
}

V.editions = {
    draw = function(app, c, v)
        local recs = v.work.records or {}
        app:header(c, T(_("Editions (%1)"), #recs))
        local x, w = px(Kit.MARGIN), Kit.W - 2 * px(Kit.MARGIN)
        local top = Kit.contentTop() + px(10)
        local rowH = px(230)
        local per = math.max(1, math.floor((Kit.contentBottom() - top) / rowH))
        local y = top
        local from, to = app:slice(v, #recs, per)
        for i = from, to do
            local r = recs[i]
            local line1 = { Util.formatLabel(r.format) or "" }
            if r.year then table.insert(line1, tostring(r.year)) end
            if r.publisher then table.insert(line1, r.publisher) end
            local line2 = {}
            if r.pages then table.insert(line2, T(_("%1 pages"), r.pages)) end
            if r.extent then table.insert(line2, r.extent) end
            if r.language then table.insert(line2, r.language) end
            if r.edition then table.insert(line2, T(_("Edition %1"), r.edition)) end
            if r.isbn then table.insert(line2, "ISBN " .. r.isbn) end
            local ty = y + px(24)
            local vw = r.blue and c:textWidth(_("Always available"), 24, true) + px(30) or 0
            ty = ty + c:text(x, ty, table.concat(line1, " · "), 34, true, 0, w - vw - px(60), 1) + px(8)
            if r.blue then c:chip(x + w - vw - px(50), y + px(24), _("Always available")) end
            ty = ty + c:text(x, ty, r.title or v.work.title, 30, false, 0.15, w - px(60), 1) + px(8)
            if #line2 > 0 then ty = ty + c:text(x, ty, table.concat(line2, " · "), 28, false, 0.35, w - px(60), 2) + px(6) end
            if r.contributors then c:text(x, ty, table.concat(r.contributors, ", "), 28, false, 0.35, w - px(60), 1) end
            c:icon("next", x + w - px(44), y + math.floor(rowH / 2) - px(21), px(42))
            c:hit(0, y, Kit.W, rowH, function() app:show("edition", { record = r, work = v.work }) end)
            y = y + rowH
            c:rule(x, y - px(2), w, 0.85)
        end
        app:pager(c, v)
    end,
}

V.edition = {
    draw = function(app, c, v)
        local r = v.record
        app:header(c, Util.formatLabel(r.format) or _("Edition"))
        local rows = {}
        local function add(label, val)
            if val and val ~= "" then table.insert(rows, { label = label, value = tostring(val) }) end
        end
        table.insert(rows, { kind = "header", label = r.title or v.work.title })
        add(_("Original title"), r.originalTitle)
        add(_("Edition"), r.edition)
        add(_("Year"), r.year)
        add(_("Publisher"), r.publisher)
        add(_("Pages"), r.pages)
        add(_("Length"), r.extent)
        add(_("Language"), r.language)
        add(_("ISBN"), r.isbn)
        add(_("Audience"), r.audience)
        add(_("Classification"), r.shelfmark)
        if r.contributors then
            table.insert(rows, { kind = "header", label = _("Contributors") })
            for _i, p in ipairs(r.contributors) do table.insert(rows, { label = p }) end
        end
        if r.notes then
            table.insert(rows, { kind = "header", label = _("Notes") })
            for _i, n in ipairs(r.notes) do table.insert(rows, { kind = "note", label = n }) end
        end
        app:rowsPage(c, v, rows, Kit.contentTop() + px(10))
    end,
}

return V
