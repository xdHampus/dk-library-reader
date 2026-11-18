--[[--
What the user can do, as methods merged into App: borrow, reserve, renew,
return, want-to-read, samples, signing in and out, and the dialogs for
searching and for the account's settings. Each one that writes to the
library goes through NetworkMgr:runWhenOnline, so it can bring Wi-Fi up.
]]

local ImageViewer = require("ui/widget/imageviewer")
local InfoMessage = require("ui/widget/infomessage")
local InputDialog = require("ui/widget/inputdialog")
local MultiInputDialog = require("ui/widget/multiinputdialog")
local NetworkMgr = require("ui/network/manager")
local UIManager = require("ui/uimanager")
local logger = require("logger")
local _ = require("bibloi18n")
local T = require("ffi/util").template

local BibloApi = require("bibloapi")
local BibloCovers = require("biblocovers")
local I18n = require("bibloi18n")
local Kit = require("biblokit")
local Util = require("bibloutil")
local px = Kit.px

local Actions = {}

---------------------------------------------------------------------- loans

function Actions:needSignIn()
    self:openPanel{
        title = _("Sign in first"),
        body = _("Sign in on the Account tab to borrow, reserve or keep a want-to-read list."),
        buttons = { { label = _("Sign in"), fn = function() self:goTab("account") end }, { label = _("Cancel") } },
    }
end

--- After anything that changes the patron's state: reload this view, and
--- everything underneath when Back reaches it.
function Actions:changed(message)
    self:markStale()
    if message then Kit.notice(message, 2) end
    self:reload()
end

--- A person's account (quotas and so on); nil `id` is the active person.
-- Kept until something changes, so asking whose card costs one call each.
function Actions:accountInfo(id)
    self.account_info = self.account_info or {}
    local key = id or ""
    if not self.account_info[key] then
        self.account_info[key] = BibloApi:call("account", { account = id })
    end
    return self.account_info[key]
end

--- On a shared device, ask whose card; with one person, just go.
function Actions:chooseAccount(title, callback)
    local accounts = BibloApi:accounts()
    if #accounts <= 1 then return callback(nil) end
    local options = {}
    for _i, acc in ipairs(accounts) do
        local info = self:accountInfo(acc.id)
        local sub
        for _j, q in ipairs(info and info.quotas or {}) do
            if q.kind == "ebook" then sub = T(_("%1 of %2 loans used"), q.used, q.max) end
        end
        table.insert(options, { label = acc.name ~= "" and acc.name or acc.card, sub = sub,
                                fn = function() callback(acc.id) end })
    end
    self:openPanel{ title = title, options = options, buttons = { { label = _("Cancel") } } }
end

function Actions:showLoanRules(account_id)
    local info = BibloApi:signedIn() and self:accountInfo(account_id) or nil
    local ebooks, audio, days, blue_max = 4, 4, 30, 30
    for _i, q in ipairs(info and info.quotas or {}) do
        if q.kind == "ebook" and q.max then ebooks = q.max end
        if q.kind == "audiobook" and q.max then audio = q.max end
    end
    if info then days, blue_max = info.loanDays or days, info.blueMax or blue_max end
    self:openPanel{
        title = _("How loans work"),
        body = T(_([[You can borrow up to %1 e-books and %2 audiobooks at a time.

A loan runs for %3 days and ends by itself: there is nothing to hand back. When it ends, the slot is free again.

Some titles are always available ("Bøger, du altid kan låne"). They don't count toward your loans, but you can have at most %4 of them at once.

If every copy of a title is out, reserve it. When it's your turn it is ready to borrow for a few days.]]),
            ebooks, audio, days, blue_max),
        buttons = { { label = _("OK") } },
    }
end

function Actions:borrow(work)
    if not BibloApi:signedIn() then return self:needSignIn() end
    self:chooseAccount(T(_("Borrow “%1” on whose card?"), work.title), function(account)
        self:borrowAs(work, account)
    end)
end

function Actions:borrowAs(work, account)
    local quota_line
    if work.blue then
        quota_line = _("This title is always available and does not count toward your loans.")
    else
        local info = self:accountInfo(account)
        for _i, q in ipairs(info and info.quotas or {}) do
            if q.kind == "ebook" and q.max and q.max > 0 then
                if q.used >= q.max then
                    return self:openPanel{
                        title = _("No loans left"),
                        body = T(_("All %1 e-book loans on this card are in use. One frees up when a loan ends or is returned."), q.max),
                        buttons = { { label = _("How loans work"), fn = function() self:showLoanRules(account) end },
                                    { label = _("Close") } },
                    }
                end
                quota_line = T(_("This uses e-book loan %1 of %2."), q.used + 1, q.max)
            end
        end
    end
    local function go()
        NetworkMgr:runWhenOnline(function()
            local loan, err = BibloApi:call("borrow", { id = work.id, account = account })
            if not loan then return Kit.notice(T(_("Could not borrow “%1”:\n%2"), work.title, err)) end
            self:changed(T(_("Borrowed “%1” until %2."), work.title, Util.formatDate(loan.dueDate)))
        end)
    end
    -- On a shared device the person was just chosen; one confirmation is enough.
    if account then return go() end
    self:openPanel{
        title = T(_("Borrow “%1”?"), work.title),
        body = quota_line,
        buttons = { { label = _("Borrow"), fn = go }, { label = _("Cancel") } },
    }
end

function Actions:reserve(work)
    if not BibloApi:signedIn() then return self:needSignIn() end
    self:chooseAccount(T(_("Reserve “%1” on whose card?"), work.title), function(account)
        NetworkMgr:runWhenOnline(function()
            local res, err = BibloApi:call("reserve", { id = work.id, account = account })
            if not res then return Kit.notice(T(_("Could not reserve “%1”:\n%2"), work.title, err)) end
            self:changed(T(_("Reserved “%1”. You'll get it when a copy is free."), work.title))
        end)
    end)
end

function Actions:cancelReservation(title, r)
    self:openPanel{
        title = _("Cancel reservation"),
        body = T(_("Cancel your reservation of “%1”? It goes to the next in the queue."), title),
        buttons = { { label = _("Cancel reservation"), fn = function()
            NetworkMgr:runWhenOnline(function()
                local ok, e = BibloApi:call("cancel_reservation",
                    { reservationId = r.reservationId, account = r.account and r.account.id or nil })
                if not ok then return Kit.notice(e) end
                self:changed()
            end)
        end }, { label = _("Keep it") } },
    }
end

function Actions:convertReservation(r, title)
    self:openPanel{
        title = T(_("Borrow “%1”?"), title or r.title),
        body = _("Your reservation becomes a loan."),
        buttons = { { label = _("Borrow"), fn = function()
            NetworkMgr:runWhenOnline(function()
                local loan, err = BibloApi:call("convert_reservation",
                    { reservationId = r.reservationId, account = r.account and r.account.id or nil })
                if not loan then return Kit.notice(T(_("Could not borrow it:\n%1"), err)) end
                self:changed(loan.dueDate and T(_("Borrowed “%1” until %2."), loan.title or title, Util.formatDate(loan.dueDate))
                    or _("Borrowed."))
            end)
        end }, { label = _("Cancel") } },
    }
end

function Actions:returnLoan(title, loan)
    self:openPanel{
        title = T(_("Return “%1” now?"), title),
        body = _("It frees up the loan straight away."),
        buttons = { { label = _("Return"), fn = function()
            NetworkMgr:runWhenOnline(function()
                local ok, err = BibloApi:call("return",
                    { loanId = loan.loanId, account = loan.account and loan.account.id or nil })
                if not ok then return Kit.notice(err) end
                self:changed(T(_("Returned “%1”."), title))
            end)
        end }, { label = _("Cancel") } },
    }
end

function Actions:renew(loans)
    local ids, by_account = {}, nil
    for _i, l in ipairs(loans) do
        table.insert(ids, l.loanId)
        by_account = by_account or (l.account and l.account.id)
    end
    NetworkMgr:runWhenOnline(function()
        local renewed, err = BibloApi:call("renew", { loanIds = ids, account = by_account })
        if not renewed then return Kit.notice(T(_("Could not renew:\n%1"), err)) end
        if #renewed == 1 then
            self:changed(T(_("Renewed “%1” until %2."), renewed[1].title, Util.formatDate(renewed[1].dueDate)))
        else
            self:changed(T(_("Renewed %1 loans."), #renewed))
        end
    end)
end

function Actions:toggleFavorite(work)
    if not BibloApi:signedIn() then return self:needSignIn() end
    NetworkMgr:runWhenOnline(function()
        local ok, e = BibloApi:call("favorite", { id = work.id, on = not work.favorite })
        if not ok then return Kit.notice(e) end
        self:changed(not work.favorite and _("Added to your want-to-read list.") or nil)
    end)
end

--- The free sample is a plain EPUB: download it and open it in the reader.
function Actions:readSample(work)
    NetworkMgr:runWhenOnline(function()
        local wait = InfoMessage:new{ text = _("Downloading the sample…") }
        UIManager:show(wait)
        UIManager:forceRePaint()
        local sample, err = BibloApi:call("sample", { id = work.id })
        UIManager:close(wait)
        if not sample then return Kit.notice(T(_("Could not get a sample of “%1”:\n%2"), work.title, err)) end
        self:close()
        local ReaderUI = require("apps/reader/readerui")
        ReaderUI:showReader(sample.path)
    end)
end

--- The cover full screen, fetched at full size.
function Actions:showCover(work)
    NetworkMgr:runWhenOnline(function()
        local bb, err = BibloCovers:fetch(work.cover)
        if not bb then return Kit.notice(T(_("Could not load the cover:\n%1"), err)) end
        UIManager:show(ImageViewer:new{
            image = bb, image_disposable = true, fullscreen = true,
            with_title_bar = true, title_text = work.title,
        })
    end)
end

---------------------------------------------------------------------- search

local SUGGEST_ROWS, SUGGEST_ROW = 6, 84
local KINDS = { -- i18n
    author = "Author", subject = "Subject", title = "Title",
}

--- The search box, with suggestions under the text as you type (the Biblo
--- app's autocomplete): they are asked for once typing pauses, and tapping
--- one runs that search (an author search for an author, and so on).
function Actions:askSearch(prefill)
    local dialog, box
    local items, asked_for = {}, nil
    local width = math.floor(Kit.W * 0.9)
    box = Kit.Painted:new{
        width = width - 2 * px(20), height = px(SUGGEST_ROWS * SUGGEST_ROW),
        draw = function(c, w, _h)
            local y = 0
            for i = 1, math.min(#items, SUGGEST_ROWS) do
                local s = items[i]
                local kind = KINDS[s.kind] and _(KINDS[s.kind]) or ""
                local kw = c:textWidth(kind, 24, false)
                c:icon("search", px(10), y + px(24), px(36))
                c:text(px(64), y + px(22), s.label or s.title or "", 30, false, 0, w - px(90) - kw, 1)
                c:text(w - px(10) - kw, y + px(28), kind, 24, false, 0.45)
                c:hit(0, y, w, px(SUGGEST_ROW), function()
                    UIManager:close(dialog)
                    self:search(s.query, s.type)
                end)
                y = y + px(SUGGEST_ROW)
                c:rule(px(10), y - 1, w - px(20), 0.88)
            end
        end,
    }
    local function ask()
        if not UIManager:isWidgetShown(dialog) then return end
        local text = dialog:getInputText()
        if text == asked_for then return end
        asked_for = text
        if #text < 2 then items = {} box:repaint() return end
        local list, err = BibloApi:call("suggest", { query = text })
        logger.dbg("Biblo: suggest", text, type(list) == "table" and #list or err)
        items = type(list) == "table" and list or {}
        box:repaint()
    end
    dialog = InputDialog:new{
        title = _("Search Biblo"),
        input = prefill or "",
        input_hint = _("Title, author or subject"),
        width = width,
        edited_callback = function()
            UIManager:unschedule(ask)
            UIManager:scheduleIn(0.5, ask)
        end,
        buttons = { {
            { text = _("Cancel"), id = "close", callback = function() UIManager:close(dialog) end },
            { text = _("Search"), is_enter_default = true, callback = function()
                local q = dialog:getInputText()
                UIManager:close(dialog)
                self:search(q)
            end },
        } },
    }
    -- Its repaints go through the dialog, the widget UIManager knows about.
    box.show_parent = dialog
    dialog:addWidget(box)
    UIManager:show(dialog)
    dialog:onShowKeyboard()
    self.search_ask = ask  -- for the screenshot demo
    self.search_dialog = dialog
    self.search_box = box
end

---------------------------------------------------------------------- people

function Actions:signInDialog()
    -- Only a name already known: looking it up here would hold up the dialog,
    -- or fail offline.
    local library = BibloApi:agencyName(true)
    local dialog
    dialog = MultiInputDialog:new{
        title = library and T(_("Sign in to %1"), library) or _("Sign in"),
        fields = {
            { text = "", hint = _("Card number or CPR") },
            { text = "", hint = _("PIN"), text_type = "password" },
        },
        buttons = { {
            { text = _("Cancel"), id = "close", callback = function() UIManager:close(dialog) end },
            { text = _("Sign in"), is_enter_default = true, callback = function()
                local fields = dialog:getFields()
                UIManager:close(dialog)
                NetworkMgr:runWhenOnline(function()
                    local session, err = BibloApi:call("login", { card = fields[1], pin = fields[2] })
                    if not session then return Kit.notice(err) end
                    Kit.notice(_("Signed in."), 2)
                    self:goTab("account")
                end)
            end },
        } },
    }
    UIManager:show(dialog)
    dialog:onShowKeyboard()
end

function Actions:signOut(account, shared)
    self:openPanel{
        title = shared and T(_("Sign out %1"), account.name) or _("Sign out"),
        body = shared and T(_("Sign %1 out of Biblo on this device? Everyone else stays signed in."), account.name)
            or _("Sign out of Biblo on this device?"),
        buttons = { { label = _("Sign out"), fn = function()
            BibloApi:call("logout", { account = account.id })
            self:goTab("account")
        end }, { label = _("Cancel") } },
    }
end

--- Makes `acc` the active person; their account page shows next.
function Actions:switchTo(acc)
    local ok, e = BibloApi:call("switch_account", { id = acc.id })
    if not ok then return Kit.notice(e) end
    Kit.notice(T(_("Switched to %1."), acc.name), 1)
    self:goTab("account")
end

function Actions:choosePerson()
    local options = {}
    for _i, acc in ipairs(BibloApi:accounts()) do
        table.insert(options, { label = acc.name, sub = acc.card, check = acc.active, fn = function()
            if not acc.active then self:switchTo(acc) end
        end })
    end
    table.insert(options, { label = _("Add another person"), fn = function() self:signInDialog() end })
    self:openPanel{ title = _("Who is reading?"), options = options, buttons = { { label = _("Cancel") } } }
end

---------------------------------------------------------------------- settings

function Actions:chooseLanguage()
    local choice = I18n.setting()
    local function pick(value) I18n.setSetting(value) self:refresh() end
    self:openPanel{
        title = _("Language"),
        options = {
            { label = _("Automatic"), sub = _("Follows KOReader's language"), check = choice == "auto", fn = function() pick("auto") end },
            { label = "Dansk", check = choice == "da", fn = function() pick("da") end },
            { label = "English", check = choice == "en", fn = function() pick("en") end },
        },
        buttons = { { label = _("Cancel") } },
    }
end

function Actions:saveContact(args)
    NetworkMgr:runWhenOnline(function()
        local updated, e = BibloApi:call("update_contact", args)
        if not updated then return Kit.notice(e) end
        Kit.notice(_("Your changes are saved."), 1)
        self:markStale()
        self:reload()
    end)
end

function Actions:askContact(kind, current)
    local is_email = kind == "email"
    local dialog
    dialog = InputDialog:new{
        title = is_email and _("Email address") or _("Phone number"),
        input = current and (is_email and current.address or current.number) or "",
        input_type = is_email and "string" or "number",
        buttons = { {
            { text = _("Cancel"), id = "close", callback = function() UIManager:close(dialog) end },
            { text = _("Save"), is_enter_default = true, callback = function()
                local val = dialog:getInputText()
                UIManager:close(dialog)
                if is_email and not val:match("^[^@%s]+@[^@%s]+%.[^@%s]+$") then
                    return Kit.notice(_("Enter a valid email address."))
                end
                self:saveContact(is_email and { email = val, emailNotify = true } or { phone = val, phoneNotify = true })
            end },
        } },
    }
    UIManager:show(dialog)
    dialog:onShowKeyboard()
end

function Actions:editContact(kind, current)
    if not current then return self:askContact(kind) end
    local is_email = kind == "email"
    self:openPanel{
        title = is_email and current.address or current.number,
        options = {
            { label = is_email and _("Change email address") or _("Change phone number"),
              fn = function() self:askContact(kind, current) end },
            { label = is_email and _("Remove email address") or _("Remove phone number"),
              sub = _("You won't get reminders there any more."),
              fn = function() self:saveContact(is_email and { email = "" } or { phone = "" }) end },
        },
        buttons = { { label = _("Cancel") } },
    }
end

function Actions:changePin(account)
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
                if old == "" then return Kit.notice(_("Enter your current PIN.")) end
                if not new:match("^%d+$") or #new < len or #new > 16 then
                    return Kit.notice(T(_("The new PIN must be %1 to 16 digits."), len))
                end
                if new ~= again then return Kit.notice(_("The new PINs don't match.")) end
                UIManager:close(dialog)
                NetworkMgr:runWhenOnline(function()
                    local ok, e = BibloApi:call("change_pin", { old = old, new = new })
                    if not ok then return Kit.notice(e) end
                    Kit.notice(_("Your PIN is saved."), 2)
                end)
            end },
        } },
    }
    UIManager:show(dialog)
    dialog:onShowKeyboard()
end

function Actions:changeLibrary()
    self:openPanel{
        title = _("Change library?"),
        body = _("Change library? Everyone on this device is signed out, and what Biblo offers can differ between municipalities."),
        buttons = { { label = _("Change library"), fn = function()
            for _i, acc in ipairs(BibloApi:accounts()) do BibloApi:call("logout", { account = acc.id }) end
            self:goTab("account")
            self:show("libraries")
        end }, { label = _("Cancel") } },
    }
end

return Actions
