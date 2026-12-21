#pragma once

#include <lua.hpp>
#include <sol/sol.hpp>

#include <set>
#include <string>

namespace noveltea::test {

inline std::set<std::string> lua_global_symbols(lua_State* state)
{
    std::set<std::string> symbols;
    std::set<const void*> ancestors;
    const auto walk = [&](const auto& visit, const std::string& prefix) -> void {
        const auto* table = lua_topointer(state, -1);
        // _G is recursive. Walk aliases independently so both public paths are checked.
        if (!ancestors.insert(table).second)
            return;
        lua_pushnil(state);
        while (lua_next(state, -2)) {
            if (lua_type(state, -2) == LUA_TSTRING) {
                const auto name = prefix + lua_tostring(state, -2);
                if (lua_istable(state, -1))
                    visit(visit, name + ".");
                else
                    symbols.insert(name);
            }
            lua_pop(state, 1);
        }
        ancestors.erase(table);
    };
    lua_pushglobaltable(state);
    walk(walk, "");
    lua_pop(state, 1);
    return symbols;
}

inline std::set<std::string> noveltea_lua_symbols(lua_State* state)
{
    sol::state standard;
    standard.open_libraries(sol::lib::base, sol::lib::coroutine, sol::lib::table, sol::lib::string,
                            sol::lib::math, sol::lib::utf8);
    auto symbols = lua_global_symbols(state);
    // sol2 exposes private usertype lifetime sentinels in the global table.
    std::erase_if(symbols, [](const auto& name) { return name.starts_with("sol."); });
    for (const auto& name : lua_global_symbols(standard.lua_state())) {
        // These Lua builtins are replaced by engine bindings.
        if (name != "print" && name != "math.random" && name != "math.randomseed")
            symbols.erase(name);
    }
    return symbols;
}

} // namespace noveltea::test
