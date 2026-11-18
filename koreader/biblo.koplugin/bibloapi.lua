--[[--
The one place the plugin talks to libbiblo.

`require("libbiblo_lua")` loads the compiled library from the plugin's lib/
directory (KOReader's plugin loader puts "<plugin>/lib/?.so" on package.cpath).
Every operation goes through `BibloApi:call(name, args)`, which returns the
normalized data (see lib/include/biblo/biblo.h) or nil plus a message.

Mock mode
---------
Live is the default: sign-in goes through login.bib.dk, and the account,
borrowing, reservations and the rest are the patron's real ones. Biblo has no
early return for e-books, so returning works only for the demo patrons.
"account" swaps in local demo patrons whose loans behave like real ones;
"all" also answers the catalogue from the bundled snapshot, fully offline.
The setting is `biblo_mock`; the BIBLO_MOCK environment variable overrides it.
]]

local DataStorage = require("datastorage")
local lfs = require("libs/libkoreader-lfs")
local logger = require("logger")
local _ = require("bibloi18n")
local T = require("ffi/util").template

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

--- "" (live, the default), "account" (demo patrons, live catalogue) or "all"
-- (offline). "live" in the environment or setting also means live.
function BibloApi:mockMode()
    local mode = os.getenv("BIBLO_MOCK") or G_reader_settings:readSetting(SETTING_MOCK) or ""
    if mode == "live" then mode = "" end
    return mode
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
    return nil, BibloApi.errorText(r.code, r.error), r.code
end

-- libbiblo's error codes, in words. In English the library's own message is
-- usually the most specific; in Danish it has to be translated, so the code
-- decides. Unknown codes fall back to the library's text.
local ERRORS = {
    wrong_credentials = "Wrong card number or PIN.",
    network = "No connection to the library. Check the Wi-Fi and try again.",
    unauthorized = "Your session has ended. Sign in again on the Account tab.",
    unsupported = "This isn't available from KOReader yet. Use the Biblo app for it.",
    quota = "Your loan quota is used up. One frees up when a loan ends.",
    already_loaned = "You already have this on loan.",
    already_reserved = "You have already reserved this.",
    not_found = "The library couldn't find it.",
    offline = "That isn't in the offline sample data.",
    rejected = "The library didn't accept that. Check what you entered.",
    not_renewable = "This loan can't be renewed.",
    available = "It's available now. Borrow it instead.",
    no_library = "Choose your library first.",
    login_failed = "Signing in failed. Try again in a moment.",
    forbidden = "Your library doesn't allow this.",
    server = "The library's service has a problem. Try again later.",
}

function BibloApi.errorText(code, message)
    local I18n = require("bibloi18n")
    local known = code and ERRORS[code]
    if I18n.language() == "da" and known then return _(known) end
    if message and message ~= "" then return message end
    return known and _(known) or _("Something went wrong.")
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

local agency_names = {}  -- agency id -> name, for this session

--- The chosen library's name, or nil. `cached_only` never asks the network.
function BibloApi:agencyName(cached_only)
    local id = self:agency()
    if agency_names[id] or cached_only then return agency_names[id] end
    local agency = self:call("agency")
    if agency and agency.name then agency_names[id] = agency.name end
    return agency_names[id]
end

function BibloApi:rememberAgencyName(id, name)
    if id and name and name ~= "" then agency_names[id] = name end
end

function BibloApi:setAgency(id)
    local ok, err = self:call("set_agency", { agency = id })
    if not ok then return nil, err end
    G_reader_settings:saveSetting(SETTING_AGENCY, id)
    return true
end

function BibloApi.version()
    return biblo.version()
end

--- "30 kr", "12,50 kr".
function BibloApi.formatKroner(amount)
    amount = amount or 0
    if amount == math.floor(amount) then return string.format("%d kr", amount) end
    return (string.format("%.2f kr", amount):gsub("%.", ","))
end

--- Biblo's loan urgency: "Expires today", "Expires in 3 days", "Expires 7 Dec".
function BibloApi.urgency(due, now)
    local days = BibloApi.daysLeft(due, now)
    if not days then return "" end
    if days < 0 then return _("Expired") end
    if days == 0 then return _("Expires today") end
    if days == 1 then return _("Expires tomorrow") end
    if days <= 7 then return T(_("Expires in %1 days"), days) end
    return T(_("Expires %1"), BibloApi.formatDate(due))
end

--- Human-readable date for unix seconds: "24 Aug".
function BibloApi.formatDate(timestamp, with_year)
    if not timestamp or timestamp <= 0 then return _("unknown") end
    return require("bibloi18n").date(timestamp, with_year)
end

--- Calendar days from `now` (default: the current time) to `timestamp`, in
-- local time: 0 is today, 1 tomorrow, -1 yesterday.
function BibloApi.daysLeft(timestamp, now)
    if not timestamp or timestamp <= 0 then return nil end
    -- Noon of each day, so a 23- or 25-hour DST day still rounds to one.
    local function noon(t)
        local d = os.date("*t", t)
        return os.time{ year = d.year, month = d.month, day = d.day, hour = 12 }
    end
    return math.floor((noon(timestamp) - noon(now or os.time())) / 86400 + 0.5)
end

return BibloApi
