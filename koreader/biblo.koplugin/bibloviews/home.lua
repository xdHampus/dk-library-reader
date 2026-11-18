--[[--
The Home tab: the front page's shelves, the always-available titles and the
categories; a category's shelves, a whole shelf, and related lists.
]]

local _ = require("bibloi18n")
local T = require("ffi/util").template

local Kit = require("biblokit")
local Util = require("bibloutil")
local px = Kit.px

local V = {}

local SECTIONS = { -- i18n: label
    { id = "discover", label = "Discover" },
    { id = "always", label = "Always available" },
    { id = "categories", label = "Categories" },
}

--- Shelves of covers: a title, "See all", and a row of same-height covers.
local function drawShelves(app, c, v, shelves, top)
    -- The Kindle app's 196 x 290 covers, made smaller when that is what it
    -- takes to fit three shelves on a page.
    local room = Kit.contentBottom() - top
    local coverH = math.min(px(290), math.floor(room / 3) - px(100 + Kit.CAPTION))
    local shelfH = px(60) + coverH + px(40 + Kit.CAPTION)
    local per = math.max(1, math.floor(room / shelfH))
    local y = top
    local from, to = app:slice(v, #shelves, per)
    for i = from, to do
        local sh = shelves[i]
        local more = T(_("See all (%1)"), #sh.items)
        local mw = c:textWidth(more, 28, false)
        c:text(px(Kit.MARGIN), y, sh.title, 38, true, 0, Kit.W - 2 * px(Kit.MARGIN) - mw - px(30), 1)
        c:text(Kit.W - px(Kit.MARGIN) - mw, y + px(8), more, 28, false, 0.35)
        c:hit(Kit.W - px(Kit.MARGIN) - mw - px(20), y - px(10), mw + px(40), px(60), function()
            app:show("shelf", { title = sh.title, items = sh.items })
        end)
        y = y + px(60)
        c:coverStrip(sh.items, px(Kit.MARGIN), y, coverH, px(24), function(b) app:openTitle(b) end)
        y = y + coverH + px(40 + Kit.CAPTION)
    end
    app:pager(c, v)
end

local TILE_GREYS = { 0.88, 0.80, 0.92, 0.84, 0.76 }

--- The categories as tiles, like the app: rows of two, every third row one
--- wide tile; shades of grey instead of the app's colours.
local function drawCategoryTiles(app, c, v, cats, top)
    local x, bw = px(Kit.MARGIN), Kit.W - 2 * px(Kit.MARGIN)
    local gap, th = px(30), px(240)
    local half = math.floor((bw - gap) / 2)
    -- Rows: {first index, count}, in the pattern 2, 2, 1.
    local rows, i, n = {}, 1, 0
    while i <= #cats do
        local count = (n % 3 == 2) and 1 or math.min(2, #cats - i + 1)
        table.insert(rows, { i, count })
        i, n = i + count, n + 1
    end
    local per = math.max(1, math.floor((Kit.contentBottom() - top + gap) / (th + gap)))
    local y = top
    local from, to = app:slice(v, #rows, per)
    for r = from, to do
        local first, count = rows[r][1], rows[r][2]
        for k = 0, count - 1 do
            local idx = first + k
            local cat = cats[idx]
            local tx = x + k * (half + gap)
            local tw = count == 1 and bw or half
            c:fillRound(tx, y, tw, th, px(24), TILE_GREYS[(idx - 1) % #TILE_GREYS + 1])
            -- The label sits at the bottom-left, growing upwards.
            local lh = math.floor(38 * 1.3 * Kit.s + 0.5)
            local tb_lines = c:textWidth(cat.title, 38, true) > tw - px(64) and 2 or 1
            local grey = TILE_GREYS[(idx - 1) % #TILE_GREYS + 1]
            c:text(tx + px(32), y + th - px(32) - tb_lines * lh, cat.title, 38, true, 0, tw - px(64), 2, nil, grey)
            c:hit(tx, y, tw, th, function() app:show("category", { id = cat.id, title = cat.title }) end)
        end
        y = y + th + gap
    end
    app:pager(c, v)
end

V.home = {
    load = function(app, v)
        v.section = v.section or "discover"
        if v.section == "categories" then
            app.fetchInto(v, "categories", "categories")
        else
            app.fetchInto(v, "shelves", v.section == "always" and "always_loanable" or "front_page", { max = 10 }, "shelves")
        end
    end,
    draw = function(app, c, v)
        app:header(c, _("Biblo"))
        local items = {}
        for _i, s in ipairs(SECTIONS) do table.insert(items, { id = s.id, label = _(s.label) }) end
        local y = c:textTabs(Kit.contentTop() + px(24), items, v.section, function(id)
            app.home_section = id
            v.section, v.page = id, 1
            app:load(v)
        end)
        if app:pending(c, v) then return end
        if v.section == "categories" then return drawCategoryTiles(app, c, v, v.categories or {}, y + px(30)) end
        if not v.shelves or #v.shelves == 0 then return c:centerMessage(_("Nothing on this page right now.")) end
        drawShelves(app, c, v, v.shelves, y + px(30))
    end,
}

V.category = {
    load = function(app, v)
        app.fetchInto(v, "shelves", "category", { id = v.id, max = 12 }, "shelves")
    end,
    draw = function(app, c, v)
        app:header(c, v.title)
        if app:pending(c, v) then return end
        if not v.shelves or #v.shelves == 0 then return c:centerMessage(_("Nothing in this category yet")) end
        drawShelves(app, c, v, v.shelves, Kit.contentTop() + px(30))
    end,
}

V.shelf = {
    draw = function(app, c, v)
        app:header(c, v.title)
        if #v.items == 0 then return c:centerMessage(_("Nothing here.")) end
        app:bookList(c, v, v.items, Kit.contentTop() + px(10), Util.searchDetail, nil, true)
    end,
}

V.related = {
    load = function(app, v)
        app.fetchInto(v, "items", "related", { url = v.url })
    end,
    draw = function(app, c, v)
        app:header(c, v.title)
        if app:pending(c, v) then return end
        if not v.items or #v.items == 0 then return c:centerMessage(_("Nothing here.")) end
        app:bookList(c, v, v.items, Kit.contentTop() + px(10), Util.searchDetail, nil, true)
    end,
}

return V
