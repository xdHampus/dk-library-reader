--[[--
The Account tab: the sign-in page or the account, and what hangs off it
(libraries, want-to-read, messages, fees, settings, help).
]]

local NetworkMgr = require("ui/network/manager")
local _ = require("bibloi18n")
local T = require("ffi/util").template

local BibloApi = require("bibloapi")
local I18n = require("bibloi18n")
local Kit = require("biblokit")
local Util = require("bibloutil")
local px = Kit.px

local V = {}

V.account = {
    load = function(app, v)
        v.signedIn = BibloApi:signedIn()
        v.mock = BibloApi:mockMode() ~= ""
        if not v.signedIn then
            v.library = BibloApi:agencyName() or BibloApi:agency()
            return
        end
        local a, err = BibloApi:call("account")
        if not a then v.error = err return end
        BibloApi:rememberAgencyName(a.agencyId, a.agencyName)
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
            table.insert(rows, { kind = "banner", label = T(_("Unpaid fees: %1"), Util.formatKroner(a.feesOutstanding)),
                sub = _("Pay at your library or in the Biblo app."), fn = function() app:show("fees") end })
        end
        if shared then
            table.insert(rows, { kind = "header", label = _("People on this device") })
            for _i, p in ipairs(v.people) do
                table.insert(rows, { label = p.name, value = p.active and _("Active") or _("Switch ›"),
                    fn = (not p.active) and function() app:switchTo(p) end or nil })
            end
            table.insert(rows, { label = _("Add another person"), value = "+", fn = function() app:signInDialog() end })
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
            table.insert(rows, { label = _("Add another person"), value = "+", fn = function() app:signInDialog() end })
        end
        table.insert(rows, { kind = "button", label = shared and T(_("Sign out %1"), Util.firstName(a.name)) or _("Sign out"),
            fn = function() app:signOut(a, shared) end })
        if v.mock then table.insert(rows, { kind = "note", label = _("Demo account: nothing is sent to the library.") }) end
        app:rowsPage(c, v, rows, Kit.contentTop() + px(10))
    end,
}

V.libraries = {
    load = function(app, v)
        app.fetchInto(v, "items", "agencies")
        v.current = BibloApi:agency()
    end,
    draw = function(app, c, v)
        app:header(c, _("Choose your library"))
        if app:pending(c, v) then return end
        local top, rowH = Kit.contentTop(), px(110)
        local per = math.max(1, math.floor((Kit.contentBottom() - top) / rowH))
        local y = top
        local from, to = app:slice(v, #v.items, per)
        for i = from, to do
            local l = v.items[i]
            local sel = l.id == v.current
            c:text(px(Kit.MARGIN), y + px(30), l.name, 34, sel, 0, Kit.W - 2 * px(Kit.MARGIN) - px(80), 1)
            if sel then c:icon("check", Kit.W - px(Kit.MARGIN) - px(50), y + px(30), px(48), true) end
            c:hit(0, y, Kit.W, rowH, function()
                local ok, e = BibloApi:setAgency(l.id)
                if not ok then return Kit.notice(e) end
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
        app.fetchInto(v, "items", "favorites")
    end,
    draw = function(app, c, v)
        app:header(c, _("Want to read"))
        if app:pending(c, v) then return end
        if #v.items == 0 then return c:centerMessage(_("Nothing on your want-to-read list")) end
        app:bookList(c, v, v.items, Kit.contentTop() + px(10), Util.searchDetail, nil, true)
    end,
}

V.messages = {
    load = function(app, v)
        app.fetchInto(v, "items", "messages")
    end,
    draw = function(app, c, v)
        app:header(c, _("Messages"))
        if app:pending(c, v) then return end
        if #v.items == 0 then return c:centerMessage(_("You have no messages")) end
        local x, w = px(Kit.MARGIN), Kit.W - 2 * px(Kit.MARGIN)
        local top, rowH = Kit.contentTop() + px(10), px(160)
        local per = math.max(1, math.floor((Kit.contentBottom() - top) / rowH))
        local y = top
        local from, to = app:slice(v, #v.items, per)
        for i = from, to do
            local m = v.items[i]
            local tx = x + px(36)
            if not m.seen then c:icon("dot", x, y + px(38), px(20)) end
            local d = Util.shortDate(m.created)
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
        y = y + c:text(x, y, Util.formatDate(m.created, true), 28, false, 0.4) + px(40)
        y = y + c:text(x, y, m.body or "", 32, false, 0.1, w, 18) + px(60)
        c:button(x, y, w, px(104), _("Delete message"), false, function()
            app:openPanel{
                title = _("Delete this message?"),
                body = _("It's removed from your messages on every device."),
                buttons = { { label = _("Delete"), fn = function()
                    NetworkMgr:runWhenOnline(function()
                        local ok, e = BibloApi:call("delete_messages", { ids = { m.id } })
                        if not ok then return Kit.notice(e) end
                        app:markStale()
                        app:back()
                    end)
                end }, { label = _("Cancel") } },
            }
        end)
    end,
}

V.fees = {
    load = function(app, v)
        app.fetchInto(v, "items", "fees")
    end,
    draw = function(app, c, v)
        app:header(c, _("Unpaid fees"))
        if app:pending(c, v) then return end
        local rows = {}
        if #v.items == 0 then table.insert(rows, { label = _("No unpaid fees") }) end
        for _i, f in ipairs(v.items) do
            table.insert(rows, { label = f.reason or _("Fee"), value = Util.formatKroner(f.amount),
                sub = f.created and T(_("Since %1"), Util.formatDate(f.created, true)) or nil })
        end
        table.insert(rows, { kind = "note", label = _("Fees are paid on your library's website, not in Biblo.") })
        app:rowsPage(c, v, rows, Kit.contentTop() + px(10))
    end,
}


local LANGUAGE_NAMES = { da = "Dansk", en = "English" }

local function languageLabel()
    local choice = I18n.setting()
    if os.getenv("BIBLO_LANG") == "da" or os.getenv("BIBLO_LANG") == "en" then return LANGUAGE_NAMES[I18n.language()] end
    if choice == "da" or choice == "en" then return LANGUAGE_NAMES[choice] end
    return T(_("Automatic (%1)"), LANGUAGE_NAMES[I18n.language()])
end

V.settings = {
    load = function(app, v)
        app.fetchInto(v, "account", "account")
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

return V
