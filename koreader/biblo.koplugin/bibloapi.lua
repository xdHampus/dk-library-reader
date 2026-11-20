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
local Async = require("bibloasync")
local Util = require("bibloutil")

local biblo = require("libbiblo_lua")

local SETTING_MOCK = "biblo_mock"
local SETTING_AGENCY = "biblo_agency"
-- Odense Bibliotekerne. Only a starting point: the account tab lets the user
-- pick their own library, and the catalogue is the same national one anyway.
local DEFAULT_AGENCY = "746100"

local BibloApi = {
    configured = false,
    mock_dir = nil,  -- the bundled mock/ unless set (the tests use lib/mock)
}

--- "" (live, the default), "account" (demo patrons, live catalogue) or "all"
-- (offline). "live" in the environment or setting also means live.
function BibloApi:mockMode()
    local mode = os.getenv("BIBLO_MOCK") or G_reader_settings:readSetting(SETTING_MOCK) or ""
    if mode == "live" then mode = "" end
    return mode
end

-- Resolve relative settings and overrides on the UI thread, where KOReader
-- supplied them. A worker must keep using the same files if cwd changes.
local function absolute(path)
    if path == "" or path:sub(1, 1) == "/" then return path end
    return lfs.currentdir() .. "/" .. path
end

function BibloApi:configure()
    if self.configured then return end
    local data_dir = absolute(DataStorage:getFullDataDir())
    local settings_dir = DataStorage:getSettingsDir()
    if settings_dir:sub(1, 2) == "./" then settings_dir = data_dir .. settings_dir:sub(2) end
    local state_dir = absolute(settings_dir .. "/biblo")
    local ca = data_dir .. "/data/ca-bundle.crt"
    if lfs.attributes(ca, "mode") ~= "file" then ca = nil end
    local mock_dir = absolute(self.mock_dir or (Util.pluginDir() .. "/mock"))
    biblo.configure{
        state_dir = state_dir,
        loan_cache_dir = absolute(os.getenv("BIBLO_LOAN_CACHE_DIR") or (data_dir .. "/cache/biblo")),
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
-- `progress(done, total)`, for downloads: total is -1 while unknown;
-- returning false cancels. It must not call back into libbiblo. Inside
-- Async.run the call yields until the answer is in, so the UI stays live.
-- Long downloads go to libbiblo's transfer lane, which has a client of its
-- own: pages keep loading while one runs instead of queueing behind it.
local TRANSFER = { sample = true, download_loan = true }

function BibloApi:call(name, args, progress)
    self:configure()
    local r
    if Async.inside() and biblo.start then
        -- Waits without holding the UI thread: see bibloasync.lua.
        r = Async.await(biblo, biblo.start(name, args or {}, TRANSFER[name] and "transfer" or nil), progress)
    else
        r = biblo.call(name, args or {}, progress)
    end
    if r.ok then
        -- An operation without a payload still has to read as success.
        if r.data == nil then return {} end
        return r.data
    end
    logger.dbg("Biblo:", name, "failed:", r.code, r.error)
    return nil, Util.errorText(r.code, r.error), r.code
end

-- The full EPUB is only passed in memory to the active renderer.
function BibloApi:loanEpub(reader, flowFixedLayout)
    self:configure()
    return biblo.loan_epub(reader, flowFixedLayout)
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

return BibloApi
