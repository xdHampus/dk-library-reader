--[[--
My Loans: everyone's loans with expiry and Renew, and the reservations,
ready ones first.
]]

local _ = require("bibloi18n")
local T = require("ffi/util").template

local BibloApi = require("bibloapi")
local Kit = require("biblokit")
local Util = require("bibloutil")
local px = Kit.px

local V = {}

--- E-books, audiobooks and always-available titles: borrowed and left.
local function quotaStrip(c, a, y, width)
    local cols = {}
    for _i, q in ipairs(a.quotas or {}) do
        table.insert(cols, { q.kind == "ebook" and _("E-books") or _("Audiobooks"), q.used or 0, q.max or 0 })
    end
    table.insert(cols, { _("Always available"), a.blueUsed or 0, a.blueMax or 30 })
    local w = math.floor(width / #cols)
    for i, col in ipairs(cols) do
        local x = px(Kit.MARGIN) + (i - 1) * w
        c:text(x, y, Kit.upper(col[1]), 24, true, 0.4, w - px(20), 1)
        c:text(x, y + px(36), T(_("%1 borrowed"), col[2]), 32, true, 0, w - px(20), 1)
        c:text(x, y + px(80), T(_("%1 left of %2"), math.max(0, col[3] - col[2]), col[3]), 26, false, 0.4, w - px(20), 1)
    end
    return px(126)
end

V.loans = {
    load = function(app, v)
        v.signedIn = BibloApi:signedIn()
        if not v.signedIn then return end
        local cached = BibloApi:call("offline_loan_available")
        v.offline_loan = cached and cached.available == true
        local loans, err = BibloApi:call("loans")
        if not loans then v.error = err return end
        v.loans = loans
        v.list = BibloApi:call("reservations") or {}
        v.account = BibloApi:call("account") or {}
        v.shared = BibloApi:shared()
        local s = BibloApi:session()
        v.canBorrow, v.canReturn = s.canBorrow, s.canReturn
    end,
    draw = function(app, c, v)
        app:header(c, _("My Loans"))
        if app:pending(c, v) then return end
        if not v.signedIn then
            c:centerMessage(_("Sign in on the Account tab to see your loans."))
            local w = px(520)
            c:button(math.floor((Kit.W - w) / 2), Kit.contentBottom() - px(200), w, px(100), _("Sign in"), true,
                function() app:goTab("account") end)
            return
        end
        local tabs = {
            { id = "loans", label = T(_("Loans (%1)"), #v.loans) },
            { id = "reservations", label = T(_("Reservations (%1)"), #v.list) },
        }
        local active = v.reservations and "reservations" or "loans"
        local y = Kit.contentTop() + px(24)
        if v.offline_loan then
            c:button(px(Kit.MARGIN), y, Kit.W - 2 * px(Kit.MARGIN), px(76),
                _("Offline book"), false, function() app:openOfflineLoan() end)
            y = y + px(94)
        end
        y = c:textTabs(y, tabs, active, function(id)
            v.reservations = id == "reservations"
            app.loans_reservations = v.reservations
            v.page = 1
            app:refresh()
        end, { label = _("How loans work"), fn = function() app:showLoanRules() end })
        y = y + px(10)
        local a = v.account

        if not v.reservations then
            if (a.feesOutstanding or 0) > 0 then
                c:banner(y - px(6), T(_("Unpaid fees: %1"), Util.formatKroner(a.feesOutstanding)),
                    _("Pay at your library or in the Biblo app."))
                c:hit(px(Kit.MARGIN), y, Kit.W - 2 * px(Kit.MARGIN), px(130), function() app:show("fees") end)
                y = y + px(140)
            end
            y = y + px(14)
            local renewable = {}
            for _i, l in ipairs(v.loans) do if l.renewable then table.insert(renewable, l) end end
            local stripW = Kit.W - 2 * px(Kit.MARGIN) - (#renewable > 0 and px(250) or 0)
            if #renewable > 0 then
                c:button(Kit.W - px(Kit.MARGIN) - px(230), y + px(22), px(230), px(80), _("Renew all"), false,
                    function() app:renew(renewable) end)
            end
            y = y + quotaStrip(c, a, y, stripW)
            c:rule(0, y, Kit.W, 0.85)
            if #v.loans == 0 then return c:centerMessage(_("No loans right now.\nBorrow a book from Home or Search.")) end
            local action = function(l)
                if not v.canReturn and l.format == "ebook" then
                    return _("Read"), function() app:readLoan(l) end
                end
                if l.renewable then return _("Renew"), function() app:renew({ l }) end end
                -- Biblo has no early return; only the demo patrons can return here.
                if v.canReturn then return _("Return"), function() app:returnLoan(l.title, l) end end
                return nil
            end
            local detail = function(l)
                local d = Util.ownerPrefix(l, v.shared) .. Util.urgency(l.dueDate)
                if l.blue then d = d .. "\n" .. _("Always available") end
                return d
            end
            return app:bookList(c, v, v.loans, y, detail, action)
        end

        -- Reservations: ready to borrow first, then the queue, each with a header.
        local ready, waiting = {}, {}
        for _i, r in ipairs(v.list) do table.insert(r.status == "ready" and ready or waiting, r) end
        if #v.list == 0 then
            return c:centerMessage(_("No reservations.\nReserve a book that's out, and borrow it when it's your turn."))
        end
        local items = {}
        if #ready > 0 then
            table.insert(items, { header = T(_("Ready to borrow (%1)"), #ready) })
            for _i, r in ipairs(ready) do table.insert(items, { r = r, ready = true }) end
        end
        if #waiting > 0 then
            table.insert(items, { header = T(_("In queue (%1)"), #waiting) })
            for _i, r in ipairs(waiting) do table.insert(items, { r = r }) end
        end
        local headerH, rowH = px(70), px(Kit.ROW)
        local starts = Util.pageStarts(#items, y, Kit.contentBottom(),
            function(i) return items[i].header and headerH or rowH end,
            function(i) return items[i].header and (headerH + rowH) or rowH end)  -- a header keeps its first row
        local from, to = app:sliceStarts(v, starts, #items)
        for i = from, to do
            local it = items[i]
            if it.header then
                c:text(px(Kit.MARGIN), y + px(24), Kit.upper(it.header), 26, true, 0.4)
                y = y + headerH
            else
                local r = it.r
                local open = function() app:openTitle(r) end
                if it.ready then
                    local d = Util.ownerPrefix(r, v.shared) .. ((r.readyUntil and r.readyUntil > 0)
                        and T(_("Borrow by %1"), Util.formatDate(r.readyUntil)) or _("Ready to borrow"))
                    y = y + c:bookRow(r, y, d, _("Borrow"), v.canBorrow and function() app:convertReservation(r) end or nil, open)
                else
                    local d = Util.ownerPrefix(r, v.shared) .. (Util.queueText(r) or _("In the queue"))
                    y = y + c:bookRow(r, y, d, nil, nil, open)
                end
            end
        end
        app:pager(c, v)
    end,
}

return V
