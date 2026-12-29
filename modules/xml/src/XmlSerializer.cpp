#include "varn/xml/XmlSerializer.h"

#include "varn/xml/XmlCharacters.h"

#include <lua.hpp>

#include <cstddef>
#include <exception>
#include <string>
#include <utility>

namespace varn::xml
{

// Writes each field of a flat table as one element under a `root` element, which is how a response turns a table into XML, raising a Lua error that names a field XML cannot carry.
std::string XmlSerializer::serialize(lua_State* L, int index)
{
    XmlDocument::Node root;
    root.name = "root";
    try
    {
        if (lua_istable(L, index))
        {
            index = lua_absindex(L, index);
            lua_pushnil(L);
            while (lua_next(L, index) != 0)
            {
                XmlDocument::Node field;
                field.name = keyName(L, -2, "A field");
                if (!XmlCharacters::isName(field.name))
                {
                    luaL_error(L, "The field name \"%s\" is not a valid XML name.", field.name.c_str());
                }

                const std::string subject = "The field \"" + field.name + "\"";
                field.text = valueText(L, -1, subject);
                XmlCharacters::checkText(*field.text, subject);
                root.children.push_back(std::move(field));
                lua_pop(L, 1);
            }
        }

        return XmlDocument::write(root, 2);
    }
    catch (const std::exception& ex)
    {
        luaL_error(L, "%s", ex.what());
        return {};
    }
}

// Reads a node table with its attributes, its children and its text, leaving what XML itself refuses to the document that writes it.
XmlDocument::Node XmlSerializer::readNode(lua_State* L, int index, int depth)
{
    // A table may hold itself, so the depth bounds the walk before the document sees the tree.
    if (depth >= XmlDocument::kMaxDepth)
    {
        luaL_error(L, "The node tree nests deeper than %d elements.", XmlDocument::kMaxDepth);
    }

    if (lua_checkstack(L, 8) == 0)
    {
        luaL_error(L, "The node tree nests too deeply for the Lua stack.");
    }

    index = lua_absindex(L, index);

    lua_getfield(L, index, "name");
    if (lua_type(L, -1) != LUA_TSTRING)
    {
        luaL_error(L, "Each node needs a \"name\" that is a string.");
    }

    XmlDocument::Node node;
    std::size_t nameLength = 0;
    const char* nameData = lua_tolstring(L, -1, &nameLength);
    node.name.assign(nameData, nameLength);
    lua_pop(L, 1);

    lua_getfield(L, index, "attributes");
    if (!lua_isnil(L, -1))
    {
        luaL_checktype(L, -1, LUA_TTABLE);
        const int attributes = lua_gettop(L);
        lua_pushnil(L);
        while (lua_next(L, attributes) != 0)
        {
            std::string name = keyName(L, -2, "An attribute");
            std::string value = valueText(L, -1, "The attribute \"" + name + "\" of the element \"" + node.name + "\"");
            node.attributes.push_back({std::move(name), std::move(value)});
            lua_pop(L, 1);
        }
    }

    lua_pop(L, 1);

    lua_getfield(L, index, "children");
    if (!lua_isnil(L, -1))
    {
        luaL_checktype(L, -1, LUA_TTABLE);
        const int children = lua_gettop(L);
        const lua_Integer count = static_cast<lua_Integer>(lua_rawlen(L, children));
        for (lua_Integer i = 1; i <= count; ++i)
        {
            if (lua_rawgeti(L, children, i) != LUA_TTABLE)
            {
                luaL_error(L, "The child %I of the element \"%s\" is a %s, not a node table.", i, node.name.c_str(), luaL_typename(L, -1));
            }

            node.children.push_back(readNode(L, -1, depth + 1));
            lua_pop(L, 1);
        }
    }

    lua_pop(L, 1);

    lua_getfield(L, index, "text");
    if (!lua_isnil(L, -1))
    {
        node.text = valueText(L, -1, "The text of the element \"" + node.name + "\"");
    }

    lua_pop(L, 1);
    return node;
}

// Pushes a node as a table with its name and only the attributes, children and text it has.
void XmlSerializer::pushNode(lua_State* L, const XmlDocument::Node& node)
{
    if (lua_checkstack(L, 8) == 0)
    {
        luaL_error(L, "The XML document nests too deeply for the Lua stack.");
    }

    lua_newtable(L);
    lua_pushlstring(L, node.name.data(), node.name.size());
    lua_setfield(L, -2, "name");

    if (!node.attributes.empty())
    {
        lua_newtable(L);
        for (const XmlDocument::Attribute& attribute : node.attributes)
        {
            lua_pushlstring(L, attribute.value.data(), attribute.value.size());
            lua_setfield(L, -2, attribute.name.c_str());
        }

        lua_setfield(L, -2, "attributes");
    }

    if (!node.children.empty())
    {
        lua_newtable(L);
        lua_Integer index = 0;
        for (const XmlDocument::Node& child : node.children)
        {
            pushNode(L, child);
            lua_rawseti(L, -2, ++index);
        }

        lua_setfield(L, -2, "children");
    }

    if (node.text)
    {
        lua_pushlstring(L, node.text->data(), node.text->size());
        lua_setfield(L, -2, "text");
    }
}

// Answers the string key that names an element or an attribute, and refuses any other key, since no number is an XML name and the text of any other value would be an address.
std::string XmlSerializer::keyName(lua_State* L, int index, const char* subject)
{
    const int type = lua_type(L, index);
    if (type != LUA_TSTRING)
    {
        luaL_error(L, "%s has a key of type %s, which XML cannot name.", subject, lua_typename(L, type));
    }

    std::size_t length = 0;
    const char* data = lua_tolstring(L, index, &length);
    return std::string(data, length);
}

// Answers the text of a string, a number or a boolean, and refuses any other value rather than writing a stand-in for it.
std::string XmlSerializer::valueText(lua_State* L, int index, const std::string& subject)
{
    switch (lua_type(L, index))
    {
    case LUA_TSTRING:
    case LUA_TNUMBER:
    {
        lua_pushvalue(L, index);
        std::size_t length = 0;
        const char* data = lua_tolstring(L, -1, &length);
        std::string text(data, length);
        lua_pop(L, 1);
        return text;
    }
    case LUA_TBOOLEAN:
        return lua_toboolean(L, index) != 0 ? "true" : "false";
    default:
        luaL_error(L, "%s is a %s, which XML cannot carry.", subject.c_str(), luaL_typename(L, index));
        return {};
    }
}

} // namespace varn::xml
