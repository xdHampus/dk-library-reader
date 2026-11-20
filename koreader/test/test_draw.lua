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
local Util = require("bibloutil")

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
    -- Loads and taps inline, so draw() sees their results at once; the
    -- background path has its own test below.
    require("bibloasync").enabled = false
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

test("draw: a load runs off the UI thread", function()
    local Async = require("bibloasync")
    local ffi = require("ffi")
    pcall(ffi.cdef, "int usleep(unsigned int usec);")
    Async.enabled = true
    app:search("orwell")
    -- The load has started its libbiblo job and handed the thread back: the
    -- view is still loading, and a tap is handled meanwhile.
    UIManager:flush(2)
    ok(app.view.loading, "still loading after the job started")
    local tapped = false
    app.screen.hits = { { x = 0, y = 0, w = 10, h = 10, fn = function() tapped = true end } }
    app.screen:onTap(nil, { pos = { x = 5, y = 5 } })
    ok(tapped, "a tap while loading")
    for _ = 1, 1000 do
        if not app.view.loading then break end
        UIManager:flush(1)
        ffi.C.usleep(2000)
    end
    Async.enabled = false
    has(draw("results, loaded in the background"), "results", "results")
end)

test("draw: a protected download progresses across views", function()
    local Async = require("bibloasync")
    local biblo = require("libbiblo_lua")
    local network = require("ui/network/manager")
    local start, poll = biblo.start, biblo.poll
    local online, repaint = network.runWhenOnline, UIManager.forceRePaint
    local shown = #Stubs.shown
    UIManager:flush()
    local passed, err = pcall(function()
        Async.enabled = true
        network.runWhenOnline = function(_, cb) UIManager:nextTick(cb) end
        local started, polls, repaints = 0, 0, 0
        local finished = false
        local main_results = {
            session = { signedIn = true },
            account = { agencyId = "746100", agencyName = "Odense" },
            accounts = {},
        }
        biblo.start = function(op, args, lane)
            if op ~= "download_loan" then
                eq(lane, nil, op .. " runs on the main lane")
                ok(main_results[op], op)
                return op
            end
            eq(lane, "transfer", "a protected download goes to the transfer lane")
            eq(args.loanId, "fixture")
            started = started + 1
            return 1
        end
        biblo.poll = function(id)
            if id ~= 1 then return { ok = true, data = main_results[id] } end
            polls = polls + 1
            if polls == 1 then return nil, 25, 100 end
            if not finished then return nil, 50, 100 end
            return { ok = true, data = { saved = true } }
        end
        UIManager.forceRePaint = function() repaints = repaints + 1 end

        local reader = App.new()
        reader.screen.shown = true
        local loan = { loanId = "fixture", title = "Fixture", format = "ebook", dueDate = os.time() + 120 }
        local title_loan = { loanId = "fixture", format = "ebook" }
        local loans = { name = "loans", page = 1, loans = { loan } }
        local title = { name = "title", page = 1, work = { loan = title_loan } }
        reader.view = loans

        local button = reader:loanAction(loan)
        eq(button[1], "Download")
        reader:setDownloadRect(button.kind, button.id, 0, 0, 100, 50)
        button[2]()
        UIManager:flush(2) -- Wi-Fi callback and first worker poll
        eq(started, 1)
        eq(reader:loanAction(loan)[1], "Downloading 25%")
        eq(repaints, 2)

        reader:goTab("account")
        UIManager:flush(16)
        ok(not reader.view.loading and reader.view.account, "Account loaded while the download was pending")
        eq(reader:downloadState("loan", button.id).status, "downloading")

        reader.stack = { loans }
        reader.view = title
        eq(reader:loanAction(title_loan)[1], "Downloading 50%")
        eq(repaints, 2, "no repaint at the old coordinates")
        finished = true
        UIManager:flush()
        eq(reader:loanAction(title_loan)[1], "Read")
        eq(reader:loanAction(loan)[1], "Read")
        local stale_loan = { loanId = "fixture", format = "ebook", dueDate = loan.dueDate }
        eq(reader:loanAction(stale_loan)[1], "Read", "a late snapshot cannot hide the completed download")
        reader:setLoanSaved(loan, button.id, false)
        eq(reader:loanAction(stale_loan)[1], "Download", "removing the saved copy clears its completion")
        eq(#Stubs.shown, shown, "no completion popup")
        ok(#Stubs.errors == 0, table.concat(Stubs.errors, "; "))
    end)
    Async.enabled = false
    biblo.start, biblo.poll = start, poll
    network.runWhenOnline, UIManager.forceRePaint = online, repaint
    if not passed then error(err) end
end)

test("draw: native loan reader default, explicit preference and fallback", function()
    local embedded, native = package.loaded.bibloreader, package.loaded.biblokoreader
    local setting = Stubs.settings.biblo_loan_reader
    local loanEpub = BibloApi.loanEpub
    local shown = #Stubs.shown
    local passed, err = pcall(function()
        local native_calls, embedded_calls = 0, 0
        package.loaded.biblokoreader = { open = function()
            native_calls = native_calls + 1
            if native_calls == 1 then return false end -- ReaderUI busy
            error("native renderer unavailable")
        end }
        package.loaded.bibloreader = { open = function()
            embedded_calls = embedded_calls + 1
        end }
        BibloApi.loanEpub = function() return "fixture" end
        local reader = App.new()
        reader.screen.shown = true
        local book = { reader = "fixture-lease", ["until"] = os.time() + 60 }
        Stubs.settings.biblo_loan_reader = nil
        eq(reader:loanReader(), "native")
        reader:showLoanBook(book)
        reader:showLoanBook(book)
        eq(native_calls, 2)
        eq(embedded_calls, 2)
        eq(#Stubs.shown, shown + 2, "fallback notices")
        Stubs.settings.biblo_loan_reader = "embedded"
        eq(reader:loanReader(), "embedded")
        reader:showLoanBook(book)
        eq(native_calls, 2)
        eq(embedded_calls, 3)
    end)
    package.loaded.bibloreader, package.loaded.biblokoreader = embedded, native
    Stubs.settings.biblo_loan_reader = setting
    BibloApi.loanEpub = loanEpub
    if not passed then error(err) end
end)

test("draw: navigating away discards a pending loan reader", function()
    local Async = require("bibloasync")
    local biblo = require("libbiblo_lua")
    local start, poll, loan_epub = biblo.start, biblo.poll, biblo.loan_epub
    local shown = #Stubs.shown
    local passed, err = pcall(function()
        Async.enabled = true
        local opened, closed = false, false
        biblo.start = function(op, args)
            if op == "open_offline_loan" then
                opened = true
                return 1
            end
            eq(op, "close_loan_reader")
            eq(args.reader, "fixture-lease")
            closed = true
            return 2
        end
        biblo.poll = function(id)
            if id == 2 then return { ok = true } end
            return { ok = true, data = { reader = "fixture-lease", ["until"] = os.time() + 60 } }
        end
        biblo.loan_epub = function() error("the EPUB was requested after leaving My Loans") end

        local reader = App.new()
        reader.screen.shown = true
        reader.view = { name = "loans", page = 1 }
        Async.run(function() reader:readLoan({ loanId = "fixture", saved = true }) end)
        ok(opened, "opening the offline loan yielded")
        reader.view = { name = "account", page = 1 }
        UIManager:flush()
        ok(closed, "the unused token was closed")
        eq(#Stubs.shown, shown, "no reader or popup opened")
        ok(#Stubs.errors == 0, table.concat(Stubs.errors, "; "))
    end)
    Async.enabled = false
    biblo.start, biblo.poll, biblo.loan_epub = start, poll, loan_epub
    if not passed then error(err) end
end)

local function hasNot(text, part, what)
    ok(not text:find(part, 1, true), string.format("%s: %q drawn", what, part))
end

test("draw: a title, its editions and related lists", function()
    app:show("title", { id = KAMMERAT })
    local text = draw("title")
    has(text, "Kammerat Napoleon", "title")
    has(text, "Read a sample", "title")
    has(text, "More about this book", "title")
    hasNot(text, "Page 1 of", "title has no pager")
    eq(app.view.pages, 1, "title pages")
    app:turnPage(1)
    eq(app.view.name, "title_more", "a page turn opens More about")
    text = draw("more about")
    for _i, part in ipairs{ "Publisher", "Original title", "Editions (" } do has(text, part, "more about") end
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

test("draw: a sample download, its progress and removing it", function()
    app.panel = nil
    app:show("title", { id = KAMMERAT })
    draw("title")
    -- Progress repaints from inside the blocking call: record what they draw.
    local frames, force = {}, UIManager.forceRePaint
    UIManager.forceRePaint = function()
        Stubs.painted = {}
        app.screen:paintTo(Stubs.bb, 0, 0)
        table.insert(frames, table.concat(Stubs.painted, "\n"))
    end
    app.screen.shown = true
    Stubs.errors, Stubs.opened = {}, nil
    app:readSample(app.view.work)
    UIManager.forceRePaint = force
    app.screen.shown = nil
    ok(#Stubs.errors == 0, "progress: " .. table.concat(Stubs.errors, "; "))
    ok(#frames >= 8, "progress repaints: " .. #frames)
    has(frames[1], "Downloading", "first frame")
    ok(table.concat(frames):match("Downloading [1-9]%d%%"), "progress drawn as a percentage")
    ok(Stubs.opened and Stubs.opened:match("%.epub$"), "the sample opened")
    eq(app:downloadState("sample", KAMMERAT).status, "done", "state")

    app:open()
    app:show("title", { id = KAMMERAT })
    draw("title, downloaded")
    local st = app:downloadState("sample", KAMMERAT)
    eq(st.status, "done", "state after reload")
    local rect = app.download_rects[Util.downloadKey("sample", KAMMERAT)]
    local trash
    for _i, h in ipairs(app.screen.hits) do
        if h.x > rect.x and h.x < rect.x + rect.w and h.w == h.h then trash = h end
    end
    ok(trash, "remove button beside the sample")
    trash.fn()
    has(draw("remove?"), "from this device?", "remove panel")

    app:goTab("account")
    app:show("downloads")
    local text = draw("downloads")
    has(text, "Kammerat Napoleon", "downloads")
    has(text, "Sample", "downloads")
    eq(#app.view.items, 1, "one download")
    app:removeDownload(app.view.items[1], "Kammerat Napoleon")
    UIManager:flush()
    app.panel.buttons[1].fn()
    has(draw("downloads, removed"), "Nothing downloaded", "downloads, removed")
    eq(app:downloadState("sample", KAMMERAT).status, "idle", "state after removing")
    app:show("title", { id = KAMMERAT })
    draw("title, removed")
    eq(app:downloadState("sample", KAMMERAT).status, "idle", "state on the title page")
end)

test("draw: account and loans, signed out", function()
    app:goTab("account")
    has(draw("sign-in page"), "Sign in with your library card", "sign-in page")
    app:show("libraries")
    draw("libraries")
    app:back()
    app:show("libraries", { ask = true })
    draw("libraries, asking")
    local v = app.view
    local dialog = app.library_dialog
    ok(dialog and not dialog.closed, "the picker opens")
    dialog.input = "ode"
    app.library_ask()
    Stubs.painted = {}
    app.library_box:paintTo(Stubs.bb, 0, 0)
    local text = table.concat(Stubs.painted, "\n")
    has(text, "Odense", "picker, ode")
    hasNot(text, "Aalborg", "picker, ode")
    dialog.input = "od"
    dialog.buttons[1][2].callback()
    eq(v.query, "od", "Show filters the list")
    text = draw("libraries, filtered")
    has(text, "Odense", "filtered")
    hasNot(text, "Aalborg", "filtered")
    hasNot(text, "Page 1 of", "filtered fits a page")
    app:askLibrary(v)
    app.library_dialog.input = "københavn"
    app.library_dialog.buttons[1][2].callback()
    eq(BibloApi:agency(), "710100", "the only match is chosen")
    eq(app.view.name, "account", "back on the account page")
    BibloApi:setAgency("746100")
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
    has(draw("title, signed in"), "Read a sample", "not on loan: the sample")
    app:show("title", { id = NINETEEN })
    local text = draw("title, on loan")
    has(text, "On loan", "on loan")
    hasNot(text, "Read a sample", "on loan: no sample")
    app:showMore(app.view)
    hasNot(draw("more about, on loan"), "Read a sample", "on loan: no sample link")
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
