#include "varn/zip/ZipModule.h"

#include "varn/async/AsyncTask.h"
#include "varn/async/Promise.h"
#include "varn/lua/LuaHelpers.h"
#include "varn/runtime/Runtime.h"
#include "varn/zip/ZipArchive.h"

#include <lua.hpp>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace varn::zip
{

using varn::async::Promise;
using varn::runtime::Runtime;

Runtime& ZipModule::luaRuntime(lua_State* L)
{
    return *static_cast<Runtime*>(varn::lua::LuaHelpers::getRuntime(L));
}

// Raises an error in a build without the zip library, before a call reads its arguments.
void ZipModule::checkAvailable(lua_State* L)
{
    if (!ZipArchive::available())
    {
        luaL_error(L, "The zip module is not available in this build.");
    }
}

int ZipModule::luaExtract(lua_State* L)
{
    checkAvailable(L);

    const std::string zipPath = varn::lua::LuaHelpers::checkString(L, 1);
    const std::string destDir = varn::lua::LuaHelpers::checkString(L, 2);

    auto& rt = luaRuntime(L);

    // clang-format off
    return varn::async::AsyncTask::runOnPool(L, rt, rt.scheduler().taskPool(), [zipPath, destDir](Promise& promise)
    {
        ZipArchive::extract(zipPath, destDir);
        promise.resolve("ok");
    });
    // clang-format on
}

int ZipModule::luaCreate(lua_State* L)
{
    checkAvailable(L);

    const std::string zipPath = varn::lua::LuaHelpers::checkString(L, 1);
    luaL_checktype(L, 2, LUA_TTABLE);
    const int len = static_cast<int>(lua_rawlen(L, 2));
    if (len <= 0)
    {
        return luaL_error(L, "The list of entries must not be empty.");
    }

    std::vector<ZipArchive::Source> sources;
    sources.reserve(static_cast<std::size_t>(len));

    for (int i = 1; i <= len; ++i)
    {
        lua_rawgeti(L, 2, i);
        if (!lua_istable(L, -1))
        {
            lua_pop(L, 1);
            return luaL_error(L, "Each entry must be a table.");
        }

        lua_getfield(L, -1, "file");
        const std::string file = varn::lua::LuaHelpers::checkString(L, -1);
        lua_pop(L, 1);
        lua_getfield(L, -1, "entry");
        const std::string entry = varn::lua::LuaHelpers::checkString(L, -1);
        lua_pop(L, 1);
        lua_pop(L, 1);
        sources.push_back({file, entry});
    }

    auto& rt = luaRuntime(L);

    // clang-format off
    return varn::async::AsyncTask::runOnPool(L, rt, rt.scheduler().taskPool(), [zipPath, sources = std::move(sources)](Promise& promise)
    {
        ZipArchive::create(zipPath, sources);
        promise.resolve("ok");
    });
    // clang-format on
}

int ZipModule::luaList(lua_State* L)
{
    checkAvailable(L);

    const std::string zipPath = varn::lua::LuaHelpers::checkString(L, 1);

    auto& rt = luaRuntime(L);

    // clang-format off
    return varn::async::AsyncTask::runOnPool(L, rt, rt.scheduler().taskPool(), [zipPath](Promise& promise)
    {
        std::vector<ZipArchive::Entry> entries = ZipArchive::list(zipPath);
        promise.resolveCustom([entries = std::move(entries)](lua_State* lua)
        {
            constexpr std::uint64_t kMaxSize = static_cast<std::uint64_t>(std::numeric_limits<lua_Integer>::max());
            lua_createtable(lua, static_cast<int>(entries.size()), 0);
            lua_Integer index = 0;
            for (const ZipArchive::Entry& entry : entries)
            {
                lua_createtable(lua, 0, 4);
                lua_pushlstring(lua, entry.name.data(), entry.name.size());
                lua_setfield(lua, -2, "name");
                lua_pushinteger(lua, static_cast<lua_Integer>(std::min(entry.size, kMaxSize)));
                lua_setfield(lua, -2, "size");
                lua_pushinteger(lua, static_cast<lua_Integer>(std::min(entry.compressedSize, kMaxSize)));
                lua_setfield(lua, -2, "compressedSize");
                lua_pushboolean(lua, entry.unsafe ? 1 : 0);
                lua_setfield(lua, -2, "unsafe");
                lua_rawseti(lua, -2, ++index);
            }
        });
    });
    // clang-format on
}

int ZipModule::luaOpen(lua_State* L)
{
    lua_newtable(L);
    lua_pushcfunction(L, &ZipModule::luaExtract);
    lua_setfield(L, -2, "extract");
    lua_pushcfunction(L, &ZipModule::luaCreate);
    lua_setfield(L, -2, "create");
    lua_pushcfunction(L, &ZipModule::luaList);
    lua_setfield(L, -2, "list");
    return 1;
}

void ZipModule::install(lua_State* L)
{
    luaL_requiref(L, "zip", &ZipModule::luaOpen, 1);
    lua_pop(L, 1);
}

} // namespace varn::zip
