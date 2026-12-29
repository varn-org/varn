#pragma once

struct lua_State;

namespace varn::runtime
{
class Runtime;
}

namespace varn::zip
{

class ZipModule
{
public:
    ZipModule() = delete;
    static void install(lua_State* L);

private:
    static varn::runtime::Runtime& luaRuntime(lua_State* L);
    static void checkAvailable(lua_State* L);

    static int luaOpen(lua_State* L);
    static int luaExtract(lua_State* L);
    static int luaCreate(lua_State* L);
    static int luaList(lua_State* L);
};

} // namespace varn::zip
