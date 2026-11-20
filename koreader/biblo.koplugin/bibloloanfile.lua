-- Native EPUB readers need a filename. The actual file is unlinked before
-- writing any loan data. Its descriptor lives only as long as the reader.
local ffi = require("ffi")
local ffiutil = require("ffi/util")
local lfs = require("libs/libkoreader-lfs")
require("ffi/posix_h")

-- KOReader 2026.03 on Kobo does not declare the temporary-file helpers
-- or these Linux fcntl flags in its shared POSIX binding.
ffi.cdef[[
char *mkdtemp(char *template);
int mkstemps(char *template, int suffixlen);
]]
local F_SETFD, FD_CLOEXEC = 2, 1

local C = ffi.C
local LoanFile = {}

local function ramDirectory()
    local mounts = io.open("/proc/self/mountinfo", "r")
    if not mounts then return end
    local contents = mounts:read("*a")
    mounts:close()
    for _, candidate in ipairs({ "/dev/shm", "/tmp" }) do
        local path = ffiutil.realpath(candidate)
        local best, filesystem = "", nil
        if path and lfs.attributes(path, "mode") == "directory" then
            for line in contents:gmatch("[^\n]+") do
                local mountpoint = line:match("^%d+ %d+ %d+:%d+ %S+ (%S+)")
                if mountpoint and #mountpoint >= #best and
                    (mountpoint == "/" or path == mountpoint or path:sub(1, #mountpoint + 1) == mountpoint .. "/") then
                    best, filesystem = mountpoint, line:match(" %- (%S+)")
                end
            end
        end
        if filesystem == "tmpfs" or filesystem == "ramfs" then return path end
    end
end

function LoanFile.open(bytes)
    local root = ramDirectory()
    if not root then return end
    local name = root .. "/biblo-XXXXXX"
    local template = ffi.new("char[?]", #name + 1, name)
    if C.mkdtemp(template) == nil then return end
    local dir = ffi.string(template)
    local source = dir .. "/content-XXXXXX"
    local temp = ffi.new("char[?]", #source + 1, source)
    local fd = C.mkstemps(temp, 0)
    local file = dir .. "/loan.epub"
    local function close()
        os.remove(file)
        if fd >= 0 then C.close(fd) fd = -1 end
        ffiutil.purgeDir(dir)
    end
    if fd < 0 or not os.remove(ffi.string(temp)) or
        C.fcntl(fd, F_SETFD, ffi.new("int", FD_CLOEXEC)) ~= 0 or
        not lfs.link("/proc/self/fd/" .. tonumber(fd), file, true) then
        close()
        return
    end
    local data = ffi.cast("const char *", bytes)
    local offset = 0
    while offset < #bytes do
        local wrote = tonumber(C.write(fd, data + offset, #bytes - offset))
        if wrote > 0 then
            offset = offset + wrote
        elseif wrote == 0 or ffi.errno() ~= C.EINTR then
            close()
            return
        end
    end
    if lfs.attributes(file, "size") ~= #bytes then close() return end
    return { path = file, dir = dir, close = close }
end

return LoanFile
