--[[--
Keeping KOReader responsive while libbiblo talks to the network.

KOReader runs every widget, tap and repaint on one Lua thread, and a call
into libbiblo used to hold it for the whole round trip: the screen froze, and
taps waited until the call was done. Now the views' loads and the taps run
as coroutines (`Async.run`). Inside one, `BibloApi:call` hands the operation
to libbiblo's background thread (biblo.start), yields, and is resumed by a
poll on the UI loop when the answer is in. Code still reads top to bottom,
one call after another; only the waiting moved.

Outside a coroutine of ours a call is the old blocking one. That covers
KOReader's own coroutines (yielding out of those would resume their code,
not ours), callbacks KOReader runs later, and the unit tests.
]]

local UIManager = require("ui/uimanager")
local logger = require("logger")

local Async = {
    enabled = true,          -- false: run everything inline (the draw tests)
    POLL = 0.03,             -- seconds between polls of a running job
    ours = setmetatable({}, { __mode = "k" }),  -- coroutine -> true
}

local function step(co, ...)
    local ok, err = coroutine.resume(co, ...)
    if not ok then logger.err("Biblo:", err, debug.traceback(co)) end
end

--- Runs `fn` now, as a coroutine whose libbiblo calls do not block the UI.
function Async.run(fn)
    if not Async.enabled then return fn() end
    local co = coroutine.create(fn)
    Async.ours[co] = true
    step(co)
end

--- `fn` wrapped so each call runs through Async.run.
function Async.wrap(fn)
    return function(...)
        local args, n = { ... }, select("#", ...)
        Async.run(function() return fn(unpack(args, 1, n)) end)
    end
end

--- True inside a coroutine started by Async.run.
function Async.inside()
    local co = coroutine.running()
    return co ~= nil and Async.ours[co] == true
end

--- Pauses a tracked coroutine until the next poll.
function Async.wait()
    local co = coroutine.running()
    UIManager:scheduleIn(Async.POLL, function() step(co) end)
    return coroutine.yield()
end

--- Waits, without blocking the UI, for libbiblo job `id`; returns its
--- result. `progress(done, total)` runs on each change, as with biblo.call;
--- returning false cancels the job. Only inside Async.run.
function Async.await(biblo, id, progress)
    local co = coroutine.running()
    local last_done, last_total
    local function tick()
        local r, done, total = biblo.poll(id)
        if r then return step(co, r) end
        if progress and (done ~= last_done or total ~= last_total) then
            last_done, last_total = done, total
            local ok, go = pcall(progress, done, total)
            if not ok then logger.err("Biblo: progress:", go) end
            if ok and go == false then biblo.cancel(id) end
        end
        UIManager:scheduleIn(Async.POLL, tick)
    end
    UIManager:nextTick(tick)
    return coroutine.yield()
end

return Async
