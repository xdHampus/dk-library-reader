-- Keep the displayed copy within the loan's lease even if the worker
-- is busy with another request. Recheck the token there for invalidation
-- such as sign-out, and leave all widget changes on the UI loop.
local Async = require("bibloasync")
local BibloApi = require("bibloapi")
local UIManager = require("ui/uimanager")
local time = require("ui/time")
local _ = require("bibloi18n")

local Lease = {}
Lease.__index = Lease

function Lease.new(book)
    local expires = book["until"]
    return setmetatable({
        args = { reader = book.reader },
        expires = expires,
        started = time.now(),
        duration = expires - os.time(),
    }, Lease)
end

function Lease:valid()
    return not self.closed and os.time() < self.expires and time.to_s(time.since(self.started)) < self.duration
end

function Lease:close()
    if self.closed then return end
    self.closed = true
    if self.check then UIManager:unschedule(self.check) end
    Async.run(function() BibloApi:call("close_loan_reader", self.args) end)
end

function Lease:watch(on_expired)
    local checking
    self.expire = function(err)
        if self.closed then return end
        self:close()
        on_expired(err or _("This reading session has ended"))
    end
    self.check = function()
        if not self:valid() then return self.expire() end
        UIManager:scheduleIn(1, self.check)
        if checking then return end
        checking = true
        Async.run(function()
            local active, err = BibloApi:call("loan_reader_status", self.args)
            checking = false
            if not active then self.expire(err) end
        end)
    end
    UIManager:scheduleIn(1, self.check)
end

return Lease
