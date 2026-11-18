--[[--
Draw smoke test: every view loads from the real libbiblo in offline mock mode
and draws through the real canvas onto stub widgets, without an error.
It signs in only the sample patrons of lib/mock, which never leave the
machine (BIBLO_MOCK=all).
]]

local Stubs = require("stubs")
local T = require("testlib")
local test, eq, ok = T.test, T.eq, T.ok
local UIManager = Stubs.UIManager

local function exists(path)
    local f = io.open(path, "rb")
    if f then f:close() end
    return f ~= nil
end

if not pcall(require, "libbiblo_lua") then
    if os.getenv("BIBLO_REQUIRE_LIB") == "1" then
        test("draw: libbiblo_lua", function() error("libbiblo_lua.so not found") end)
    else
        test("draw", function() T.skip("libbiblo_lua.so not found; see run.lua") end)
    end
    return
end

local BibloApi, App, app

--- Runs what is scheduled, paints the screen and returns what it painted as
--- one string. Fails on anything logged as an error or a view error.
local function draw(what)
    UIManager:flush()
    Stubs.errors, Stubs.painted = {}, {}
    app.screen:paintTo(Stubs.bb, 0, 0)
    ok(#Stubs.errors == 0, what .. ": " .. table.concat(Stubs.errors, "; "))
    ok(not app.view.loading, what .. ": still loading")
    ok(not app.view.error, what .. ": " .. tostring(app.view.error))
    return table.concat(Stubs.painted, "\n")
end

local function has(text, part, what)
    ok(text:find(part, 1, true), string.format("%s: %q not drawn", what, part))
end

local KAMMERAT = "work-of:870970-basis:01572571"
local NINETEEN = "work-of:870970-basis:07813414"

test("draw: setup", function()
    Stubs.settings.biblo_language = "en"
    BibloApi = require("bibloapi")
    BibloApi.mock_dir = exists(T.plugin .. "/mock/account.json") and (T.plugin .. "/mock") or T.repo_mock
    eq(BibloApi:mockMode(), "all")
    App = require("bibloapp")
    app = App.new(function() end)
    app:open()
end)

test("draw: home, signed out", function()
    has(draw("discover"), "Discover", "discover")
    eq(app.view.name, "home")
    ok(#app.view.shelves > 0, "shelves")
    local shelf = app.view.shelves[1]
    for _i, section in ipairs{ "always", "categories" } do
        app.home_section = section
        app:goTab("home")
        draw(section)
    end
    local cat = app.view.categories[1]
    app:show("category", { id = cat.id, title = cat.title })
    has(draw("category"), cat.title, "category")
    app:show("shelf", { title = shelf.title, items = shelf.items })
    has(draw("shelf"), shelf.title, "shelf")
    app:turnPage(1)
    draw("shelf page 2")
    app:back()
    app:back()
    draw("back")
end)

test("draw: search", function()
    app:goTab("search")
    draw("search, empty")
    app:search("orwell")
    local text = draw("results")
    has(text, "results", "results")
    app:turnPage(1)
    draw("results page 2")
    app:show("filters", { query = "orwell" })
    has(draw("filters"), "Clear", "filters")
    app:turnPage(1)
    draw("filters page 2")
    app:show("suggest", { query = "orwell" })
    draw("suggest")
end)

test("draw: a title, its editions and related lists", function()
    app:show("title", { id = KAMMERAT })
    has(draw("title"), "Kammerat Napoleon", "title")
    app:turnPage(1)
    has(draw("title page 2"), "Original title", "title page 2")
    local w = app.view.work
    app:show("editions", { work = w })
    draw("editions")
    app:show("edition", { record = w.records[1], work = w })
    draw("edition")
    local r = w.related and w.related[1]
    if r then
        app:show("related", { title = r.title, url = r.url })
        draw("related")
    end
    app:borrow(w)
    has(draw("borrow, signed out"), "Sign in first", "needSignIn")
end)

test("draw: account and loans, signed out", function()
    app:goTab("account")
    has(draw("sign-in page"), "Sign in with your library card", "sign-in page")
    app:show("libraries")
    draw("libraries")
    app:goTab("loans")
    has(draw("loans, signed out"), "Sign in on the Account tab", "loans, signed out")
end)

test("draw: signed in", function()
    -- The sample patron in lib/mock/account.json.
    ok(BibloApi:call("login", { card = "0101231234", pin = "1234" }), "mock sign-in")
    app:goTab("account")
    has(draw("account"), "LIBRARY CARD", "account")
    for _i, name in ipairs{ "favorites", "messages", "fees", "settings", "help" } do
        app:goTab("account")
        app:show(name)
        draw(name)
    end
    app:goTab("account")
    app:show("messages")
    UIManager:flush()
    app:show("message", { message = app.view.items[1] })
    draw("message")
    app.loans_reservations = false
    app:goTab("loans")
    has(draw("loans"), "Loans (", "loans")
    app:showLoanRules()
    has(draw("how loans work"), "How loans work", "rules panel")
    app.loans_reservations = true
    app:goTab("loans")
    has(draw("reservations"), "Reservations (", "reservations")
    app:show("title", { id = KAMMERAT })
    draw("title, signed in")
end)

test("draw: two people on one device", function()
    local first = BibloApi:call("accounts")[1]
    ok(BibloApi:call("login", { card = "1503085678", pin = "1234" }), "second mock sign-in")
    BibloApi:call("switch_account", { id = first.id })
    app:goTab("account")
    has(draw("account, shared"), "PEOPLE ON THIS DEVICE", "account, shared")
    app:goTab("loans")
    draw("loans, shared")
    app:show("title", { id = KAMMERAT })
    UIManager:flush()
    app:borrow(app.view.work)
    has(draw("whose card"), "on whose card?", "whose card")
    app:choosePerson()
    has(draw("who is reading"), "Who is reading?", "who is reading")
end)

test("draw: in Danish", function()
    Stubs.settings.biblo_language = "da"
    app:goTab("loans")
    has(draw("lån"), "Lån (", "loans in Danish")
    app:goTab("account")
    draw("konto")
    app:show("title", { id = NINETEEN })
    draw("titel")
    app:goTab("home")
    draw("hjem")
    Stubs.settings.biblo_language = "en"
end)

test("BIBLO_DEMO does nothing outside BIBLO_MOCK=all", function()
    local calls = {}
    local call = BibloApi.call
    BibloApi.call = function(self, op, args) table.insert(calls, op) return call(self, op, args) end
    Stubs.setenv("BIBLO_MOCK", "account")
    UIManager.queue = {}
    local Biblo = require("main")
    Stubs.setenv("BIBLO_DEMO", "shared:loans")
    local plugin = setmetatable({ ui = { menu = { registerToMainMenu = function() end } } }, { __index = Biblo })
    plugin:init()
    eq(#UIManager.queue, 0, "nothing scheduled")
    require("biblodemo").run(app, "shared:loans")
    eq(#calls, 0, "no library calls")
    Stubs.setenv("BIBLO_DEMO", nil)
    Stubs.setenv("BIBLO_MOCK", "all")
    BibloApi.call = call
end)

test("opening Biblo again reuses the open one", function()
    local Biblo = require("main")
    local plugin = setmetatable({ ui = {} }, { __index = Biblo })
    app:close()
    local a = plugin:showCatalog()
    eq(plugin:showCatalog(), a, "same app")
    UIManager:flush()
    a:close()
    eq(App.instance, nil, "closed")
end)
