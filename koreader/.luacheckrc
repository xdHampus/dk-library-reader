-- luacheck for the plugin and its tests: luacheck biblo.koplugin test
std = "luajit"
read_globals = { "G_reader_settings" }
max_line_length = false
-- `function M:f()` methods that do not need self are fine.
self = false
-- Names starting with "_" are unused on purpose (loop indices, callback
-- arguments a handler doesn't need).
ignore = { "21[123]/_.*" }
