--[[--
Search tab: search the catalogue, ask for suggestions, or browse the library's
curated categories.
]]

local InfoMessage = require("ui/widget/infomessage")
local InputDialog = require("ui/widget/inputdialog")
local NetworkMgr = require("ui/network/manager")
local Screen = require("device").screen
local UIManager = require("ui/uimanager")
local _ = require("bibloi18n")
local T = require("ffi/util").template

local BibloApi = require("bibloapi")
local BibloItem = require("bibloitem")
local BibloView = require("bibloview")

local PAGE_SIZE = 20  -- libbiblo's default page; the offline snapshot is recorded at it
local SETTING_EBOOKS_ONLY = "biblo_ebooks_only"
-- Biblo's material-type facet: the value that means e-books.
local EBOOK_FACET, EBOOK_VALUE = "materialTypesGeneral", "e-bøger"

--- On by default: this is an e-reader, audiobooks are noise in the results.
local function ebooksOnly()
    local v = G_reader_settings:readSetting(SETTING_EBOOKS_ONLY)
    if v == nil then return true end
    return v
end

local BibloSearch = BibloView:extend{
    width = Screen:getWidth(),
    height = Screen:getHeight() * 0.9,
    no_title = false,
    parent = nil,
}

function BibloSearch:init()
    self.title = _("Search")
    self.title_bar_left_icon = nil
    self.item_table = self:genStartStateItemTable()
    self:setupViewToggle()
    BibloView.init(self)
end

function BibloSearch:showStart()
    self:switchItemTable(_("Search"), self:genStartStateItemTable())
end

function BibloSearch:showPage(title, item_table, on_back)
    self:showRecords(title, item_table, on_back or function() self:showStart() end)
end

function BibloSearch:genStartStateItemTable()
    local item_table = {}
    local function plain(text, callback, value)
        table.insert(item_table, { text = text, value = value, callback = callback, deletable = false, editable = false })
    end
    plain(_("New search"), function() self:displayNewSearch() end)
    plain(_("E-books only"), function()
        G_reader_settings:saveSetting(SETTING_EBOOKS_ONLY, not ebooksOnly())
        self:showStart()
    end, ebooksOnly() and _("On") or _("Off"))
    plain(_("Browse categories"), function() self:showCategories() end)
    -- Recent searches, newest first, from libbiblo.
    local recent = BibloApi:call("recent_searches") or {}
    if #recent > 0 then
        table.insert(item_table, { kind = "header", text = _("Recent searches"), deletable = false, editable = false })
        for _i, q in ipairs(recent) do
            plain(q, function() self:runSearch(q, 0) end)
        end
    end
    return item_table
end

--- The filters for the next search: e-books only, plus whatever was picked
--- from the facets. `{ <facet id> = { <value key>, ... } }`.
function BibloSearch:activeFilters()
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

function BibloSearch:filterCount()
    local n = 0
    for _id, keys in pairs(self.filters or {}) do
        for _k, on in pairs(keys) do if on then n = n + 1 end end
    end
    return n
end

--- Biblo's "Tilpas": facet groups, then their values, toggled on and off.
function BibloSearch:showFilters(query)
    NetworkMgr:runWhenOnline(function()
        local facets, err = BibloApi:call("facets", { query = query })
        if not facets then return UIManager:show(InfoMessage:new{ text = err }) end
        local back = function() self:runSearch(query, 0, self.last_label) end
        local rows = {}
        table.insert(rows, {
            text = _("E-books only"), value = ebooksOnly() and _("On") or _("Off"),
            deletable = false, editable = false,
            callback = function()
                G_reader_settings:saveSetting(SETTING_EBOOKS_ONLY, not ebooksOnly())
                self:showFilters(query)
            end,
        })
        if self:filterCount() > 0 then
            table.insert(rows, {
                text = _("Clear filters"), deletable = false, editable = false,
                callback = function() self.filters = {} self:showFilters(query) end,
            })
        end
        table.insert(rows, {
            kind = "button", text = _("Show results"), deletable = false, editable = false,
            callback = back,
        })
        for _i, facet in ipairs(facets) do
            -- The material type is the e-books toggle above; the rest are filters.
            if facet.id ~= "accessTypes" and #facet.values > 0 then
                local picked = 0
                for _k, on in pairs((self.filters or {})[facet.id] or {}) do if on then picked = picked + 1 end end
                table.insert(rows, {
                    text = facet.name,
                    value = picked > 0 and T(_("%1 chosen ›"), picked) or nil,
                    deletable = false, editable = false,
                    callback = function() self:showFacet(query, facet) end,
                })
            end
        end
        self:showRecords(_("Filters"), rows, back)
    end)
end

function BibloSearch:showFacet(query, facet)
    self.filters = self.filters or {}
    self.filters[facet.id] = self.filters[facet.id] or {}
    local chosen = self.filters[facet.id]
    local rows = {}
    for _i, v in ipairs(facet.values) do
        table.insert(rows, {
            text = v.term ~= "" and v.term or v.key,
            value = chosen[v.key] and "✓" or nil,
            deletable = false, editable = false,
            callback = function()
                chosen[v.key] = not chosen[v.key] or nil
                self:showFacet(query, facet)
            end,
        })
    end
    table.insert(rows, {
        kind = "button", text = _("Show results"), deletable = false, editable = false,
        callback = function() self:runSearch(query, 0, self.last_label) end,
    })
    self:showRecords(facet.name, rows, function() self:showFilters(query) end)
end

function BibloSearch:showSuggestions(prefix)
    if prefix == nil or prefix == "" then
        UIManager:show(InfoMessage:new{ text = _("Type something to get suggestions for.") })
        return
    end
    NetworkMgr:runWhenOnline(function()
        local suggestions, err = BibloApi:call("suggest", { query = prefix })
        if not suggestions then
            UIManager:show(InfoMessage:new{ text = err })
            return
        end
        local item_table = {}
        if #suggestions == 0 then
            table.insert(item_table, { text = _("No suggestions"), deletable = false, editable = false })
        end
        for _i, s in ipairs(suggestions) do
            table.insert(item_table, {
                text = s.title,
                deletable = false, editable = false,
                callback = function()
                    -- A suggestion is a ready-made search (by author, subject
                    -- or title), so open it as a list rather than re-typing it.
                    NetworkMgr:runWhenOnline(function()
                        local works, e = BibloApi:call("related", { url = s.url })
                        self:showWorks(s.title, works or {}, e, function() self:showSuggestions(prefix) end)
                    end)
                end,
            })
        end
        self:showPage(T(_("Suggestions for “%1”"), prefix), item_table)
    end)
end

function BibloSearch:showWorks(title, works, empty_text, on_back)
    local item_table = {}
    if #works == 0 then
        table.insert(item_table, { text = empty_text or _("No results"), deletable = false, editable = false })
    end
    for _i, w in ipairs(works) do
        table.insert(item_table, BibloView.recordRow(w, function() BibloItem.show(self, w) end))
    end
    self:showPage(title, item_table, on_back)
end

function BibloSearch:showCategories()
    NetworkMgr:runWhenOnline(function()
        local categories, err = BibloApi:call("categories")
        if not categories then
            UIManager:show(InfoMessage:new{ text = T(_("Could not load the categories:\n%1"), err) })
            return
        end
        local item_table = {}
        for _i, category in ipairs(categories) do
            table.insert(item_table, {
                text = category.title,
                deletable = false, editable = false,
                callback = function() self:showCategory(category) end,
            })
        end
        self:showPage(_("Categories"), item_table)
    end)
end

function BibloSearch:showCategory(category)
    NetworkMgr:runWhenOnline(function()
        local page, err = BibloApi:call("category", { id = category.id, max = 12 })
        local item_table = {}
        if not page then
            table.insert(item_table, { text = err, deletable = false, editable = false })
        else
            for _i, shelf in ipairs(page.shelves or {}) do
                table.insert(item_table, {
                    shelf = shelf,
                    text = shelf.title,
                    deletable = false, editable = false,
                    on_item = function(item) BibloItem.show(self, item) end,
                    callback = function()
                        self:showWorks(shelf.title, shelf.items, nil, function() self:showCategory(category) end)
                    end,
                })
            end
            if #item_table == 0 then
                table.insert(item_table, { text = _("Nothing in this category yet"), deletable = false, editable = false })
            end
        end
        self:showPage(category.title, item_table, function() self:showCategories() end)
    end)
end

function BibloSearch:displayNewSearch(default_text)
    self.search_input = InputDialog:new{
        title = _("Search Biblo"),
        input = default_text,
        show_parent = self,
        input_hint = _("Title, author or subject"),
        buttons = {
            {
                {
                    text = _("Cancel"),
                    id = "close",
                    callback = function()
                        self.search_input:onClose()
                        UIManager:close(self.search_input)
                    end,
                },
                {
                    text = _("Suggest"),
                    callback = function()
                        local prefix = self.search_input:getInputText()
                        self.search_input:onClose()
                        UIManager:close(self.search_input)
                        self:showSuggestions(prefix)
                    end,
                },
                {
                    text = _("Search"),
                    is_enter_default = true,
                    callback = function()
                        local query = self.search_input:getInputText()
                        self.search_input:onClose()
                        UIManager:close(self.search_input)
                        self:runSearch(query, 0)
                    end,
                },
            }
        },
        close_callback = function() self.search_input = nil end,
    }
    UIManager:show(self.search_input)
    self.search_input:onShowKeyboard()
end

--- Run `query` from `offset`. `append` grows the current list ("Show more").
function BibloSearch:runSearch(query, offset, label, append)
    if query == nil or query == "" then return end
    self.last_query = query
    self.last_label = label

    NetworkMgr:runWhenOnline(function()
        if self.filters_for ~= query then
            -- New words, fresh filters (the e-books setting stays).
            if not append and offset == 0 and self.filters_for then self.filters = {} end
            self.filters_for = query
        end
        local page, err = BibloApi:call("search",
            { query = query, offset = offset, limit = PAGE_SIZE, filters = self:activeFilters() })
        if not page then
            UIManager:show(InfoMessage:new{ text = err })
            return
        end

        local rows = append and self.result_rows or {}
        for _i, w in ipairs(page.items or {}) do
            table.insert(rows, BibloView.recordRow(w, function() BibloItem.show(self, w) end))
        end
        self.result_rows = rows

        local item_table = {}
        -- First row: what the results are narrowed to, and the way to change it.
        local n = self:filterCount()
        local label_bits = {}
        if ebooksOnly() then table.insert(label_bits, _("e-books only")) end
        if n > 0 then table.insert(label_bits, T(_("%1 more"), n)) end
        table.insert(item_table, {
            text = #label_bits > 0 and T(_("Filters: %1 ›"), table.concat(label_bits, ", ")) or _("Filters ›"),
            bar = "top",
            deletable = false, editable = false,
            callback = function() self:showFilters(query) end,
        })
        if #rows == 0 then
            table.insert(item_table, { text = _("No results"), deletable = false, editable = false })
            table.insert(item_table, {
                text = T(_("Suggestions for “%1”"), query),
                deletable = false, editable = false,
                callback = function() self:showSuggestions(query) end,
            })
        end
        for i = 1, #rows do table.insert(item_table, rows[i]) end

        local total = page.total or #rows
        local next_offset = offset + #(page.items or {})
        if next_offset < total and #(page.items or {}) > 0 then
            table.insert(item_table, {
                text = T(_("Show more (%1 of %2)"), #rows, total),
                bar = "bottom",
                deletable = false, editable = false,
                callback = function() self:runSearch(query, next_offset, label, true) end,
            })
        end

        local name = label or query
        local title = #rows > 0 and T(_("%1 · %2 results"), name, total) or name
        self:showRecords(title, item_table, function() self:showStart() end)
        if append then self.page = math.min(self.page, self.page_num) end
    end)
end

return BibloSearch
