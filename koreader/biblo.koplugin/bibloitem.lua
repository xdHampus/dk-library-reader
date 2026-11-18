--[[--
One title: what it is, whether you can have it, and what to do about it.

`BibloItem.show(host, work, on_back)` takes any normalized Work, Loan or
Reservation (only the work id is needed), fetches the full Work and shows it as
a BibloItemPage over whatever list it was opened from. Related lists (more by
the author, the rest of the series, recommendations) render back into `host`,
which must provide showPage(title, item_table, on_back).

Borrowing is real in shape and mocked in substance: libbiblo records the loan
against the patron, but fetching the book itself is not implemented, because
Biblo delivers books encrypted for its own reader. A loan therefore offers a
clear "not yet" rather than a download.
]]

local ButtonDialog = require("ui/widget/buttondialog")
local ConfirmBox = require("ui/widget/confirmbox")
local ImageViewer = require("ui/widget/imageviewer")
local InfoMessage = require("ui/widget/infomessage")
local NetworkMgr = require("ui/network/manager")
local TextViewer = require("ui/widget/textviewer")
local Screen = require("device").screen
local Size = require("ui/size")
local UIManager = require("ui/uimanager")
local _ = require("bibloi18n")
local T = require("ffi/util").template

local BibloApi = require("bibloapi")
local BibloCovers = require("biblocovers")
local BibloItemPage = require("bibloitempage")
local BibloView = require("bibloview")

local BibloItem = {}

local function joinList(list, sep)
    if not list or #list == 0 then return nil end
    return table.concat(list, sep or ", ")
end

--- The availability entry for the e-book, if the title has one.
local function ebookAvailability(work)
    for _i, a in ipairs(work.availability or {}) do
        if a.format == "ebook" then return a end
    end
    return nil
end

local function notice(text, timeout)
    UIManager:show(InfoMessage:new{ text = text, timeout = timeout })
end

local function needSignIn()
    notice(_("Sign in on the Account tab to borrow, reserve or keep a want-to-read list."))
end

--- On a shared device, ask whose card to use; with one account, just go.
-- `callback(account_id_or_nil)`; nil means the active account.
function BibloItem.chooseAccount(title, callback)
    local accounts = BibloApi:accounts()
    if #accounts <= 1 then return callback(nil) end
    local dialog
    local buttons = {}
    for _i, acc in ipairs(accounts) do
        local label = acc.name ~= "" and acc.name or acc.card
        local info = BibloApi:call("account", { account = acc.id })
        for _j, q in ipairs(info and info.quotas or {}) do
            if q.kind == "ebook" then label = T(_("%1 · %2 of %3 loans used"), label, q.used, q.max) end
        end
        table.insert(buttons, { {
            text = label,
            callback = function()
                UIManager:close(dialog)
                callback(acc.id)
            end,
        } })
    end
    table.insert(buttons, { { text = _("Cancel"), callback = function() UIManager:close(dialog) end } })
    dialog = ButtonDialog:new{ title = title, title_align = "center", buttons = buttons }
    UIManager:show(dialog)
end

--- Biblo's "How loans work", with the numbers from the patron's account.
function BibloItem.showLoanRules(account_id)
    local info = BibloApi:signedIn() and BibloApi:call("account", { account = account_id }) or nil
    local ebooks, audio, days, blue_max = 4, 4, 30, 30
    for _i, q in ipairs(info and info.quotas or {}) do
        if q.kind == "ebook" and q.max then ebooks = q.max end
        if q.kind == "audiobook" and q.max then audio = q.max end
    end
    if info then
        days = info.loanDays or days
        blue_max = info.blueMax or blue_max
    end
    UIManager:show(TextViewer:new{
        title = _("How loans work"),
        text = T(_([[You can borrow up to %1 e-books and %2 audiobooks at a time.

A loan runs for %3 days and ends by itself: there is nothing to hand back. When it ends, the slot is free again.

Some titles are always available ("Bøger, du altid kan låne"). They don't count toward your loans, but you can have at most %4 of them at once.

If every copy of a title is out, reserve it. When it's your turn it is ready to borrow for a few days.]]),
            ebooks, audio, days, blue_max),
        add_default_buttons = true,
    })
end

--- Download the title's free sample (a plain EPUB) and open it in the reader.
function BibloItem.readSample(work, page)
    local wait = InfoMessage:new{ text = _("Downloading the sample…") }
    UIManager:show(wait)
    UIManager:forceRePaint()
    NetworkMgr:runWhenOnline(function()
        local sample, err = BibloApi:call("sample", { id = work.id })
        UIManager:close(wait)
        if not sample then
            return notice(T(_("Could not get a sample of “%1”:\n%2"), work.title, err))
        end
        -- Leave Biblo for the reader; the sample is an ordinary book now.
        if page then UIManager:close(page) end
        local catalog = package.loaded["biblocatalog"]
        if catalog and catalog.instance then catalog.instance:onClose() end
        local ReaderUI = require("apps/reader/readerui")
        ReaderUI:showReader(sample.path)
    end)
end

local function formatName(f)
    return BibloView.formatLabel(f) or f or ""
end

--- Every edition of a title, each opening its full record details.
function BibloItem.showEditions(host, work, on_back)
    local rows = {}
    for _i, rec in ipairs(work.records or {}) do
        local bits = {}
        if rec.year then table.insert(bits, rec.year) end
        if rec.publisher then table.insert(bits, rec.publisher) end
        if rec.extent then table.insert(bits, rec.extent) end
        if rec.pages and not rec.extent then table.insert(bits, T(_("%1 pages"), rec.pages)) end
        table.insert(rows, {
            text = formatName(rec.format) .. (rec.edition and (" · " .. rec.edition) or ""),
            value = rec.blue and _("Always available") or nil,
            hint = table.concat(bits, " · "),
            deletable = false, editable = false,
            callback = function()
                local lines = {}
                local function add(label, v) if v and v ~= "" then table.insert(lines, label .. ": " .. tostring(v)) end end
                add(_("Title"), rec.title)
                add(_("Format"), formatName(rec.format))
                add(_("Original title"), rec.originalTitle)
                add(_("Edition"), rec.edition)
                add(_("Year"), rec.year)
                add(_("Publisher"), rec.publisher)
                add(_("Pages"), rec.pages)
                add(_("Length"), rec.extent)
                add(_("Language"), rec.language)
                add(_("ISBN"), rec.isbn)
                add(_("Audience"), rec.audience)
                add(_("Classification"), rec.shelfmark)
                if rec.contributors then add(_("Contributors"), table.concat(rec.contributors, ", ")) end
                if rec.notes then add(_("Notes"), table.concat(rec.notes, "; ")) end
                UIManager:show(TextViewer:new{
                    title = rec.title or work.title,
                    text = table.concat(lines, "\n"),
                    add_default_buttons = true,
                })
            end,
        })
    end
    host:showPage(T(_("Editions of %1"), work.title), rows, on_back)
end

function BibloItem.borrow(work, reopen)
    if not BibloApi:signedIn() then return needSignIn() end
    BibloItem.chooseAccount(T(_("Borrow “%1” on whose card?"), work.title), function(account)
        BibloItem.borrowAs(work, account, reopen)
    end)
end

function BibloItem.borrowAs(work, account, reopen)
    local quota_line = ""
    if not work.blue then
        local info = BibloApi:call("account", { account = account })
        for _i, q in ipairs(info and info.quotas or {}) do
            if q.kind == "ebook" and q.max and q.max > 0 then
                if q.used >= q.max then
                    UIManager:show(ConfirmBox:new{
                        text = T(_("All %1 e-book loans on this card are in use. One frees up when a loan ends or is returned."), q.max),
                        ok_text = _("How loans work"),
                        cancel_text = _("Close"),
                        ok_callback = function() BibloItem.showLoanRules(account) end,
                    })
                    return
                end
                quota_line = T(_("\n\nThis uses e-book loan %1 of %2."), q.used + 1, q.max)
            end
        end
    else
        quota_line = _("\n\nThis title is always available and does not count toward your loans.")
    end

    UIManager:show(ConfirmBox:new{
        text = T(_("Borrow “%1”?%2"), work.title, quota_line),
        ok_text = _("Borrow"),
        ok_callback = function()
            NetworkMgr:runWhenOnline(function()
                local loan, err = BibloApi:call("borrow", { id = work.id, account = account })
                if not loan then
                    notice(T(_("Could not borrow “%1”:\n%2"), work.title, err))
                    return
                end
                notice(T(_("Borrowed “%1” until %2."), work.title, BibloApi.formatDate(loan.dueDate)), 2)
                if reopen then reopen() end
            end)
        end,
    })
end

function BibloItem.read(work)
    notice(_("Reading Biblo books in KOReader isn't available yet.\n\nBiblo sends books encrypted for its own app, and this plugin can't open them. Your loan is safe: read it in the Biblo app until it ends."))
end

function BibloItem.returnLoan(work, loan, reopen)
    UIManager:show(ConfirmBox:new{
        text = T(_("Return “%1” now?\n\nIt frees up the loan straight away."), work.title),
        ok_text = _("Return"),
        ok_callback = function()
            local ok, err = BibloApi:call("return",
                { loanId = loan.loanId, account = loan.account and loan.account.id or nil })
            if not ok then return notice(err) end
            notice(T(_("Returned “%1”."), work.title), 2)
            if reopen then reopen() end
        end,
    })
end

--- Renew one or more loans (each must be renewable).
function BibloItem.renew(loans, reopen)
    local ids, by_account = {}, nil
    for _i, l in ipairs(loans) do
        table.insert(ids, l.loanId)
        by_account = by_account or (l.account and l.account.id)
    end
    NetworkMgr:runWhenOnline(function()
        local renewed, err = BibloApi:call("renew", { loanIds = ids, account = by_account })
        if not renewed then return notice(T(_("Could not renew:\n%1"), err)) end
        if #renewed == 1 then
            notice(T(_("Renewed “%1” until %2."), renewed[1].title, BibloApi.formatDate(renewed[1].dueDate)), 2)
        else
            notice(T(_("Renewed %1 loans."), #renewed), 2)
        end
        if reopen then reopen() end
    end)
end

--- A reservation that is ready becomes a loan.
function BibloItem.convertReservation(reservation, title, reopen)
    UIManager:show(ConfirmBox:new{
        text = T(_("Borrow “%1” now? Your reservation becomes a loan."), title or reservation.title),
        ok_text = _("Borrow"),
        ok_callback = function()
            NetworkMgr:runWhenOnline(function()
                local loan, err = BibloApi:call("convert_reservation", {
                    reservationId = reservation.reservationId,
                    account = reservation.account and reservation.account.id or nil,
                })
                if not loan then return notice(T(_("Could not borrow it:\n%1"), err)) end
                notice(T(_("Borrowed “%1” until %2."), loan.title, BibloApi.formatDate(loan.dueDate)), 2)
                if reopen then reopen() end
            end)
        end,
    })
end

function BibloItem.reserve(work, reopen)
    if not BibloApi:signedIn() then return needSignIn() end
    BibloItem.chooseAccount(T(_("Reserve “%1” on whose card?"), work.title), function(account)
    NetworkMgr:runWhenOnline(function()
        local res, err = BibloApi:call("reserve", { id = work.id, account = account })
        if not res then
            notice(T(_("Could not reserve “%1”:\n%2"), work.title, err))
            return
        end
        notice(T(_("Reserved “%1”. You'll get it when a copy is free."), work.title), 2)
        if reopen then reopen() end
    end)
    end)
end

local function showCover(work)
    NetworkMgr:runWhenOnline(function()
        local bb, err = BibloCovers:fetch(work.cover)
        if not bb then
            notice(T(_("Could not load the cover:\n%1"), err))
            return
        end
        UIManager:show(ImageViewer:new{
            image = bb,
            image_disposable = true,  -- the viewer frees the BlitBuffer
            fullscreen = true,
            with_title_bar = true,
            title_text = work.title,
        })
    end)
end

--- A page of works in `host`, each opening its own title page.
function BibloItem.showList(host, title, works, on_back, empty_text)
    local item_table = {}
    if #works == 0 then
        table.insert(item_table, {
            text = empty_text or _("Nothing here"),
            deletable = false, editable = false,
        })
    end
    for _i, w in ipairs(works) do
        table.insert(item_table, BibloView.recordRow(w, function()
            BibloItem.show(host, w)
        end))
    end
    host:showPage(title, item_table, on_back)
end

local RELATED_LABELS = {
    AUTHOR = function(t) return T(_("More by %1"), t) end,
    SERIES = function(t) return T(_("The series: %1"), t) end,
    RECOMMENDATION = function() return _("Readers also borrowed") end,
}

--- Where the title stands for this patron: a bold line and a quiet one.
local function statusOf(work)
    if work.external and not work.loan then
        return { title = _("Not offered in your municipality"),
                 detail = _("Your library doesn't lend this title through Biblo.") }
    end
    if work.loan then
        local days = BibloApi.daysLeft(work.loan.dueDate)
        local left = days and days >= 0
            and (days == 1 and _("1 day left. ") or T(_("%1 days left. "), days)) or ""
        local owner = BibloApi:shared() and BibloApi.ownerName(work.loan)
        return { title = owner and T(_("On loan to %1 until %2"), owner, BibloApi.formatDate(work.loan.dueDate))
                    or T(_("On loan until %1"), BibloApi.formatDate(work.loan.dueDate)),
                 detail = left .. _("The loan ends by itself. Read it in the Biblo app for now.") }
    end
    if work.reservation then
        if work.reservation.status == "ready" then
            local by = work.reservation.readyUntil and work.reservation.readyUntil > 0
                and T(_("Borrow it by %1, or it goes to the next in the queue."), BibloApi.formatDate(work.reservation.readyUntil))
                or _("Borrow it before the reservation runs out.")
            return { title = _("Reserved · ready to borrow"), detail = by }
        end
        local when = work.reservation.expectedDate and work.reservation.expectedDate > 0
            and T(_("Expected around %1."), BibloApi.formatDate(work.reservation.expectedDate))
            or _("You'll get it when a copy is free.")
        local owner = BibloApi:shared() and BibloApi.ownerName(work.reservation)
        return { title = owner and T(_("Reserved by %1"), owner) or _("Reserved"), detail = when }
    end
    local ebook = ebookAvailability(work)
    if not ebook then
        if work.format == "audiobook" then
            return { title = _("Audiobook only"), detail = _("Biblo has no e-book edition of this title.") }
        end
        if work.format == "podcast" then return { title = _("Podcast") } end
        return { title = _("Not available as an e-book") }
    end
    if not BibloApi:session().canBorrow and (work.blue or ebook.available) then
        return { title = _("Available to borrow"),
                 detail = _("Borrowing from KOReader isn't available yet. Borrow it in the Biblo app.") }
    end
    if work.blue then
        return { title = _("Available to borrow"), detail = _("Always available: doesn't count toward your loans.") }
    end
    if ebook.available then return { title = _("Available to borrow"), detail = _("Uses one of your e-book loans.") } end
    if ebook.reservable then
        return { title = _("All copies are out"), detail = _("Reserve it and borrow it when it's your turn.") }
    end
    return { title = _("Not available right now") }
end

--- Open `item`'s title page over the current screen.
function BibloItem.show(host, item, on_back)
    local id = item.workId or item.id
    NetworkMgr:runWhenOnline(function()
        local work, err = BibloApi:call("work", { id = id })
        if not work then
            notice(T(_("Could not open “%1”:\n%2"), item.title or id, err))
            return
        end
        BibloItem.render(host, work, on_back)
    end)
end

function BibloItem.render(host, work, on_back)
    local page
    local reopen = function()
        if page then UIManager:close(page) end
        BibloItem.show(host, work, on_back)
    end

    local actions, sections = {}, {}
    local function section(text, callback) table.insert(sections, { text = text, callback = callback }) end

    --------------------------------------------------------------- header
    local facts = {}
    local formats = {}
    for _i, f in ipairs(work.formats or {}) do
        local label = BibloView.formatLabel(f)
        if label then table.insert(formats, label) end
    end
    if #formats > 0 then table.insert(facts, table.concat(formats, " / ")) end
    if work.year and work.year ~= "" then table.insert(facts, work.year) end
    if work.language and work.language ~= "" then table.insert(facts, work.language) end
    if work.publisher and work.publisher ~= "" then table.insert(facts, work.publisher) end
    if work.audience and work.audience ~= "" then table.insert(facts, work.audience) end
    if work.shelfmark and work.shelfmark ~= "" then table.insert(facts, T(_("Classification %1"), work.shelfmark)) end

    local series
    if work.series and work.series.title then
        series = work.series.number and T(_("%1, book %2"), work.series.title, work.series.number)
            or work.series.title
    end

    -------------------------------------------------------------- actions
    -- One main action and want-to-read beside it.
    local ebook = ebookAvailability(work)
    local wantToRead
    if work.favorite then
        wantToRead = { text = _("On your list"), callback = function()
            local ok, e = BibloApi:call("favorite", { id = work.id, on = false })
            if not ok then return notice(e) end
            reopen()
        end }
    else
        wantToRead = { text = _("Want to read"), callback = function()
            if not BibloApi:signedIn() then return needSignIn() end
            local ok, e = BibloApi:call("favorite", { id = work.id, on = true })
            if not ok then return notice(e) end
            notice(_("Added to your want-to-read list."), 2)
            reopen()
        end }
    end

    -- Borrowing is real; returning early isn't something Biblo allows, so
    -- only the demo patrons get Return.
    local session = BibloApi:session()
    local can_borrow = session.canBorrow
    local can_return = session.canReturn
    if work.loan then
        -- Read stays visible but disabled: it is the thing a loan is for, and
        -- the status line above says why it can't be done yet.
        actions.primary = { text = _("Read") }
        local renew = work.loan.renewable and { text = _("Renew loan"), callback = function()
            BibloItem.renew({ work.loan }, reopen)
        end } or nil
        if can_return then
            -- Demo patrons can return early; Biblo itself has no early
            -- return for e-books and audiobooks, so live loans show none.
            actions.secondary = { text = _("Return"), callback = function()
                BibloItem.returnLoan(work, work.loan, reopen)
            end }
            if renew then actions.extra = { renew } end
        else
            actions.secondary = renew
        end
    elseif work.reservation and work.reservation.status == "ready" then
        actions.primary = { text = _("Borrow"), callback = can_borrow and function()
            BibloItem.convertReservation(work.reservation, work.title, reopen)
        end or nil }
        actions.secondary = { text = _("Cancel reservation"), callback = function()
            UIManager:show(ConfirmBox:new{
                text = T(_("Cancel your reservation of “%1”? It goes to the next in the queue."), work.title),
                ok_text = _("Cancel reservation"),
                ok_callback = function()
                    local ok, e = BibloApi:call("cancel_reservation",
                        { reservationId = work.reservation.reservationId,
                          account = work.reservation.account and work.reservation.account.id or nil })
                    if not ok then return notice(e) end
                    reopen()
                end,
            })
        end }
    elseif work.reservation then
        actions.primary = { text = _("Cancel reservation"), callback = function()
            UIManager:show(ConfirmBox:new{
                text = T(_("Cancel your reservation of “%1”?"), work.title),
                ok_text = _("Cancel reservation"),
                ok_callback = function()
                    local ok, e = BibloApi:call("cancel_reservation",
                        { reservationId = work.reservation.reservationId,
                          account = work.reservation.account and work.reservation.account.id or nil })
                    if not ok then return notice(e) end
                    reopen()
                end,
            })
        end }
        actions.secondary = wantToRead
    elseif ebook and (ebook.available or work.blue) then
        actions.primary = { text = _("Borrow"), callback = can_borrow
            and function() BibloItem.borrow(work, reopen) end or nil }
        actions.secondary = wantToRead
    elseif ebook and ebook.reservable then
        actions.primary = { text = _("Reserve"), callback = function() BibloItem.reserve(work, reopen) end }
        actions.secondary = wantToRead
    else
        actions.primary = { text = _("Borrow") }
        actions.secondary = wantToRead
    end

    -- The free sample is a plain EPUB: something this plugin can really open.
    local has_ebook = false
    for _i, rec in ipairs(work.records or {}) do
        if rec.format == "ebook" then has_ebook = true break end
    end
    if has_ebook and not work.loan then
        actions.extra = actions.extra or {}
        table.insert(actions.extra, { text = _("Read a sample"), callback = function()
            BibloItem.readSample(work, page)
        end })
    end

    ------------------------------------------------------------- sections
    for _i, link in ipairs(work.related or {}) do
        local label = RELATED_LABELS[link.type]
        if label then
            -- "Kristian Leth (f. 1980)": the catalogue's disambiguation, not a name.
            local name = (link.title or ""):gsub("%s*%b()%s*$", "")
            local title = link.type == "RECOMMENDATION" and _("Readers also borrowed") or name
            section(label(name), function()
                if page then UIManager:close(page) end
                NetworkMgr:runWhenOnline(function()
                    local works, err = BibloApi:call("related", { url = link.url })
                    BibloItem.showList(host, title, works or {}, on_back, err)
                end)
            end)
        end
    end
    if work.records and #work.records > 0 then
        section(T(_("Editions (%1)"), #work.records), function()
            if page then UIManager:close(page) end
            BibloItem.showEditions(host, work, on_back)
        end)
    end
    if work.cover then
        section(_("View cover full size"), function() showCover(work) end)
    end
    if work.subjects and #work.subjects > 0 then
        section(T(_("Subjects: %1"), joinList(work.subjects)), function()
            notice(joinList(work.subjects, "\n"))
        end)
    end

    ----------------------------------------------------------------- show
    -- A work's own cover is whichever edition the catalogue picked, often the
    -- square audiobook one; on an e-reader the e-book's portrait cover fits.
    for _i, rec in ipairs(work.records or {}) do
        if rec.format == "ebook" and rec.cover then work.cover = rec.cover break end
    end
    local cover_bb
    if work.cover then
        local page_cover_w = math.floor((Screen:getWidth() - 2 * Size.padding.large - 18) * 0.30)
        cover_bb = BibloCovers:thumbnail(work.cover, page_cover_w, math.floor(page_cover_w * 1.45))
    end

    page = BibloItemPage:new{
        record = work,
        cover_bb = cover_bb,
        headline = joinList(work.creators),
        facts = #facts > 0 and table.concat(facts, " · ") or nil,
        series = series,
        status = statusOf(work),
        summary = work.description,
        actions = actions,
        sections = sections,
        on_close = on_back,
    }
    UIManager:show(page)
end

return BibloItem
