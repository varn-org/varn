#include "varn/log/JsonLine.h"

#include <cstdio>
#include <stdexcept>

namespace varn::log
{

std::string JsonLine::render(std::chrono::system_clock::time_point time, std::optional<Level> level, std::string_view name, std::string_view message)
{
    std::string out;
    out.reserve(message.size() + name.size() + 80);

    out += "{\"time\":\"";
    appendTime(out, time);
    out += '"';

    if (level)
    {
        out += ",\"level\":\"";
        out += levelName(*level);
        out += '"';
    }

    out += ",\"name\":";
    appendString(out, name);
    out += ",\"message\":";
    appendString(out, message);
    out += '}';
    return out;
}

void JsonLine::appendTime(std::string& out, std::chrono::system_clock::time_point time)
{
    const auto milliseconds = std::chrono::floor<std::chrono::milliseconds>(time);
    const auto days = std::chrono::floor<std::chrono::days>(milliseconds);
    const std::chrono::year_month_day date(days);
    const std::chrono::hh_mm_ss<std::chrono::milliseconds> clock(milliseconds - days);

    char text[32] = {};
    const int written = std::snprintf(text, sizeof(text), "%04d-%02u-%02uT%02d:%02d:%02d.%03dZ", static_cast<int>(date.year()), static_cast<unsigned>(date.month()), static_cast<unsigned>(date.day()), static_cast<int>(clock.hours().count()), static_cast<int>(clock.minutes().count()), static_cast<int>(clock.seconds().count()), static_cast<int>(clock.subseconds().count()));
    out.append(text, static_cast<std::size_t>(written));
}

void JsonLine::appendString(std::string& out, std::string_view text)
{
    out += '"';

    std::size_t index = 0;
    while (index < text.size())
    {
        const auto byte = static_cast<unsigned char>(text[index]);
        if (byte >= 0x80)
        {
            // A byte that starts no valid sequence stands for one replacement character, and the next byte starts over.
            const std::size_t length = sequenceLength(text, index);
            if (length == 0)
            {
                out += "\\ufffd";
                ++index;
                continue;
            }

            out.append(text.substr(index, length));
            index += length;
            continue;
        }

        switch (byte)
        {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (byte < 0x20)
            {
                char escaped[8] = {};
                std::snprintf(escaped, sizeof(escaped), "\\u%04x", static_cast<unsigned>(byte));
                out += escaped;
            }
            else
            {
                out += static_cast<char>(byte);
            }
            break;
        }

        ++index;
    }

    out += '"';
}

// The length of the UTF-8 sequence that starts at the index, or zero when the bytes there are no valid sequence, as RFC 3629 defines it: no overlong form, no surrogate and nothing past U+10FFFF.
std::size_t JsonLine::sequenceLength(std::string_view text, std::size_t index)
{
    const auto lead = static_cast<unsigned char>(text[index]);
    std::size_t length = 0;
    unsigned char low = 0x80;
    unsigned char high = 0xBF;

    if (lead >= 0xC2 && lead <= 0xDF)
    {
        length = 2;
    }
    else if (lead == 0xE0)
    {
        length = 3;
        low = 0xA0;
    }
    else if ((lead >= 0xE1 && lead <= 0xEC) || lead == 0xEE || lead == 0xEF)
    {
        length = 3;
    }
    else if (lead == 0xED)
    {
        length = 3;
        high = 0x9F;
    }
    else if (lead == 0xF0)
    {
        length = 4;
        low = 0x90;
    }
    else if (lead >= 0xF1 && lead <= 0xF3)
    {
        length = 4;
    }
    else if (lead == 0xF4)
    {
        length = 4;
        high = 0x8F;
    }
    else
    {
        return 0;
    }

    if (index + length > text.size())
    {
        return 0;
    }

    const auto second = static_cast<unsigned char>(text[index + 1]);
    if (second < low || second > high)
    {
        return 0;
    }

    for (std::size_t next = index + 2; next < index + length; ++next)
    {
        const auto continuation = static_cast<unsigned char>(text[next]);
        if (continuation < 0x80 || continuation > 0xBF)
        {
            return 0;
        }
    }

    return length;
}

const char* JsonLine::levelName(Level level)
{
    switch (level)
    {
    case Level::Debug:
        return "debug";
    case Level::Info:
        return "info";
    case Level::Warn:
        return "warn";
    case Level::Error:
        return "error";
    }

    throw std::runtime_error("The log level is unknown.");
}

} // namespace varn::log
