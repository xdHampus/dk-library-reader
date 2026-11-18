local Blitbuffer = require("ffi/blitbuffer")
local FrameContainer = require("ui/widget/container/framecontainer")
local InputContainer = require("ui/widget/container/inputcontainer")

local WidgetContainer = require("ui/widget/container/widgetcontainer")
local VerticalGroup = require("ui/widget/verticalgroup")
local HorizontalGroup = require("ui/widget/horizontalgroup")
local UIManager = require("ui/uimanager")
local logger = require("logger")
local _ = require("bibloi18n")
local Screen = require("device").screen
local BibloNavBar = require("biblonavbar")

local BibloBrowser = require("biblobrowser")
local BibloSearch =require("biblosearch")
local BibloAccount =require("bibloaccount")

local BibloCatalog = InputContainer:extend{
    title = _("Biblo"),
}

function BibloCatalog:init()
    -- Every tab fills exactly the space above the nav bar. A shorter page left
    -- a strip of whatever was underneath (the file manager's footer) showing.
    local nav_h = math.floor(Screen:getHeight() * 0.085)
    local page_h = Screen:getHeight() - nav_h
    local biblo_browser = BibloBrowser:new{
        title = _("Front"),
        show_parent = self,
        height = page_h,
        is_popout = false,
        is_borderless = true,
        has_close_button = false,
        -- No close_callback here. Menu:onMenuSelect calls it after *every* leaf
        -- row's callback, so wiring it to onClose meant tapping any front-page
        -- row tore the whole catalog down -- the list loaded and the window
        -- vanished with no error. The CLOSE tab below is the way out.
    }
    local biblo_search = BibloSearch:new{
        title = _("Search"),
        show_parent = self,
        height = page_h,
        is_popout = false,
        is_borderless = true,
        has_close_button = false,
    }
    local biblo_account = BibloAccount:new{
        title = _("Account"),
        show_parent = self,
        height = page_h,
        is_popout = false,
        is_borderless = true,
        has_close_button = false,
    }
    self.active_page = FrameContainer:new{
        padding = 0,
        bordersize = 0,
        height = page_h,
        width = Screen:getWidth(),
        background = Blitbuffer.COLOR_WHITE,
    }
    local function switchTo(id, widget, before)
        self.active_page[1] = widget
        if before then before() end
        self.nav_bar:setActive(id)
        UIManager:setDirty(self, function()
            return "ui", self[1].dimen
        end)
    end

    self.nav_bar = BibloNavBar:new{
        show_parent = self,
        height = nav_h,
        tabs = {
            {
                id = "front", label = _("Front"), icon = "home",
                callback = function() switchTo("front", biblo_browser) end,
            },
            {
                id = "search", label = _("Search"), icon = "appbar.search",
                callback = function()
                    -- Tapping Search while already on it means "search for
                    -- something else", which is why results carry no edit row.
                    if self.active_page[1] == biblo_search then
                        biblo_search:displayNewSearch(biblo_search.last_query)
                        return
                    end
                    switchTo("search", biblo_search)
                end,
            },
            {
                id = "loans", label = _("Loans"), icon = "book.opened",
                callback = function()
                    switchTo("loans", biblo_account, function()
                        biblo_account:showLoans(true)
                    end)
                end,
            },
            {
                id = "account", label = _("Account"), icon = "appbar.settings",
                callback = function()
                    switchTo("account", biblo_account, function()
                        biblo_account:showStart()
                    end)
                end,
            },
            {
                id = "close", label = _("Close"), icon = "exit",
                callback = function() return self:onClose() end,
            },
        },
    }

    self.switchTo = switchTo
    self.browser, self.search, self.account = biblo_browser, biblo_search, biblo_account
    self.active_page[1] = biblo_browser
    self[1] = FrameContainer:new{
        padding = 0,
        bordersize = 0,
        background = Blitbuffer.COLOR_WHITE,
        VerticalGroup:new{
            self.active_page,
            self.nav_bar,
        },
    }
    
end

function BibloCatalog:onShow()
    UIManager:setDirty(self, function()
        return "ui", self[1].dimen
    end)
end

function BibloCatalog:onCloseWidget()
    UIManager:setDirty(nil, function()
        return "ui", self[1].dimen
    end)
end

--- Open one screen straight away. Used by BIBLO_DEMO for screenshots:
--   frontpage | always | categories | category:<n> | search:<query> |
--   title:<workId> | mytitle:<workId> | loans | reservations | favorites |
--   account | signin | messages | settings | fees | rules | sample:<workId> |
--   editions:<workId> | searchstart | filters:<query> | shared:<any of these>
function BibloCatalog:runDemo(spec)
    local BibloApi = require("bibloapi")
    local BibloItem = require("bibloitem")
    local what, arg = spec:match("^([^:]+):?(.*)$")
    -- "shared:<screen>": two people signed in on the device, the first active.
    if what == "shared" then
        local first = BibloApi:call("login", { card = "0101231234", pin = "1234" })
        BibloApi:call("login", { card = "1503085678", pin = "1234" })
        if first then BibloApi:call("switch_account", { id = first.id }) end
        return self:runDemo(arg)
    end
    -- "mytitle" is "title" as the signed-in sample patron, so loans show.
    local account_screens = { borrow = true, loans = true, reservations = true, favorites = true, account = true,
        mytitle = true, messages = true, settings = true, fees = true, rules = true }
    if account_screens[what] and not BibloApi:signedIn() then
        BibloApi:call("login", { card = "0101231234", pin = "1234" })
    end
    if what == "always" then
        self.browser:showAlwaysAvailable()
    elseif what == "search" then
        self.switchTo("search", self.search)
        self.search:runSearch(arg, 0)
    elseif what == "categories" then
        self.switchTo("search", self.search)
        self.search:showCategories()
    elseif what == "category" then
        self.switchTo("search", self.search)
        local cats = BibloApi:call("categories") or {}
        local cat = cats[tonumber(arg) or 1]
        if cat then self.search:showCategory(cat) end
    elseif what == "title" or what == "mytitle" then
        BibloItem.show(self.browser, { id = arg })
    elseif what == "borrow" then
        -- The borrow flow for a title (on a shared device: whose card?).
        local work = BibloApi:call("work", { id = arg })
        if work then BibloItem.borrow(work) end
    elseif what == "loans" then
        self.switchTo("loans", self.account, function() self.account:showLoans(true) end)
    elseif what == "reservations" then
        self.switchTo("account", self.account, function() self.account:showReservations() end)
    elseif what == "favorites" then
        self.switchTo("account", self.account, function() self.account:showFavorites() end)
    elseif what == "messages" then
        self.switchTo("account", self.account, function() self.account:showMessages() end)
    elseif what == "fees" then
        self.switchTo("account", self.account, function() self.account:showFees() end)
    elseif what == "settings" then
        self.switchTo("account", self.account, function()
            self.account:showSettings(BibloApi:call("account") or {})
        end)
    elseif what == "rules" then
        self.switchTo("account", self.account, function() self.account:showStart() end)
        BibloItem.showLoanRules()
    elseif what == "sample" then
        local work = BibloApi:call("work", { id = arg })
        if work then BibloItem.readSample(work) end
    elseif what == "editions" then
        local work = BibloApi:call("work", { id = arg })
        if work then BibloItem.showEditions(self.browser, work) end
    elseif what == "searchstart" then
        -- Two earlier searches, so "Recent searches" has something to show.
        BibloApi:call("search", { query = "tove ditlevsen" })
        BibloApi:call("search", { query = "orwell", filters = self.search:activeFilters() })
        self.switchTo("search", self.search)
        self.search:showStart()
    elseif what == "filters" then
        self.switchTo("search", self.search)
        self.search:runSearch(arg, 0)
        self.search:showFilters(arg)
    elseif what == "account" or what == "signin" then
        self.switchTo("account", self.account, function() self.account:showStart() end)
        if what == "signin" then self.account:signInDialog() end
    end
end

function BibloCatalog:showCatalog()
    logger.dbg("show Biblo catalog")
    local catalog = BibloCatalog:new{
        dimen = Screen:getSize(),
        covers_fullscreen = true, -- hint for UIManager:_repaint()
    }
    BibloCatalog.instance = catalog
    UIManager:show(catalog)
    return catalog
end

function BibloCatalog:onClose()
    logger.dbg("close Biblo catalog")
    if BibloCatalog.instance == self then
        BibloCatalog.instance = nil
    end
    UIManager:close(self)
    return true
end

return BibloCatalog
