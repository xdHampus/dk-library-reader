--[[--
Account tab: your library and card, how much of your loan quota is used, and
your loans, reservations and want-to-read list.

Signed out it is where you pick a library and sign in. Real Biblo sign-in goes
through login.bib.dk, which libbiblo does not drive yet, so in the default mock
mode any card number and PIN sign in to a local sample account.
]]

local ConfirmBox = require("ui/widget/confirmbox")
local InfoMessage = require("ui/widget/infomessage")
local MultiInputDialog = require("ui/widget/multiinputdialog")
local NetworkMgr = require("ui/network/manager")
local Screen = require("device").screen
local UIManager = require("ui/uimanager")
local _ = require("gettext")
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
            -- Everyone on this device; tap a name to switch, no PIN needed.
            table.insert(rows, header(_("People on this device")))
            for _i, acc in ipairs(accounts) do
                if acc.active then
                    table.insert(rows, setting(acc.name, _("Active")))
                else
                    table.insert(rows, setting(acc.name, _("Switch ›"), nil, function()
                        local ok, e = BibloApi:call("switch_account", { id = acc.id })
                        if not ok then return notice(e) end
                        notice(T(_("Switched to %1."), acc.name), 1)
                        self:showStart()
                    end))
                end
            end
            table.insert(rows, setting(_("Add another person"), "+", nil, function() self:signInDialog() end))
        end
        table.insert(rows, header(shared and T(_("%1's card"), account.name) or _("Library card")))
        if not shared and account.name and account.name ~= "" then table.insert(rows, setting(_("Name"), account.name)) end
        table.insert(rows, setting(_("Card"), account.card or ""))
        table.insert(rows, setting(_("Library"), account.agencyName or account.agencyId))

        table.insert(rows, header(_("Borrowing")))
        for _i, q in ipairs(account.quotas or {}) do
            local ebook = q.kind == "ebook"
            table.insert(rows, setting(ebook and _("E-book loans") or _("Audiobook loans"),
                T(_("%1 of %2"), q.used, q.max)))
        end
        table.insert(rows, setting(_("Loans"), tostring(account.loans or 0), nil, function()
            self:showLoans(false, shared and account.id or nil)
        end))
        table.insert(rows, setting(_("Reservations"),
            account.reservationMax and account.reservationMax > 0
                and T(_("%1 of %2"), account.reservations or 0, account.reservationMax)
                or tostring(account.reservations or 0),
            nil, function() self:showReservations() end))
        table.insert(rows, setting(_("Want to read"), tostring(account.favorites or 0), nil, function() self:showFavorites() end))

        if not shared then
            table.insert(rows, setting(_("Add another person"), "+", nil, function() self:signInDialog() end))
        end
        table.insert(rows, buttonRow(shared and T(_("Sign out %1"), account.name) or _("Sign out"),
            function() self:signOut(account) end))
        local terms = T(_("Loans run %1 days. Always-available titles don't count toward the limit."), account.loanDays or 30)
        if BibloApi:mockMode() ~= "" then
            terms = terms .. " " .. _("Demo account: nothing is sent to the library.")
        end
        table.insert(rows, note(terms))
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
        local rows = {}
        if #loans == 0 then table.insert(rows, row(_("No loans right now"))) end
        for _i, loan in ipairs(loans) do
            local days = BibloApi.daysLeft(loan.dueDate)
            local status = T(_("until %1"), BibloApi.formatDate(loan.dueDate))
            if days and days >= 0 and days <= 7 then status = T(_("%1 days left"), days) end
            local owner = shared and not account and BibloApi.ownerName(loan)
            if owner then status = T(_("%1 · %2"), owner, status) end
            local entry = BibloView.recordRow(loan, function() BibloItem.show(self, loan) end, status)
            -- Real returns aren't built yet; only the demo accounts return here.
            entry.action = BibloApi:session().canBorrow and { text = _("Return"), callback = function()
                BibloItem.returnLoan(loan, loan, function() self:showLoans(as_tab, account) end)
            end } or nil
            table.insert(rows, entry)
        end
        if as_tab then self:showRecords(title, rows) else self:showPage(title, rows) end
    end)
end

function BibloAccount:showReservations()
    local title = _("Reservations")
    NetworkMgr:runWhenOnline(function()
        if not BibloApi:signedIn() then return self:needSignIn(title) end
        local list, err = BibloApi:call("reservations")
        if not list then return self:showPage(title, { row(err) }) end
        local rows = {}
        if #list == 0 then table.insert(rows, row(_("No reservations"))) end
        for _i, r in ipairs(list) do
            local status = r.status == "ready" and _("ready for you")
                or (r.expectedDate and r.expectedDate > 0
                    and T(_("expected %1"), BibloApi.formatDate(r.expectedDate)) or _("waiting"))
            local owner = BibloApi:shared() and BibloApi.ownerName(r)
            if owner then status = T(_("%1 · %2"), owner, status) end
            table.insert(rows, BibloView.recordRow(r, function() BibloItem.show(self, r) end, status))
        end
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

return BibloAccount
