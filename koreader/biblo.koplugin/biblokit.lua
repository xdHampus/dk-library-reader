--[[--
The plugin's own UI kit.

KOReader's stock screens (Menu, TitleBar, its page footer and tabs) are built
for file browsing, and a catalogue built from them looks like a file browser.
Instead, every Biblo screen is painted here, the way the Kindle app draws its
pages with cairo: a full-screen widget asks the app to draw, and the app does
so through a small canvas -- text at chosen sizes, hairline rules, rounded
black or outlined buttons, covers, stroked icons -- and registers tap targets
as it goes. The sizes are the Kindle app's, designed at 1236 px wide and
scaled to the screen, so both apps share one design.

Only KOReader's text-entry dialogs, confirmations and the keyboard remain
KOReader's own.
]]

local Blitbuffer = require("ffi/blitbuffer")
local Device = require("device")
local Font = require("ui/font")
local Geom = require("ui/geometry")
local GestureRange = require("ui/gesturerange")
local ImageWidget = require("ui/widget/imagewidget")
local InfoMessage = require("ui/widget/infomessage")
local InputContainer = require("ui/widget/container/inputcontainer")
local NetworkMgr = require("ui/network/manager")
local TextBoxWidget = require("ui/widget/textboxwidget")
local TextWidget = require("ui/widget/textwidget")
local UIManager = require("ui/uimanager")
local logger = require("logger")
local time = require("ui/time")
local Screen = Device.screen

local Async = require("bibloasync")
local BibloApi = require("bibloapi")
local BibloCovers = require("biblocovers")
local Util = require("bibloutil")

local Kit = {
    -- The Kindle app's chrome, in its 1236 px design units.
    HEADER = 150, NAV = 150, PAGER = 96, MARGIN = 60,
}

local ICONS = Util.pluginDir() .. "/icons/"

function Kit.setup()
    Kit.W, Kit.H = Screen:getWidth(), Screen:getHeight()
    Kit.s = Kit.W / 1236
    -- Font:getFace scales sizes by the screen's DPI; this undoes that, so a
    -- size here is a pixel size, like the Kindle app's.
    Kit.unit = Screen:scaleBySize(1000) / 1000
end

function Kit.px(v) return math.floor(v * Kit.s + 0.5) end

Kit.upper = Util.upper
local px = Kit.px

function Kit.contentTop() return px(Kit.HEADER) end
function Kit.contentBottom() return Kit.H - px(Kit.NAV) - px(Kit.PAGER) end

local faces = {}
local function face(size, bold)
    local p = px(size)
    local key = (bold and "b" or "r") .. p
    if not faces[key] then
        -- cfont/tfont are KOReader's Noto Sans Regular and Bold.
        faces[key] = Font:getFace(bold and "tfont" or "cfont", p / Kit.unit)
    end
    return faces[key]
end

local colors = {}
local function color(g)
    g = g or 0
    local v = math.floor(g * 255 + 0.5)
    if not colors[v] then colors[v] = Blitbuffer.Color8(v) end
    return colors[v]
end
Kit.color = color

---------------------------------------------------------------------- canvas

local Canvas = {}
Canvas.__index = Canvas

function Kit.canvas(bb, ox, oy, screen)
    return setmetatable({ bb = bb, ox = ox, oy = oy, screen = screen }, Canvas)
end

function Canvas:hit(x, y, w, h, fn)
    if fn then table.insert(self.screen.hits, { x = x, y = y, w = w, h = h, fn = fn }) end
end

function Canvas:rect(x, y, w, h, g)
    self.bb:paintRect(self.ox + x, self.oy + y, math.max(0, w), math.max(0, h), color(g))
end

--- A hairline: 2 design px, light grey.
function Canvas:rule(x, y, w, g)
    self:rect(x, y, w, math.max(1, px(2)), g or 0.8)
end

function Canvas:fillRound(x, y, w, h, r, g)
    self.bb:paintRoundedRect(self.ox + x, self.oy + y, w, h, color(g), r)
end

function Canvas:strokeRound(x, y, w, h, r, t, g)
    self.bb:paintBorder(self.ox + x, self.oy + y, w, h, t, color(g), r)
end

--- Text with its top-left at (x, y); returns the height used.
-- `width` truncates (one line) or wraps (`lines` > 1) with an ellipsis.
-- `align`: "left" (default), "center" or "right" within `width`.
-- `bg`: the grey under wrapped text when it is not white (tiles).
function Canvas:text(x, y, str, size, bold, g, width, lines, align, bg)
    if str == nil or str == "" then return 0 end
    str = tostring(str)
    local f = face(size, bold)
    if (not lines or lines <= 1) and not str:find("\n") then
        local w = TextWidget:new{
            text = str, face = f, fgcolor = color(g), padding = 0,
            max_width = width and math.max(1, math.floor(width)) or nil,
        }
        local sz = w:getSize()
        local dx = 0
        if width and align == "center" then dx = math.floor((width - sz.w) / 2)
        elseif width and align == "right" then dx = math.floor(width - sz.w) end
        w:paintTo(self.bb, self.ox + x + dx, self.oy + y)
        w:free()
        return sz.h
    end
    local line_h = math.floor((1 + 0.3) * f.size + 0.5)
    local tb = TextBoxWidget:new{
        text = str, face = f, fgcolor = color(g),
        width = math.max(1, math.floor(width or (Kit.W - x))),
        alignment = align or "left",
        height = lines and lines * line_h or nil,
        height_adjust = true,
        height_overflow_show_ellipsis = true,
        bgcolor = bg and color(bg) or nil,
    }
    local h = tb:getSize().h
    tb:paintTo(self.bb, self.ox + x, self.oy + y)
    tb:free()
    return h
end

function Canvas:textWidth(str, size, bold)
    if str == nil or str == "" then return 0 end
    local w = TextWidget:new{ text = tostring(str), face = face(size, bold), padding = 0 }
    local width = w:getSize().w
    w:free()
    return width
end
Kit.textWidth = Canvas.textWidth

--- A stroked icon from icons/<name>.svg, sz px square.
function Canvas:icon(name, x, y, sz, heavy)
    local file = ICONS .. name .. (heavy and "-bold" or "") .. ".svg"
    local w = ImageWidget:new{ file = file, width = sz, height = sz, alpha = true }
    w:paintTo(self.bb, self.ox + x, self.oy + y)
    w:free()
end

--- Rounded button: filled black (primary) or a 3 px outline; greyed when
-- there is nothing to do.
function Canvas:button(x, y, w, h, label, primary, fn, enabled)
    if enabled == nil then enabled = fn ~= nil end
    local r = px(12)
    if primary and enabled then
        self:fillRound(x, y, w, h, r, 0)
    else
        self:strokeRound(x, y, w, h, r, px(3), enabled and 0 or 0.6)
    end
    local g = (primary and enabled) and 1 or (enabled and 0 or 0.6)
    local th = face(34, true).size * 1.3
    self:text(x + px(10), y + math.floor((h - th) / 2), label, 34, true, g, w - px(20), 1, "center")
    if enabled and fn then self:hit(x, y, w, h, fn) end
end

--- A button showing a download in progress: outlined, filling with grey from
-- the left as `fraction` (0..1) grows; just outlined when it is nil (size
-- unknown). The label stays black, readable over the light fill.
function Canvas:progressButton(x, y, w, h, label, fraction)
    local r = px(12)
    if fraction and fraction > 0 then
        self:fillRound(x, y, math.max(2 * r, math.floor(w * fraction)), h, r, 0.8)
    end
    self:strokeRound(x, y, w, h, r, px(3), 0)
    local th = face(34, true).size * 1.3
    self:text(x + px(10), y + math.floor((h - th) / 2), label, 34, true, 0, w - px(20), 1, "center")
end

--- A square outlined button with an icon (remove a download).
function Canvas:iconButton(x, y, sz, icon, fn)
    self:strokeRound(x, y, sz, sz, px(12), px(3), 0)
    local isz = math.floor(sz * 0.5)
    self:icon(icon, x + math.floor((sz - isz) / 2), y + math.floor((sz - isz) / 2), isz)
    self:hit(x, y, sz, sz, fn)
end

--- A small outlined pill, e.g. "Always available".
function Canvas:chip(x, y, label)
    local w, h = self:textWidth(label, 24, true) + px(28), px(44)
    self:strokeRound(x, y, w, h, px(22), px(2), 0)
    self:text(x + px(14), y + px(7), label, 24, true, 0)
    return w
end

--- A toggle pill: filled when on.
function Canvas:toggleChip(x, y, label, on, fn)
    local w, h = self:textWidth(label, 28, true) + px(48), px(64)
    if on then self:fillRound(x, y, w, h, px(32), 0)
    else self:strokeRound(x, y, w, h, px(32), px(3), 0) end
    self:text(x + px(24), y + px(12), label, 28, true, on and 1 or 0)
    self:hit(x, y - px(10), w, h + px(20), fn)
    return w
end

---------------------------------------------------------------------- covers

-- Covers download in the background, in libbiblo (the "prefetch"
-- operation), several at a time; this side only asks what has landed and
-- repaints, at most once a poll. Fetching them here, one after another on
-- the UI thread, made a page fill in slowly and froze it meanwhile.
local wanted, polling = {}, false
local poll_started  -- time.now() when the queue last went from empty to busy
-- After a failed connection, no fetches until then (os.time()): offline, every
-- repaint would otherwise queue the same covers again.
local retry_after = 0
local RETRY_DELAY = 30
local POLL = 0.4
local failed_at = {}  -- url -> os.time() of a failure; skipped for a minute

--- The decoded cover if it is on disk already; nil means "draw a
--- placeholder and fetch it".
local function coverReady(url, w, h)
    return BibloCovers:ready(url, w, h)
end

local poll
poll = Async.wrap(function(screen)
    if not screen.shown then return end
    if #wanted == 0 then polling = false return end
    local batch = wanted
    local files = {}
    for _i, url in ipairs(wanted) do table.insert(files, { url = url, path = BibloCovers:cachePath(url) }) end
    local r = BibloApi:call("prefetch", { files = files })
    if wanted ~= batch then return end -- the app closed while this poll was pending
    if not r then wanted, polling = {}, false return end
    local settled = {}
    for _i, url in ipairs(r.done or {}) do settled[url] = true end
    for _i, url in ipairs(r.failed or {}) do
        settled[url] = true
        failed_at[url] = os.time()
    end
    local left = {}
    for _i, url in ipairs(wanted) do if not settled[url] then table.insert(left, url) end end
    -- Nothing in flight: whatever is neither here nor failed never will be.
    if (r.pending or 0) == 0 then
        for _i, url in ipairs(left) do failed_at[url] = os.time() end
        left = {}
    end
    wanted = left
    if r.offline then
        logger.dbg("Biblo: covers paused, offline")
        retry_after = os.time() + RETRY_DELAY
        wanted = {}
    end
    if #(r.done or {}) > 0 and screen.shown then UIManager:setDirty(screen, "ui") end
    if #wanted > 0 then
        UIManager:scheduleIn(POLL, function() poll(screen) end)
    else
        polling = false
        logger.dbg("Biblo: covers in", time.to_s(time.since(poll_started)), "s")
    end
end)

local function want(url, screen)
    if os.time() < retry_after or not NetworkMgr:isConnected() then return end
    if failed_at[url] and os.time() - failed_at[url] < 60 then return end
    for _i, u in ipairs(wanted) do if u == url then return end end
    table.insert(wanted, url)
    if not polling then
        polling, poll_started = true, time.now()
        -- After this paint, so every cover it wants goes in one request.
        UIManager:nextTick(function() poll(screen) end)
    end
end

--- A cover fitted into w x h, centred and bottom-aligned like a library grid.
function Canvas:cover(book, x, y, w, h)
    local url = book and book.cover
    local thumb = url and coverReady(url, w, h)
    if not thumb then
        self:rect(x, y, w, h, 0.93)
        self:text(x + px(12), y + px(12), book and book.title or "", 24, true, 0.3, w - px(24), 4)
        if url then want(url, self.screen) end
        return
    end
    local tw, th = thumb:getWidth(), thumb:getHeight()
    local dx, dy = x + math.floor((w - tw) / 2), y + (h - th)
    self.bb:blitFrom(thumb, self.ox + dx, self.oy + dy, 0, 0, tw, th)
    self.bb:paintBorder(self.ox + dx, self.oy + dy, tw, th, 1, color(0.75))
end

--- Height of the title and author lines under a shelf cover.
Kit.CAPTION = 74
--- A bookRow's height, without the rule under it; compact or not.
Kit.ROW, Kit.ROW_COMPACT = 270, 236

--- A shelf row like the Biblo app's: every cover h tall at its own width
--- (never stretched), left to right with `gap` between, title and author
--- underneath. The row runs off the right edge of the screen, cutting the
--- last cover, so it reads as "there is more". onTap(book) for each.
function Canvas:coverStrip(books, x, y, h, gap, onTap)
    local cx = x
    for _i, book in ipairs(books) do
        if cx >= Kit.W then break end
        local url = book.cover
        -- Wide enough for a square audiobook cover, a little more for odd ones.
        local thumb = url and coverReady(url, math.floor(h * 1.5), h)
        local w = thumb and thumb:getWidth() or math.floor(h * 2 / 3)
        local vw = math.min(w, Kit.W - cx)  -- what is on screen of it
        if thumb then
            local th = thumb:getHeight()
            local ty = y + (h - th)
            self.bb:blitFrom(thumb, self.ox + cx, self.oy + ty, 0, 0, vw, th)
            if vw == w then
                self.bb:paintBorder(self.ox + cx, self.oy + ty, w, th, 1, color(0.75))
            else  -- cut by the screen edge: no border on that side
                self:rect(cx, ty, vw, 1, 0.75)
                self:rect(cx, ty + th - 1, vw, 1, 0.75)
                self:rect(cx, ty, 1, th, 0.75)
            end
        else
            self:rect(cx, y, vw, h, 0.93)
            if vw > px(60) then
                self:text(cx + px(12), y + px(12), book.title or "", 24, true, 0.3, vw - px(24), 4)
            end
            if url then want(url, self.screen) end
        end
        if vw > px(40) then
            self:text(cx, y + h + px(10), book.title or "", 24, true, 0, vw, 1)
            self:text(cx, y + h + px(42), book.creator or "", 22, false, 0.4, vw, 1)
        end
        if onTap then self:hit(cx, y, vw, h + px(Kit.CAPTION), function() onTap(book) end) end
        cx = cx + w + gap
    end
end

--- The width a cover takes at height h (cap w), when it is on disk; nil
--- before that, so the caller can use a placeholder width.
function Kit.coverSize(url, w, h)
    local thumb = coverReady(url, w, h)
    return thumb and thumb:getWidth() or nil
end

function Kit.forgetWantedCovers() wanted, polling = {}, false end

---------------------------------------------------------------------- chrome

--- The page header: back arrow (pushed screens) or nothing, the title, and a
--- close button for leaving Biblo.
function Canvas:header(title, onBack, onClose)
    local x = px(Kit.MARGIN)
    if onBack then
        self:icon("back", px(30), px(Kit.HEADER / 2 - 28), px(56), true)
        self:hit(0, 0, px(130), px(Kit.HEADER), onBack)
        x = px(110)
    end
    local th = face(52, true).size * 1.3
    self:text(x, math.floor((px(Kit.HEADER) - th) / 2), title, 52, true, 0, Kit.W - x - px(160), 1)
    if onClose then
        self:icon("close", Kit.W - px(100), px(Kit.HEADER / 2 - 26), px(52))
        self:hit(Kit.W - px(140), 0, px(140), px(Kit.HEADER), onClose)
    end
    self:rule(0, px(Kit.HEADER) - px(2), Kit.W, 0.8)
end

--- The four tabs along the bottom.
function Canvas:tabs(tabs, active, onTab)
    local y = Kit.H - px(Kit.NAV)
    self:rule(0, y, Kit.W, 0.8)
    local tw = Kit.W / #tabs
    for i, t in ipairs(tabs) do
        local sel = t.id == active
        local cx = math.floor(tw * (i - 1) + tw / 2)
        if sel then self:rect(cx - px(70), y, px(140), px(6), 0) end
        self:icon(t.icon, cx - px(28), y + px(24), px(56), sel)
        self:text(math.floor(tw * (i - 1)), y + px(86), t.label, 28, sel, 0, math.floor(tw), 1, "center")
        self:hit(math.floor(tw * (i - 1)), y, math.floor(tw), px(Kit.NAV), function() onTab(t.id) end)
    end
end

--- "‹  Page 1 of 3  ›" just above the tabs. `page` is 1-based.
function Canvas:pager(page, pages, label, onTurn)
    if pages <= 1 then return end
    local y = Kit.H - px(Kit.NAV) - px(Kit.PAGER)
    local lw = self:textWidth(label, 30, false)
    self:text(math.floor((Kit.W - lw) / 2), y + px(26), label, 30, false, 0)
    if page > 1 then
        self:icon("prev", math.floor(Kit.W / 2 - lw / 2) - px(110), y + px(20), px(52))
        self:hit(0, y, math.floor(Kit.W / 2 - lw / 2) - px(20), px(Kit.PAGER), function() onTurn(-1) end)
    end
    if page < pages then
        self:icon("next", math.floor(Kit.W / 2 + lw / 2) + px(58), y + px(20), px(52))
        self:hit(math.floor(Kit.W / 2 + lw / 2) + px(20), y, Kit.W, px(Kit.PAGER), function() onTurn(1) end)
    end
end

--- Text tabs with an underline, like the Kindle library's filters, and an
--- optional link on the right ({label, fn}). Returns the y of the rule below.
function Canvas:textTabs(y, items, active, onPick, right)
    local x = px(Kit.MARGIN)
    for _i, t in ipairs(items) do
        local sel = t.id == active
        local w = self:textWidth(t.label, 32, sel)
        self:text(x, y, t.label, 32, sel, sel and 0 or 0.35)
        if sel then self:rect(x, y + px(52), w, px(5), 0) end
        local id = t.id
        self:hit(x - px(20), y - px(20), w + px(40), px(90), function() onPick(id) end)
        x = x + w + px(56)
    end
    if right then
        local room = Kit.W - px(Kit.MARGIN) - x
        local rw = math.min(self:textWidth(right.label, 28, false), room)
        if rw > px(80) then
            self:text(Kit.W - px(Kit.MARGIN) - rw, y + px(4), right.label, 28, false, 0.35, rw, 1)
            self:hit(Kit.W - px(Kit.MARGIN) - rw - px(20), y - px(20), rw + px(40), px(90), right.fn)
        end
    end
    y = y + px(80)
    self:rule(0, y, Kit.W, 0.85)
    return y
end

function Canvas:centerMessage(msg)
    local y = math.floor((Kit.contentTop() + Kit.contentBottom()) / 2) - px(40)
    self:text(px(Kit.MARGIN), y, msg, 34, false, 0.35, Kit.W - 2 * px(Kit.MARGIN), 4, "center")
end

--- A book in a list: cover, title, author, detail lines, optional action.
-- `compact`: the shorter row long lists use, so four fit a page.
function Canvas:bookRow(book, y, detail, action, onAction, onOpen, compact, drawAction)
    local rowH = px(compact and Kit.ROW_COMPACT or Kit.ROW)
    local cw, ch = compact and px(132) or px(150), compact and px(198) or px(225)
    local x = px(Kit.MARGIN)
    self:cover(book, x, y + math.floor((rowH - ch) / 2), cw, ch)
    local tx = x + cw + px(40)
    local btnW = action and action ~= "" and px(240) or 0
    local tw = Kit.W - tx - px(Kit.MARGIN) - (btnW > 0 and btnW + px(30) or 0)
    local ty = y + (compact and px(20) or px(28))
    ty = ty + self:text(tx, ty, book.title or "", compact and 36 or 38, true, 0, tw, compact and 1 or 2) + px(6)
    if book.creator and book.creator ~= "" then
        ty = ty + self:text(tx, ty, book.creator, 32, false, 0.15, tw, 1) + px(10)
    end
    if detail and detail ~= "" then self:text(tx, ty, detail, 28, false, 0.35, tw, 2) end
    self:hit(x, y, Kit.W - 2 * px(Kit.MARGIN) - (btnW > 0 and btnW + px(30) or 0), rowH, onOpen)
    if btnW > 0 then
        local bx, by = Kit.W - px(Kit.MARGIN) - btnW, y + math.floor((rowH - px(84)) / 2)
        if drawAction then drawAction(self, bx, by, btnW, px(84))
        elseif onAction then self:button(bx, by, btnW, px(84), action, false, onAction)
        else self:text(bx, by + px(22), action, 30, false, 0.35, btnW, 1) end
    end
    self:rule(px(Kit.MARGIN), y + rowH, Kit.W - 2 * px(Kit.MARGIN), 0.85)
    return rowH
end

---------------------------------------------------------------- settings rows

--[[ Rows in the Kindle Settings style, paged when they don't fit:
  { kind = "header", label }                   small grey capitals
  { label, value, sub, fn }                     label left, value right
  { kind = "button", label, fn, primary }       full-width rounded button
  { kind = "banner", label, sub }               outlined box (unpaid fees)
  { kind = "note", label }                      small grey text
]]
local function rowHeight(r)
    if r.kind == "header" then return px(66) end
    if r.kind == "button" then return px(140) end
    if r.kind == "banner" then return px(150) end
    if r.kind == "note" then return px(110) end
    return (r.sub and r.sub ~= "") and px(134) or px(104)
end

--- Splits rows into pages for the space below `top`; a header never ends a
--- page. Returns the list of first-row indexes.
function Kit.pageRows(rows, top)
    local function height(i) return rowHeight(rows[i]) end
    return Util.pageStarts(#rows, top, Kit.contentBottom(), height, function(i)
        local r, nxt = rows[i], rows[i + 1]
        return rowHeight(r) + ((r.kind == "header" and nxt) and rowHeight(nxt) or 0)
    end)
end

function Canvas:banner(y, label, sub)
    local x, w, h = px(Kit.MARGIN), Kit.W - 2 * px(Kit.MARGIN), px(120)
    self:strokeRound(x, y + px(10), w, h, px(14), px(4), 0)
    self:text(x + px(30), y + px(28), label, 34, true, 0, w - px(60), 1)
    if sub and sub ~= "" then self:text(x + px(30), y + px(76), sub, 28, false, 0.3, w - px(60), 1) end
end

--- Draws rows[from..to] from `top`.
function Canvas:rows(rows, from, to, top)
    local y = top
    local x, w = px(Kit.MARGIN), Kit.W - 2 * px(Kit.MARGIN)
    for i = from, to do
        local r = rows[i]
        local h = rowHeight(r)
        if r.kind == "header" then
            self:text(x, y + px(24), Kit.upper(r.label), 26, true, 0.4, w, 1)
        elseif r.kind == "button" then
            self:button(x, y + px(18), w, px(104), r.label, r.primary, r.fn)
        elseif r.kind == "banner" then
            self:banner(y, r.label, r.sub)
            if r.fn then self:hit(x, y, w, h, r.fn) end
        elseif r.kind == "note" then
            self:text(x, y + px(20), r.label, 26, false, 0.4, w, 3)
        else
            local value = r.value
            local chevron = (value == nil or value == "") and r.fn ~= nil
            local vw = 0
            if value and value ~= "" then vw = math.min(math.floor(w * 0.55), self:textWidth(value, 32, false))
            elseif chevron then vw = px(50) end
            self:text(x, y + px(30), r.label, 34, true, 0, w - vw - px(30), 1)
            if r.sub and r.sub ~= "" then self:text(x, y + px(80), r.sub, 26, false, 0.4, w - vw - px(30), 1) end
            if value and value ~= "" then self:text(x + w - vw, y + px(32), value, 32, false, 0.2, vw, 1) end
            if chevron then self:icon("next", x + w - px(44), y + px(30), px(42)) end
            self:rule(x, y + h - px(2), w, 0.85)
            if r.fn then self:hit(0, y, Kit.W, h, r.fn) end
        end
        y = y + h
    end
end

------------------------------------------------------------------- panels

--[[ A bottom sheet over the current screen (only the sheet takes taps):
  { title, body, options = { {label, sub, fn, check}, ... }, buttons = { {label, fn}, ... } }
  The page between the header and `bottom` (the top of the tab bar) is
  blanked, so the sheet never sits on top of half-visible text. The first
  of several buttons is filled. Every tap closes the sheet before acting; a
  tap in the blank space above it just closes it.
]]
function Canvas:panel(p, close, bottom)
    self.screen.hits = {}
    bottom = bottom or Kit.H
    local top = px(Kit.HEADER)
    local x, w = px(Kit.MARGIN), Kit.W - 2 * px(Kit.MARGIN)
    local opts = p.options or {}
    local btns = p.buttons or {}
    local body_h = 0
    if p.body and p.body ~= "" then
        local tb = TextBoxWidget:new{ text = p.body, face = face(30, false), width = w }
        body_h = tb:getSize().h + px(30)
        tb:free()
    end
    local title_h = 0
    if p.title and p.title ~= "" then
        local tb = TextBoxWidget:new{ text = p.title, face = face(36, true), width = w, alignment = "center" }
        title_h = tb:getSize().h + px(30)
        tb:free()
    end
    local h = px(64) + title_h + body_h + #opts * px(120) + (#opts > 0 and px(20) or 0) + #btns * px(124) + px(30)
    local y = math.max(top + px(20), bottom - h)
    -- Blank the page and let a tap there close the sheet.
    self:rect(0, top, Kit.W, bottom - top, 1)
    self:hit(0, top, Kit.W, y - top, close)
    -- The sheet: a heavy top edge with rounded corners.
    -- Only the top edge is drawn: the sheet spans the screen's width.
    local r = px(28)
    self:strokeRound(0, y, Kit.W, 2 * r, r, px(3), 0)
    self:rect(0, y + r, Kit.W, r + px(4), 1)
    self:hit(0, y, Kit.W, bottom - y, function() end)  -- taps on the sheet itself stay
    self:fillRound(math.floor((Kit.W - px(80)) / 2), y + px(20), px(80), px(8), px(4), 0.6)
    y = y + px(64)
    if title_h > 0 then
        self:text(x, y, p.title, 36, true, 0, w, 3, "center")
        y = y + title_h
    end
    if body_h > 0 then
        self:text(x, y, p.body, 30, false, 0.15, w, 30)
        y = y + body_h
    end
    for _i, o in ipairs(opts) do
        self:rule(x, y, w, 0.85)
        local inner = w - (o.check and px(70) or 0)
        self:text(x, y + px(20), o.label, 36, true, 0, inner, 1)
        if o.sub and o.sub ~= "" then self:text(x, y + px(70), o.sub, 28, false, 0.35, inner, 1) end
        if o.check then self:icon("check", x + w - px(50), y + px(34), px(48), true) end
        local fn = o.fn
        self:hit(x, y, w, px(120), function() close() if fn then fn() end end)
        y = y + px(120)
    end
    if #opts > 0 then self:rule(x, y, w, 0.85) y = y + px(20) end
    for i, b in ipairs(btns) do
        local fn = b.fn
        self:button(x, y, w, px(100), b.label, i == 1 and #btns > 1, function()
            close()
            if fn then fn() end
        end, true)
        y = y + px(124)
    end
end

------------------------------------------------------------------- screen

--- The one full-screen widget. `app` draws it and handles turns and back.
local BibloScreen = InputContainer:extend{
    app = nil,
    -- UIManager then neither paints nor refreshes the widgets underneath.
    covers_fullscreen = true,
}

function BibloScreen:init()
    Kit.setup()
    self.dimen = Geom:new{ x = 0, y = 0, w = Kit.W, h = Kit.H }
    self.hits = {}
    if Device:isTouchDevice() then
        self.ges_events = {
            Tap = { GestureRange:new{ ges = "tap", range = self.dimen } },
            Swipe = { GestureRange:new{ ges = "swipe", range = self.dimen } },
        }
    end
    if Device:hasKeys() then
        self.key_events = {
            Back = { { Device.input.group.Back } },
            NextPage = { { Device.input.group.PgFwd } },
            PrevPage = { { Device.input.group.PgBack } },
        }
    end
end

function BibloScreen:paintTo(bb, x, y)
    self.dimen.x, self.dimen.y = x, y
    bb:paintRect(x, y, self.dimen.w, self.dimen.h, Blitbuffer.COLOR_WHITE)
    self.hits = {}
    local c = Kit.canvas(bb, x, y, self)
    local ok, err = pcall(self.app.draw, self.app, c)
    if not ok then
        logger.err("Biblo: drawing failed:", err)
        c:text(px(60), px(200), tostring(err), 24, false, 0, Kit.W - px(120), 20)
    end
end

function BibloScreen:onShow()
    self.shown = true
    UIManager:setDirty(self, "ui")
    return true
end

function BibloScreen:onCloseWidget()
    self.shown = false
    Kit.forgetWantedCovers()
    -- UIManager:close repaints what was underneath but, without a refresh
    -- type, refreshes nothing on the panel.
    UIManager:setDirty(nil, "ui")
end

-- What a tap does runs as a coroutine (bibloasync.lua), so a borrow or a
-- download does not freeze the screen. A second tap on the same spot while
-- the first is still at work is ignored: one borrow, not two.
local busy = {}  -- "x,y,w,h" of a hit whose action is still running

local function runHit(h)
    local key = string.format("%d,%d,%d,%d", h.x, h.y, h.w, h.h)
    if busy[key] then return end
    busy[key] = true
    Async.run(function()
        local ok, err = pcall(h.fn)
        busy[key] = nil
        if not ok then logger.err("Biblo: tap failed:", err) end
    end)
end

function BibloScreen:onTap(_, ges)
    local p = ges.pos
    for i = #self.hits, 1, -1 do
        local h = self.hits[i]
        if p.x >= h.x and p.x < h.x + h.w and p.y >= h.y and p.y < h.y + h.h then
            runHit(h)
            return true
        end
    end
    return true
end

function BibloScreen:onSwipe(_, ges)
    if self.app.panel then return true end
    if ges.direction == "west" then self.app:turnPage(1)
    elseif ges.direction == "east" then self.app:turnPage(-1) end
    return true
end

function BibloScreen:onNextPage() self.app:turnPage(1) return true end
function BibloScreen:onPrevPage() self.app:turnPage(-1) return true end
function BibloScreen:onBack() self.app:back() return true end

Kit.Screen = BibloScreen

------------------------------------------------------------------- painted

--- A fixed-size painted area for use inside KOReader widgets (the search
--- dialog's suggestions). `draw(c, w, h)` paints it with the kit; hits are
--- relative to its corner.
local Painted = InputContainer:extend{
    width = 0, height = 0,
    draw = nil,
}

function Painted:init()
    self.dimen = Geom:new{ x = 0, y = 0, w = self.width, h = self.height }
    self.hits = {}
    if Device:isTouchDevice() then
        self.ges_events = { Tap = { GestureRange:new{ ges = "tap", range = function() return self.dimen end } } }
    end
end

function Painted:getSize() return Geom:new{ w = self.width, h = self.height } end

function Painted:paintTo(bb, x, y)
    self.dimen.x, self.dimen.y = x, y
    bb:paintRect(x, y, self.width, self.height, Blitbuffer.COLOR_WHITE)
    self.hits = {}
    local c = Kit.canvas(bb, x, y, self)
    local ok, err = pcall(self.draw, c, self.width, self.height)
    if not ok then logger.err("Biblo: drawing failed:", err) end
end

function Painted:onTap(_, ges)
    local px_, py_ = ges.pos.x - self.dimen.x, ges.pos.y - self.dimen.y
    for i = #self.hits, 1, -1 do
        local h = self.hits[i]
        if px_ >= h.x and px_ < h.x + h.w and py_ >= h.y and py_ < h.y + h.h then
            Async.run(h.fn)
            return true
        end
    end
end

--- Repaints just this area.
function Painted:repaint()
    UIManager:setDirty(self.show_parent or "all", function() return "ui", self.dimen end)
end

Kit.Painted = Painted

--- A KOReader message box; it closes itself after `timeout` seconds if given.
function Kit.notice(text, timeout)
    UIManager:show(InfoMessage:new{ text = text, timeout = timeout })
end

return Kit
