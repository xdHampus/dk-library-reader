--[[--
Cover art.

Every record from libbiblo already carries an absolute cover URL (DBC's image
service), so there is nothing to resolve: this module only fetches and caches.

Three caches:

  * the encoded bytes, on disk, keyed by URL. The image service only serves
    960 px JPEGs (about 300 KB; the size is part of a signed URL), and a
    cover never changes, so re-fetching one to draw a grid the user has
    already seen is pure latency. libbiblo's "prefetch" downloads them in the
    background (see biblokit's want/poll).
  * the thumbnails, on disk, as PNGs keyed by URL and size: decoding and
    scaling a 960 px JPEG takes an e-reader's CPU far longer than reading a
    shelf-sized PNG, and a grid would do it for every cover each time Biblo
    opens.
  * decoded thumbnails, in memory, keyed by URL and target size, since a grid
    redraws on every page turn.

pruneCache keeps the directory to CACHE_MAX_FILES, oldest out first; it runs
when Biblo closes.
]]

local DataStorage = require("datastorage")
local RenderImage = require("ui/renderimage")
local Screen = require("device").screen
local http = require("socket.http")
local lfs = require("libs/libkoreader-lfs")
local ltn12 = require("ltn12")
local socket = require("socket")
local socketutil = require("socketutil")
local logger = require("logger")
local util = require("util")

local Util = require("bibloutil")

-- getFullDataDir, not getDataDir: on a Kobo or Kindle the latter is ".", and
-- libbiblo's background downloads ("prefetch") take absolute paths only.
local CACHE_DIR = DataStorage:getFullDataDir() .. "/cache/biblo-covers"
local CACHE_MAX_FILES = 800  -- covers and their thumbnails
local THUMB_LRU_MAX = 24
-- Seconds. A cover is small; a connection this slow will not draw a grid anyway.
local QUICK_BLOCK_TIMEOUT, QUICK_TOTAL_TIMEOUT = 8, 15

local BibloCovers = {
    -- "<url>@<w>x<h>" -> BlitBuffer, most recently used last in `thumb_order`.
    thumbs = {},
    thumb_order = {},
}

--- True when the URL is already on disk, so drawing it costs no network.
function BibloCovers:isCached(url)
    return url ~= nil and lfs.attributes(self:cachePath(url), "mode") == "file"
end

function BibloCovers:cachePath(url)
    return Util.cachePath(CACHE_DIR, url)
end

local function ensureCacheDir()
    if lfs.attributes(CACHE_DIR, "mode") == "directory" then return true end
    return util.makePath(CACHE_DIR)
end

--- Keep the cover cache from growing without bound. Cheap: one readdir.
function BibloCovers:pruneCache()
    if lfs.attributes(CACHE_DIR, "mode") ~= "directory" then return end
    local entries = {}
    for name in lfs.dir(CACHE_DIR) do
        if name ~= "." and name ~= ".." then
            local path = CACHE_DIR .. "/" .. name
            local attr = lfs.attributes(path)
            if attr and attr.mode == "file" then
                table.insert(entries, { path = path, at = attr.modification or 0 })
            end
        end
    end
    if #entries <= CACHE_MAX_FILES then return end
    table.sort(entries, function(a, b) return a.at < b.at end)
    for i = 1, #entries - CACHE_MAX_FILES do
        os.remove(entries[i].path)
    end
    logger.dbg("Biblo: pruned", #entries - CACHE_MAX_FILES, "cached covers")
end

--- Encoded image bytes for `url`, from disk when possible. Returns the data,
-- or nil, a message and true when the connection failed (rather than the
-- server answering with an error). `quick`: short timeouts, for thumbnails
-- fetched while the user waits on the UI.
function BibloCovers:bytes(url, quick)
    local path = self:cachePath(url)
    local file = io.open(path, "rb")
    if file then
        local data = file:read("*a")
        file:close()
        if data and #data > 0 then return data end
    end

    local sink = {}
    if quick then
        socketutil:set_timeout(QUICK_BLOCK_TIMEOUT, QUICK_TOTAL_TIMEOUT)
    else
        socketutil:set_timeout(socketutil.FILE_BLOCK_TIMEOUT, socketutil.FILE_TOTAL_TIMEOUT)
    end
    local code, headers = socket.skip(1, http.request{
        url = url,
        method = "GET",
        sink = ltn12.sink.table(sink),
    })
    socketutil:reset_timeout()

    -- LuaSocket reports a failed connection as a message in place of the code.
    if type(code) ~= "number" then return nil, tostring(code), true end
    if code ~= 200 then
        return nil, "HTTP " .. tostring(code)
    end
    local data = table.concat(sink)
    if data == "" then
        return nil, "empty response"
    end

    if ensureCacheDir() then
        local out = io.open(path, "wb")
        if out then
            out:write(data)
            out:close()
        end
    end
    return data, nil, headers
end

--- Scale `bb` so it fits, without distorting it.
-- scaleBlitBuffer scales to exactly the width and height it is given, so the
-- ratio has to be worked out here.
--
-- `fit` picks which dimension rules. "box" keeps the whole image inside w x h,
-- which is right for a full-screen viewer. "height" makes every cover exactly
-- `h` tall and lets the width fall where it may -- covers are not all the same
-- shape, and matching on the smaller scale left rows of them visibly ragged
-- along the bottom. Width is still clamped to the slot, so a wide cover cannot
-- push into its neighbours.
local function fitTo(bb, w, h, fit)
    if not (w and h) then return bb end
    local scale
    if fit == "height" then
        scale = h / bb:getHeight()
        -- Never wider than the slot: a square or landscape cover (audiobooks,
        -- podcasts) would otherwise spill over its neighbour in a strip.
        if bb:getWidth() * scale > w then scale = w / bb:getWidth() end
    else
        scale = math.min(w / bb:getWidth(), h / bb:getHeight())
    end
    -- A shelf wants every cover the same height, so small ones grow there.
    if scale == 1 or (scale > 1 and fit ~= "height") then return bb end
    -- true: the full-size decode is not needed once scaled.
    return RenderImage:scaleBlitBuffer(bb,
        math.max(1, math.floor(bb:getWidth() * scale)),
        math.max(1, math.floor(bb:getHeight() * scale)), true)
end

--- GET `url` and decode it at full size, capped to the screen.
-- Returns a BlitBuffer, or nil plus a message.
function BibloCovers:fetch(url)
    local data, err, headers = self:bytes(url)
    if not data then return nil, err end

    local bb = RenderImage:renderImageData(data, #data, false)
    if not bb then
        return nil, "could not decode " .. tostring(headers and headers["content-type"])
    end
    return fitTo(bb, Screen:getWidth(), Screen:getHeight(), "box")
end

local function lruTouch(self, key)
    for i = #self.thumb_order, 1, -1 do
        if self.thumb_order[i] == key then table.remove(self.thumb_order, i) end
    end
    table.insert(self.thumb_order, key)
    while #self.thumb_order > THUMB_LRU_MAX do
        local evicted = table.remove(self.thumb_order, 1)
        local bb = self.thumbs[evicted]
        self.thumbs[evicted] = nil
        if bb then bb:free() end
    end
end

function BibloCovers:thumbPath(url, w, h)
    return string.format("%s@%dx%d.png", self:cachePath(url), w, h)
end

local function readable(path)
    return lfs.attributes(path, "mode") == "file"
end

--- A cover scaled to fit `w` x `h`, from the caches only (no network); nil
-- when it has not been downloaded yet. The buffer belongs to this cache:
-- draw it, do not free it, and do not hand it to a widget that disposes of
-- its image.
function BibloCovers:ready(url, w, h)
    if not url then return nil end
    local key = string.format("%s@%dx%d", url, w, h)
    local hit = self.thumbs[key]
    if hit then
        lruTouch(self, key)
        return hit
    end
    local png = self:thumbPath(url, w, h)
    local bb = readable(png) and RenderImage:renderImageFile(png, false)
    if not bb then
        if not self:isCached(url) then return nil end
        bb = self:decodeThumbnail(url, w, h)
        if not bb then return nil end
        -- Not fatal when it fails (full disk): the JPEG is still there.
        local ok, err = pcall(bb.writePNG, bb, png)
        if not ok then logger.dbg("Biblo: could not save thumbnail", png, err) end
    end
    self.thumbs[key] = bb
    lruTouch(self, key)
    return bb
end

function BibloCovers:decodeThumbnail(url, w, h)
    local data, err = self:bytes(url)
    if not data then
        logger.dbg("Biblo: cover fetch failed", url, err)
        return nil
    end
    -- Decoded at full size, then scaled: the decoders would stretch the image
    -- to whatever box they are given, and covers differ in shape.
    local bb = RenderImage:renderImageData(data, #data, false)
    if not bb then return nil end
    return fitTo(bb, w, h, "height")
end

--- Drop decoded thumbnails. Called when a view that used them goes away.
function BibloCovers:releaseThumbnails()
    for _, bb in pairs(self.thumbs) do
        if bb then bb:free() end
    end
    self.thumbs = {}
    self.thumb_order = {}
end

return BibloCovers
