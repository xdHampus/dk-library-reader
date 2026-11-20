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

-- The worker threads: a page's shelves side by side, then covers in the
-- background, polled until they land.
local front = biblo.call("front_page", { max = 6 })
print("front page shelves:", front.ok, front.ok and #front.data.shelves or front.error)
local covers = os.tmpname()
os.remove(covers)
local files = {}
for _, shelf in ipairs(front.ok and front.data.shelves or {}) do
    for _, w in ipairs(shelf.items) do
        if w.cover and #files < 6 then table.insert(files, { url = w.cover, path = covers .. "/" .. #files }) end
    end
end
local landed = 0
for _ = 1, 100 do
    local r = biblo.call("prefetch", { files = files })
    landed = r.ok and #r.data.done or 0
    if not r.ok or r.data.pending == 0 then break end
    os.execute("sleep 0.3")
end
print("covers prefetched:", landed .. "/" .. #files)
os.execute("rm -rf '" .. covers .. "'")
-- biblo.start/poll: a job on the binding's own thread, as KOReader uses it.
local function background(op, args, lane)
    local job = biblo.start(op, args, lane)
    for _ = 1, 300 do
        local result = biblo.poll(job)
        if result then return result end
        os.execute("sleep 0.1")
    end
    error(op .. ": background job timed out")
end
local polled = background("agencies")
print("background job:", polled and polled.ok, polled and #polled.data)
local fetched = front.ok and #front.data.shelves > 0 and landed == #files and landed > 0 and polled and polled.ok

local mock_dir = os.getenv("BIBLO_MOCK_DIR")
if not mock_dir then if not fetched then os.exit(1) end return end
biblo.configure{ mock = "all", mock_dir = mock_dir, state_dir = state, agency = "746100" }
local login = biblo.call("login", { card = "0101231234", pin = "1234" })
local loans = biblo.call("loans")
print("mock login/loans:", login.ok, loans.ok, loans.ok and #loans.data or loans.error)
-- The mock patron cannot request real protected content. Confirm the
-- worker reaches those handlers and returns their normal mock responses.
local download = background("download_loan", { loanId = "smoke" }, "transfer")
local status = background("loan_reader_status", { reader = "smoke" })
local closed = background("close_loan_reader", { reader = "smoke" })
print("protected loan jobs:", download.code, status.code, closed.ok)
assert(not download.ok and download.code == "reader_setup", "unexpected mock download result")
assert(not status.ok and status.code == "reader_expired" and closed.ok, "unexpected loan session result")
os.execute("rm -rf '" .. state .. "'")
if not (agencies.ok and search.ok and fetched and login.ok and loans.ok) then os.exit(1) end
