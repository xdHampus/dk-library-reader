// Lua C module: `local biblo = require("libbiblo_lua")`.
//
// The binding is deliberately generic. Every API operation goes through
// Client::call(name, args), and JSON crosses the boundary as plain Lua tables,
// so adding an operation to the library needs no change here.
//
//   biblo.configure{ base_url=..., ca_bundle=..., mock="account"|"all"|"", mock_dir=..., state_dir=... }
//   local r = biblo.call("search", { query = "orwell", offset = 0, limit = 20 })
//   -- r.ok, r.status, r.error, r.data
//   biblo.operations() -> { "account", "agencies", ... }
//
// The lua_* symbols come from the host interpreter (KOReader's LuaJIT), so
// this is compiled against Lua 5.1 headers and never links liblua itself.
extern "C" {
#include <lauxlib.h>
#include <lua.h>
}

#include <memory>
#include <mutex>

#include "biblo/biblo.h"

using biblo::json;

namespace {

std::unique_ptr<biblo::Client> g_client;
std::mutex g_mutex;

biblo::Client& client() {
    if (!g_client) g_client = std::make_unique<biblo::Client>(biblo::Config{});
    return *g_client;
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

int l_configure(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    json cfg = toJson(L, 1);
    biblo::Config c;
    c.baseUrl = cfg.value("base_url", c.baseUrl);
    c.caBundle = cfg.value("ca_bundle", c.caBundle);
    c.mock = cfg.value("mock", c.mock);
    c.mockDir = cfg.value("mock_dir", c.mockDir);
    c.stateDir = cfg.value("state_dir", c.stateDir);
    c.loanCacheDir = cfg.value("loan_cache_dir", c.loanCacheDir);
    c.userAgent = cfg.value("user_agent", c.userAgent);
    c.agencyId = cfg.value("agency", c.agencyId);
    std::lock_guard<std::mutex> lock(g_mutex);
    g_client = std::make_unique<biblo::Client>(c);
    return 0;
}

int l_call(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    json args = lua_isnoneornil(L, 2) ? json::object() : toJson(L, 2);
    biblo::Result r;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        r = client().call(name, args);
    }
    pushResult(L, r);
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
    {"operations", l_operations},
    {"version", l_version},
    {nullptr, nullptr},
};

}  // namespace

extern "C" __attribute__((visibility("default"))) int luaopen_libbiblo_lua(lua_State* L) {
    lua_newtable(L);
    luaL_register(L, nullptr, kFunctions);
    return 1;
}
