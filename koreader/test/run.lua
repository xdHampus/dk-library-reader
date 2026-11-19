--[[--
The plugin's tests, under plain LuaJIT with KOReader stubbed out.

  luajit koreader/test/run.lua [PLUGIN_DIR]

PLUGIN_DIR defaults to ../biblo.koplugin. The draw smoke test needs the Lua
module libbiblo_lua.so: from PLUGIN_DIR/lib (as in `nix build .#koplugin`'s
output) or the directory in BIBLO_LIB_DIR (`nix build .#libbiblo`'s lib/).
Without one it is skipped, unless BIBLO_REQUIRE_LIB=1. Its mock data comes
from PLUGIN_DIR/mock, or lib/mock in the repository.
]]

local here = (arg[0]:match("^(.*)/[^/]*$") or ".")
local plugin = arg[1] or (here .. "/../biblo.koplugin")
package.path = here .. "/?.lua;" .. plugin .. "/?.lua;" .. package.path
package.cpath = plugin .. "/lib/?.so;" .. package.cpath
if os.getenv("BIBLO_LIB_DIR") then package.cpath = os.getenv("BIBLO_LIB_DIR") .. "/?.so;" .. package.cpath end

local Stubs = require("stubs")
-- The environment must not choose for the tests.
Stubs.setenv("BIBLO_LANG", nil)
Stubs.setenv("BIBLO_DEMO", nil)
Stubs.setenv("BIBLO_MOCK", "all")
-- Copenhagen's rules without needing tzdata: dates and DST in local time.
Stubs.setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3")

local T = require("testlib")
T.plugin = plugin
T.repo_mock = here .. "/../../lib/mock"

for _i, name in ipairs{ "test_util", "test_draw" } do
    require(name)
end

Stubs.cleanup()
os.exit(T.report() and 0 or 1)
