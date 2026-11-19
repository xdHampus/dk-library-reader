--[[--
Just enough of KOReader for the plugin's modules to load under plain LuaJIT.

Widgets measure text as 10 px per byte and 40 px per line and paint nothing;
UIManager queues scheduled functions until `UIManager:flush()`. Everything
shown, closed or logged as an error is recorded for the tests to inspect.
]]

local ffi = require("ffi")
ffi.cdef[[
int setenv(const char *name, const char *value, int overwrite);
int unsetenv(const char *name);
void tzset(void);
]]

local Stubs = { shown = {}, errors = {}, painted = {}, settings = {} }

function Stubs.setenv(name, value)
    if value then ffi.C.setenv(name, value, 1) else ffi.C.unsetenv(name) end
    if name == "TZ" then ffi.C.tzset() end
end

local function class(base)
    base = base or {}
    base.__index = base
    function base:extend(o)
        o = o or {}
        o.__index = o
        return setmetatable(o, self)
    end
    function base:new(o)
        o = setmetatable(o or {}, self)
        if o.init then o:init() end
        return o
    end
    return base
end

local settings = {
    readSetting = function(_self, key) return Stubs.settings[key] end,
    saveSetting = function(_self, key, value) Stubs.settings[key] = value end,
    isTrue = function(_self, key) return Stubs.settings[key] == true end,
}
_G.G_reader_settings = settings

local tmp = (os.getenv("TMPDIR") or "/tmp") .. "/biblo-test-" .. tostring(os.time()) .. "-" .. tostring(math.random(1e6))
os.execute("mkdir -p '" .. tmp .. "'")
Stubs.tmp = tmp

local UIManager = {
    queue = {},
    show = function(_self, w) table.insert(Stubs.shown, w) end,
    close = function(_self, w) w.closed = true end,
    setDirty = function() end,
    forceRePaint = function() end,
    scheduleIn = function(self, _t, fn) table.insert(self.queue, fn) end,
    nextTick = function(self, fn) table.insert(self.queue, fn) end,
    unschedule = function() end,
    isWidgetShown = function(_self, w) return not w.closed end,
    sendEvent = function() end,
}
--- Runs what was scheduled, including what that schedules, up to `limit`.
function UIManager:flush(limit)
    limit = limit or 100
    while #self.queue > 0 and limit > 0 do
        table.remove(self.queue, 1)()
        limit = limit - 1
    end
end
Stubs.UIManager = UIManager

local Widget = class()
function Widget:getSize()
    local text = tostring(self.text or "")
    local lines = select(2, text:gsub("\n", "")) + 1
    return { w = math.min(#text * 10, self.max_width or self.width or math.huge), h = 40 * lines }
end
function Widget:paintTo()
    if self.text then table.insert(Stubs.painted, tostring(self.text)) end
end
function Widget:free() end

local bb = {}
for _i, m in ipairs{ "paintRect", "paintRoundedRect", "paintBorder", "blitFrom" } do bb[m] = function() end end
Stubs.bb = bb

local function upper(s)
    s = s:upper()
    for lower, up in pairs{ ["æ"] = "Æ", ["ø"] = "Ø", ["å"] = "Å", ["é"] = "É", ["ü"] = "Ü", ["ö"] = "Ö" } do
        s = s:gsub(lower, up)
    end
    return s
end

local modules = {
    ["gettext"] = setmetatable({}, { __call = function(_self, s) return s end }),
    ["logger"] = {
        dbg = function() end, info = function() end, warn = function() end,
        err = function(...) table.insert(Stubs.errors, table.concat({ ... }, " ", 1, select("#", ...))) end,
    },
    ["ffi/util"] = {
        template = function(str, ...)
            local args = { ... }
            return (str:gsub("%%(%d+)", function(i) return tostring(args[tonumber(i)]) end))
        end,
    },
    ["ffi/utf8proc"] = { uppercase_dumb = upper },
    ["ffi/blitbuffer"] = { Color8 = function(v) return v end, COLOR_WHITE = 255 },
    ["datastorage"] = {
        getSettingsDir = function() return tmp end,
        getDataDir = function() return tmp end,
        getFullDataDir = function() return tmp end,
    },
    ["libs/libkoreader-lfs"] = {
        attributes = function(path, what)
            local f = io.open(path, "rb")
            if not f then return nil end
            f:close()
            local attr = { mode = "file", modification = 0 }
            if what then return attr[what] end
            return attr
        end,
        currentdir = function() return os.getenv("PWD") or "." end,
        dir = function() return function() return nil end end,
    },
    ["device"] = {
        screen = {
            getWidth = function() return 1264 end,
            getHeight = function() return 1680 end,
            scaleBySize = function(_self, v) return v end,
        },
        isTouchDevice = function() return false end,
        hasKeys = function() return false end,
    },
    ["ui/font"] = { getFace = function(_self, _name, size) return { size = size } end },
    ["ui/geometry"] = class(),
    ["ui/gesturerange"] = class(),
    ["ui/event"] = class(),
    ["ui/uimanager"] = UIManager,
    ["ui/time"] = { now = function() return 0 end, since = function() return 0 end, to_s = function() return 0 end },
    ["ui/network/manager"] = {
        -- Covers stay placeholders: nothing in the tests may reach the network.
        isConnected = function() return false end,
        isOnline = function() return false end,
        runWhenOnline = function(_self, fn) fn() end,
    },
    ["ui/renderimage"] = {},
    ["dispatcher"] = { registerAction = function() end },
    ["apps/filemanager/filemanager"] = { showFiles = function() end },
    ["apps/reader/readerui"] = { showReader = function(_self, path) Stubs.opened = path end },
    ["ui/widget/container/inputcontainer"] = class(),
    ["ui/widget/container/widgetcontainer"] = class(),
    ["ui/widget/textwidget"] = Widget:extend{},
    ["ui/widget/textboxwidget"] = Widget:extend{},
    ["ui/widget/imagewidget"] = Widget:extend{},
    ["ui/widget/imageviewer"] = Widget:extend{},
    ["ui/widget/infomessage"] = Widget:extend{},
    ["ui/widget/confirmbox"] = Widget:extend{},
    ["ui/widget/inputdialog"] = Widget:extend{
        getInputText = function(self) return self.input or "" end,
        addWidget = function() end,
        onShowKeyboard = function() end,
    },
    ["ui/widget/multiinputdialog"] = Widget:extend{ onShowKeyboard = function() end },
    ["socket"] = {}, ["socket.http"] = {}, ["ltn12"] = { sink = {} },
    ["socketutil"] = { set_timeout = function() end, reset_timeout = function() end },
    ["util"] = { makePath = function() return true end },
}
for name, m in pairs(modules) do
    package.preload[name] = function() return m end
end

--- Clears what earlier steps recorded.
function Stubs.reset()
    Stubs.shown, Stubs.errors, Stubs.painted = {}, {}, {}
    UIManager.queue = {}
end

function Stubs.cleanup()
    os.execute("rm -rf '" .. tmp .. "'")
end

return Stubs
