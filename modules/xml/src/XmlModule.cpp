#include "varn/xml/XmlModule.h"
#include "varn/lua/LuaHelpers.h"
#include "varn/xml/XmlDocument.h"
#include "varn/xml/XmlSerializer.h"

#include <lua.hpp>

#include <exception>
#include <string>
#include <string_view>

namespace varn::xml
{

int XmlModule::luaEncode(lua_State* L)
{
    luaL_checktype(L, 1, LUA_TTABLE);
    const int indent = varn::lua::LuaHelpers::readIndent(L, 2);
    try
    {
        const std::string out = XmlDocument::write(XmlSerializer::readNode(L, 1), indent);
        lua_pushlstring(L, out.data(), out.size());
        return 1;
    }
    catch (const std::exception& ex)
    {
        return luaL_error(L, "%s", ex.what());
    }
}

int XmlModule::luaDecode(lua_State* L)
{
    std::size_t length = 0;
    const char* text = luaL_checklstring(L, 1, &length);
    try
    {
        XmlSerializer::pushNode(L, XmlDocument::parse(std::string_view(text, length)));
        return 1;
    }
    catch (const std::exception& ex)
    {
        return luaL_error(L, "%s", ex.what());
    }
}

int XmlModule::luaOpen(lua_State* L)
{
    lua_newtable(L);

    lua_pushcfunction(L, &XmlModule::luaEncode);
    lua_setfield(L, -2, "encode");

    lua_pushcfunction(L, &XmlModule::luaDecode);
    lua_setfield(L, -2, "decode");

    return 1;
}

void XmlModule::install(lua_State* L)
{
    luaL_requiref(L, "xml", &XmlModule::luaOpen, 1);
    lua_pop(L, 1);
}

} // namespace varn::xml
