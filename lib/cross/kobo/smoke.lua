--[[
Smoke test for a cross-built libbiblo_lua.so: load the module, then exercise
the live catalogue over TLS (anonymous: no account needed) and the mock
patron offline.

    ./cross/kobo/qemu-run.sh cross/kobo/smoke.lua
]]

local biblo = require("libbiblo_lua")
print("libbiblo", biblo.version())

local state = os.tmpname()
os.remove(state)

biblo.configure{
    ca_bundle = os.getenv("BIBLO_CA_BUNDLE"),
    agency = "746100",  -- Odense
}
local agencies = biblo.call("agencies")
print("agencies:", agencies.ok, agencies.status, agencies.ok and #agencies.data or agencies.error)
local search = biblo.call("search", { query = "orwell", limit = 5 })
print("search orwell:", search.ok, search.ok and search.data.total or search.error)
if search.ok then
    for i, w in ipairs(search.data.items) do
        print(("  %d. %s | %s | %s"):format(i, w.title, w.creator, w.format))
    end
end

local mock_dir = os.getenv("BIBLO_MOCK_DIR")
if not mock_dir then return end
biblo.configure{ mock = "all", mock_dir = mock_dir, state_dir = state, agency = "746100" }
local login = biblo.call("login", { card = "0101231234", pin = "1234" })
local loans = biblo.call("loans")
print("mock login/loans:", login.ok, loans.ok, loans.ok and #loans.data or loans.error)
os.execute("rm -rf '" .. state .. "'")
if not (agencies.ok and search.ok and login.ok and loans.ok) then os.exit(1) end
