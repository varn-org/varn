#pragma once

#include "varn/xml/XmlDocument.h"

#include <string>

struct lua_State;

namespace varn::xml
{

class XmlSerializer
{
public:
    XmlSerializer() = delete;

    static std::string serialize(lua_State* L, int index);
    static XmlDocument::Node readNode(lua_State* L, int index, int depth = 0);
    static void pushNode(lua_State* L, const XmlDocument::Node& node);

private:
    static std::string keyName(lua_State* L, int index, const char* subject);
    static std::string valueText(lua_State* L, int index, const std::string& subject);
};

} // namespace varn::xml
