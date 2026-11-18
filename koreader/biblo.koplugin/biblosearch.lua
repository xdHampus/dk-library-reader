--[[--
Search tab: search the catalogue, ask for suggestions, or browse the library's
curated categories.
]]

local InfoMessage = require("ui/widget/infomessage")
local InputDialog = require("ui/widget/inputdialog")
local NetworkMgr = require("ui/network/manager")
local Screen = require("device").screen
local UIManager = require("ui/uimanager")
local _ = require("gettext")
local T = require("ffi/util").template

local BibloApi = require("bibloapi")
local BibloItem = require("bibloitem")
local BibloView = require("bibloview")

local PAGE_SIZE = 20  -- libbiblo's default page; the offline snapshot is recorded at it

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
    table.insert(item_table, {
        text = _("New search"),
        deletable = false, editable = false,
        callback = function() self:displayNewSearch() end,
    })
    if self.last_query then
        table.insert(item_table, {
            text = T(_("Again: %1"), self.last_label or self.last_query),
            deletable = false, editable = false,
            callback = function() self:runSearch(self.last_query, 0, self.last_label) end,
        })
    end
    table.insert(item_table, {
        text = _("Browse categories"),
        deletable = false, editable = false,
        callback = function() self:showCategories() end,
    })
    return item_table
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
        local page, err = BibloApi:call("search", { query = query, offset = offset, limit = PAGE_SIZE })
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
