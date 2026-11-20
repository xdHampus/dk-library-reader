--[[--
Biblo inside KOReader: navigation and paging.

One full-screen widget (biblokit's Screen) shows the current view; views are
plain tables { name, tab, page, ... } kept on a stack, so Back returns to
exactly where you were. Each kind of view has a `load` (talks to libbiblo
through BibloApi, may be slow) and a `draw` (paints through the kit's canvas,
fast); they live in bibloviews/, and what the user can do (borrow, sign in,
the dialogs) in bibloactions.lua. The layout and sizes are the Kindle app's
(kindle/src/main.cpp), so the two look and behave alike.

The plugin's modules carry a "biblo" prefix: KOReader appends plugin
directories to the end of package.path, so a plain name like "app" would
load whichever module of that name comes first.
]]

local UIManager = require("ui/uimanager")
local logger = require("logger")
local time = require("ui/time")
local _ = require("bibloi18n")
local T = require("ffi/util").template

local Async = require("bibloasync")
local BibloApi = require("bibloapi")
local BibloCovers = require("biblocovers")
local Kit = require("biblokit")
local Util = require("bibloutil")
local px = Kit.px

local App = {}
App.__index = App

local SETTING_EBOOKS_ONLY = "biblo_ebooks_only"

-- View name -> { load = fn(app, v), draw = fn(app, c, v), turn = fn(app, v, d)?,
-- noTabs = bool? }, from bibloviews/.
local V = {}

local TABS = {
    { id = "home", icon = "home" },
    { id = "search", icon = "search" },
    { id = "loans", icon = "book" },
    { id = "account", icon = "person" },
}
local TAB_LABEL = { -- i18n
    home = "Home", search = "Search", loans = "My Loans", account = "Account",
}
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
    BibloCovers:pruneCache()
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
    -- A view can be loaded again before the last load is in (a Home section
    -- tapped twice): only the newest one ends the loading.
    v.load_gen = (v.load_gen or 0) + 1
    local gen = v.load_gen
    self:refresh()
    -- Taps and repaints go on while it loads (bibloasync.lua); the delay lets
    -- "Loading…" reach the screen first.
    UIManager:scheduleIn(0.05, Async.wrap(function()
        local t0 = time.now()
        local ok, err = pcall(spec.load, self, v)
        if v.load_gen ~= gen then return end
        if not ok then
            logger.err("Biblo: loading", v.name, "failed:", err)
            v.error = tostring(err)
        end
        logger.dbg("Biblo: loaded", v.name, "in", time.to_s(time.since(t0)), "s")
        v.loading = false
        if v == self.view then self:refresh() end
    end))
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
    self.account_info = nil  -- the active person may have changed
    self.view = { name = ROOT[id], tab = id, page = 1, section = id == "home" and (self.home_section or "discover") or nil,
                  reservations = id == "loans" and self.loans_reservations or nil }
    self:load(self.view)
end

--- After a borrow, return, renew...: everything below may show old data.
function App:markStale()
    for _i, v in ipairs(self.stack) do v.stale = true end
    self.account_info = nil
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
    self.download_rects = {}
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

--- Paging `n` items, `per` to a page: sets v.pages, keeps v.page in range
--- and returns the first and last item on it.
function App:slice(v, n, per)
    self:clampPage(v, math.ceil(n / per))
    return Util.pageSlice(v.page, per, n)
end

--- The same for pages from Util.pageStarts (items of differing heights).
function App:sliceStarts(v, starts, n)
    self:clampPage(v, #starts)
    return Util.pageRange(starts, v.page, n)
end

--- A paged list of book rows below `top`. `total`: how many there are in
--- all, when only some are loaded (search); the pager counts those pages.
function App:bookList(c, v, list, top, detail, action, compact, total)
    local rowH = compact and Kit.ROW_COMPACT or Kit.ROW
    local per = math.max(1, math.floor((Kit.contentBottom() - top) / px(rowH + 2)))
    local y = top
    local from, to = self:slice(v, #list, per)
    for i = from, to do
        local b = list[i]
        local label, fn, drawAction
        if action then label, fn, drawAction = action(b) end
        y = y + c:bookRow(b, y, detail and detail(b) or "", label, fn, function() self:openTitle(b) end,
            compact, drawAction)
    end
    local shown = v.pages
    if total and total > #list then shown = math.max(shown, math.ceil(total / per)) end
    c:pager(v.page, shown, T(_("Page %1 of %2"), v.page, shown), function(d) self:turnPage(d) end)
end

--- Settings-style rows below `top`, paged.
function App:rowsPage(c, v, rows, top)
    local from, to = self:sliceStarts(v, Kit.pageRows(rows, top), #rows)
    if #rows > 0 then c:rows(rows, from, to, top) end
    self:pager(c, v)
end

--- Loading / error placeholder; true when the view has nothing to draw yet.
function App:pending(c, v)
    if v.loading then c:centerMessage(_("Loading…")) return true end
    if v.error then c:centerMessage(v.error) return true end
    return false
end

--- "More about this book" for the title view `tv`.
function App:showMore(tv)
    self:show("title_more", { work = tv.work, activeId = tv.activeId, sample_link = tv.sample_link })
end

function App:openTitle(item)
    self:show("title", { id = item.workId or item.id, seed = item })
end

--- For a view's load: calls `op` and keeps the result in v[field] (its
--- `key` when given), or the error in v.error. Returns the result.
function App.fetchInto(v, field, op, args, key)
    local r, err = BibloApi:call(op, args)
    if r and key then v[field] = r[key] else v[field] = r end
    v.error = (not r) and err or nil
    return r
end

--- Runs a search into the Search tab's root view. `kind` is the search type
--- a suggestion chose (creator, subject, title); nil searches everything.
function App:search(query, kind)
    if not query or query == "" then return end
    if self.filters_for ~= query then self.filters = {} self.filters_for = query end
    self.stack = {}
    self.view = { name = "search", tab = "search", page = 1, query = query, type = kind }
    self:load(self.view)
end

--- Whether searches are limited to e-books (the default).
function App.ebooksOnly()
    local v = G_reader_settings:readSetting(SETTING_EBOOKS_ONLY)
    if v == nil then return true end
    return v
end

function App.setEbooksOnly(on) G_reader_settings:saveSetting(SETTING_EBOOKS_ONLY, on) end

function App:activeFilters() return Util.activeFilters(self.filters, App.ebooksOnly()) end
function App:filterCount() return Util.filterCount(self.filters) end

for name, fn in pairs(require("bibloactions")) do App[name] = fn end
for _i, module in ipairs{ "home", "search", "title", "loans", "account" } do
    for name, spec in pairs(require("bibloviews/" .. module)) do V[name] = spec end
end

return App
