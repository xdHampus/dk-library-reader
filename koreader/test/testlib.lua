--- A minimal test harness: test(name, fn), eq, ok, skip; report() at the end.
local M = { passed = 0, failed = 0, skipped = 0 }

local function where()
    local info = debug.getinfo(3, "Sl")
    return info and (info.short_src .. ":" .. info.currentline) or "?"
end

function M.eq(actual, expected, what)
    if actual ~= expected then
        error(string.format("%s: %s: expected %q, got %q", where(), what or "value",
            tostring(expected), tostring(actual)), 0)
    end
end

function M.ok(cond, what)
    if not cond then error(where() .. ": " .. (what or "assertion failed"), 0) end
end

function M.skip(reason) error({ skip = reason }, 0) end

function M.test(name, fn)
    local ok, err = xpcall(fn, function(e)
        if type(e) == "table" then return e end
        return debug.traceback(tostring(e), 2)
    end)
    if ok then
        M.passed = M.passed + 1
    elseif type(err) == "table" and err.skip then
        M.skipped = M.skipped + 1
        print("SKIP " .. name .. ": " .. err.skip)
    else
        M.failed = M.failed + 1
        print("FAIL " .. name .. "\n  " .. tostring(err):gsub("\n", "\n  "))
    end
end

function M.report()
    print(string.format("%d passed, %d failed, %d skipped", M.passed, M.failed, M.skipped))
    return M.failed == 0
end

return M
