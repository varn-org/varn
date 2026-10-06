#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace varn::xml
{

class XmlCharacters
{
public:
    XmlCharacters() = delete;

    static bool isName(std::string_view text);
    static void checkText(std::string_view text, const std::string& subject);

private:
    static bool nextCharacter(std::string_view text, std::size_t& offset, char32_t& character);
    static bool xmlCharacter(char32_t c);
    static bool nameStartCharacter(char32_t c);
    static bool nameCharacter(char32_t c);
};

} // namespace varn::xml
