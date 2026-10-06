#include "varn/xml/XmlDocument.h"

#include "varn/xml/XmlCharacters.h"

#include <pugixml.hpp>

#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>

namespace varn::xml
{

namespace
{
class PugixmlConverter
{
public:
    static XmlDocument::Node read(const pugi::xml_node& element, int depth);
    static void append(pugi::xml_node parent, const XmlDocument::Node& node, int depth);

private:
    static void appendAttribute(pugi::xml_node element, const XmlDocument::Attribute& attribute, const std::string& elementName);
};

XmlDocument::Node PugixmlConverter::read(const pugi::xml_node& element, int depth)
{
    if (depth >= XmlDocument::kMaxDepth)
    {
        throw std::runtime_error("The XML document nests deeper than " + std::to_string(XmlDocument::kMaxDepth) + " elements.");
    }

    XmlDocument::Node node;
    node.name = element.name();
    for (const pugi::xml_attribute& attribute : element.attributes())
    {
        node.attributes.push_back({attribute.name(), attribute.value()});
    }

    // The text between the children of an element joins into one text.
    std::string text;
    for (const pugi::xml_node& child : element.children())
    {
        const pugi::xml_node_type type = child.type();
        if (type == pugi::node_pcdata || type == pugi::node_cdata)
        {
            text += child.value();
        }
        else if (type == pugi::node_element)
        {
            node.children.push_back(read(child, depth + 1));
        }
    }

    if (!text.empty())
    {
        node.text = std::move(text);
    }

    return node;
}

void PugixmlConverter::append(pugi::xml_node parent, const XmlDocument::Node& node, int depth)
{
    if (depth >= XmlDocument::kMaxDepth)
    {
        throw std::runtime_error("The node tree nests deeper than " + std::to_string(XmlDocument::kMaxDepth) + " elements.");
    }

    if (!XmlCharacters::isName(node.name))
    {
        throw std::runtime_error(std::string("The element name \"") + node.name.c_str() + "\" is not a valid XML name.");
    }

    pugi::xml_node element = parent.append_child(node.name.c_str());
    for (const XmlDocument::Attribute& attribute : node.attributes)
    {
        appendAttribute(element, attribute, node.name);
    }

    for (const XmlDocument::Node& child : node.children)
    {
        append(element, child, depth + 1);
    }

    if (node.text)
    {
        XmlCharacters::checkText(*node.text, "The text of the element \"" + node.name + "\"");
        element.text().set(node.text->c_str(), node.text->size());
    }
}

void PugixmlConverter::appendAttribute(pugi::xml_node element, const XmlDocument::Attribute& attribute, const std::string& elementName)
{
    if (!XmlCharacters::isName(attribute.name))
    {
        throw std::runtime_error(std::string("The attribute name \"") + attribute.name.c_str() + "\" of the element \"" + elementName + "\" is not a valid XML name.");
    }

    const std::string subject = "The attribute \"" + attribute.name + "\" of the element \"" + elementName + "\"";
    if (element.attribute(attribute.name.c_str()))
    {
        throw std::runtime_error(subject + " appears more than once.");
    }

    XmlCharacters::checkText(attribute.value, subject);
    element.append_attribute(attribute.name.c_str()) = attribute.value.c_str();
}
} // namespace

bool XmlDocument::available()
{
    return true;
}

// Answers the root element of a document. The parser loads no external entity and expands none of a DTD.
XmlDocument::Node XmlDocument::parse(std::string_view text)
{
    pugi::xml_document document;
    const pugi::xml_parse_result result = document.load_buffer(text.data(), text.size(), pugi::parse_default);
    const pugi::xml_node root = document.document_element();
    if (!result || !root)
    {
        throw std::runtime_error("The input is not valid XML.");
    }

    return PugixmlConverter::read(root, 0);
}

// Writes a document with its declaration, on one line without an indent and else with that many spaces for each level, refusing a name or a text that no parser would read back.
std::string XmlDocument::write(const Node& root, int indent)
{
    pugi::xml_document document;
    pugi::xml_node declaration = document.append_child(pugi::node_declaration);
    declaration.append_attribute("version") = "1.0";
    declaration.append_attribute("encoding") = "UTF-8";
    PugixmlConverter::append(document, root, 0);

    std::ostringstream out;
    if (indent > 0)
    {
        const std::string pad(static_cast<std::size_t>(indent), ' ');
        document.save(out, pad.c_str(), pugi::format_indent);
        return out.str();
    }

    document.save(out, "", pugi::format_raw);
    return out.str();
}

} // namespace varn::xml
