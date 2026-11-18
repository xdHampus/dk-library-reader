--[[--
The one place the plugin talks to libbiblo.

`require("libbiblo_lua")` loads the compiled library from the plugin's lib/
directory (KOReader's plugin loader puts "<plugin>/lib/?.so" on package.cpath).
Every operation goes through `BibloApi:call(name, args)`, which returns the
normalized data (see lib/include/biblo/biblo.h) or nil plus a message.

Mock mode
---------
Real sign-in (login.bib.dk) and borrowing are not implemented in libbiblo yet,
so the default is "account": the catalogue is live, the patron is a local fake
whose loans and reservations behave like real ones. "all" also answers the
catalogue from the bundled snapshot, fully offline. "" is live throughout.
The setting is `biblo_mock`; the BIBLO_MOCK environment variable overrides it.
]]

local DataStorage = require("datastorage")
local lfs = require("libs/libkoreader-lfs")
local logger = require("logger")
local _ = require("gettext")

local biblo = require("libbiblo_lua")

local SETTING_MOCK = "biblo_mock"
local SETTING_AGENCY = "biblo_agency"
-- Odense Bibliotekerne. Only a starting point: the account tab lets the user
-- pick their own library, and the catalogue is the same national one anyway.
local DEFAULT_AGENCY = "746100"

local BibloApi = {
    configured = false,
}

--- Directory this file lives in, absolute.
local function pluginDir()
    local source = debug.getinfo(1, "S").source
    local dir = source:match("^@(.*)/[^/]*$") or "."
    if dir:sub(1, 1) ~= "/" then dir = lfs.currentdir() .. "/" .. dir end
    return dir
end

function BibloApi:mockMode()
    local env = os.getenv("BIBLO_MOCK")
    if env then return env end
    return G_reader_settings:readSetting(SETTING_MOCK) or "account"
end

function BibloApi:setMockMode(mode)
    G_reader_settings:saveSetting(SETTING_MOCK, mode)
    self.configured = false
end

function BibloApi:configure()
    if self.configured then return end
    local state_dir = DataStorage:getSettingsDir() .. "/biblo"
    -- getFullDataDir, not getDataDir: on a Kobo the latter is "." and libcurl
    -- would resolve it against whatever the cwd is when a request runs.
    local ca = DataStorage:getFullDataDir() .. "/data/ca-bundle.crt"
    if lfs.attributes(ca, "mode") ~= "file" then ca = nil end
    local mock_dir = pluginDir() .. "/mock"
    biblo.configure{
        state_dir = state_dir,
        ca_bundle = ca,
        mock = self:mockMode(),
        mock_dir = mock_dir,
        agency = G_reader_settings:readSetting(SETTING_AGENCY) or DEFAULT_AGENCY,
        user_agent = "biblo.koplugin/" .. biblo.version(),
    }
    logger.dbg("Biblo: libbiblo", biblo.version(), "mock:", self:mockMode(), "mock_dir:", mock_dir)
    self.configured = true
end

--- Run `name`. Returns data, or nil plus a human-readable message and a code.
function BibloApi:call(name, args)
    self:configure()
    local r = biblo.call(name, args or {})
    if r.ok then
        -- An operation without a payload still has to read as success.
        if r.data == nil then return {} end
        return r.data
    end
    logger.dbg("Biblo:", name, "failed:", r.code, r.error)
    return nil, r.error or _("Something went wrong."), r.code
end

function BibloApi:session()
    return self:call("session") or { signedIn = false }
end

function BibloApi:signedIn()
    return self:session().signedIn == true
end

--- Everyone signed in on this device: { {id, name, card, agencyId, active}, ... }.
function BibloApi:accounts()
    return self:call("accounts") or {}
end

--- True when more than one person is signed in, so lists say whose is whose.
function BibloApi:shared()
    return #self:accounts() > 1
end

--- First name of the account a loan or reservation belongs to, for labels.
function BibloApi.ownerName(item)
    local acc = item and item.account
    if not acc or not acc.name or acc.name == "" then return nil end
    return acc.name:match("^(%S+)") or acc.name
end

function BibloApi:agency()
    return G_reader_settings:readSetting(SETTING_AGENCY) or DEFAULT_AGENCY
end

function BibloApi:setAgency(id)
    local ok, err = self:call("set_agency", { agency = id })
    if not ok then return nil, err end
    G_reader_settings:saveSetting(SETTING_AGENCY, id)
    return true
end

--- Human-readable date for unix seconds: "24 Aug".
function BibloApi.formatDate(timestamp, with_year)
    if not timestamp or timestamp <= 0 then return _("unknown") end
    return (os.date(with_year and "%d %b %Y" or "%d %b", timestamp):gsub("^0", ""))
end

--- Whole days from now until `timestamp`.
function BibloApi.daysLeft(timestamp)
    if not timestamp or timestamp <= 0 then return nil end
    return math.floor((timestamp - os.time()) / 86400 + 0.5)
end

return BibloApi
