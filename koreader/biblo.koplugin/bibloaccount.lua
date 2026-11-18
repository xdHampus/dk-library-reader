--[[--
Account tab: your library and card, how much of your loan quota is used, and
your loans, reservations and want-to-read list.

Signed out it is where you pick a library and sign in. Real Biblo sign-in goes
through login.bib.dk, which libbiblo does not drive yet, so in the default mock
mode any card number and PIN sign in to a local sample account.
]]

local ConfirmBox = require("ui/widget/confirmbox")
local InfoMessage = require("ui/widget/infomessage")
local ButtonDialog = require("ui/widget/buttondialog")
local InputDialog = require("ui/widget/inputdialog")
local MultiInputDialog = require("ui/widget/multiinputdialog")
local TextViewer = require("ui/widget/textviewer")
local NetworkMgr = require("ui/network/manager")
local Screen = require("device").screen
local UIManager = require("ui/uimanager")
local _ = require("bibloi18n")
local T = require("ffi/util").template

local BibloApi = require("bibloapi")
local BibloItem = require("bibloitem")
local BibloView = require("bibloview")

local BibloAccount = BibloView:extend{
    -- Loans and reservations read best as rows with their dates; the grid
    -- toggle in the title bar is still there.
    view_mode = "list",
    width = Screen:getWidth(),
    height = Screen:getHeight() * 0.9,
    no_title = false,
    parent = nil,
}

local function row(text, callback)
    return { text = text, deletable = false, editable = false, callback = callback }
end

local function notice(text, timeout)
    UIManager:show(InfoMessage:new{ text = text, timeout = timeout })
end

function BibloAccount:init()
    self.title = _("Account")
    self.title_bar_left_icon = nil
    self.item_table = { row(_("Loading…")) }
    self:setupViewToggle()
    BibloView.init(self)
end

function BibloAccount:showPage(title, item_table, on_back)
    self:showRecords(title, item_table, on_back or function() self:showStart() end)
end

function BibloAccount:libraryName()
    local agency = BibloApi:call("agency")
    return agency and agency.name or BibloApi:agency()
end

local function header(text) return { kind = "header", text = text, deletable = false, editable = false } end
local function note(text) return { kind = "note", text = text, deletable = false, editable = false } end
local function setting(text, value, hint, callback)
    return { text = text, value = value, hint = hint, callback = callback, deletable = false, editable = false }
end
local function buttonRow(text, callback)
    return { kind = "button", text = text, callback = callback, deletable = false, editable = false }
end

function BibloAccount:signedOutRows()
    local rows = {
        header(_("Your library")),
        setting(_("Library"), self:libraryName(), nil, function() self:showLibraries() end),
        buttonRow(_("Sign in with your library card"), function() self:signInDialog() end),
    }
    if BibloApi:mockMode() ~= "" then
        table.insert(rows, note(_("Demo mode: any card number and PIN opens a sample account. Nothing is sent to the library.")))
    end
    return rows
end

function BibloAccount:showStart()
    NetworkMgr:runWhenOnline(function()
        if not BibloApi:signedIn() then
            self:showRecords(_("Account"), self:signedOutRows())
            return
        end
        local account, err = BibloApi:call("account")
        if not account then
            self:showRecords(_("Account"), { row(err) })
            return
        end
        local rows = {}
        local accounts = BibloApi:accounts()
        local shared = #accounts > 1
        if shared then
            -- Everyone on this device: one row, tap to switch (no PIN).
            table.insert(rows, setting(_("Person"), T(_("%1 · switch ›"), account.name), nil, function()
                self:choosePerson(accounts)
            end))
        end
        if (account.feesOutstanding or 0) > 0 then
            table.insert(rows, setting(_("Unpaid fees"), BibloApi.formatKroner(account.feesOutstanding),
                nil, function() self:showFees() end))
        end
        table.insert(rows, header(T(_("%1's card"), account.name ~= "" and account.name or _("Your"))))
        table.insert(rows, setting(_("Card"), account.card or ""))
        table.insert(rows, setting(_("Library"), account.agencyName or account.agencyId))

        -- Biblo's own quota display: borrowed and left, per kind.
        table.insert(rows, header(_("Borrowing")))
        local rules = function() BibloItem.showLoanRules(account.id) end
        for _i, q in ipairs(account.quotas or {}) do
            local ebook = q.kind == "ebook"
            table.insert(rows, setting(ebook and _("E-books") or _("Audiobooks"),
                T(_("%1 borrowed / %2 left"), q.used, math.max(0, q.max - q.used)), nil, rules))
        end
        table.insert(rows, setting(_("Always available"),
            T(_("%1 of %2"), account.blueUsed or 0, account.blueMax or 30), nil, rules))

        table.insert(rows, header(_("Your shelf")))
        table.insert(rows, setting(_("Loans"), tostring(account.loans or 0), nil, function()
            self:showLoans(false, shared and account.id or nil)
        end))
        table.insert(rows, setting(_("Reservations"),
            account.reservationMax and account.reservationMax > 0
                and T(_("%1 of %2"), account.reservations or 0, account.reservationMax)
                or tostring(account.reservations or 0),
            nil, function() self:showReservations() end))
        table.insert(rows, setting(_("Want to read"), tostring(account.favorites or 0), nil, function() self:showFavorites() end))
        table.insert(rows, setting(_("Messages"),
            (account.unreadMessages or 0) > 0 and T(_("%1 new ›"), account.unreadMessages) or nil,
            nil, function() self:showMessages() end))

        table.insert(rows, setting(_("Settings"), nil, nil, function() self:showSettings(account) end))
        local foot = _("Tap a loan count to see how loans work.")
        if BibloApi:mockMode() ~= "" then foot = foot .. " " .. _("Demo account: nothing is sent to the library.") end
        table.insert(rows, note(foot))
        self:showRecords(_("Account"), rows)
    end)
end

function BibloAccount:showLibraries()
    NetworkMgr:runWhenOnline(function()
        local agencies, err = BibloApi:call("agencies")
        if not agencies then return notice(err) end
        local current = BibloApi:agency()
        local rows = {}
        for _i, a in ipairs(agencies) do
            local text = a.id == current and T(_("%1 ✓"), a.name) or a.name
            table.insert(rows, row(text, function()
                local ok, e = BibloApi:setAgency(a.id)
                if not ok then return notice(e) end
                self:showStart()
            end))
        end
        self:showPage(_("Choose your library"), rows)
    end)
end

function BibloAccount:signInDialog()
    local dialog
    dialog = MultiInputDialog:new{
        title = T(_("Sign in to %1"), self:libraryName()),
        fields = {
            { text = "", hint = _("Card number or CPR") },
            { text = "", hint = _("PIN"), text_type = "password" },
        },
        buttons = { {
            {
                text = _("Cancel"),
                id = "close",
                callback = function() UIManager:close(dialog) end,
            },
            {
                text = _("Sign in"),
                is_enter_default = true,
                callback = function()
                    local fields = dialog:getFields()
                    UIManager:close(dialog)
                    self:signIn(fields[1], fields[2])
                end,
            },
        } },
    }
    UIManager:show(dialog)
    dialog:onShowKeyboard()
end

function BibloAccount:signIn(card, pin)
    NetworkMgr:runWhenOnline(function()
        local session, err = BibloApi:call("login", { card = card, pin = pin })
        if not session then return notice(err) end
        notice(_("Signed in."), 2)
        self:showStart()
    end)
end

function BibloAccount:signOut(account)
    local shared = BibloApi:shared()
    UIManager:show(ConfirmBox:new{
        text = shared and T(_("Sign %1 out of Biblo on this device? Everyone else stays signed in."), account.name)
            or _("Sign out of Biblo on this device?"),
        ok_text = _("Sign out"),
        ok_callback = function()
            BibloApi:call("logout", { account = account and account.id or nil })
            self:showStart()
        end,
    })
end

function BibloAccount:needSignIn(title)
    self:showPage(title, { row(_("Sign in on the Account tab to see this."), function() self:showStart() end) })
end

--- `as_tab`: opened from the Loans tab, so there is nothing to go back to.
--- `account`: one person's loans; by default everyone's on this device.
function BibloAccount:showLoans(as_tab, account)
    local title = _("Loans")
    NetworkMgr:runWhenOnline(function()
        if not BibloApi:signedIn() then return self:needSignIn(title) end
        local shared = BibloApi:shared()
        local loans, err = BibloApi:call("loans", { account = account })
        if not loans then return self:showPage(title, { row(err) }) end
        local can_borrow = BibloApi:session().canBorrow
        local reload = function() self:showLoans(as_tab, account) end
        local rows = {}
        local fees = BibloApi:call("fees") or {}
        local owed = 0
        for _i, f in ipairs(fees) do owed = owed + (f.amount or 0) end
        if owed > 0 then
            local fee = row(T(_("Unpaid fees: %1 · see Account"), BibloApi.formatKroner(owed)),
                function() self:showFees() end)
            fee.bar = "top"
            table.insert(rows, fee)
        end
        local renewable = {}
        for _i, loan in ipairs(loans) do if loan.renewable then table.insert(renewable, loan) end end
        if #renewable > 1 then
            local renew_all = row(T(_("Renew all renewable (%1)"), #renewable),
                function() BibloItem.renew(renewable, reload) end)
            renew_all.bar = "top"
            table.insert(rows, renew_all)
        end
        if #loans == 0 then table.insert(rows, row(_("No loans right now"))) end
        for _i, loan in ipairs(loans) do
            local status = BibloApi.urgency(loan.dueDate)
            local owner = shared and not account and BibloApi.ownerName(loan)
            if owner then status = T(_("%1 · %2"), owner, status) end
            local entry = BibloView.recordRow(loan, function() BibloItem.show(self, loan) end, status)
            if loan.renewable then
                entry.action = { text = _("Renew"), callback = function() BibloItem.renew({ loan }, reload) end }
            elseif can_borrow then
                -- Real returns aren't built yet; only the demo accounts return here.
                entry.action = { text = _("Return"), callback = function()
                    BibloItem.returnLoan(loan, loan, reload)
                end }
            end
            table.insert(rows, entry)
        end
        if as_tab then self:showRecords(title, rows) else self:showPage(title, rows) end
    end)
end

--- Ready to borrow first (with the deadline), then the ones in the queue.
function BibloAccount:showReservations()
    NetworkMgr:runWhenOnline(function()
        if not BibloApi:signedIn() then return self:needSignIn(_("Reservations")) end
        local list, err = BibloApi:call("reservations")
        if not list then return self:showPage(_("Reservations"), { row(err) }) end
        local can_borrow = BibloApi:session().canBorrow
        local reload = function() self:showReservations() end
        local ready, waiting = {}, {}
        for _i, r in ipairs(list) do
            table.insert(r.status == "ready" and ready or waiting, r)
        end
        local rows = {}
        if #list == 0 then table.insert(rows, row(_("No reservations"))) end
        local shared = BibloApi:shared()
        for _i, r in ipairs(ready) do
            local status = r.readyUntil and r.readyUntil > 0
                and T(_("Ready · borrow by %1"), BibloApi.formatDate(r.readyUntil)) or _("Ready to borrow")
            local owner = shared and BibloApi.ownerName(r)
            if owner then status = T(_("%1 · %2"), owner, status) end
            local entry = BibloView.recordRow(r, function() BibloItem.show(self, r) end, status)
            if can_borrow then
                entry.action = { text = _("Borrow"), callback = function()
                    BibloItem.convertReservation(r, r.title, reload)
                end }
            end
            table.insert(rows, entry)
        end
        for _i, r in ipairs(waiting) do
            local status
            if r.queuePosition then
                status = T(_("In queue · %1 ahead of you"), r.queuePosition)
            elseif r.expectedDate and r.expectedDate > 0 then
                status = T(_("In queue · expected around %1"), BibloApi.formatDate(r.expectedDate))
            else
                status = _("In queue")
            end
            local owner = shared and BibloApi.ownerName(r)
            if owner then status = T(_("%1 · %2"), owner, status) end
            table.insert(rows, BibloView.recordRow(r, function() BibloItem.show(self, r) end, status))
        end
        local title = #ready > 0 and T(_("Reservations · %1 ready"), #ready) or _("Reservations")
        self:showPage(title, rows)
    end)
end

function BibloAccount:showFavorites()
    local title = _("Want to read")
    NetworkMgr:runWhenOnline(function()
        if not BibloApi:signedIn() then return self:needSignIn(title) end
        local works, err = BibloApi:call("favorites")
        if not works then return self:showPage(title, { row(err) }) end
        local rows = {}
        if #works == 0 then table.insert(rows, row(_("Nothing on your want-to-read list"))) end
        for _i, w in ipairs(works) do
            table.insert(rows, BibloView.recordRow(w, function() BibloItem.show(self, w) end))
        end
        self:showPage(title, rows)
    end)
end

--- Switch person on a shared device; no PIN needed.
function BibloAccount:choosePerson(accounts)
    local dialog
    local buttons = {}
    for _i, acc in ipairs(accounts) do
        table.insert(buttons, { {
            text = acc.active and T(_("%1 ✓"), acc.name) or acc.name,
            callback = function()
                UIManager:close(dialog)
                if acc.active then return end
                local ok, e = BibloApi:call("switch_account", { id = acc.id })
                if not ok then return notice(e) end
                notice(T(_("Switched to %1."), acc.name), 1)
                self:showStart()
            end,
        } })
    end
    table.insert(buttons, { { text = _("Add another person"), callback = function()
        UIManager:close(dialog)
        self:signInDialog()
    end } })
    table.insert(buttons, { { text = _("Cancel"), callback = function() UIManager:close(dialog) end } })
    dialog = ButtonDialog:new{ title = _("Who is reading?"), title_align = "center", buttons = buttons }
    UIManager:show(dialog)
end

--- The library's messages, newest first; new ones marked.
function BibloAccount:showMessages()
    NetworkMgr:runWhenOnline(function()
        if not BibloApi:signedIn() then return self:needSignIn(_("Messages")) end
        local list, err = BibloApi:call("messages")
        if not list then return self:showPage(_("Messages"), { row(err) }) end
        local rows = {}
        if #list == 0 then table.insert(rows, row(_("You have no messages"))) end
        for _i, m in ipairs(list) do
            table.insert(rows, setting((m.seen and "" or "● ") .. (m.title or ""),
                m.seen and BibloApi.formatDate(m.created) or _("New"),
                (m.body or ""):gsub("%s+", " "),
                function() self:openMessage(m) end))
        end
        self:showPage(_("Messages"), rows)
    end)
end

function BibloAccount:openMessage(m)
    if not m.seen then BibloApi:call("message_seen", { id = m.id }) end
    local viewer
    viewer = TextViewer:new{
        title = m.title,
        text = (m.body or "") .. "\n\n" .. BibloApi.formatDate(m.created, true),
        buttons_table = { {
            {
                text = _("Delete"),
                callback = function()
                    UIManager:close(viewer)
                    local ok, e = BibloApi:call("delete_messages", { ids = { m.id } })
                    if not ok then return notice(e) end
                    self:showMessages()
                end,
            },
            {
                text = _("Close"),
                callback = function()
                    UIManager:close(viewer)
                    self:showMessages()
                end,
            },
        } },
    }
    UIManager:show(viewer)
end

function BibloAccount:showFees()
    NetworkMgr:runWhenOnline(function()
        local fees, err = BibloApi:call("fees")
        if not fees then return notice(err) end
        local rows = {}
        if #fees == 0 then table.insert(rows, row(_("No unpaid fees"))) end
        for _i, f in ipairs(fees) do
            table.insert(rows, setting(f.reason or _("Fee"), BibloApi.formatKroner(f.amount),
                f.created and T(_("Since %1"), BibloApi.formatDate(f.created, true)) or nil))
        end
        table.insert(rows, note(_("Fees are paid on your library's website, not in Biblo.")))
        self:showPage(_("Unpaid fees"), rows)
    end)
end

--- Biblo's "Mere": your details, PIN, help, library, version.
function BibloAccount:showSettings(account)
    local back = function() self:showStart() end
    local rows = {}
    table.insert(rows, header(_("My details")))
    local email, phone = account.email, account.phone
    table.insert(rows, setting(_("Email"), email and email.address or _("Add ›"),
        email and (email.notify and _("Reminders by email: on") or _("Reminders by email: off")) or nil,
        function() self:editContact("email", account) end))
    table.insert(rows, setting(_("Phone"), phone and phone.number or _("Add ›"),
        phone and (phone.notify and _("Reminders by text message: on") or _("Reminders by text message: off")) or nil,
        function() self:editContact("phone", account) end))
    table.insert(rows, setting(_("Change PIN"), nil, nil, function() self:changePin(account) end))
    table.insert(rows, header(_("This device")))
    table.insert(rows, setting(_("Add another person"), "+", nil, function() self:signInDialog() end))
    table.insert(rows, setting(_("Change library"), account.agencyName, nil, function() self:changeLibrary() end))
    table.insert(rows, setting(_("Language"), self:languageLabel(), nil, function() self:chooseLanguage(account) end))
    table.insert(rows, setting(_("Help and support"), nil, nil, function() self:showHelp() end))
    table.insert(rows, buttonRow(BibloApi:shared() and T(_("Sign out %1"), account.name) or _("Sign out"),
        function() self:signOut(account) end))
    table.insert(rows, note(T(_("Biblo for KOReader · libbiblo %1"), BibloApi.version())))
    self:showRecords(_("Settings"), rows, back)
end

local LANGUAGE_NAMES = { da = "Dansk", en = "English" }

function BibloAccount:languageLabel()
    local I18n = require("bibloi18n")
    local choice = I18n.setting()
    if choice == "da" or choice == "en" then return LANGUAGE_NAMES[choice] end
    return T(_("Automatic (%1)"), LANGUAGE_NAMES[I18n.language()])
end

--- Automatic (follow KOReader) / Dansk / English. The tab bar picks the
-- change up the next time Biblo opens; everything else at once.
function BibloAccount:chooseLanguage(account)
    local ButtonDialog = require("ui/widget/buttondialog")
    local I18n = require("bibloi18n")
    local dialog
    local function pick(value)
        UIManager:close(dialog)
        I18n.setSetting(value)
        self:showSettings(account)
    end
    dialog = ButtonDialog:new{
        title = _("Language"),
        title_align = "center",
        buttons = {
            { { text = _("Automatic"), callback = function() pick("auto") end } },
            { { text = "Dansk", callback = function() pick("da") end } },
            { { text = "English", callback = function() pick("en") end } },
            { { text = _("Cancel"), callback = function() UIManager:close(dialog) end } },
        },
    }
    UIManager:show(dialog)
end

--- Email or phone: change it, switch its reminders, or remove it.
function BibloAccount:editContact(kind, account)
    local is_email = kind == "email"
    local current = is_email and account.email or account.phone
    local function save(args)
        local updated, e = BibloApi:call("update_contact", args)
        if not updated then return notice(e) end
        notice(_("Your changes are saved."), 1)
        self:showSettings(updated)
    end
    local function ask()
        local dialog
        dialog = InputDialog:new{
            title = is_email and _("Email address") or _("Phone number"),
            input = current and (is_email and current.address or current.number) or "",
            input_type = is_email and "string" or "number",
            buttons = { {
                { text = _("Cancel"), id = "close", callback = function() UIManager:close(dialog) end },
                { text = _("Save"), is_enter_default = true, callback = function()
                    local v = dialog:getInputText()
                    UIManager:close(dialog)
                    if is_email and not v:match("^[^@%s]+@[^@%s]+%.[^@%s]+$") then
                        return notice(_("Enter a valid email address."))
                    end
                    save(is_email and { email = v, emailNotify = true } or { phone = v, phoneNotify = true })
                end },
            } },
        }
        UIManager:show(dialog)
        dialog:onShowKeyboard()
    end
    if not current then return ask() end
    local menu
    local notify_key = is_email and "emailNotify" or "phoneNotify"
    menu = ButtonDialog:new{
        title = is_email and current.address or current.number,
        title_align = "center",
        buttons = {
            { { text = is_email and _("Change email address") or _("Change phone number"),
                callback = function() UIManager:close(menu) ask() end } },
            { { text = current.notify and _("Turn reminders off") or _("Turn reminders on"),
                callback = function()
                    UIManager:close(menu)
                    save({ [notify_key] = not current.notify })
                end } },
            { { text = is_email and _("Remove email address") or _("Remove phone number"),
                callback = function()
                    UIManager:close(menu)
                    UIManager:show(ConfirmBox:new{
                        text = _("Remove it? You won't get reminders there any more, e.g. when a reservation is ready."),
                        ok_text = _("Remove"),
                        ok_callback = function() save(is_email and { email = "" } or { phone = "" }) end,
                    })
                end } },
            { { text = _("Cancel"), callback = function() UIManager:close(menu) end } },
        },
    }
    UIManager:show(menu)
end

function BibloAccount:changePin(account)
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

function BibloAccount:showHelp()
    local help = BibloApi:call("help") or {}
    UIManager:show(TextViewer:new{
        title = help.title or _("Help"),
        text = T(_("%1\n\nSupport:\n%2\n\nService status:\n%3"), help.text or "", help.url or "", help.status or ""),
        add_default_buttons = true,
    })
end

--- Another municipality: everyone on the device signs out first.
function BibloAccount:changeLibrary()
    UIManager:show(ConfirmBox:new{
        text = _("Change library? Everyone on this device is signed out, and what Biblo offers can differ between municipalities."),
        ok_text = _("Change library"),
        ok_callback = function()
            for _i, acc in ipairs(BibloApi:accounts()) do
                BibloApi:call("logout", { account = acc.id })
            end
            self:showLibraries()
        end,
    })
end

return BibloAccount
