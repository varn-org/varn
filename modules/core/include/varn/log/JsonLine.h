#pragma once

#include "varn/log/Log.h"

#include <chrono>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace varn::log
{

// A record as one JSON object on one line, the form of the platform log in the format `Json`: the time in UTC as RFC 3339 with milliseconds, the level, which a printed line has none of, the name of the log and the message, whose bytes that are not UTF-8 become U+FFFD.
class JsonLine
{
public:
    JsonLine() = delete;

    static std::string render(std::chrono::system_clock::time_point time, std::optional<Level> level, std::string_view name, std::string_view message);

private:
    static void appendTime(std::string& out, std::chrono::system_clock::time_point time);
    static void appendString(std::string& out, std::string_view text);
    static std::size_t sequenceLength(std::string_view text, std::size_t index);
    static const char* levelName(Level level);
};

} // namespace varn::log
