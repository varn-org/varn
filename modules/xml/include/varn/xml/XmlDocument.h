#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace varn::xml
{

class XmlDocument
{
public:
    struct Attribute
    {
        std::string name;
        std::string value;
    };

    struct Node
    {
        std::string name;
        std::vector<Attribute> attributes;
        std::vector<Node> children;
        std::optional<std::string> text;
    };

    static constexpr int kMaxDepth = 256;

    XmlDocument() = delete;

    static bool available();
    static Node parse(std::string_view text);
    static std::string write(const Node& root, int indent = 0);
};

} // namespace varn::xml
