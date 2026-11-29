--[[--
BIBLO_DEMO: open one screen at startup, for the README screenshots.

main.lua loads this only in fully offline mock mode (BIBLO_MOCK=all), because
it signs in with made-up card numbers that must never reach a real library.
Specs (`what` or `what:arg`):

  frontpage | always | categories | category:<n> | search:<query> |
  type:<text> (the search box with suggestions) | pick:<text> (and a tap on
  the first one) | searchstart | filters:<query> | title:<workId> |
  title2:<workId> (its "More about this book") | mytitle:<workId> |
  borrow:<workId> | editions:<workId> | sample:<workId> |
  downloading:<workId> (the sample's download, frozen past 60 %) |
  downloaded:<workId> (the title with its sample saved) | downloads |
  native-reader[:expired] | loans | loan-downloads | reservations | favorites | account | signedout | signin |
  messages | message | settings | fees | rules | libraries |
  libpick:<text> (the library picker, <text> typed) | people |
  shared:<spec> (two people signed in)
]]

local UIManager = require("ui/uimanager")

local BibloApi = require("bibloapi")
local BibloCovers = require("biblocovers")
local Kit = require("biblokit")
local px = Kit.px

local Demo = {}

-- The sample patrons in lib/mock/account.json; mock mode takes any PIN.
local CARD, CARD2, PIN = "0101231234", "1503085678", "1234"

local ACCOUNT_SCREENS = {
    borrow = true, loans = true, ["loan-downloads"] = true, reservations = true, favorites = true, account = true, mytitle = true,
    messages = true, message = true, settings = true, fees = true, rules = true, people = true,
}

function Demo.run(app, spec)
    if BibloApi:mockMode() ~= "all" then return end
    local what, arg = spec:match("^([^:]+):?(.*)$")
    if what == "shared" then
        local first = BibloApi:call("login", { card = CARD, pin = PIN })
        BibloApi:call("login", { card = CARD2, pin = PIN })
        if first then BibloApi:call("switch_account", { id = first.id }) end
        return Demo.run(app, arg)
    end
    if ACCOUNT_SCREENS[what] and not BibloApi:signedIn() then
        BibloApi:call("login", { card = CARD, pin = PIN })
    end
    local function work(id) return BibloApi:call("work", { id = id }) end
    local function typeInSearch(text)
        app:goTab("search")
        app:askSearch()
        app.search_dialog:setInputText(text)
        UIManager:scheduleIn(0.5, app.search_ask)
    end
    if what == "frontpage" then app:goTab("home")
    elseif what == "always" then app.home_section = "always" app:goTab("home")
    elseif what == "categories" then app.home_section = "categories" app:goTab("home")
    elseif what == "category" then
        local cats = BibloApi:call("categories") or {}
        local cat = cats[tonumber(arg) or 1]
        app.home_section = "categories"
        app:goTab("home")
        if cat then app:show("category", { id = cat.id, title = cat.title }) end
    elseif what == "search" then app:search(arg)
    elseif what == "type" then typeInSearch(arg)
    elseif what == "pick" then
        typeInSearch(arg)
        UIManager:scheduleIn(2, function()
            local d = app.search_box.dimen
            local Event, Geom = require("ui/event"), require("ui/geometry")
            UIManager:sendEvent(Event:new("Gesture",
                { ges = "tap", pos = Geom:new{ x = d.x + px(100), y = d.y + px(40), w = 0, h = 0 } }))
        end)
    elseif what == "searchstart" then  -- two recent searches
        BibloApi:call("search", { query = "tove ditlevsen" })
        BibloApi:call("search", { query = "orwell", filters = app:activeFilters() })
        app:goTab("search")
    elseif what == "filters" then
        app:search(arg)
        app:show("filters", { query = arg })
    elseif what == "title" or what == "mytitle" then app:show("title", { id = arg })
    elseif what == "title2" then
        app:show("title", { id = arg })
        UIManager:scheduleIn(1.5, function() app:turnPage(1) end)
    elseif what == "borrow" then
        app:show("title", { id = arg })
        UIManager:scheduleIn(1, function() local w = work(arg) if w then app:borrow(w) end end)
    elseif what == "editions" then
        local w = work(arg)
        if w then app:show("editions", { work = w }) end
    elseif what == "sample" then
        local w = work(arg)
        if w then app:readSample(w) end
    elseif what == "downloading" then
        app:show("title", { id = arg })
        local w, tries = work(arg), 0
        local function start()
            if not w then return end
            -- After the cover has come (it queues behind the front page's).
            local view = app.view.work
            local cover = view and view.cover
            tries = tries + 1
            if cover and not BibloCovers:isCached(cover) and tries < 120 then
                return UIManager:scheduleIn(1, start)
            end
            -- Hold the download once it passes 60 %, for the screenshot. The
            -- progress callback has to run inside the download, so this one
            -- runs inline rather than on libbiblo's background thread.
            require("bibloasync").enabled = false
            local call = BibloApi.call
            BibloApi.call = function(api, op, args, progress)
                if not progress then return call(api, op, args) end
                return call(api, op, args, function(done, total)
                    local go = progress(done, total)
                    if total > 0 and done / total >= 0.6 then os.execute("sleep 60") end
                    return go
                end)
            end
            UIManager:scheduleIn(1, function() app:readSample(w) end)
        end
        UIManager:scheduleIn(1.5, start)
    elseif what == "downloaded" then
        BibloApi:call("sample", { id = arg })
        app:show("title", { id = arg })
    elseif what == "downloads" then
        for _i, id in ipairs{ "work-of:870970-basis:01572571", "work-of:870970-basis:07813414" } do
            BibloApi:call("sample", { id = id })
        end
        app:goTab("account")
        app:show("downloads")
    elseif what == "libpick" then
        app:goTab("account")
        app:show("libraries", { ask = true })
        UIManager:scheduleIn(1, function()
            if not app.library_dialog then return end
            app.library_dialog:setInputText(arg)
            UIManager:scheduleIn(0.5, app.library_ask)
        end)
    elseif what == "native-reader" then
        -- Feed the bundled, unprotected EPUB fixture through the same native
        -- path without making a provider request or changing a live account.
        local fixture = assert(io.open(require("bibloutil").pluginDir() .. "/mock/samples/offline-sample.epub", "rb"))
        local bytes = fixture:read("*a")
        fixture:close()
        local call, loanEpub = BibloApi.call, BibloApi.loanEpub
        local active = true
        BibloApi.loanEpub = function() return bytes end
        BibloApi.call = function(api, op, args, ...)
            if op == "loan_reader_status" or op == "close_loan_reader" then
                if args.reader == "mock-native-epub" then
                    if op == "close_loan_reader" then
                        BibloApi.call, BibloApi.loanEpub = call, loanEpub
                        return {}
                    end
                    return active and {} or nil, "Fixture reading session ended"
                end
            end
            return call(api, op, args, ...)
        end
        assert(app:loanReader() == "native", "The default loan reader is not native")
        app:showLoanBook({ reader = "mock-native-epub", ["until"] = os.time() + 60 })
        local reader = require("apps/reader/readerui")
        local original = assert(reader.instance, "Native EPUB fixture did not open")
        if arg == "expired" then
            local file = original.document.file
            UIManager:scheduleIn(1, function()
                original:reloadDocument()
                assert(reader.instance ~= original and reader.instance.document.file == file,
                    "Native EPUB fixture did not reload")
            end)
            UIManager:scheduleIn(3, function() active = false end)
            UIManager:scheduleIn(5, function()
                assert(not reader.instance, "The expired fixture is still open")
                assert(not require("libs/libkoreader-lfs").symlinkattributes(file), "The fixture path survived expiry")
                assert(G_reader_settings:readSetting("lastfile") ~= file, "The loan was added to history")
            end)
        end
    elseif what == "loans" or what == "loan-downloads" then
        app.demoLoanDownloads = what == "loan-downloads"
        app.loans_reservations = false
        app:goTab("loans")
    elseif what == "reservations" then app.loans_reservations = true app:goTab("loans")
    elseif what == "favorites" then app:goTab("account") app:show("favorites")
    elseif what == "messages" then app:goTab("account") app:show("messages")
    elseif what == "message" then
        app:goTab("account")
        local list = BibloApi:call("messages") or {}
        if list[1] then app:show("message", { message = list[1] }) end
    elseif what == "fees" then app:goTab("account") app:show("fees")
    elseif what == "settings" then app:goTab("account") app:show("settings")
    elseif what == "rules" then app.loans_reservations = false app:goTab("loans") app:showLoanRules()
    elseif what == "libraries" then app:goTab("account") app:show("libraries")
    elseif what == "people" then app:goTab("account") app:choosePerson()
    elseif what == "account" or what == "signedout" then app:goTab("account")
    elseif what == "signin" then
        app:goTab("account")
        -- After the page has loaded, so the dialog can name the library.
        UIManager:scheduleIn(0.5, function() app:signInDialog() end)
    end
end

return Demo
