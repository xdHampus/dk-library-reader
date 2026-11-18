--[[--
The front page: the library's editorial shelves, each a title over a strip of
cover art, as on Biblo's own "Opdag" page.

The title bar's left button switches to the page of titles that are always
available (they never count toward the loan quota), and back again.
]]

local InfoMessage = require("ui/widget/infomessage")
local NetworkMgr = require("ui/network/manager")
local Screen = require("device").screen
local UIManager = require("ui/uimanager")
local _ = require("bibloi18n")

local BibloApi = require("bibloapi")
local BibloItem = require("bibloitem")
local BibloView = require("bibloview")

local BibloBrowser = BibloView:extend{
    width = Screen:getWidth(),
    height = Screen:getHeight() * 0.9,
    no_title = false,
    parent = nil,
}

local PAGES = {
    front_page = { title = _("Biblo"), icon = "star.empty", other = "always_loanable" },
    always_loanable = { title = _("Always available"), icon = "home", other = "front_page" },
}

function BibloBrowser:init()
    self.which = "front_page"
    self.title = PAGES[self.which].title
    self.title_bar_left_icon = PAGES[self.which].icon
    self.onLeftButtonTap = function() self:switchPage() end
    -- Loaded here rather than after the first paint: a placeholder page laid
    -- out at one height and then replaced left its footer drawn under the
    -- nav bar.
    self.item_table = self:load(self.which)
    BibloView.init(self)
end

--- The rows for a page of shelves.
function BibloBrowser:shelfRows(shelves)
    local item_table = {}
    for _i, shelf in ipairs(shelves) do
        table.insert(item_table, {
            shelf = shelf,
            text = shelf.title,
            deletable = false, editable = false,
            on_item = function(item) BibloItem.show(self, item) end,
            callback = function() self:showShelf(shelf) end,
        })
    end
    return item_table
end

function BibloBrowser:load(which)
    local page, err = BibloApi:call(which, { max = 10 })
    if not page then
        return { { text = err, deletable = false, editable = false } }, PAGES[which].title
    end
    local rows = self:shelfRows(page.shelves or {})
    if #rows == 0 then
        table.insert(rows, { text = _("Nothing on this page right now."), deletable = false, editable = false })
    end
    return rows, PAGES[which].title
end

--- A whole shelf as a grid. Its items are already here, so this is instant.
function BibloBrowser:showShelf(shelf)
    local item_table = {}
    for _i, item in ipairs(shelf.items) do
        table.insert(item_table, BibloView.recordRow(item, function() BibloItem.show(self, item) end))
    end
    self:showPage(shelf.title, item_table)
end

function BibloBrowser:setLeftButton(mode)
    local icon, tap
    if mode == "toggle" then
        icon, tap = "appbar.pageview", function() self:toggleViewMode() end
    else
        icon, tap = PAGES[self.which].icon, function() self:switchPage() end
    end
    self.onLeftButtonTap = tap
    if self.title_bar and self.title_bar.setLeftIcon then self.title_bar:setLeftIcon(icon) end
end

--- Same contract as the other tabs, so BibloItem can render lists into us.
function BibloBrowser:showPage(title, item_table, on_back)
    self:setLeftButton("toggle")
    self:showRecords(title, item_table, on_back or function() self:showStart() end)
end

function BibloBrowser:switchPage()
    self.which = PAGES[self.which].other
    self:showStart()
end

--- Back to the shelves without re-running Menu.init on a live widget.
function BibloBrowser:showStart()
    NetworkMgr:runWhenOnline(function()
        local rows, title = self:load(self.which)
        self:setLeftButton("page")
        self:showRecords(title, rows)
    end)
end

function BibloBrowser:showAlwaysAvailable()
    self.which = "always_loanable"
    self:showStart()
end

function BibloBrowser:refresh()
    self:showStart()
end

return BibloBrowser
