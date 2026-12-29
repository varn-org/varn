#include "varn/xml/XmlCharacters.h"

#include <cstdint>
#include <iomanip>
#include <ios>
#include <sstream>
#include <stdexcept>

namespace varn::xml
{

// Refuses text that is not UTF-8 or that holds a character XML 1.0 cannot carry, rather than writing a document no parser reads back.
void XmlCharacters::checkText(std::string_view text, const std::string& subject)
{
    std::size_t offset = 0;
    while (offset < text.size())
    {
        char32_t character = 0;
        if (!nextCharacter(text, offset, character))
        {
            throw std::runtime_error(subject + " is not valid UTF-8.");
        }

        if (!xmlCharacter(character))
        {
            std::ostringstream code;
            code << std::uppercase << std::hex << std::setw(4) << std::setfill('0') << static_cast<std::uint32_t>(character);
            throw std::runtime_error(subject + " holds the character U+" + code.str() + ", which XML cannot carry.");
        }
    }
}

// Answers whether the text is a name of XML 1.0, a start character followed by name characters.
bool XmlCharacters::isName(std::string_view text)
{
    if (text.empty())
    {
        return false;
    }

    std::size_t offset = 0;
    bool first = true;
    while (offset < text.size())
    {
        char32_t character = 0;
        if (!nextCharacter(text, offset, character))
        {
            return false;
        }

        const bool allowed = first ? nameStartCharacter(character) : nameCharacter(character);
        if (!allowed)
        {
            return false;
        }

        first = false;
    }

    return true;
}

// Decodes the UTF-8 character at the offset and moves past it, refusing a truncated, overlong or surrogate sequence and a value past U+10FFFF.
bool XmlCharacters::nextCharacter(std::string_view text, std::size_t& offset, char32_t& character)
{
    const auto lead = static_cast<unsigned char>(text[offset]);
    if (lead < 0x80)
    {
        character = lead;
        ++offset;
        return true;
    }

    std::size_t length = 0;
    char32_t minimum = 0;
    if ((lead & 0xE0) == 0xC0)
    {
        length = 2;
        minimum = 0x80;
        character = lead & 0x1F;
    }
    else if ((lead & 0xF0) == 0xE0)
    {
        length = 3;
        minimum = 0x800;
        character = lead & 0x0F;
    }
    else if ((lead & 0xF8) == 0xF0)
    {
        length = 4;
        minimum = 0x10000;
        character = lead & 0x07;
    }
    else
    {
        return false;
    }

    if (text.size() - offset < length)
    {
        return false;
    }

    for (std::size_t i = 1; i < length; ++i)
    {
        const auto continuation = static_cast<unsigned char>(text[offset + i]);
        if ((continuation & 0xC0) != 0x80)
        {
            return false;
        }

        character = (character << 6) | (continuation & 0x3F);
    }

    if (character < minimum || character > 0x10FFFF || (character >= 0xD800 && character <= 0xDFFF))
    {
        return false;
    }

    offset += length;
    return true;
}

// The production Char of XML 1.0.
bool XmlCharacters::xmlCharacter(char32_t c)
{
    return c == 0x09 || c == 0x0A || c == 0x0D || (c >= 0x20 && c <= 0xD7FF) || (c >= 0xE000 && c <= 0xFFFD) || (c >= 0x10000 && c <= 0x10FFFF);
}

// The production NameStartChar of XML 1.0.
bool XmlCharacters::nameStartCharacter(char32_t c)
{
    return c == ':' || (c >= 'A' && c <= 'Z') || c == '_' || (c >= 'a' && c <= 'z') || (c >= 0xC0 && c <= 0xD6) || (c >= 0xD8 && c <= 0xF6) || (c >= 0xF8 && c <= 0x2FF) || (c >= 0x370 && c <= 0x37D) || (c >= 0x37F && c <= 0x1FFF) || (c >= 0x200C && c <= 0x200D) || (c >= 0x2070 && c <= 0x218F) || (c >= 0x2C00 && c <= 0x2FEF) || (c >= 0x3001 && c <= 0xD7FF) || (c >= 0xF900 && c <= 0xFDCF) || (c >= 0xFDF0 && c <= 0xFFFD) || (c >= 0x10000 && c <= 0xEFFFF);
}

// The production NameChar of XML 1.0.
bool XmlCharacters::nameCharacter(char32_t c)
{
    return nameStartCharacter(c) || c == '-' || c == '.' || (c >= '0' && c <= '9') || c == 0xB7 || (c >= 0x300 && c <= 0x36F) || (c >= 0x203F && c <= 0x2040);
}

} // namespace varn::xml
