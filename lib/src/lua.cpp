// Lua C module: `local biblo = require("libbiblo_lua")`.
//
// The binding is deliberately generic. Every API operation goes through
// Client::call(name, args), and JSON crosses the boundary as plain Lua tables,
// so adding an operation to the library needs no change here.
//
//   biblo.configure{ base_url=..., ca_bundle=..., mock="account"|"all"|"", mock_dir=..., state_dir=... }
//   local r = biblo.call("search", { query = "orwell", offset = 0, limit = 20 })
//   -- r.ok, r.status, r.error, r.data
//   biblo.call("sample", { id = id }, function(done, total) ... end)
//   -- optional progress function for downloads: bytes done, total (-1 while
//   -- unknown); return false to cancel. It must not call biblo itself.
//   biblo.operations() -> { "account", "agencies", ... }
//
// Without blocking the caller (KOReader's single UI thread):
//   local id = biblo.start("search", { query = "orwell" })
//   biblo.poll(id) -> nil, done, total while it runs (bytes, for downloads;
//                     total -1 while unknown), then the result as from call
//   biblo.cancel(id)  -- a download stops; the result says "cancelled"
//   biblo.start(name, args, "transfer")  -- on the transfer lane, see below
// Jobs run one at a time, in order, per lane. The main lane shares the client
// with biblo.call, so a call made meanwhile waits for its running job. The
// transfer lane has a client of its own on the same configuration and state
// directory, for long downloads: pages keep loading while one runs.
// Protected downloads use the main client to authorize and publish. The
// provider transfer and encrypted file write run independently.
//
// On an e-reader the lua_* symbols come from the host interpreter
// (KOReader's LuaJIT): build with -DBIBLO_LUA_LINK=OFF so the module uses
// Lua 5.1 headers only. The default (ON) also links liblua, for hosts that
// expect it.
extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <mutex>
#include <optional>
#include <thread>

#include "biblo/biblo.h"
#include "client_access.h"

using biblo::json;

namespace {

// Never deleted at exit: the job thread may still be inside it.
biblo::Client* g_client = nullptr;
std::mutex& g_mutex = *new std::mutex;  // leaked too: the job thread may hold it at exit

unsigned g_configVersion = 0;  // under g_mutex
biblo::Config& g_config = *new biblo::Config;  // the last configure, for the transfer client

biblo::Client& client() {
    if (!g_client) g_client = new biblo::Client(g_config);
    return *g_client;
}

// The transfer lane's client, created on first use. Leaked like the other.
biblo::Client* g_transferClient = nullptr;
std::mutex& g_transferMutex = *new std::mutex;

biblo::Client& transferClient() {
    if (!g_transferClient) g_transferClient = new biblo::Client(g_config);
    return *g_transferClient;
}

// ---- background jobs (biblo.start / poll / cancel)

struct Job {
    std::string name;
    json args;
    std::atomic<int64_t> done{0}, total{-1};
    std::atomic<bool> cancel{false}, finished{false};
    biblo::Result result;
};

// Leaked, like the client: destroying a condition variable at exit while the
// job thread waits on it hangs the process.
enum Lane { kMain = 0, kTransfer = 1, kLanes = 2 };

struct Jobs {
    std::mutex mutex;
    std::condition_variable cv[kLanes];
    std::deque<std::shared_ptr<Job>> queue[kLanes];
    std::map<int, std::shared_ptr<Job>> started;  // not yet collected by poll
    int next = 1;
};
Jobs& jobs() {
    static Jobs* j = new Jobs;
    return *j;
}

void runJobs(Lane lane) {
    for (;;) {
        std::shared_ptr<Job> job;
        {
            Jobs& js = jobs();
            std::unique_lock<std::mutex> lock(js.mutex);
            js.cv[lane].wait(lock, [&js, lane] { return !js.queue[lane].empty(); });
            job = js.queue[lane].front();
            js.queue[lane].pop_front();
        }
        biblo::Result r;
        const biblo::Client::Progress progress = [job](int64_t done, int64_t total) {
            job->done = done;
            job->total = total;
            return !job->cancel.load();
        };
        try {
            if (job->cancel) {
                r = biblo::Result::fail("cancelled", "Stopped");
            } else if (lane == kTransfer && job->name == "download_loan") {
                auto version = std::optional<unsigned>{};
                r = biblo::detail::ClientAccess::downloadLoan([&](const auto& phase) {
                    std::lock_guard<std::mutex> lock(g_mutex);
                    if (job->cancel || (version && *version != g_configVersion))
                        return biblo::Result::fail("cancelled", "Stopped");
                    version = g_configVersion;
                    return phase(client());
                }, job->args, progress);
            } else {
                std::lock_guard<std::mutex> lock(lane == kMain ? g_mutex : g_transferMutex);
                biblo::Client& c = lane == kMain ? client() : transferClient();
                c.setProgress(progress);
                try {
                    r = c.call(job->name, job->args);
                } catch (...) {
                    c.setProgress({});
                    throw;
                }
                c.setProgress({});
            }
        } catch (const std::exception& e) {
            r = biblo::Result::fail("internal", e.what());
        }
        job->result = std::move(r);
        job->finished = true;
    }
}

int startJob(const std::string& name, json args, Lane lane) {
    static std::once_flag started[kLanes];
    std::call_once(started[lane], [lane] { std::thread(runJobs, lane).detach(); });
    auto job = std::make_shared<Job>();
    job->name = name;
    job->args = std::move(args);
    Jobs& js = jobs();
    std::lock_guard<std::mutex> lock(js.mutex);
    int id = js.next++;
    js.started[id] = job;
    js.queue[lane].push_back(job);
    js.cv[lane].notify_one();
    return id;
}

std::shared_ptr<Job> findJob(int id) {
    Jobs& js = jobs();
    std::lock_guard<std::mutex> lock(js.mutex);
    auto it = js.started.find(id);
    return it == js.started.end() ? nullptr : it->second;
}

void pushJson(lua_State* L, const json& j);

void pushJson(lua_State* L, const json& j) {
    switch (j.type()) {
    case json::value_t::null:
    case json::value_t::discarded:
        lua_pushnil(L);
        break;
    case json::value_t::boolean:
        lua_pushboolean(L, j.get<bool>());
        break;
    case json::value_t::number_integer:
    case json::value_t::number_unsigned:
    case json::value_t::number_float:
        lua_pushnumber(L, j.get<double>());
        break;
    case json::value_t::string: {
        const auto& s = j.get_ref<const std::string&>();
        lua_pushlstring(L, s.data(), s.size());
        break;
    }
    case json::value_t::array: {
        lua_createtable(L, static_cast<int>(j.size()), 0);
        int i = 1;
        for (const auto& v : j) {
            pushJson(L, v);
            lua_rawseti(L, -2, i++);
        }
        break;
    }
    case json::value_t::object: {
        lua_createtable(L, 0, static_cast<int>(j.size()));
        for (const auto& [k, v] : j.items()) {
            if (v.is_null()) continue;  // a nil value would not be stored anyway
            lua_pushlstring(L, k.data(), k.size());
            pushJson(L, v);
            lua_rawset(L, -3);
        }
        break;
    }
    case json::value_t::binary:
        lua_pushnil(L);
        break;
    }
}

// A table is an array when its keys are exactly 1..n.
json toJson(lua_State* L, int idx, int depth = 0) {
    if (depth > 32) return nullptr;
    idx = idx < 0 ? lua_gettop(L) + idx + 1 : idx;
    switch (lua_type(L, idx)) {
    case LUA_TBOOLEAN:
        return lua_toboolean(L, idx) != 0;
    case LUA_TNUMBER: {
        double d = lua_tonumber(L, idx);
        auto i = static_cast<long long>(d);
        if (static_cast<double>(i) == d) return i;
        return d;
    }
    case LUA_TSTRING: {
        size_t n = 0;
        const char* s = lua_tolstring(L, idx, &n);
        return std::string(s, n);
    }
    case LUA_TTABLE: {
        size_t n = lua_objlen(L, idx);
        size_t count = 0;
        lua_pushnil(L);
        while (lua_next(L, idx) != 0) {
            ++count;
            lua_pop(L, 1);
        }
        if (n > 0 && n == count) {
            json arr = json::array();
            for (size_t i = 1; i <= n; ++i) {
                lua_rawgeti(L, idx, static_cast<int>(i));
                arr.push_back(toJson(L, -1, depth + 1));
                lua_pop(L, 1);
            }
            return arr;
        }
        json obj = json::object();
        lua_pushnil(L);
        while (lua_next(L, idx) != 0) {
            if (lua_type(L, -2) == LUA_TSTRING) {
                obj[lua_tostring(L, -2)] = toJson(L, -1, depth + 1);
            } else if (lua_type(L, -2) == LUA_TNUMBER) {
                lua_pushvalue(L, -2);  // tostring on a copy, never on the key itself
                obj[lua_tostring(L, -1)] = toJson(L, -2, depth + 1);
                lua_pop(L, 1);
            }
            lua_pop(L, 1);
        }
        return obj;
    }
    default:
        return nullptr;
    }
}

void pushResult(lua_State* L, const biblo::Result& r) {
    lua_createtable(L, 0, 4);
    lua_pushboolean(L, r.ok);
    lua_setfield(L, -2, "ok");
    lua_pushnumber(L, static_cast<double>(r.status));
    lua_setfield(L, -2, "status");
    if (!r.error.empty()) {
        lua_pushlstring(L, r.error.data(), r.error.size());
        lua_setfield(L, -2, "error");
    }
    if (!r.code.empty()) {
        lua_pushlstring(L, r.code.data(), r.code.size());
        lua_setfield(L, -2, "code");
    }
    pushJson(L, r.data);
    lua_setfield(L, -2, "data");
}

// lua_error/luaL_error longjmp (or unwind, depending on the LuaJIT build)
// through the C frames, so they must never be called while a C++ object
// with a destructor is alive in the same frame. The *Impl functions do the
// C++ work and leave an error message on the Lua stack; the l_* wrappers,
// which own no C++ objects, raise it.

// Optional string field of the configure table; false on a wrong type.
bool stringField(const json& cfg, const char* key, std::string& out, std::string& err) {
    auto it = cfg.find(key);
    if (it == cfg.end() || it->is_null()) return true;
    if (!it->is_string()) {
        err = std::string("biblo.configure: ") + key + " must be a string";
        return false;
    }
    out = it->get<std::string>();
    return true;
}

bool configureImpl(lua_State* L) {
    std::string err;
    try {
        json cfg = toJson(L, 1);
        biblo::Config c;
        if (!cfg.is_object()) cfg = json::object();
        bool ok = stringField(cfg, "base_url", c.baseUrl, err) && stringField(cfg, "ca_bundle", c.caBundle, err) &&
                  stringField(cfg, "mock", c.mock, err) && stringField(cfg, "mock_dir", c.mockDir, err) &&
                  stringField(cfg, "state_dir", c.stateDir, err) && stringField(cfg, "loan_cache_dir", c.loanCacheDir, err) &&
                  stringField(cfg, "user_agent", c.userAgent, err) &&
                  stringField(cfg, "agency", c.agencyId, err);
        if (ok) {
            auto* fresh = new biblo::Client(c);
            // Both lanes idle: the transfer client is made again on its next job.
            std::scoped_lock lock(g_mutex, g_transferMutex);
            delete g_client;
            g_client = fresh;
            g_config = c;
            ++g_configVersion;
            delete g_transferClient;
            g_transferClient = nullptr;
            return true;
        }
    } catch (const std::exception& e) {
        err = std::string("biblo.configure: ") + e.what();
    }
    lua_pushlstring(L, err.data(), err.size());
    return false;
}

int l_configure(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    if (!configureImpl(L)) return lua_error(L);
    return 0;
}

// Set while biblo.call runs, so a progress function calling back in fails
// cleanly instead of deadlocking on g_mutex.
thread_local bool t_inCall = false;

bool callImpl(lua_State* L, const char* name) {
    std::string err;
    if (t_inCall) {
        lua_pushliteral(L, "biblo.call: not allowed inside a progress function");
        return false;
    }
    try {
        json args = lua_isnoneornil(L, 2) ? json::object() : toJson(L, 2);
        const bool hasProgress = lua_isfunction(L, 3);
        std::string progressError;
        biblo::Result r;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            t_inCall = true;
            if (hasProgress) {
                // progress(done, total): total is -1 while unknown; returning
                // false cancels. Runs on this thread, inside biblo.call.
                client().setProgress([L, &progressError](int64_t done, int64_t total) {
                    lua_pushvalue(L, 3);
                    lua_pushnumber(L, static_cast<lua_Number>(done));
                    lua_pushnumber(L, static_cast<lua_Number>(total));
                    if (lua_pcall(L, 2, 1, 0) != 0) {
                        progressError = lua_tostring(L, -1) ? lua_tostring(L, -1) : "error in progress function";
                        lua_pop(L, 1);
                        return false;
                    }
                    bool go = !(lua_isboolean(L, -1) && !lua_toboolean(L, -1));
                    lua_pop(L, 1);
                    return go;
                });
            }
            try {
                r = client().call(name, args);
            } catch (...) {
                client().setProgress({});
                t_inCall = false;
                throw;
            }
            client().setProgress({});
            t_inCall = false;
        }
        if (!progressError.empty()) {
            err = "biblo.call: progress function: " + progressError;
            lua_pushlstring(L, err.data(), err.size());
            return false;
        }
        pushResult(L, r);
        return true;
    } catch (const std::exception& e) {
        err = std::string("biblo.call: ") + e.what();
    }
    lua_pushlstring(L, err.data(), err.size());
    return false;
}

int l_call(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    if (!callImpl(L, name)) return lua_error(L);
    return 1;
}

bool startImpl(lua_State* L, const char* name, int& id) {
    std::string err;
    try {
        json args = lua_isnoneornil(L, 2) ? json::object() : toJson(L, 2);
        const char* lane = lua_isstring(L, 3) ? lua_tostring(L, 3) : "main";
        if (std::string(lane) != "main" && std::string(lane) != "transfer") {
            err = std::string("biblo.start: unknown lane ") + lane;
            lua_pushlstring(L, err.data(), err.size());
            return false;
        }
        id = startJob(name, std::move(args), std::string(lane) == "transfer" ? kTransfer : kMain);
        return true;
    } catch (const std::exception& e) {
        err = std::string("biblo.start: ") + e.what();
    }
    lua_pushlstring(L, err.data(), err.size());
    return false;
}

int l_start(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    int id = 0;
    if (!startImpl(L, name, id)) return lua_error(L);
    lua_pushinteger(L, id);
    return 1;
}

// nil, done, total while running; the result (once) when finished.
bool pollImpl(lua_State* L, int id, int& results) {
    std::string err;
    try {
        auto job = findJob(id);
        if (!job) {
            err = "biblo.poll: no such job";
        } else if (!job->finished) {
            lua_pushnil(L);
            lua_pushnumber(L, static_cast<lua_Number>(job->done.load()));
            lua_pushnumber(L, static_cast<lua_Number>(job->total.load()));
            results = 3;
            return true;
        } else {
            {
                std::lock_guard<std::mutex> lock(jobs().mutex);
                jobs().started.erase(id);
            }
            pushResult(L, job->result);
            results = 1;
            return true;
        }
    } catch (const std::exception& e) {
        err = std::string("biblo.poll: ") + e.what();
    }
    lua_pushlstring(L, err.data(), err.size());
    return false;
}

int l_poll(lua_State* L) {
    int id = static_cast<int>(luaL_checkinteger(L, 1));
    int results = 0;
    if (!pollImpl(L, id, results)) return lua_error(L);
    return results;
}

int l_cancel(lua_State* L) {
    int id = static_cast<int>(luaL_checkinteger(L, 1));
    if (auto job = findJob(id)) job->cancel = true;
    return 0;
}

int l_loan_epub(lua_State* L) {
    const char* reader = luaL_checkstring(L, 1);
    const bool flowFixedLayout = lua_toboolean(L, 2) != 0;
    if (t_inCall) return luaL_error(L, "biblo.loan_epub: not allowed inside a progress function");
    std::string bytes;
    bool busy, loaded = false;
    {
        // Keep the direct EPUB transfer from waiting behind a network job.
        std::unique_lock<std::mutex> lock(g_mutex, std::try_to_lock);
        busy = !lock.owns_lock();
        if (!busy) loaded = client().loanEpub(reader, bytes, flowFixedLayout);
    }
    if (!loaded) {
        lua_pushnil(L);
        if (!busy) return 1;
        lua_pushliteral(L, "busy");
        return 2;
    }
    lua_pushlstring(L, bytes.data(), bytes.size());
    std::fill(bytes.begin(), bytes.end(), '\0');
    return 1;
}

int l_operations(lua_State* L) {
    std::lock_guard<std::mutex> lock(g_mutex);
    auto ops = client().operations();
    lua_createtable(L, static_cast<int>(ops.size()), 0);
    int i = 1;
    for (const auto& o : ops) {
        lua_pushlstring(L, o.data(), o.size());
        lua_rawseti(L, -2, i++);
    }
    return 1;
}

int l_version(lua_State* L) {
    lua_pushstring(L, biblo::version());
    return 1;
}

const luaL_Reg kFunctions[] = {
    {"configure", l_configure},
    {"call", l_call},
    {"start", l_start},
    {"poll", l_poll},
    {"cancel", l_cancel},
    {"operations", l_operations},
    {"loan_epub", l_loan_epub},
    {"version", l_version},
    {nullptr, nullptr},
};

}  // namespace

extern "C" __attribute__((visibility("default"))) int luaopen_libbiblo_lua(lua_State* L) {
    lua_newtable(L);
    luaL_register(L, nullptr, kFunctions);
    return 1;
}
