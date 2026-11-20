--[[--
The Search tab: the search box and results, recent searches, suggestions
for a search that found nothing, and the filters.
]]

local _ = require("bibloi18n")
local T = require("ffi/util").template

local Async = require("bibloasync")
local BibloApi = require("bibloapi")
local Kit = require("biblokit")
local Util = require("bibloutil")
local px = Kit.px

local V = {}

local PAGE_SIZE = 20  -- libbiblo's page; the offline snapshot is recorded at it

V.search = {
    load = function(app, v)
        if not v.query then
            v.recent = BibloApi:call("recent_searches") or {}
            return
        end
        local page, err = BibloApi:call("search",
            { query = v.query, type = v.type, offset = 0, limit = PAGE_SIZE, filters = app:activeFilters() })
        if not page then v.error = err return end
        v.results, v.total = page.items or {}, page.total or 0
    end,
    -- Turning past the last loaded page fetches the next 20.
    turn = function(app, v, d)
        if d > 0 and v.results and v.page == v.pages and #v.results < (v.total or 0) then
            if v.fetching then return true end
            v.fetching = true
            local results, start_page, gen = v.results, v.page, v.load_gen
            Async.run(function()
                local page, err = BibloApi:call("search",
                    { query = v.query, type = v.type, offset = #results, limit = PAGE_SIZE, filters = app:activeFilters() })
                v.fetching = nil
                if v.load_gen ~= gen then return end
                local current = app.screen.shown and app.view == v and v.page == start_page
                if not page then
                    if current then Kit.notice(err) end
                    return
                end
                for _i, w in ipairs(page.items or {}) do table.insert(results, w) end
                if current then
                    if #(page.items or {}) > 0 then v.page = v.page + 1 end
                    app:refresh("partial")
                end
            end)
            return true
        end
        return false
    end,
    draw = function(app, c, v)
        app:header(c, _("Search"))
        local bx, by = px(Kit.MARGIN), Kit.contentTop() + px(30)
        local bw, bh = Kit.W - 2 * px(Kit.MARGIN), px(100)
        c:strokeRound(bx, by, bw, bh, px(14), px(3), 0)
        c:icon("search", bx + px(28), by + px(25), px(50))
        if v.query then c:text(bx + px(100), by + px(26), v.query, 34, false, 0, bw - px(130), 1)
        else c:text(bx + px(100), by + px(26), _("Title, author or subject"), 34, false, 0.55, bw - px(130), 1) end
        c:hit(bx, by, bw, bh, function() app:askSearch(v.query) end)
        local y = by + bh + px(24)
        local cx = px(Kit.MARGIN)
        cx = cx + c:toggleChip(cx, y, app.ebooksOnly() and _("✓ E-books only") or _("E-books only"), app.ebooksOnly(), function()
            app.setEbooksOnly(not app.ebooksOnly())
            if v.query then app:load(v) else app:refresh() end
        end) + px(20)
        local nf = app:filterCount()
        cx = cx + c:toggleChip(cx, y, nf > 0 and T(_("Filters (%1)"), nf) or _("Filters"), nf > 0, function()
            if not v.query then return Kit.notice(_("Search first, then narrow the results."), 2) end
            app:show("filters", { query = v.query, type = v.type })
        end) + px(30)
        if v.results and not v.loading then
            local n = v.total == 1 and T(_("%1 result"), v.total) or T(_("%1 results"), v.total)
            local room = Kit.W - px(Kit.MARGIN) - cx
            local nw = math.min(room, c:textWidth(n, 28, false))
            if room > px(80) then c:text(Kit.W - px(Kit.MARGIN) - nw, y + px(14), n, 28, false, 0.35, nw, 1) end
        end
        y = y + px(84)
        c:rule(0, y, Kit.W, 0.85)
        if v.loading then return c:centerMessage(v.query and _("Searching…") or _("Loading…")) end
        if v.error then return c:centerMessage(v.error) end
        if not v.query then
            if v.recent and #v.recent > 0 then
                c:text(px(Kit.MARGIN), y + px(30), Kit.upper(_("Recent searches")), 26, true, 0.4)
                y = y + px(80)
                for _i, q in ipairs(v.recent) do
                    if y + px(96) > Kit.contentBottom() then break end
                    c:icon("search", px(Kit.MARGIN), y + px(26), px(40))
                    c:text(px(Kit.MARGIN) + px(70), y + px(24), q, 34, false, 0, Kit.W - 2 * px(Kit.MARGIN) - px(70), 1)
                    c:hit(0, y, Kit.W, px(96), function() app:search(q) end)
                    y = y + px(96)
                    c:rule(px(Kit.MARGIN), y - px(2), Kit.W - 2 * px(Kit.MARGIN), 0.88)
                end
                return
            end
            return c:centerMessage(_("Search the library by title, author or subject."))
        end
        if #v.results == 0 then
            c:centerMessage(T(_("Nothing found for “%1”."), v.query))
            local w = px(520)
            c:button(math.floor((Kit.W - w) / 2), Kit.contentBottom() - px(200), w, px(100),
                _("Suggestions"), false, function() app:show("suggest", { query = v.query }) end)
            return
        end
        app:bookList(c, v, v.results, y, Util.searchDetail, nil, true, v.total)
    end,
}

V.suggest = {
    load = function(app, v)
        app.fetchInto(v, "items", "suggest", { query = v.query })
    end,
    draw = function(app, c, v)
        app:header(c, T(_("Suggestions for “%1”"), v.query))
        if app:pending(c, v) then return end
        local rows = {}
        for _i, s in ipairs(v.items or {}) do
            table.insert(rows, { label = s.title, fn = function()
                app:show("related", { title = s.title, url = s.url })
            end })
        end
        if #rows == 0 then return c:centerMessage(_("No suggestions")) end
        app:rowsPage(c, v, rows, Kit.contentTop() + px(10))
    end,
}

local CHIP_H, CHIP_GAP, CHIP_PAD, CHIP_FONT = 72, 16, 28, 30

--- Lays out a section's chips from y; returns the chip boxes and the height.
local function layoutChips(c, chips, y)
    local x0, maxx = px(Kit.MARGIN), Kit.W - px(Kit.MARGIN)
    local x, boxes = x0, {}
    for _i, ch in ipairs(chips) do
        local w = math.min(maxx - x0, c:textWidth(ch.label, CHIP_FONT, false) + 2 * px(CHIP_PAD))
        if x > x0 and x + w > maxx then x, y = x0, y + px(CHIP_H + CHIP_GAP) end
        table.insert(boxes, { x = x, y = y, w = w, chip = ch })
        x = x + w + px(CHIP_GAP)
    end
    return boxes, y + px(CHIP_H)
end

local function sectionHeight(c, sec)
    if sec.toggle then return px(120) end
    local _boxes, bottom = layoutChips(c, sec.chips, 0)
    return px(70) + bottom + px(34)
end

V.filters = {
    load = function(app, v)
        app.fetchInto(v, "facets", "facets", { query = v.query })
    end,
    draw = function(app, c, v)
        app:header(c, _("Filters"))
        if app:pending(c, v) then return end
        local sections = Util.filterSections(v.facets)
        local top = Kit.contentTop() + px(10)
        local barY = Kit.contentBottom() - px(110)
        -- Whole sections to a page.
        local starts = Util.pageStarts(#sections, top, barY - px(10), function(i) return sectionHeight(c, sections[i]) end)
        local from, to = app:sliceStarts(v, starts, #sections)
        local x, bw = px(Kit.MARGIN), Kit.W - 2 * px(Kit.MARGIN)
        local y = top
        for i = from, to do
            local sec = sections[i]
            local id = sec.id
            if sec.toggle then
                local on = app.filters[id] and app.filters[id][sec.key]
                local sw, sh = px(110), px(60)
                local sx, sy = x + bw - sw, y + px(30)
                c:text(x, y + px(38), sec.label, 32, false, 0, bw - sw - px(30), 1)
                if on then
                    c:fillRound(sx, sy, sw, sh, math.floor(sh / 2), 0)
                    c:fillRound(sx + sw - sh + px(8), sy + px(8), sh - px(16), sh - px(16), math.floor((sh - px(16)) / 2), 1)
                else
                    c:strokeRound(sx, sy, sw, sh, math.floor(sh / 2), px(2), 0)
                    c:fillRound(sx + px(8), sy + px(8), sh - px(16), sh - px(16), math.floor((sh - px(16)) / 2), 0.6)
                end
                local key = sec.key
                c:hit(0, y, Kit.W, px(120), function()
                    app.filters[id] = app.filters[id] or {}
                    app.filters[id][key] = (not on) or nil
                    app:refresh()
                end)
                y = y + px(120)
            else
                c:text(x, y + px(24), sec.label, 28, false, 0.4, bw, 1)
                local boxes, bottom = layoutChips(c, sec.chips, y + px(70))
                for _j, b in ipairs(boxes) do
                    local key = b.chip.key
                    local chosen = app.filters[id] and app.filters[id][key]
                    if chosen then c:fillRound(b.x, b.y, b.w, px(CHIP_H), px(14), 0)
                    else c:strokeRound(b.x, b.y, b.w, px(CHIP_H), px(14), px(2), 0) end
                    c:text(b.x + px(CHIP_PAD), b.y + px(14), b.chip.label, CHIP_FONT, false, chosen and 1 or 0,
                        b.w - 2 * px(CHIP_PAD), 1)
                    c:hit(b.x, b.y - px(6), b.w, px(CHIP_H + 12), function()
                        app.filters[id] = app.filters[id] or {}
                        app.filters[id][key] = (not chosen) or nil
                        app:refresh()
                    end)
                end
                y = bottom + px(34)
            end
            if i < to then c:rule(x, y - px(2), bw, 0.85) end
        end
        -- Clear and Show results, always in the same place.
        local half = math.floor((bw - px(20)) / 2)
        c:button(x, barY, half, px(100), _("Clear"), false, function()
            app.filters = {}
            app:refresh()
        end, app:filterCount() > 0)
        c:button(x + half + px(20), barY, half, px(100), _("Show results"), true, function()
            app:search(v.query, v.type)
        end)
        app:pager(c, v)
    end,
}

return V
