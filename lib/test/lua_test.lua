-- ctest lua-binding: libbiblo_lua.so loaded by LuaJIT against the offline
-- data, checking how JSON and Lua values cross the boundary.
--   luajit lua_test.lua <dir with libbiblo_lua.so> <mock dir>
local moduleDir, mockDir = arg[1], arg[2]
package.cpath = moduleDir .. "/?.so;" .. package.cpath
local biblo = require("libbiblo_lua")

local failures = 0
local function check(cond, what)
    if not cond then
        failures = failures + 1
        io.stderr:write("FAIL: " .. what .. "\n")
    end
end

-- Wrong types in configure are a Lua error, not a crash.
local ok, err = pcall(biblo.configure, { mock = 5 })
check(not ok and tostring(err):find("mock must be a string"), "configure rejects a non-string: " .. tostring(err))
ok = pcall(biblo.configure, "nope")
check(not ok, "configure needs a table")

biblo.configure({ mock = "all", mock_dir = mockDir, agency = "746100" })
check(type(biblo.version()) == "string" and biblo.version():match("^%d+%.%d+%.%d+"), "version")

local ops = biblo.operations()
check(type(ops) == "table" and #ops > 30 and ops[1] == "session", "operations() is an array")

-- Objects become tables with keys, arrays become sequences.
local s = biblo.call("search", { query = "orwell", offset = 0, limit = 20 })
check(s.ok, "search ok")
check(s.status == 200, "status is a number")
check(type(s.data.items) == "table" and #s.data.items > 1, "items is a sequence")
check(s.data.items[1].title ~= nil, "an item is a table with keys")
check(s.data.total == math.floor(s.data.total), "an integer stays integral")
check(#s.data.items[1].formats >= 1 and s.data.items[1].formats[1] == "ebook", "nested string array")

-- An empty JSON array is an empty table; a missing field is nil.
local rs = biblo.call("recent_searches", {})
check(rs.ok and type(rs.data) == "table" and next(rs.data) == nil, "empty array")
check(s.data.items[1].doesNotExist == nil, "absent field")

-- Floats survive; booleans are booleans.
biblo.call("login", { card = "1234567890", pin = "0000" })
local acct = biblo.call("account", {})
check(acct.ok and acct.data.feesOutstanding == 30, "a float")
check(type(acct.data.email.notify) == "boolean", "a boolean")

-- Lua tables to JSON: a sequence is an array (ids), integral numbers
-- integers (limit 2.0 reads as 2).
local msgs = biblo.call("messages", {})
check(msgs.ok and #msgs.data == 3, "messages")
check(biblo.call("delete_messages", { ids = { msgs.data[1].id } }).ok, "delete_messages")
check(#biblo.call("messages", {}).data == 2, "a sequence crossed as an array")
local two = biblo.call("search", { query = "orwell", limit = 2.0 })
check(not two.ok and two.code == "offline", "limit 2.0 is the integer 2 (not recorded, so offline)")

-- Errors carry code and error; args that are not a table count as none.
local bad = biblo.call("search", "not a table")
check(not bad.ok and bad.code == "rejected" and type(bad.error) == "string", "error fields")
local unknown = biblo.call("nope")
check(unknown.code == "unknown_operation", "unknown operation")

-- A cyclic table does not hang or crash the conversion.
local t = {}
t.self = t
check(biblo.call("search", { query = "orwell", filters = t }).ok ~= nil, "cyclic table")

if failures > 0 then
    io.stderr:write(failures .. " failure(s)\n")
    os.exit(1)
end
print("lua binding: all checks passed")
