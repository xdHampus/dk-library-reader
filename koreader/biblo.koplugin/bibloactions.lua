--[[--
What the user can do, as methods merged into App: borrow, reserve, renew,
return, want-to-read, samples, signing in and out, and the dialogs for
searching and for the account's settings. Each one that writes to the
library goes through NetworkMgr:runWhenOnline, so it can bring Wi-Fi up.
]]

local ConfirmBox = require("ui/widget/confirmbox")
local Geom = require("ui/geometry")
local ImageViewer = require("ui/widget/imageviewer")
local InputDialog = require("ui/widget/inputdialog")
local MultiInputDialog = require("ui/widget/multiinputdialog")
local NetworkMgr = require("ui/network/manager")
local UIManager = require("ui/uimanager")
local logger = require("logger")
local _ = require("bibloi18n")
local T = require("ffi/util").template

local Async = require("bibloasync")
local BibloApi = require("bibloapi")
local BibloCovers = require("biblocovers")
local I18n = require("bibloi18n")
local Kit = require("biblokit")
local Lease = require("bibloloanlease")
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

---------------------------------------------------------------------- downloads

-- The kinds of download: the libbiblo operation that fetches one for a work.
-- Other download kinds plug in here; the state, the progress on the button
-- and the downloads list treat every kind alike.
local DOWNLOAD_OPS = { sample = "sample", loan = "download_loan" }
local DOWNLOAD_KINDS = { -- i18n
    sample = "Sample",
}

--- "Sample", or nil for a kind without a name.
function Actions.downloadKindLabel(kind)
    return DOWNLOAD_KINDS[kind] and _(DOWNLOAD_KINDS[kind]) or nil
end

--- The state of `kind` of work `id` (see Util.DOWNLOAD_IDLE and on).
function Actions:downloadState(kind, id)
    return self.downloads and self.downloads[Util.downloadKey(kind, id)] or Util.DOWNLOAD_IDLE
end

function Actions:setDownloadState(kind, id, st)
    self.downloads = self.downloads or {}
    self.downloads[Util.downloadKey(kind, id)] = st
end

--- What this device holds of work `id`, from libbiblo: the states of its
--- downloads become "done", or idle again for files that have gone.
function Actions:loadDownloads(id)
    for key, st in pairs(self.downloads or {}) do
        if st.id == id and st.status == "done" then self.downloads[key] = nil end
    end
    local list = BibloApi:call("downloads", { id = id }) or {}
    for _i, d in ipairs(list) do
        self:setDownloadState(d.kind, d.id, { status = "done", kind = d.kind, id = d.id, path = d.path, size = d.size })
    end
    return list
end

local function currentView(app)
    local v = app.view
    local page, reservations = v.page, v.reservations
    return function()
        return app.screen.shown and app.view == v and v.page == page and v.reservations == reservations
    end
end

--- Where a download's progress is drawn, in screen pixels; views set it as
--- they draw the element, so progress refreshes only that.
function Actions:setDownloadRect(kind, id, x, y, w, h)
    self.download_rects = self.download_rects or {}
    self.download_rects[Util.downloadKey(kind, id)] = {
        x = x, y = y, w = w, h = h, current = currentView(self),
    }
end

--- Paints the screen now and refreshes the element showing download `key`.
-- Use the most recent paint of this button for its e-ink update.
function Actions:showDownload(key, final)
    local r = self.download_rects and self.download_rects[key]
    if not r or not r.current() then return end
    local region = Geom:new{ x = r.x, y = r.y, w = r.w, h = r.h }
    UIManager:setDirty(self.screen, function() return final and "ui" or "fast", region end)
    UIManager:forceRePaint()
end

--- Downloads `kind` of `work`, its progress drawn on the element that shows
--- it, then calls on_done(state). Returns once the file is saved; inside
--- Async.run the screen keeps working meanwhile.
function Actions:download(kind, work, on_done, args)
    if self:downloadState(kind, work.id).status == "downloading" then return end
    local current = currentView(self)
    local key = Util.downloadKey(kind, work.id)
    local st = { status = "downloading", kind = kind, id = work.id, done = 0, total = -1 }
    self:setDownloadState(kind, work.id, st)
    Util.downloadStep(st, 0, -1)
    self:showDownload(key)
    local result, err = BibloApi:call(DOWNLOAD_OPS[kind], args or { id = work.id }, function(done, total)
        -- No calls into libbiblo from here, so views draw from what they loaded.
        if Util.downloadStep(st, done, total) then self:showDownload(key) end
        return true
    end)
    if result then
        st = { status = "done", kind = kind, id = work.id, path = result.path }
    else
        st = { status = "error", kind = kind, id = work.id, error = err }
    end
    self:setDownloadState(kind, work.id, st)
    if on_done then on_done(st) end
    self:showDownload(key, true)
    if not result and current() then Kit.notice(T(_("Could not download “%1”:\n%2"), work.title, err)) end
end

-- Fixed-layout EPUBs (comics, manga, picture books) place every page's
-- image with absolute positioning, which crengine, KOReader's EPUB engine,
-- does not have: the pages come out blank. KOReader's MuPDF (1.27) predates
-- fixed-layout support too. What works is crengine without the book's own
-- stylesheet, which lets each page's image flow onto a screen of its own,
-- with the page-number markers laid over the art hidden.
local FIXED_LAYOUT_CSS = '*[type~="pagebreak"] { display: none !important; }'

--- True when the EPUB at `path` says it is fixed layout.
local function fixedLayout(path)
    if not path:lower():match("%.epub$") then return false end
    local ok, Archiver = pcall(require, "ffi/archiver")
    if not ok then return false end
    local reader = Archiver.Reader:new()
    if not reader:open(path) then return false end
    -- The reader learns entry names as it walks the archive; walk it once.
    for _entry in reader:iterate() do end
    local opf_path = Util.opfPath(reader:extractToMemory("META-INF/container.xml"))
    local opf = opf_path and reader:extractToMemory(opf_path)
    reader:close()
    return Util.isFixedLayout(opf)
end

--- The settings above, as the book's own, the first time it opens; what the
--- reader changes after that is theirs.
local function prepareFixedLayout(path)
    local DocSettings = require("docsettings")
    local settings = DocSettings:open(path)
    if settings:has("copt_embedded_css") or settings:has("book_style_tweak") then return end
    settings:saveSetting("copt_embedded_css", 0)
    settings:saveSetting("book_style_tweak", FIXED_LAYOUT_CSS)
    settings:saveSetting("book_style_tweak_enabled", true)
    settings:flush()
end

--- Opens a downloaded file in KOReader's reader, leaving Biblo.
function Actions:openDownload(path)
    self:close()
    if fixedLayout(path) then
        logger.dbg("Biblo: fixed-layout EPUB, without its own styles:", path)
        local ok, err = pcall(prepareFixedLayout, path)
        if not ok then logger.warn("Biblo: fixed-layout settings:", err) end
    end
    require("apps/reader/readerui"):showReader(path)
end

--- The free sample is a plain EPUB: download it (unless it is here already)
--- and open it in the reader.
function Actions:readSample(work)
    local st = self:downloadState("sample", work.id)
    if st.status == "downloading" then return end
    if st.status == "done" and st.path then return self:openDownload(st.path) end
    local current = currentView(self)
    NetworkMgr:runWhenOnline(Async.wrap(function()
        if not current() then return end
        self:download("sample", work, function(res)
            if res.status == "done" and current() then self:openDownload(res.path) end
        end)
    end))
end

local function loanArgs(loan)
    return { loanId = loan.loanId, account = loan.account and loan.account.id }
end

local function loanKey(loan)
    return (loan.account and loan.account.id or "") .. ":" .. loan.loanId
end

-- A title page and My Loans can each hold a copy of the same loan.
function Actions:setLoanSaved(loan, id, saved)
    loan.saved = saved
    -- A page load may still deliver a snapshot taken before the transfer
    -- committed. Keep its completed state until the saved copy is removed.
    if not saved then self:setDownloadState("loan", id, nil) end
    local function update(item)
        if item and item.loanId and loanKey(item) == id then item.saved = saved end
    end
    local function updateView(v)
        for _, item in ipairs(v.loans or {}) do update(item) end
        update(v.work and v.work.loan)
    end
    updateView(self.view)
    for _, v in ipairs(self.stack) do updateView(v) end
end

function Actions:readLoan(loan)
    local args = loanArgs(loan)
    local current = currentView(self)
    local function open(recheck)
        if not current() or self.opening_loan then return end
        self.opening_loan = true
        args.recheck = recheck
        local book, err, code = BibloApi:call("open_offline_loan", args)
        if book then
            self:showLoanBook(book, current)
            self.opening_loan = nil
            return
        end
        self.opening_loan = nil
        if code == "not_found" then
            local id = loanKey(loan)
            self:setLoanSaved(loan, id, false)
            self:showDownload(Util.downloadKey("loan", id), true)
        end
        if not current() then return end
        if not recheck and code == "reader_recheck" then
            UIManager:show(ConfirmBox:new{
                text = err,
                ok_text = _("Check with Biblo"),
                ok_callback = function() NetworkMgr:runWhenOnline(Async.wrap(function() open(true) end)) end,
            })
        else
            if code == "not_found" then
                if recheck then self:reload() else self:refresh() end
            end
            Kit.notice(err)
        end
    end
    open(false)
end

function Actions:loanAction(loan)
    if loan.format ~= "ebook" or not loan.loanId or loan.loanId == "" then return end
    local id = loanKey(loan)
    local state = self:downloadState("loan", id)
    if state.status == "downloading" then
        return { Util.downloadLabel(state), kind = "loan", id = id, state = state }
    end
    if loan.saved or state.status == "done" then
        return { _("Read"), function() self:readLoan(loan) end, kind = "loan", id = id,
                 state = {status = "done"}, remove = function() self:removeLoan(loan, id) end }
    end
    if loan.offlineOnly or (loan.dueDate or 0) <= os.time() then return end
    return { _("Download"), function()
        local current = currentView(self)
        NetworkMgr:runWhenOnline(Async.wrap(function()
            if not current() then return end
            self:download("loan", { id = id, title = loan.title }, function(result)
                if result.status == "done" then self:setLoanSaved(loan, id, true) end
            end, loanArgs(loan))
        end))
    end, kind = "loan", id = id, state = state }
end

function Actions:removeLoan(loan, id)
    local current = currentView(self)
    self:openPanel{
        title = T(_("Remove “%1” from this device?"), loan.title or ""),
        buttons = { { label = _("Remove"), fn = function()
            local ok, err = BibloApi:call("delete_offline_loan", loanArgs(loan))
            if ok then
                self:setLoanSaved(loan, id, false)
                self:showDownload(Util.downloadKey("loan", id), true)
            end
            if not current() then return end
            if not ok then return Kit.notice(err) end
            if loan.offlineOnly then self:reload() else self:refresh() end
        end }, { label = _("Cancel") } },
    }
end

function Actions:drawActionButton(c, a, x, y, w, h, primary)
    local st = a.state
    if st and st.status == "downloading" then
        c:progressButton(x, y, w, h, a[1], Util.downloadFraction(st))
    elseif st and st.status == "done" then
        c:button(x, y, w - h - px(20), h, a[1], primary, a[2])
        c:iconButton(x + w - h, y, h, "trash", a.remove or function() self:removeDownload(st, a.title) end)
    else
        c:button(x, y, w, h, a[1], primary, a[2])
    end
    if a.kind then self:setDownloadRect(a.kind, a.id, c.ox + x, c.oy + y, w, h) end
end

function Actions:showLoanBook(book, current)
    current = current or currentView(self)
    local lease = Lease.new(book)
    local bytes, reason
    while current() and lease:valid() do
        bytes, reason = BibloApi:loanEpub(book.reader)
        if reason ~= "busy" or not Async.inside() then break end
        Async.wait()
    end
    if not bytes then
        lease:close()
        if current() then Kit.notice(_("Could not open the e-book.")) end
        return
    end
    if self:loanReader() == "native" then
        local ok, opened = pcall(function() return require("biblokoreader").open(lease, bytes) end)
        if ok and opened then return end
        require("bibloreader").open(book, lease, bytes)
        Kit.notice(_("KOReader could not open this loan. Using the embedded reader."))
        return
    end
    require("bibloreader").open(book, lease, bytes)
end

--- Asks, then deletes a file listed by `downloads` ({ kind, id, path }).
function Actions:removeDownload(d, title)
    self:openPanel{
        title = T(_("Remove “%1” from this device?"), title or d.title or ""),
        body = _("You can download it again at any time."),
        buttons = { { label = _("Remove"), fn = function()
            local ok, e = BibloApi:call("delete_download", { path = d.path })
            if not ok then return Kit.notice(e) end
            self:setDownloadState(d.kind, d.id, nil)
            Kit.notice(_("Removed."), 1)
            self:reload()
        end }, { label = _("Cancel") } },
    }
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

local LIVE_ROWS, LIVE_ROW = 6, 84
local KINDS = { -- i18n
    author = "Author", subject = "Subject", title = "Title",
}

--[[ A text box with a live list under it, like the Biblo app's autocomplete.
Once typing pauses for `delay` seconds, `find(text)` returns the rows; each is
drawn by `row(c, item, y, w, h)`, and a tap on one closes the dialog and calls
`pick(item)`. The Enter button (`submit_label`) calls `submit(text)`.
`empty(c, w, text)`, when given, draws the list with nothing in it.
Returns the dialog, the list widget and the function that refreshes it. ]]
function Actions:liveInput(o)
    local dialog, box
    local items, asked_for = {}, nil
    local width = math.floor(Kit.W * 0.9)
    box = Kit.Painted:new{
        width = width - 2 * px(20), height = px(LIVE_ROWS * LIVE_ROW),
        draw = function(c, w, _h)
            local y, rh = 0, px(LIVE_ROW)
            for i = 1, math.min(#items, LIVE_ROWS) do
                local item = items[i]
                o.row(c, item, y, w, rh)
                c:hit(0, y, w, rh, function()
                    UIManager:close(dialog)
                    o.pick(item)
                end)
                y = y + rh
                c:rule(px(10), y - 1, w - px(20), 0.88)
            end
            if #items == 0 and o.empty then o.empty(c, w, asked_for or "") end
        end,
    }
    -- Typing goes on while suggestions load; an answer for text that has
    -- changed since is dropped.
    local ask_async = Async.wrap(function()
        if not UIManager:isWidgetShown(dialog) then return end
        local text = dialog:getInputText()
        if text == asked_for then return end
        asked_for = text
        local found = o.find(text) or {}
        if asked_for ~= text or not UIManager:isWidgetShown(dialog) then return end
        items = found
        box:repaint()
    end)
    local function ask() ask_async() end
    dialog = InputDialog:new{
        title = o.title,
        input = o.prefill or "",
        input_hint = o.hint,
        width = width,
        edited_callback = function()
            UIManager:unschedule(ask)
            UIManager:scheduleIn(o.delay or 0.5, ask)
        end,
        buttons = { {
            { text = _("Cancel"), id = "close", callback = function() UIManager:close(dialog) end },
            { text = o.submit_label, is_enter_default = true, callback = Async.wrap(function()
                local text = dialog:getInputText()
                UIManager:close(dialog)
                o.submit(text)
            end) },
        } },
    }
    -- Its repaints go through the dialog, the widget UIManager knows about.
    box.show_parent = dialog
    dialog:addWidget(box)
    UIManager:show(dialog)
    dialog:onShowKeyboard()
    if o.prefill and o.prefill ~= "" then UIManager:scheduleIn(0.1, ask) end
    return dialog, box, ask
end

--- The search box, with suggestions under the text as you type: they are
--- asked for once typing pauses, and tapping one runs that search (an
--- author search for an author, and so on).
function Actions:askSearch(prefill)
    local dialog, box, ask = self:liveInput{
        title = _("Search Biblo"),
        hint = _("Title, author or subject"),
        prefill = prefill,
        submit_label = _("Search"),
        find = function(text)
            if #text < 2 then return {} end
            local list, err = BibloApi:call("suggest", { query = text })
            logger.dbg("Biblo: suggest", text, type(list) == "table" and #list or err)
            return type(list) == "table" and list or {}
        end,
        row = function(c, s, y, w)
            local kind = KINDS[s.kind] and _(KINDS[s.kind]) or ""
            local kw = c:textWidth(kind, 24, false)
            c:icon("search", px(10), y + px(24), px(36))
            c:text(px(64), y + px(22), s.label or s.title or "", 30, false, 0, w - px(90) - kw, 1)
            c:text(w - px(10) - kw, y + px(28), kind, 24, false, 0.45)
        end,
        pick = function(s) self:search(s.query, s.type) end,
        submit = function(text) self:search(text) end,
    }
    -- For the screenshot demo.
    self.search_ask, self.search_dialog, self.search_box = ask, dialog, box
end

---------------------------------------------------------------------- libraries

--- Makes `agency` ({ id, name }) the library and goes back from the list.
function Actions:chooseLibrary(agency)
    local ok, e = BibloApi:setAgency(agency.id)
    if not ok then return Kit.notice(e) end
    BibloApi:rememberAgencyName(agency.id, agency.name)
    self:markStale()
    if self.view.name == "libraries" then self:back() else self:reload() end
end

--- The library picker: a box that narrows the list of `agencies` (the
--- libraries view's v.items) by name or town as you type. Enter shows the
--- matches as the list, or takes the library when only one matches.
function Actions:askLibrary(v)
    local current = BibloApi:agency()
    local dialog, box, ask = self:liveInput{
        title = _("Search for a library"),
        hint = _("Library or town"),
        prefill = v.query,
        delay = 0.3,
        submit_label = _("Show"),
        find = function(text) return Util.fold(text) ~= "" and Util.filterAgencies(v.items, text) or {} end,
        row = function(c, l, y, w)
            local sel = l.id == current
            local city = l.city or ""
            local cw = math.min(math.floor(w * 0.35), c:textWidth(city, 24, false))
            c:text(px(10), y + px(22), l.name, 30, sel, 0, w - cw - px(50) - (sel and px(50) or 0), 1)
            if sel then c:icon("check", w - cw - px(80), y + px(22), px(40), true) end
            c:text(w - px(10) - cw, y + px(28), city, 24, false, 0.45, cw, 1)
        end,
        empty = function(c, w, text)
            if Util.fold(text) == "" then return end
            c:text(px(10), px(30), T(_("No library matches “%1”"), text), 28, false, 0.45, w - px(20), 2)
        end,
        pick = function(l) self:chooseLibrary(l) end,
        submit = function(text)
            local found = Util.filterAgencies(v.items, text)
            if #found == 1 then return self:chooseLibrary(found[1]) end
            v.query, v.page = text, 1
            self:refresh()
        end,
    }
    -- For the screenshot demo and the tests.
    self.library_ask, self.library_dialog, self.library_box = ask, dialog, box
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
            { text = _("Sign in"), is_enter_default = true, callback = Async.wrap(function()
                local fields = dialog:getFields()
                UIManager:close(dialog)
                NetworkMgr:runWhenOnline(function()
                    local session, err = BibloApi:call("login", { card = fields[1], pin = fields[2] })
                    if not session then return Kit.notice(err) end
                    Kit.notice(_("Signed in."), 2)
                    self:goTab("account")
                end)
            end) },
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

function Actions:loanReader()
    return G_reader_settings:readSetting("biblo_loan_reader") == "embedded" and "embedded" or "native"
end

function Actions:chooseLoanReader()
    local choice = self:loanReader()
    local function pick(value)
        G_reader_settings:saveSetting("biblo_loan_reader", value)
        G_reader_settings:flush()
        self:refresh()
    end
    self:openPanel{
        title = _("Loan reader"),
        options = {
            { label = _("Native KOReader"), check = choice == "native", fn = function() pick("native") end },
            { label = _("Embedded reader"), check = choice == "embedded", fn = function() pick("embedded") end },
        },
        buttons = { { label = _("Cancel") } },
    }
end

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
            { text = _("Save"), is_enter_default = true, callback = Async.wrap(function()
                local val = dialog:getInputText()
                UIManager:close(dialog)
                if is_email and not val:match("^[^@%s]+@[^@%s]+%.[^@%s]+$") then
                    return Kit.notice(_("Enter a valid email address."))
                end
                self:saveContact(is_email and { email = val, emailNotify = true } or { phone = val, phoneNotify = true })
            end) },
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
            { text = _("Save"), is_enter_default = true, callback = Async.wrap(function()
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
            end) },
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
            self:show("libraries", { ask = true })
        end }, { label = _("Cancel") } },
    }
end

return Actions
