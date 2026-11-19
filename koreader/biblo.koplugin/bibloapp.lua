--[[--
Biblo inside KOReader: navigation, screens and actions.

One full-screen widget (biblokit's Screen) shows the current view; views are
plain tables { name, tab, page, ... } kept on a stack, so Back returns to
exactly where you were. Each view has a `load` (talks to libbiblo through
BibloApi, may be slow) and a `draw` (paints through the kit's canvas, fast).
The layout and sizes are the Kindle app's (kindle/src/main.cpp), so the two
look and behave alike.
]]

local ConfirmBox = require("ui/widget/confirmbox")
local ImageViewer = require("ui/widget/imageviewer")
local InfoMessage = require("ui/widget/infomessage")
local InputDialog = require("ui/widget/inputdialog")
local MultiInputDialog = require("ui/widget/multiinputdialog")
local NetworkMgr = require("ui/network/manager")
local UIManager = require("ui/uimanager")
local logger = require("logger")
local _ = require("bibloi18n")
local T = require("ffi/util").template

local BibloApi = require("bibloapi")
local BibloCovers = require("biblocovers")
local I18n = require("bibloi18n")
local Kit = require("biblokit")
local px = Kit.px

local App = {}
App.__index = App

local SETTING_EBOOKS_ONLY = "biblo_ebooks_only"
local EBOOK_FACET, EBOOK_VALUE = "materialTypesGeneral", "e-bøger"
local PAGE_SIZE = 20  -- libbiblo's page; the offline snapshot is recorded at it

local V = {}  -- view name -> { load = fn(app, v), draw = fn(app, c, v), turn = fn? }

---------------------------------------------------------------------- helpers

local function notice(text, timeout)
    UIManager:show(InfoMessage:new{ text = text, timeout = timeout })
end

local function ebooksOnly()
    local v = G_reader_settings:readSetting(SETTING_EBOOKS_ONLY)
    if v == nil then return true end
    return v
end

local function formatLabel(f)
    if f == "ebook" then return _("E-book") end
    if f == "audiobook" then return _("Audiobook") end
    if f == "podcast" then return _("Podcast") end
    return nil
end

local function formatList(w)
    local out = {}
    for _i, f in ipairs(w.formats or { w.format }) do
        local l = formatLabel(f)
        if l then table.insert(out, l) end
    end
    return table.concat(out, " · ")
end

local function hasEbook(w)
    for _i, f in ipairs(w.formats or {}) do if f == "ebook" then return true end end
    for _i, r in ipairs(w.records or {}) do if r.format == "ebook" then return true end end
    return w.format == "ebook"
end

local function ebookAvailability(w)
    for _i, a in ipairs(w.availability or {}) do
        if a.format == "ebook" then return a end
    end
    return nil
end

local function searchDetail(w)
    local bits = {}
    if w.year and w.year ~= "" then table.insert(bits, tostring(w.year)) end
    local f = formatList(w)
    if f ~= "" then table.insert(bits, f) end
    if w.blue then table.insert(bits, _("Always available")) end
    return table.concat(bits, " · ")
end

local function date(t, with_year) return BibloApi.formatDate(t, with_year) end

local function firstName(name)
    return name and (name:match("^(%S+)") or name) or ""
end

--- The first-name owner prefix on a shared device ("Anne · "), else "".
local function who(item, shared)
    local o = shared and BibloApi.ownerName(item)
    return o and (o .. " · ") or ""
end

---------------------------------------------------------------------- the app

local TABS = {
    { id = "home", icon = "home" },
    { id = "search", icon = "search" },
    { id = "loans", icon = "book" },
    { id = "account", icon = "person" },
}
local TAB_LABEL = { home = "Home", search = "Search", loans = "My Loans", account = "Account" }
local ROOT = { home = "home", search = "search", loans = "loans", account = "account" }

function App.new(on_close)
    local self = setmetatable({}, App)
    self.stack = {}
    self.on_close = on_close
    self.filters = {}
    self.screen = Kit.Screen:new{ app = self }
    self.view = { name = "home", tab = "home", page = 1, section = "discover" }
    return self
end

function App:open()
    App.instance = self
    UIManager:show(self.screen)
    self:load(self.view)
end

function App:close()
    if App.instance == self then App.instance = nil end
    UIManager:close(self.screen)
    BibloCovers:releaseThumbnails()
    if self.on_close then self.on_close() end
end

function App:refresh(mode)
    if self.screen.shown then UIManager:setDirty(self.screen, mode or "ui") end
end

function App:load(v)
    local spec = V[v.name]
    v.page = v.page or 1
    if not spec.load then return self:refresh() end
    v.loading, v.error = true, nil
    self:refresh()
    UIManager:scheduleIn(0.05, function()
        local ok, err = pcall(spec.load, self, v)
        if not ok then
            logger.err("Biblo: loading", v.name, "failed:", err)
            v.error = tostring(err)
        end
        v.loading = false
        if v == self.view then self:refresh() end
    end)
end

--- Opens a view on top of the current one.
function App:show(name, args)
    local v = args or {}
    v.name, v.page = name, 1
    v.tab = v.tab or self.view.tab
    table.insert(self.stack, self.view)
    self.view = v
    self:load(v)
end

function App:back()
    if self.panel then self.panel = nil return self:refresh() end
    local prev = table.remove(self.stack)
    if not prev then
        if self.view.name ~= "home" then return self:goTab("home") end
        return self:close()
    end
    self.view = prev
    if prev.stale then prev.stale = nil return self:load(prev) end
    self:refresh()
end

function App:goTab(id)
    self.panel = nil
    self.stack = {}
    self.view = { name = ROOT[id], tab = id, page = 1, section = id == "home" and (self.home_section or "discover") or nil,
                  reservations = id == "loans" and self.loans_reservations or nil }
    self:load(self.view)
end

--- After a borrow, return, renew...: everything below may show old data.
function App:markStale()
    for _i, v in ipairs(self.stack) do v.stale = true end
end

function App:reload() self:load(self.view) end

function App:turnPage(d)
    local v = self.view
    local spec = V[v.name]
    if spec.turn and spec.turn(self, v, d) then return end
    if not v.pages or v.pages <= 1 then return end
    local p = math.max(1, math.min(v.pages, v.page + d))
    if p ~= v.page then
        v.page = p
        self:refresh("partial")
    end
end

function App:openPanel(p)
    self.panel = p
    self:refresh()
end

function App:draw(c)
    local v = self.view
    V[v.name].draw(self, c, v)
    if not V[v.name].noTabs then
        local tabs = {}
        for _i, t in ipairs(TABS) do
            table.insert(tabs, { id = t.id, icon = t.icon, label = _(TAB_LABEL[t.id]) })
        end
        c:tabs(tabs, v.tab, function(id) self:goTab(id) end)
    end
    if self.panel then
        c:panel(self.panel, function() self.panel = nil self:refresh() end,
            V[v.name].noTabs and Kit.H or Kit.H - px(Kit.NAV))
    end
end

--- Header: a back arrow when there is somewhere to go back to, a close
--- button on the tabs' own pages.
function App:header(c, title)
    local root = #self.stack == 0
    c:header(title, (not root) and function() self:back() end or nil,
        root and function() self:close() end or nil)
end

function App:pager(c, v)
    c:pager(v.page, v.pages or 1, T(_("Page %1 of %2"), v.page, v.pages or 1), function(d) self:turnPage(d) end)
end

function App:clampPage(v, pages)
    v.pages = math.max(1, pages)
    v.page = math.max(1, math.min(v.page or 1, v.pages))
end

--- A paged list of book rows below `top`. `total`: how many there are in
--- all, when only some are loaded (search); the pager counts those pages.
function App:bookList(c, v, list, top, detail, action, compact, total)
    local rowH = compact and Kit.ROW_COMPACT or Kit.ROW
    local per = math.max(1, math.floor((Kit.contentBottom() - top) / px(rowH + 2)))
    self:clampPage(v, math.ceil(#list / per))
    local y = top
    for i = (v.page - 1) * per + 1, math.min(#list, v.page * per) do
        local b = list[i]
        local label, fn
        if action then label, fn = action(b) end
        y = y + c:bookRow(b, y, detail and detail(b) or "", label, fn, function() self:openTitle(b) end, compact)
    end
    local shown = v.pages
    if total and total > #list then shown = math.max(shown, math.ceil(total / per)) end
    c:pager(v.page, shown, T(_("Page %1 of %2"), v.page, shown), function(d) self:turnPage(d) end)
end

--- Settings-style rows below `top`, paged.
function App:rowsPage(c, v, rows, top)
    local starts = Kit.pageRows(rows, top)
    self:clampPage(v, #starts)
    local from = starts[v.page]
    local to = starts[v.page + 1] and (starts[v.page + 1] - 1) or #rows
    if #rows > 0 then c:rows(rows, from, to, top) end
    self:pager(c, v)
end

--- Loading / error placeholder; true when the view has nothing to draw yet.
function App:pending(c, v)
    if v.loading then c:centerMessage(_("Loading…")) return true end
    if v.error then c:centerMessage(v.error) return true end
    return false
end

function App:openTitle(item)
    self:show("title", { id = item.workId or item.id, seed = item })
end

---------------------------------------------------------------------- home

local SECTIONS = {
    { id = "discover", label = "Discover" },
    { id = "always", label = "Always available" },
    { id = "categories", label = "Categories" },
}

--- Text tabs with an underline, like the Kindle library's filters.
local function textTabs(c, y, items, active, onPick, right)
    local x = px(Kit.MARGIN)
    for _i, t in ipairs(items) do
        local sel = t.id == active
        local w = c:textWidth(t.label, 32, sel)
        c:text(x, y, t.label, 32, sel, sel and 0 or 0.35)
        if sel then c:rect(x, y + px(52), w, px(5), 0) end
        local id = t.id
        c:hit(x - px(20), y - px(20), w + px(40), px(90), function() onPick(id) end)
        x = x + w + px(56)
    end
    if right then
        local room = Kit.W - px(Kit.MARGIN) - x
        local rw = math.min(c:textWidth(right.label, 28, false), room)
        if rw > px(80) then
            c:text(Kit.W - px(Kit.MARGIN) - rw, y + px(4), right.label, 28, false, 0.35, rw, 1)
            c:hit(Kit.W - px(Kit.MARGIN) - rw - px(20), y - px(20), rw + px(40), px(90), right.fn)
        end
    end
    y = y + px(80)
    c:rule(0, y, Kit.W, 0.85)
    return y
end

--- Shelves of covers: a title, "See all", and a row of same-height covers.
local function drawShelves(app, c, v, shelves, top)
    -- The Kindle app's 196 x 290 covers, made smaller when that is what it
    -- takes to fit three shelves on a page.
    local room = Kit.contentBottom() - top
    local coverH = math.min(px(290), math.floor(room / 3) - px(100 + Kit.CAPTION))
    local shelfH = px(60) + coverH + px(40 + Kit.CAPTION)
    local per = math.max(1, math.floor(room / shelfH))
    app:clampPage(v, math.ceil(#shelves / per))
    local y = top
    for i = (v.page - 1) * per + 1, math.min(#shelves, v.page * per) do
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
    app:clampPage(v, math.ceil(#rows / per))
    local y = top
    for r = (v.page - 1) * per + 1, math.min(#rows, v.page * per) do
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
            local cats, err = BibloApi:call("categories")
            v.categories, v.error = cats, (not cats) and err or nil
        else
            local page, err = BibloApi:call(v.section == "always" and "always_loanable" or "front_page", { max = 10 })
            v.shelves, v.error = page and page.shelves or nil, (not page) and err or nil
        end
    end,
    draw = function(app, c, v)
        app:header(c, _("Biblo"))
        local items = {}
        for _i, s in ipairs(SECTIONS) do table.insert(items, { id = s.id, label = _(s.label) }) end
        local y = textTabs(c, Kit.contentTop() + px(24), items, v.section, function(id)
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
        local page, err = BibloApi:call("category", { id = v.id, max = 12 })
        v.shelves, v.error = page and page.shelves or nil, (not page) and err or nil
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
        app:bookList(c, v, v.items, Kit.contentTop() + px(10), searchDetail, nil, true)
    end,
}

V.related = {
    load = function(app, v)
        local works, err = BibloApi:call("related", { url = v.url })
        v.items, v.error = works, (not works) and err or nil
    end,
    draw = function(app, c, v)
        app:header(c, v.title)
        if app:pending(c, v) then return end
        if not v.items or #v.items == 0 then return c:centerMessage(_("Nothing here.")) end
        app:bookList(c, v, v.items, Kit.contentTop() + px(10), searchDetail, nil, true)
    end,
}

---------------------------------------------------------------------- search

function App:activeFilters()
    local filters = {}
    for id, keys in pairs(self.filters or {}) do
        local list = {}
        for key, on in pairs(keys) do if on then table.insert(list, key) end end
        if #list > 0 then filters[id] = list end
    end
    if ebooksOnly() then
        filters[EBOOK_FACET] = filters[EBOOK_FACET] or {}
        local present = false
        for _i, k in ipairs(filters[EBOOK_FACET]) do if k == EBOOK_VALUE then present = true end end
        if not present then table.insert(filters[EBOOK_FACET], EBOOK_VALUE) end
    end
    return filters
end

function App:filterCount()
    local n = 0
    for _id, keys in pairs(self.filters or {}) do
        for _k, on in pairs(keys) do if on then n = n + 1 end end
    end
    return n
end

--- Runs a search into the Search tab's root view.
--- `kind` is the search type a suggestion chose (creator, subject, title);
--- nil searches everything.
function App:search(query, kind)
    if not query or query == "" then return end
    if self.filters_for ~= query then self.filters = {} self.filters_for = query end
    self.stack = {}
    self.view = { name = "search", tab = "search", page = 1, query = query, type = kind }
    self:load(self.view)
end

local SUGGEST_ROWS, SUGGEST_ROW = 6, 84
local KINDS = { author = "Author", subject = "Subject", title = "Title" }

--- The search box, with suggestions under the text as you type (the Biblo
--- app's autocomplete): they are asked for once typing pauses, and tapping
--- one runs that search (an author search for an author, and so on).
function App:askSearch(prefill)
    local dialog, box
    local items, asked_for = {}, nil
    local width = math.floor(Kit.W * 0.9)
    box = Kit.Painted:new{
        width = width - 2 * px(20), height = px(SUGGEST_ROWS * SUGGEST_ROW),
        draw = function(c, w, h)
            local y = 0
            for i = 1, math.min(#items, SUGGEST_ROWS) do
                local s = items[i]
                local kind = KINDS[s.kind] and _(KINDS[s.kind]) or ""
                local kw = c:textWidth(kind, 24, false)
                c:icon("search", px(10), y + px(24), px(36))
                c:text(px(64), y + px(22), s.label or s.title or "", 30, false, 0, w - px(90) - kw, 1)
                c:text(w - px(10) - kw, y + px(28), kind, 24, false, 0.45)
                c:hit(0, y, w, px(SUGGEST_ROW), function()
                    UIManager:close(dialog)
                    self:search(s.query, s.type)
                end)
                y = y + px(SUGGEST_ROW)
                c:rule(px(10), y - 1, w - px(20), 0.88)
            end
        end,
    }
    local function ask()
        if not UIManager:isWidgetShown(dialog) then return end
        local text = dialog:getInputText()
        if text == asked_for then return end
        asked_for = text
        if #text < 2 then items = {} box:repaint() return end
        local list, err = BibloApi:call("suggest", { query = text })
        logger.dbg("Biblo: suggest", text, type(list) == "table" and #list or err)
        if dialog:getInputText() ~= text then return end  -- typed on meanwhile
        items = type(list) == "table" and list or {}
        box:repaint()
    end
    dialog = InputDialog:new{
        title = _("Search Biblo"),
        input = prefill or "",
        input_hint = _("Title, author or subject"),
        width = width,
        edited_callback = function()
            UIManager:unschedule(ask)
            UIManager:scheduleIn(0.5, ask)
        end,
        buttons = { {
            { text = _("Cancel"), id = "close", callback = function() UIManager:close(dialog) end },
            { text = _("Search"), is_enter_default = true, callback = function()
                local q = dialog:getInputText()
                UIManager:close(dialog)
                self:search(q)
            end },
        } },
    }
    box.show_parent = dialog
    dialog:addWidget(box)
    UIManager:show(dialog)
    dialog:onShowKeyboard()
    self.search_ask = ask  -- for the screenshot demo
    self.search_dialog = dialog
    self.search_box = box
end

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
            local page = BibloApi:call("search",
                { query = v.query, type = v.type, offset = #v.results, limit = PAGE_SIZE, filters = app:activeFilters() })
            for _i, w in ipairs(page and page.items or {}) do table.insert(v.results, w) end
            if page and #(page.items or {}) > 0 then v.page = v.page + 1 end
            app:refresh("partial")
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
        cx = cx + c:toggleChip(cx, y, ebooksOnly() and _("✓ E-books only") or _("E-books only"), ebooksOnly(), function()
            G_reader_settings:saveSetting(SETTING_EBOOKS_ONLY, not ebooksOnly())
            if v.query then app:load(v) else app:refresh() end
        end) + px(20)
        local nf = app:filterCount()
        cx = cx + c:toggleChip(cx, y, nf > 0 and T(_("Filters (%1)"), nf) or _("Filters"), nf > 0, function()
            if not v.query then return notice(_("Search first, then narrow the results."), 2) end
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
        app:bookList(c, v, v.results, y, searchDetail, nil, true, v.total)
    end,
}

V.suggest = {
    load = function(app, v)
        local list, err = BibloApi:call("suggest", { query = v.query })
        v.items, v.error = list, (not list) and err or nil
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

-- The catalogue names facets in Danish; in English the common ones get
-- English labels, in Danish the catalogue's own names stand.
local FACET_NAMES = {
    canAlwaysBeLoaned = "Always available", childrenOrAdults = "Children or adults",
    creators = "Author", fictionNonfiction = "Fiction or non-fiction", genreAndForm = "Genre",
    mainLanguages = "Language", subjects = "Subjects", year = "Year published", age = "Age",
}
local FACET_TERMS = { FICTION = "Fiction", NONFICTION = "Non-fiction", ["til voksne"] = "For adults", ["til børn"] = "For children" }
-- The app's order; facets not listed here are left out.
local FACET_ORDER = { "canAlwaysBeLoaned", "childrenOrAdults", "fictionNonfiction", "age", "genreAndForm",
                      "mainLanguages", "creators", "subjects", "year" }
local MAX_CHIPS = 8

--- "george orwell" -> "George Orwell" (UTF-8 aware for the first letters).
local function titleCase(str)
    return (str:gsub("(%S+)", function(word)
        local first, rest = word:match("^([%z\1-\127\194-\244][\128-\191]*)(.*)$")
        return first and (Kit.upper(first) .. rest) or word
    end))
end
local function sentenceCase(str)
    local first, rest = str:match("^([%z\1-\127\194-\244][\128-\191]*)(.*)$")
    return first and (Kit.upper(first) .. rest) or str
end

--- The filters as sections: a toggle for "always available", chips for the rest.
local function filterSections(app, facets)
    local by_id = {}
    for _i, f in ipairs(facets or {}) do by_id[f.id] = f end
    local sections = {}
    for _i, id in ipairs(FACET_ORDER) do
        local f = by_id[id]
        if f and #(f.values or {}) > 0 then
            local name = FACET_NAMES[id] and _(FACET_NAMES[id]) or f.name
            if id == "canAlwaysBeLoaned" then
                for _j, val in ipairs(f.values) do
                    if val.key == "true" then
                        table.insert(sections, { toggle = true, label = _("Only titles that are always available"),
                                                 id = id, key = val.key })
                    end
                end
            else
                local chips, seen = {}, {}
                local values = f.values
                if id == "age" then  -- "for 9 år" before "for 10 år"
                    values = {}
                    for _j, val in ipairs(f.values) do table.insert(values, val) end
                    table.sort(values, function(p, q)
                        return (tonumber((p.key or ""):match("%d+")) or 0) < (tonumber((q.key or ""):match("%d+")) or 0)
                    end)
                end
                for _j, val in ipairs(values) do
                    local key, term = val.key, (val.term ~= "" and val.term or val.key)
                    local dup = (term or ""):lower()
                    if key ~= "NOT_SPECIFIED" and not seen[dup] and #chips < MAX_CHIPS then
                        seen[dup] = true
                        if FACET_TERMS[key] then term = _(FACET_TERMS[key])
                        elseif id == "age" and _("Age") ~= "Alder" then
                            term = term:gsub("^for (%d+) år$", "Age %1")
                        elseif id == "creators" then term = titleCase(term)
                        else term = sentenceCase(term) end
                        table.insert(chips, { label = term, key = key })
                    end
                end
                if #chips > 0 then table.insert(sections, { label = name, id = id, chips = chips }) end
            end
        end
    end
    return sections
end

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
        local facets, err = BibloApi:call("facets", { query = v.query })
        v.facets, v.error = facets, (not facets) and err or nil
    end,
    draw = function(app, c, v)
        app:header(c, _("Filters"))
        if app:pending(c, v) then return end
        local sections = filterSections(app, v.facets)
        local top = Kit.contentTop() + px(10)
        local barY = Kit.contentBottom() - px(110)
        -- Whole sections to a page.
        local starts, y = { 1 }, top
        for i, sec in ipairs(sections) do
            local h = sectionHeight(c, sec)
            if y + h > barY - px(10) and i > starts[#starts] then table.insert(starts, i) y = top end
            y = y + h
        end
        app:clampPage(v, #starts)
        local from = starts[v.page]
        local to = starts[v.page + 1] and starts[v.page + 1] - 1 or #sections
        local x, bw = px(Kit.MARGIN), Kit.W - 2 * px(Kit.MARGIN)
        y = top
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

---------------------------------------------------------------------- title

function App:needSignIn()
    self:openPanel{
        title = _("Sign in first"),
        body = _("Sign in on the Account tab to borrow, reserve or keep a want-to-read list."),
        buttons = { { label = _("Sign in"), fn = function() self:goTab("account") end }, { label = _("Cancel") } },
    }
end

--- After anything that changes the patron's state: reload this view, and
--- everything underneath when Back reaches it.
function App:changed(message)
    self:markStale()
    if message then notice(message, 2) end
    self:reload()
end

--- On a shared device, ask whose card; with one person, just go.
function App:chooseAccount(title, callback)
    local accounts = BibloApi:accounts()
    if #accounts <= 1 then return callback(nil) end
    local options = {}
    for _i, acc in ipairs(accounts) do
        local info = BibloApi:call("account", { account = acc.id })
        local sub
        for _j, q in ipairs(info and info.quotas or {}) do
            if q.kind == "ebook" then sub = T(_("%1 of %2 loans used"), q.used, q.max) end
        end
        table.insert(options, { label = acc.name ~= "" and acc.name or acc.card, sub = sub,
                                fn = function() callback(acc.id) end })
    end
    self:openPanel{ title = title, options = options, buttons = { { label = _("Cancel") } } }
end

function App:showLoanRules(account_id)
    local info = BibloApi:signedIn() and BibloApi:call("account", { account = account_id }) or nil
    local ebooks, audio, days, blue_max = 4, 4, 30, 30
    for _i, q in ipairs(info and info.quotas or {}) do
        if q.kind == "ebook" and q.max then ebooks = q.max end
        if q.kind == "audiobook" and q.max then audio = q.max end
    end
    if info then days, blue_max = info.loanDays or days, info.blueMax or blue_max end
    self:openPanel{
        title = _("How loans work"),
        body = T(_([[You can borrow up to %1 e-books and %2 audiobooks at a time.

A loan runs for %3 days and ends by itself: there is nothing to hand back. When it ends, the slot is free again.

Some titles are always available ("Bøger, du altid kan låne"). They don't count toward your loans, but you can have at most %4 of them at once.

If every copy of a title is out, reserve it. When it's your turn it is ready to borrow for a few days.]]),
            ebooks, audio, days, blue_max),
        buttons = { { label = _("OK") } },
    }
end

function App:borrow(work)
    if not BibloApi:signedIn() then return self:needSignIn() end
    self:chooseAccount(T(_("Borrow “%1” on whose card?"), work.title), function(account)
        self:borrowAs(work, account)
    end)
end

function App:borrowAs(work, account)
    local quota_line
    if work.blue then
        quota_line = _("This title is always available and does not count toward your loans.")
    else
        local info = BibloApi:call("account", { account = account })
        for _i, q in ipairs(info and info.quotas or {}) do
            if q.kind == "ebook" and q.max and q.max > 0 then
                if q.used >= q.max then
                    return self:openPanel{
                        title = _("No loans left"),
                        body = T(_("All %1 e-book loans on this card are in use. One frees up when a loan ends or is returned."), q.max),
                        buttons = { { label = _("How loans work"), fn = function() self:showLoanRules(account) end },
                                    { label = _("Close") } },
                    }
                end
                quota_line = T(_("This uses e-book loan %1 of %2."), q.used + 1, q.max)
            end
        end
    end
    local function go()
        NetworkMgr:runWhenOnline(function()
            local loan, err = BibloApi:call("borrow", { id = work.id, account = account })
            if not loan then return notice(T(_("Could not borrow “%1”:\n%2"), work.title, err)) end
            self:changed(T(_("Borrowed “%1” until %2."), work.title, date(loan.dueDate)))
        end)
    end
    -- On a shared device the person was just chosen; one confirmation is enough.
    if account then return go() end
    self:openPanel{
        title = T(_("Borrow “%1”?"), work.title),
        body = quota_line,
        buttons = { { label = _("Borrow"), fn = go }, { label = _("Cancel") } },
    }
end

function App:reserve(work)
    if not BibloApi:signedIn() then return self:needSignIn() end
    self:chooseAccount(T(_("Reserve “%1” on whose card?"), work.title), function(account)
        NetworkMgr:runWhenOnline(function()
            local res, err = BibloApi:call("reserve", { id = work.id, account = account })
            if not res then return notice(T(_("Could not reserve “%1”:\n%2"), work.title, err)) end
            self:changed(T(_("Reserved “%1”. You'll get it when a copy is free."), work.title))
        end)
    end)
end

function App:cancelReservation(title, r)
    self:openPanel{
        title = _("Cancel reservation"),
        body = T(_("Cancel your reservation of “%1”? It goes to the next in the queue."), title),
        buttons = { { label = _("Cancel reservation"), fn = function()
            local ok, e = BibloApi:call("cancel_reservation",
                { reservationId = r.reservationId, account = r.account and r.account.id or nil })
            if not ok then return notice(e) end
            self:changed()
        end }, { label = _("Keep it") } },
    }
end

function App:convertReservation(r, title)
    self:openPanel{
        title = T(_("Borrow “%1”?"), title or r.title),
        body = _("Your reservation becomes a loan."),
        buttons = { { label = _("Borrow"), fn = function()
            NetworkMgr:runWhenOnline(function()
                local loan, err = BibloApi:call("convert_reservation",
                    { reservationId = r.reservationId, account = r.account and r.account.id or nil })
                if not loan then return notice(T(_("Could not borrow it:\n%1"), err)) end
                self:changed(loan.dueDate and T(_("Borrowed “%1” until %2."), loan.title or title, date(loan.dueDate))
                    or _("Borrowed."))
            end)
        end }, { label = _("Cancel") } },
    }
end

function App:returnLoan(title, loan)
    self:openPanel{
        title = T(_("Return “%1” now?"), title),
        body = _("It frees up the loan straight away."),
        buttons = { { label = _("Return"), fn = function()
            local ok, err = BibloApi:call("return", { loanId = loan.loanId, account = loan.account and loan.account.id or nil })
            if not ok then return notice(err) end
            self:changed(T(_("Returned “%1”."), title))
        end }, { label = _("Cancel") } },
    }
end

function App:renew(loans)
    local ids, by_account = {}, nil
    for _i, l in ipairs(loans) do
        table.insert(ids, l.loanId)
        by_account = by_account or (l.account and l.account.id)
    end
    NetworkMgr:runWhenOnline(function()
        local renewed, err = BibloApi:call("renew", { loanIds = ids, account = by_account })
        if not renewed then return notice(T(_("Could not renew:\n%1"), err)) end
        if #renewed == 1 then
            self:changed(T(_("Renewed “%1” until %2."), renewed[1].title, date(renewed[1].dueDate)))
        else
            self:changed(T(_("Renewed %1 loans."), #renewed))
        end
    end)
end

function App:toggleFavorite(work)
    if not BibloApi:signedIn() then return self:needSignIn() end
    local ok, e = BibloApi:call("favorite", { id = work.id, on = not work.favorite })
    if not ok then return notice(e) end
    self:changed(not work.favorite and _("Added to your want-to-read list.") or nil)
end

--- The free sample is a plain EPUB: download it and open it in the reader.
function App:readSample(work)
    local wait = InfoMessage:new{ text = _("Downloading the sample…") }
    UIManager:show(wait)
    UIManager:forceRePaint()
    NetworkMgr:runWhenOnline(function()
        local sample, err = BibloApi:call("sample", { id = work.id })
        UIManager:close(wait)
        if not sample then return notice(T(_("Could not get a sample of “%1”:\n%2"), work.title, err)) end
        self:close()
        local ReaderUI = require("apps/reader/readerui")
        ReaderUI:showReader(sample.path)
    end)
end

function App:openOfflineLoan()
    local function open(recheck)
        local book, err, code = BibloApi:call("open_offline_loan", { recheck = recheck })
        if book then return self:showLoanBook(book) end
        if not recheck and code == "reader_recheck" then
            UIManager:show(ConfirmBox:new{
                text = err,
                ok_text = _("Check with Biblo"),
                ok_callback = function() NetworkMgr:runWhenOnline(function() open(true) end) end,
            })
        else
            notice(err)
        end
    end
    open(false)
end

function App:readLoan(loan)
    local wait = InfoMessage:new{ text = _("Downloading the e-book…") }
    UIManager:show(wait)
    UIManager:forceRePaint()
    NetworkMgr:runWhenOnline(function()
        local book, err = BibloApi:call("read_loan", {
            loanId = loan.loanId,
            account = loan.account and loan.account.id or nil,
        })
        UIManager:close(wait)
        if not book then return notice(err) end
        self:showLoanBook(book)
    end)
end

function App:showLoanBook(book)
    local TextViewer = require("ui/widget/textviewer")
    local viewer, finished, check
    local function finish()
        if finished then return end
        finished = true
        UIManager:unschedule(check)
        BibloApi:call("close_loan_reader", { reader = book.reader })
    end
    check = function()
        if finished then return end
        local ok, error = BibloApi:call("loan_reader_status", { reader = book.reader })
        if not ok then
            if viewer then viewer:onClose() else finish() end
            return notice(error)
        end
        UIManager:scheduleIn(1, check)
    end
    local function show(index)
        if finished then return end
        local page, error = BibloApi:call("loan_reader_section", { reader = book.reader, section = index })
        if not page then
            if viewer then viewer:onClose() else finish() end
            return notice(error)
        end
        if viewer then UIManager:close(viewer) end
        local buttons = {{
            { text = _("Prev"), enabled = index > 0, callback = function() show(index - 1) end },
            { text = _("Next"), enabled = index + 1 < book.sections, callback = function() show(index + 1) end },
            { text = _("Back"), callback = function() viewer:onClose() end },
        }}
        if book.canSaveOffline then
            table.insert(buttons, {{ text = _("Save offline"), callback = function()
                local ok, err = BibloApi:call("save_offline_loan", { reader = book.reader })
                notice(ok and _("Saved for offline reading") or err)
            end }})
        end
        viewer = TextViewer:new{
            title = book.title or _("Offline book"),
            text = page.text,
            show_menu = false,
            text_selection_callback = function() end,
            close_callback = finish,
            buttons_table = buttons,
        }
        viewer.onSuspend = function(widget) widget:onClose() end
        UIManager:show(viewer)
    end
    show(0)
    if not finished then UIManager:scheduleIn(1, check) end
end

local function showCover(work)
    NetworkMgr:runWhenOnline(function()
        local bb, err = BibloCovers:fetch(work.cover)
        if not bb then return notice(T(_("Could not load the cover:\n%1"), err)) end
        UIManager:show(ImageViewer:new{
            image = bb, image_disposable = true, fullscreen = true,
            with_title_bar = true, title_text = work.title,
        })
    end)
end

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
        local owner = shared and BibloApi.ownerName(w.loan)
        return owner and T(_("On loan to %1"), owner) or _("On loan"),
            BibloApi.urgency(w.loan.dueDate)
    end
    if w.reservation then
        local r = w.reservation
        if r.status == "ready" then
            return _("Ready to borrow"), (r.readyUntil and r.readyUntil > 0) and T(_("Borrow by %1"), date(r.readyUntil)) or nil
        end
        local owner = shared and BibloApi.ownerName(r)
        local sub = r.queuePosition and T(_("%1 ahead of you in the queue"), r.queuePosition)
            or (r.expectedDate and r.expectedDate > 0) and T(_("Expected around %1"), date(r.expectedDate)) or nil
        return owner and T(_("Reserved by %1"), owner) or _("Reserved"), sub
    end
    local ebook = ebookAvailability(w)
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
        local sample = hasEbook(w) and { _("Read a sample"), function() app:readSample(w) end } or nil
        local ebook = ebookAvailability(w)
        local primary, second
        if w.loan then
            local ret = v.canReturn and { _("Return"), function() app:returnLoan(w.title, w.loan) end } or nil
            if not v.canReturn and w.loan.format == "ebook" then
                primary = { _("Read"), function() app:readLoan(w.loan) end }
                second = w.loan.renewable and { _("Renew"), function() app:renew({ w.loan }) end } or sample
            elseif w.loan.renewable then primary, second = { _("Renew"), function() app:renew({ w.loan }) end }, ret or sample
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
        if w.cover then link(_("View cover full size"), function() showCover(w) end) end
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
        c:hit(cx, y, cw, ch, function() if w.cover then showCover(w) end end)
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
            local l = formatLabel(f)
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
        app:clampPage(v, math.ceil(#recs / per))
        local y = top
        for i = (v.page - 1) * per + 1, math.min(#recs, v.page * per) do
            local r = recs[i]
            local line1 = { formatLabel(r.format) or "" }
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
        app:header(c, formatLabel(r.format) or _("Edition"))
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

---------------------------------------------------------------------- loans

--- E-books, audiobooks and always-available titles: borrowed and left.
local function quotaStrip(c, a, y, width)
    local cols = {}
    for _i, q in ipairs(a.quotas or {}) do
        table.insert(cols, { q.kind == "ebook" and _("E-books") or _("Audiobooks"), q.used or 0, q.max or 0 })
    end
    table.insert(cols, { _("Always available"), a.blueUsed or 0, a.blueMax or 30 })
    local w = math.floor(width / #cols)
    for i, col in ipairs(cols) do
        local x = px(Kit.MARGIN) + (i - 1) * w
        c:text(x, y, Kit.upper(col[1]), 24, true, 0.4, w - px(20), 1)
        c:text(x, y + px(36), T(_("%1 borrowed"), col[2]), 32, true, 0, w - px(20), 1)
        c:text(x, y + px(80), T(_("%1 left of %2"), math.max(0, col[3] - col[2]), col[3]), 26, false, 0.4, w - px(20), 1)
    end
    return px(126)
end

V.loans = {
    load = function(app, v)
        v.signedIn = BibloApi:signedIn()
        if not v.signedIn then return end
        local loans, err = BibloApi:call("loans")
        if not loans then v.error = err return end
        v.loans = loans
        v.list = BibloApi:call("reservations") or {}
        v.account = BibloApi:call("account") or {}
        v.shared = BibloApi:shared()
        local s = BibloApi:session()
        v.canBorrow, v.canReturn = s.canBorrow, s.canReturn
    end,
    draw = function(app, c, v)
        app:header(c, _("My Loans"))
        local cached = BibloApi:call("offline_loan_available")
        local tabY = Kit.contentTop() + px(24)
        if cached and cached.available then
            local width = px(440)
            c:button(math.floor((Kit.W - width) / 2), tabY, width, px(84),
                _("Offline book"), false, function() app:openOfflineLoan() end)
            tabY = tabY + px(102)
        end
        if app:pending(c, v) then return end
        if not v.signedIn then
            c:centerMessage(_("Sign in on the Account tab to see your loans."))
            local w = px(520)
            c:button(math.floor((Kit.W - w) / 2), Kit.contentBottom() - px(200), w, px(100), _("Sign in"), true,
                function() app:goTab("account") end)
            return
        end
        local tabs = {
            { id = "loans", label = T(_("Loans (%1)"), #v.loans) },
            { id = "reservations", label = T(_("Reservations (%1)"), #v.list) },
        }
        local active = v.reservations and "reservations" or "loans"
        local y = textTabs(c, tabY, tabs, active, function(id)
            v.reservations = id == "reservations"
            app.loans_reservations = v.reservations
            v.page = 1
            app:refresh()
        end, { label = _("How loans work"), fn = function() app:showLoanRules() end })
        y = y + px(10)
        local a = v.account

        if not v.reservations then
            if (a.feesOutstanding or 0) > 0 then
                c:banner(y - px(6), T(_("Unpaid fees: %1"), BibloApi.formatKroner(a.feesOutstanding)),
                    _("Pay at your library or in the Biblo app."))
                c:hit(px(Kit.MARGIN), y, Kit.W - 2 * px(Kit.MARGIN), px(130), function() app:show("fees") end)
                y = y + px(140)
            end
            y = y + px(14)
            local renewable = {}
            for _i, l in ipairs(v.loans) do if l.renewable then table.insert(renewable, l) end end
            local stripW = Kit.W - 2 * px(Kit.MARGIN) - (#renewable > 0 and px(250) or 0)
            if #renewable > 0 then
                c:button(Kit.W - px(Kit.MARGIN) - px(230), y + px(22), px(230), px(80), _("Renew all"), false,
                    function() app:renew(renewable) end)
            end
            y = y + quotaStrip(c, a, y, stripW)
            c:rule(0, y, Kit.W, 0.85)
            if #v.loans == 0 then return c:centerMessage(_("No loans right now.\nBorrow a book from Home or Search.")) end
            local action = function(l)
                if not v.canReturn and l.format == "ebook" then return _("Read"), function() app:readLoan(l) end end
                if l.renewable then return _("Renew"), function() app:renew({ l }) end end
                -- Biblo has no early return; only the demo patrons can return here.
                if v.canReturn then return _("Return"), function() app:returnLoan(l.title, l) end end
                return nil
            end
            local detail = function(l)
                local d = who(l, v.shared) .. BibloApi.urgency(l.dueDate)
                if l.blue then d = d .. "\n" .. _("Always available") end
                return d
            end
            return app:bookList(c, v, v.loans, y, detail, action)
        end

        -- Reservations: ready to borrow first, then the queue, each with a header.
        local ready, waiting = {}, {}
        for _i, r in ipairs(v.list) do table.insert(r.status == "ready" and ready or waiting, r) end
        if #v.list == 0 then
            return c:centerMessage(_("No reservations.\nReserve a book that's out, and borrow it when it's your turn."))
        end
        local items = {}
        if #ready > 0 then
            table.insert(items, { header = T(_("Ready to borrow (%1)"), #ready) })
            for _i, r in ipairs(ready) do table.insert(items, { r = r, ready = true }) end
        end
        if #waiting > 0 then
            table.insert(items, { header = T(_("In queue (%1)"), #waiting) })
            for _i, r in ipairs(waiting) do table.insert(items, { r = r }) end
        end
        local top, headerH, rowH = y, px(70), px(Kit.ROW)
        local starts, yy = { 1 }, top
        for i, it in ipairs(items) do
            local h = it.header and (headerH + rowH) or rowH
            if yy + h > Kit.contentBottom() and i > starts[#starts] then table.insert(starts, i) yy = top end
            yy = yy + (it.header and headerH or rowH)
        end
        app:clampPage(v, #starts)
        local from = starts[v.page]
        local to = starts[v.page + 1] and (starts[v.page + 1] - 1) or #items
        for i = from, to do
            local it = items[i]
            if it.header then
                c:text(px(Kit.MARGIN), y + px(24), Kit.upper(it.header), 26, true, 0.4)
                y = y + headerH
            else
                local r = it.r
                local open = function() app:openTitle(r) end
                if it.ready then
                    local d = who(r, v.shared) .. ((r.readyUntil and r.readyUntil > 0)
                        and T(_("Borrow by %1"), date(r.readyUntil)) or _("Ready to borrow"))
                    y = y + c:bookRow(r, y, d, _("Borrow"), v.canBorrow and function() app:convertReservation(r) end or nil, open)
                else
                    local d = who(r, v.shared) .. (r.queuePosition and T(_("%1 ahead of you in the queue"), r.queuePosition)
                        or (r.expectedDate and r.expectedDate > 0) and T(_("Expected around %1"), date(r.expectedDate))
                        or _("In the queue"))
                    y = y + c:bookRow(r, y, d, nil, nil, open)
                end
            end
        end
        app:pager(c, v)
    end,
}

---------------------------------------------------------------------- account

function App:libraryName()
    local agency = BibloApi:call("agency")
    return agency and agency.name or BibloApi:agency()
end

function App:signInDialog(adding)
    local dialog
    dialog = MultiInputDialog:new{
        title = T(_("Sign in to %1"), self:libraryName()),
        fields = {
            { text = "", hint = _("Card number or CPR") },
            { text = "", hint = _("PIN"), text_type = "password" },
        },
        buttons = { {
            { text = _("Cancel"), id = "close", callback = function() UIManager:close(dialog) end },
            { text = _("Sign in"), is_enter_default = true, callback = function()
                local fields = dialog:getFields()
                UIManager:close(dialog)
                NetworkMgr:runWhenOnline(function()
                    local session, err = BibloApi:call("login", { card = fields[1], pin = fields[2] })
                    if not session then return notice(err) end
                    notice(_("Signed in."), 2)
                    self:goTab("account")
                end)
            end },
        } },
    }
    UIManager:show(dialog)
    dialog:onShowKeyboard()
end

function App:signOut(account, shared)
    self:openPanel{
        title = shared and T(_("Sign out %1"), account.name) or _("Sign out"),
        body = shared and T(_("Sign %1 out of Biblo on this device? Everyone else stays signed in."), account.name)
            or _("Sign out of Biblo on this device?"),
        buttons = { { label = _("Sign out"), fn = function()
            BibloApi:call("logout", { account = account.id })
            self:goTab("account")
        end }, { label = _("Cancel") } },
    }
end

function App:choosePerson()
    local options = {}
    for _i, acc in ipairs(BibloApi:accounts()) do
        table.insert(options, { label = acc.name, sub = acc.card, check = acc.active, fn = function()
            if acc.active then return end
            local ok, e = BibloApi:call("switch_account", { id = acc.id })
            if not ok then return notice(e) end
            notice(T(_("Switched to %1."), acc.name), 1)
            self:goTab("account")
        end })
    end
    table.insert(options, { label = _("Add another person"), fn = function() self:signInDialog(true) end })
    self:openPanel{ title = _("Who is reading?"), options = options, buttons = { { label = _("Cancel") } } }
end

V.account = {
    load = function(app, v)
        v.signedIn = BibloApi:signedIn()
        v.mock = BibloApi:mockMode() ~= ""
        if not v.signedIn then
            v.library = app:libraryName()
            return
        end
        local a, err = BibloApi:call("account")
        if not a then v.error = err return end
        v.account = a
        v.people = BibloApi:accounts()
    end,
    draw = function(app, c, v)
        if v.loading then app:header(c, _("Account")) return c:centerMessage(_("Loading…")) end
        if not v.signedIn and not v.error then
            -- Signed out: the sign-in page.
            app:header(c, _("Account"))
            local x, w = px(Kit.MARGIN), Kit.W - 2 * px(Kit.MARGIN)
            local y = Kit.contentTop() + px(60)
            y = y + c:text(x, y, "Biblo", 72, true) + px(16)
            y = y + c:text(x, y, _("Sign in with your library card to borrow e-books from Danish public libraries."),
                32, false, 0.25, w, 3) + px(60)
            c:text(x, y, _("Library"), 30, true)
            y = y + px(54)
            c:strokeRound(x, y, w, px(100), px(14), px(3), 0)
            c:text(x + px(30), y + px(26), v.library or _("Choose your library"), 34, false, 0, w - px(120), 1)
            c:icon("next", x + w - px(70), y + px(25), px(50))
            c:hit(x, y, w, px(100), function() app:show("libraries") end)
            y = y + px(150)
            c:button(x, y, w, px(110), _("Sign in"), true, function() app:signInDialog() end)
            y = y + px(150)
            local note = v.mock and _("Demo mode: any card number and PIN opens a sample account. Nothing is sent to the library.")
                or _("Your card number and PIN go only to your library's login. The PIN is never stored.")
            c:text(x, y, note, 26, false, 0.4, w, 3)
            return
        end
        app:header(c, _("Account"))
        if v.error then return c:centerMessage(v.error) end
        local a = v.account
        local shared = #(v.people or {}) > 1
        local rows = {}
        if (a.feesOutstanding or 0) > 0 then
            table.insert(rows, { kind = "banner", label = T(_("Unpaid fees: %1"), BibloApi.formatKroner(a.feesOutstanding)),
                sub = _("Pay at your library or in the Biblo app."), fn = function() app:show("fees") end })
        end
        if shared then
            table.insert(rows, { kind = "header", label = _("People on this device") })
            for _i, p in ipairs(v.people) do
                table.insert(rows, { label = p.name, value = p.active and _("Active") or _("Switch ›"),
                    fn = (not p.active) and function()
                        local ok, e = BibloApi:call("switch_account", { id = p.id })
                        if not ok then return notice(e) end
                        app:goTab("account")
                    end or nil })
            end
            table.insert(rows, { label = _("Add another person"), value = "+", fn = function() app:signInDialog(true) end })
            table.insert(rows, { kind = "header", label = T(_("%1's card"), a.name) })
        else
            table.insert(rows, { kind = "header", label = _("Library card") })
            if a.name and a.name ~= "" then table.insert(rows, { label = _("Name"), value = a.name }) end
        end
        table.insert(rows, { label = _("Card"), value = a.card or "" })
        table.insert(rows, { label = _("Library"), value = a.agencyName or a.agencyId })
        table.insert(rows, { kind = "header", label = _("Borrowing") })
        local rules = function() app:showLoanRules(a.id) end
        for _i, q in ipairs(a.quotas or {}) do
            table.insert(rows, { label = q.kind == "ebook" and _("E-book loans") or _("Audiobook loans"),
                value = T(_("%1 of %2"), q.used, q.max), fn = rules })
        end
        table.insert(rows, { label = _("Always available"), value = T(_("%1 of %2"), a.blueUsed or 0, a.blueMax or 30), fn = rules })
        table.insert(rows, { label = _("Reservations"),
            value = (a.reservationMax and a.reservationMax > 0) and T(_("%1 of %2"), a.reservations or 0, a.reservationMax)
                or tostring(a.reservations or 0),
            fn = function()
                app.loans_reservations = true
                app:goTab("loans")
            end })
        table.insert(rows, { label = _("Want to read"), value = tostring(a.favorites or 0), fn = function() app:show("favorites") end })
        table.insert(rows, { kind = "header", label = _("More") })
        table.insert(rows, { label = _("Messages"),
            value = (a.unreadMessages or 0) > 0 and T(_("%1 new ›"), a.unreadMessages) or nil,
            fn = function() app:show("messages") end })
        table.insert(rows, { label = _("Settings"), fn = function() app:show("settings") end })
        if not shared then
            table.insert(rows, { label = _("Add another person"), value = "+", fn = function() app:signInDialog(true) end })
        end
        table.insert(rows, { kind = "button", label = shared and T(_("Sign out %1"), firstName(a.name)) or _("Sign out"),
            fn = function() app:signOut(a, shared) end })
        if v.mock then table.insert(rows, { kind = "note", label = _("Demo account: nothing is sent to the library.") }) end
        app:rowsPage(c, v, rows, Kit.contentTop() + px(10))
    end,
}

V.libraries = {
    load = function(app, v)
        local list, err = BibloApi:call("agencies")
        v.items, v.error = list, (not list) and err or nil
        v.current = BibloApi:agency()
    end,
    draw = function(app, c, v)
        app:header(c, _("Choose your library"))
        if app:pending(c, v) then return end
        local top, rowH = Kit.contentTop(), px(110)
        local per = math.max(1, math.floor((Kit.contentBottom() - top) / rowH))
        app:clampPage(v, math.ceil(#v.items / per))
        local y = top
        for i = (v.page - 1) * per + 1, math.min(#v.items, v.page * per) do
            local l = v.items[i]
            local sel = l.id == v.current
            c:text(px(Kit.MARGIN), y + px(30), l.name, 34, sel, 0, Kit.W - 2 * px(Kit.MARGIN) - px(80), 1)
            if sel then c:icon("check", Kit.W - px(Kit.MARGIN) - px(50), y + px(30), px(48), true) end
            c:hit(0, y, Kit.W, rowH, function()
                local ok, e = BibloApi:setAgency(l.id)
                if not ok then return notice(e) end
                app:markStale()
                app:back()
            end)
            y = y + rowH
            c:rule(px(Kit.MARGIN), y - px(2), Kit.W - 2 * px(Kit.MARGIN), 0.88)
        end
        app:pager(c, v)
    end,
}

V.favorites = {
    load = function(app, v)
        local works, err = BibloApi:call("favorites")
        v.items, v.error = works, (not works) and err or nil
    end,
    draw = function(app, c, v)
        app:header(c, _("Want to read"))
        if app:pending(c, v) then return end
        if #v.items == 0 then return c:centerMessage(_("Nothing on your want-to-read list")) end
        app:bookList(c, v, v.items, Kit.contentTop() + px(10), searchDetail, nil, true)
    end,
}

local function shortDate(t)
    local d = BibloApi.daysLeft(t)
    if d == 0 and t <= os.time() then return _("Today") end
    return date(t)
end

V.messages = {
    load = function(app, v)
        local list, err = BibloApi:call("messages")
        v.items, v.error = list, (not list) and err or nil
    end,
    draw = function(app, c, v)
        app:header(c, _("Messages"))
        if app:pending(c, v) then return end
        if #v.items == 0 then return c:centerMessage(_("You have no messages")) end
        local x, w = px(Kit.MARGIN), Kit.W - 2 * px(Kit.MARGIN)
        local top, rowH = Kit.contentTop() + px(10), px(160)
        local per = math.max(1, math.floor((Kit.contentBottom() - top) / rowH))
        app:clampPage(v, math.ceil(#v.items / per))
        local y = top
        for i = (v.page - 1) * per + 1, math.min(#v.items, v.page * per) do
            local m = v.items[i]
            local tx = x + px(36)
            if not m.seen then c:icon("dot", x, y + px(38), px(20)) end
            local d = shortDate(m.created)
            local dw = c:textWidth(d, 26, false)
            c:text(tx, y + px(28), m.title, 34, not m.seen, 0, w - px(36) - dw - px(30), 1)
            c:text(x + w - dw, y + px(34), d, 26, false, 0.4)
            c:text(tx, y + px(84), (m.body or ""):gsub("%s+", " "), 28, false, 0.35, w - px(36), 1)
            c:hit(0, y, Kit.W, rowH, function()
                if not m.seen then
                    BibloApi:call("message_seen", { id = m.id })
                    m.seen = true
                    app:markStale()
                end
                app:show("message", { message = m })
            end)
            y = y + rowH
            c:rule(x, y - px(2), w, 0.85)
        end
        app:pager(c, v)
    end,
}

V.message = {
    draw = function(app, c, v)
        local m = v.message
        app:header(c, _("Message"))
        local x, w = px(Kit.MARGIN), Kit.W - 2 * px(Kit.MARGIN)
        local y = Kit.contentTop() + px(40)
        y = y + c:text(x, y, m.title, 44, true, 0, w, 3) + px(14)
        y = y + c:text(x, y, date(m.created, true), 28, false, 0.4) + px(40)
        y = y + c:text(x, y, m.body or "", 32, false, 0.1, w, 18) + px(60)
        c:button(x, y, w, px(104), _("Delete message"), false, function()
            app:openPanel{
                title = _("Delete this message?"),
                body = _("It's removed from your messages on every device."),
                buttons = { { label = _("Delete"), fn = function()
                    local ok, e = BibloApi:call("delete_messages", { ids = { m.id } })
                    if not ok then return notice(e) end
                    app:markStale()
                    app:back()
                end }, { label = _("Cancel") } },
            }
        end)
    end,
}

V.fees = {
    load = function(app, v)
        local fees, err = BibloApi:call("fees")
        v.items, v.error = fees, (not fees) and err or nil
    end,
    draw = function(app, c, v)
        app:header(c, _("Unpaid fees"))
        if app:pending(c, v) then return end
        local rows = {}
        if #v.items == 0 then table.insert(rows, { label = _("No unpaid fees") }) end
        for _i, f in ipairs(v.items) do
            table.insert(rows, { label = f.reason or _("Fee"), value = BibloApi.formatKroner(f.amount),
                sub = f.created and T(_("Since %1"), date(f.created, true)) or nil })
        end
        table.insert(rows, { kind = "note", label = _("Fees are paid on your library's website, not in Biblo.") })
        app:rowsPage(c, v, rows, Kit.contentTop() + px(10))
    end,
}

---------------------------------------------------------------------- settings

local LANGUAGE_NAMES = { da = "Dansk", en = "English" }

local function languageLabel()
    local choice = I18n.setting()
    if os.getenv("BIBLO_LANG") == "da" or os.getenv("BIBLO_LANG") == "en" then return LANGUAGE_NAMES[I18n.language()] end
    if choice == "da" or choice == "en" then return LANGUAGE_NAMES[choice] end
    return T(_("Automatic (%1)"), LANGUAGE_NAMES[I18n.language()])
end

function App:chooseLanguage()
    local choice = I18n.setting()
    local function pick(value) I18n.setSetting(value) self:refresh() end
    self:openPanel{
        title = _("Language"),
        options = {
            { label = _("Automatic"), sub = _("Follows KOReader's language"), check = choice == "auto", fn = function() pick("auto") end },
            { label = "Dansk", check = choice == "da", fn = function() pick("da") end },
            { label = "English", check = choice == "en", fn = function() pick("en") end },
        },
        buttons = { { label = _("Cancel") } },
    }
end

function App:saveContact(args)
    local updated, e = BibloApi:call("update_contact", args)
    if not updated then return notice(e) end
    notice(_("Your changes are saved."), 1)
    self:markStale()
    self:reload()
end

function App:askContact(kind, current)
    local is_email = kind == "email"
    local dialog
    dialog = InputDialog:new{
        title = is_email and _("Email address") or _("Phone number"),
        input = current and (is_email and current.address or current.number) or "",
        input_type = is_email and "string" or "number",
        buttons = { {
            { text = _("Cancel"), id = "close", callback = function() UIManager:close(dialog) end },
            { text = _("Save"), is_enter_default = true, callback = function()
                local val = dialog:getInputText()
                UIManager:close(dialog)
                if is_email and not val:match("^[^@%s]+@[^@%s]+%.[^@%s]+$") then
                    return notice(_("Enter a valid email address."))
                end
                self:saveContact(is_email and { email = val, emailNotify = true } or { phone = val, phoneNotify = true })
            end },
        } },
    }
    UIManager:show(dialog)
    dialog:onShowKeyboard()
end

function App:editContact(kind, current)
    if not current then return self:askContact(kind) end
    local is_email = kind == "email"
    self:openPanel{
        title = is_email and current.address or current.number,
        options = {
            { label = is_email and _("Change email address") or _("Change phone number"),
              fn = function() self:askContact(kind, current) end },
            { label = is_email and _("Remove email address") or _("Remove phone number"),
              sub = _("You won't get reminders there any more."),
              fn = function() self:saveContact(is_email and { email = "" } or { phone = "" }) end },
        },
        buttons = { { label = _("Cancel") } },
    }
end

function App:changePin(account)
    local len = account.pinLength or 4
    local dialog
    dialog = MultiInputDialog:new{
        title = _("Change PIN"),
        fields = {
            { text = "", hint = _("Current PIN"), text_type = "password", input_type = "number" },
            { text = "", hint = T(_("New PIN (%1 digits or more)"), len), text_type = "password", input_type = "number" },
            { text = "", hint = _("Repeat new PIN"), text_type = "password", input_type = "number" },
        },
        buttons = { {
            { text = _("Cancel"), id = "close", callback = function() UIManager:close(dialog) end },
            { text = _("Save"), is_enter_default = true, callback = function()
                local f = dialog:getFields()
                local old, new, again = f[1], f[2], f[3]
                if old == "" then return notice(_("Enter your current PIN.")) end
                if not new:match("^%d+$") or #new < len or #new > 16 then
                    return notice(T(_("The new PIN must be %1 to 16 digits."), len))
                end
                if new ~= again then return notice(_("The new PINs don't match.")) end
                UIManager:close(dialog)
                local ok, e = BibloApi:call("change_pin", { old = old, new = new })
                if not ok then return notice(e) end
                notice(_("Your PIN is saved."), 2)
            end },
        } },
    }
    UIManager:show(dialog)
    dialog:onShowKeyboard()
end

function App:changeLibrary()
    self:openPanel{
        title = _("Change library?"),
        body = _("Change library? Everyone on this device is signed out, and what Biblo offers can differ between municipalities."),
        buttons = { { label = _("Change library"), fn = function()
            for _i, acc in ipairs(BibloApi:accounts()) do BibloApi:call("logout", { account = acc.id }) end
            self:goTab("account")
            self:show("libraries")
        end }, { label = _("Cancel") } },
    }
end

V.settings = {
    load = function(app, v)
        local a, err = BibloApi:call("account")
        v.account, v.error = a, (not a) and err or nil
    end,
    draw = function(app, c, v)
        app:header(c, _("Settings"))
        if app:pending(c, v) then return end
        local a = v.account
        local email, phone = a.email, a.phone
        local rows = {
            { kind = "header", label = _("My details") },
            { label = _("Email"), value = email and email.address or _("Add ›"), fn = function() app:editContact("email", email) end },
        }
        if email then
            table.insert(rows, { label = _("Email reminders"), value = email.notify and _("On") or _("Off"),
                sub = _("When a reservation is ready or a loan is ending"),
                fn = function() app:saveContact({ emailNotify = not email.notify }) end })
        end
        table.insert(rows, { label = _("Phone"), value = phone and phone.number or _("Add ›"), fn = function() app:editContact("phone", phone) end })
        if phone then
            table.insert(rows, { label = _("SMS reminders"), value = phone.notify and _("On") or _("Off"),
                fn = function() app:saveContact({ phoneNotify = not phone.notify }) end })
        end
        table.insert(rows, { kind = "header", label = _("Security") })
        table.insert(rows, { label = _("Change PIN"), fn = function() app:changePin(a) end })
        table.insert(rows, { kind = "header", label = _("This device") })
        table.insert(rows, { label = _("Change library"), value = a.agencyName, fn = function() app:changeLibrary() end })
        table.insert(rows, { label = _("Language"), value = languageLabel(), fn = function() app:chooseLanguage() end })
        table.insert(rows, { label = _("Help and support"), fn = function() app:show("help") end })
        table.insert(rows, { kind = "header", label = _("About") })
        table.insert(rows, { label = "Biblo for KOReader", value = "libbiblo " .. BibloApi.version() })
        app:rowsPage(c, v, rows, Kit.contentTop() + px(10))
    end,
}

V.help = {
    load = function(app, v) v.help = BibloApi:call("help") or {} end,
    draw = function(app, c, v)
        app:header(c, _("Help and support"))
        if app:pending(c, v) then return end
        local h = v.help
        local x, w = px(Kit.MARGIN), Kit.W - 2 * px(Kit.MARGIN)
        local y = Kit.contentTop() + px(40)
        y = y + c:text(x, y, h.title or _("Help"), 44, true, 0, w, 2) + px(30)
        y = y + c:text(x, y, h.text or "", 32, false, 0.1, w, 8) + px(50)
        local function block(label, val)
            if not val or val == "" then return end
            c:text(x, y, Kit.upper(label), 26, true, 0.4, w, 1)
            y = y + px(50)
            y = y + c:text(x, y, val, 30, false, 0, w, 3) + px(40)
        end
        block(_("Support"), h.url)
        block(_("Service status"), h.status)
    end,
}

---------------------------------------------------------------------- demo

--- Open one screen straight away. Used by BIBLO_DEMO for screenshots:
--   frontpage | always | categories | category:<n> | search:<query> |
--   title:<workId> | mytitle:<workId> | borrow:<workId> | loans |
--   reservations | favorites | account | signin | messages | message |
--   settings | fees | rules | sample:<workId> | editions:<workId> |
--   searchstart | filters:<query> | libraries | people | signedout |
--   shared:<any>
function App:runDemo(spec)
    local what, arg = spec:match("^([^:]+):?(.*)$")
    if what == "shared" then
        local first = BibloApi:call("login", { card = "0101231234", pin = "1234" })
        BibloApi:call("login", { card = "1503085678", pin = "1234" })
        if first then BibloApi:call("switch_account", { id = first.id }) end
        return self:runDemo(arg)
    end
    local account_screens = { borrow = true, loans = true, reservations = true, favorites = true, account = true,
        mytitle = true, messages = true, message = true, settings = true, fees = true, rules = true, people = true }
    if account_screens[what] and not BibloApi:signedIn() then
        BibloApi:call("login", { card = "0101231234", pin = "1234" })
    end
    local function work(id) return BibloApi:call("work", { id = id }) end
    if what == "frontpage" then self:goTab("home")
    elseif what == "always" then self.home_section = "always" self:goTab("home")
    elseif what == "categories" then self.home_section = "categories" self:goTab("home")
    elseif what == "category" then
        local cats = BibloApi:call("categories") or {}
        local cat = cats[tonumber(arg) or 1]
        self.home_section = "categories"
        self:goTab("home")
        if cat then self:show("category", { id = cat.id, title = cat.title }) end
    elseif what == "search" then self:search(arg)
    elseif what == "type" then  -- the search box with arg typed, and its suggestions
        self:goTab("search")
        self:askSearch()
        self.search_dialog:setInputText(arg)
        UIManager:scheduleIn(0.5, self.search_ask)
    elseif what == "pick" then  -- ...and a real tap on the first suggestion
        self:goTab("search")
        self:askSearch()
        self.search_dialog:setInputText(arg)
        UIManager:scheduleIn(0.5, self.search_ask)
        UIManager:scheduleIn(2, function()
            local d = self.search_box.dimen
            local Event, Geom = require("ui/event"), require("ui/geometry")
            UIManager:sendEvent(Event:new("Gesture",
                { ges = "tap", pos = Geom:new{ x = d.x + px(100), y = d.y + px(40), w = 0, h = 0 } }))
        end)
    elseif what == "searchstart" then
        BibloApi:call("search", { query = "tove ditlevsen" })
        BibloApi:call("search", { query = "orwell", filters = self:activeFilters() })
        self:goTab("search")
    elseif what == "filters" then
        self:search(arg)
        self:show("filters", { query = arg })
    elseif what == "title" or what == "mytitle" then self:show("title", { id = arg })
    elseif what == "title2" then  -- a title's second page
        self:show("title", { id = arg })
        UIManager:scheduleIn(1.5, function() self:turnPage(1) end)
    elseif what == "borrow" then
        self:show("title", { id = arg })
        UIManager:scheduleIn(1, function() local w = work(arg) if w then self:borrow(w) end end)
    elseif what == "editions" then
        local w = work(arg)
        if w then self:show("editions", { work = w }) end
    elseif what == "sample" then
        local w = work(arg)
        if w then self:readSample(w) end
    elseif what == "loans" then self.loans_reservations = false self:goTab("loans")
    elseif what == "reservations" then self.loans_reservations = true self:goTab("loans")
    elseif what == "favorites" then self:goTab("account") self:show("favorites")
    elseif what == "messages" then self:goTab("account") self:show("messages")
    elseif what == "message" then
        self:goTab("account")
        local list = BibloApi:call("messages") or {}
        if list[1] then self:show("message", { message = list[1] }) end
    elseif what == "fees" then self:goTab("account") self:show("fees")
    elseif what == "settings" then self:goTab("account") self:show("settings")
    elseif what == "rules" then self.loans_reservations = false self:goTab("loans") self:showLoanRules()
    elseif what == "libraries" then self:goTab("account") self:show("libraries")
    elseif what == "people" then self:goTab("account") self:choosePerson()
    elseif what == "account" or what == "signedout" then self:goTab("account")
    elseif what == "signin" then self:goTab("account") self:signInDialog()
    end
end

return App
