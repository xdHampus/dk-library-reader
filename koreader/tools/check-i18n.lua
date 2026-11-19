--[==[
Checks the plugin's Danish against the strings the code translates.

  luajit koreader/tools/check-i18n.lua [PLUGIN_DIR]

A string is translated when it is a literal in `_("…")` or `_([[…]])`, or a
value in a table marked for translation, which `_` gets indirectly:

  local KINDS = { -- i18n            every string value
  local SECTIONS = { -- i18n: label  only the values of `label = "…"`

Fails (exit 1) when a translated string has no Danish in bibloi18n.lua or
the Danish table has a key twice; lists Danish keys nothing uses.
]==]

local here = arg[0]:match("^(.*)/[^/]*$") or "."
local dir = arg[1] or (here .. "/../biblo.koplugin")

local function read(path)
    local f = assert(io.open(path, "rb"))
    local s = f:read("*a")
    f:close()
    return s
end

local function luaFiles()
    local list = {}
    local p = assert(io.popen("cd '" .. dir .. "' && find . -name '*.lua' | sort"))
    for line in p:lines() do table.insert(list, (line:gsub("^%./", ""))) end
    p:close()
    return list
end

--- String literals and braces outside comments: { kind, s, e, text }.
local function scan(src)
    local i, n, out = 1, #src, {}
    while i <= n do
        local c = src:sub(i, i)
        if c == "-" and src:sub(i + 1, i + 1) == "-" then
            local level = src:match("^%[(=*)%[", i + 2)
            if level then
                local _s, e = src:find("]" .. level .. "]", i + 2, true)
                i = (e or n) + 1
            else
                i = (src:find("\n", i, true) or n) + 1
            end
        elseif c == '"' or c == "'" then
            local j = i + 1
            while j <= n do
                local d = src:sub(j, j)
                if d == "\\" then j = j + 2
                elseif d == c then break
                else j = j + 1 end
            end
            table.insert(out, { kind = "string", s = i, e = j, text = src:sub(i, j) })
            i = j + 1
        elseif c == "[" and src:match("^%[=*%[", i) then
            local level = src:match("^%[(=*)%[", i)
            local _s, e = src:find("]" .. level .. "]", i, true)
            table.insert(out, { kind = "string", s = i, e = e, text = src:sub(i, e) })
            i = e + 1
        else
            if c == "{" or c == "}" then table.insert(out, { kind = c, s = i, e = i }) end
            i = i + 1
        end
    end
    return out
end

local function value(tok) return assert(load("return " .. tok.text))() end
local function lineOf(src, pos) return select(2, src:sub(1, pos):gsub("\n", "")) + 1 end
local function before(src, tok) return src:sub(math.max(1, tok.s - 80), tok.s - 1) end

--- The tokens inside the table whose "{" is at `open`.
local function tableTokens(tokens, open)
    local inside, depth = {}, 0
    for _i, tok in ipairs(tokens) do
        if tok.s >= open then
            if tok.kind == "{" then depth = depth + 1
            elseif tok.kind == "}" then
                depth = depth - 1
                if depth == 0 then break end
            elseif depth > 0 then table.insert(inside, tok) end
        end
    end
    return inside
end

local used, used_at = {}, {}
local function use(s, where)
    if not used[s] then used[s] = true used_at[s] = where end
end

local da, da_seen, failed = {}, {}, false
for _i, file in ipairs(luaFiles()) do
    local src = read(dir .. "/" .. file)
    local tokens = scan(src)
    for _j, tok in ipairs(tokens) do
        if tok.kind == "string" and (before(src, tok):match("[^%w_]_%($") or before(src, tok) == "_(") then
            use(value(tok), file .. ":" .. lineOf(src, tok.s))
        end
    end
    for open, key in src:gmatch("=%s*(){[ \t]*%-%-[ \t]*i18n:?[ \t]*([%w_]*)") do
        for _j, tok in ipairs(tableTokens(tokens, open)) do
            local prefix = before(src, tok)
            if tok.kind == "string" and prefix:match("[^=]=%s*$")
                    and (key == "" or prefix:match("[^%w_]" .. key .. "%s*=%s*$")) then
                use(value(tok), file .. ":" .. lineOf(src, tok.s))
            end
        end
    end
    if file == "bibloi18n.lua" then
        local open = assert(src:find("local da = {", 1, true)) + #"local da = "
        for _j, tok in ipairs(tableTokens(tokens, open)) do
            if tok.kind == "string" and src:match("^%s*%]%s*=", tok.e + 1) then
                local k = value(tok)
                if da_seen[k] then
                    print(string.format("duplicate Danish key (bibloi18n.lua:%d): %q", lineOf(src, tok.s), k))
                    failed = true
                end
                da_seen[k] = true
                table.insert(da, { key = k, line = lineOf(src, tok.s) })
            end
        end
    end
end

local missing = {}
for s in pairs(used) do
    if not da_seen[s] then table.insert(missing, s) end
end
table.sort(missing)
for _i, s in ipairs(missing) do
    print(string.format("no Danish (%s): %q", used_at[s], s))
    failed = true
end

local unused = 0
for _i, entry in ipairs(da) do
    if not used[entry.key] then
        print(string.format("unused Danish (bibloi18n.lua:%d): %q", entry.line, entry.key))
        unused = unused + 1
    end
end

local n = 0
for _s in pairs(used) do n = n + 1 end
print(string.format("%d strings translated, %d Danish entries, %d missing, %d unused",
    n, #da, #missing, unused))
os.exit(failed and 1 or 0)
