#pragma once

#include <functional>
#include <string>
#include <string_view>

namespace varn::log
{

enum class Level
{
    Debug,
    Info,
    Warn,
    Error
};

enum class Format
{
    Text,
    Json
};

class Log
{
public:
    Log() = delete;

    static void emit(Level level, std::string_view message);

    static void output(std::string_view message);

    using Sink = std::function<void(Level, std::string_view)>;

    static void setSink(Sink sink);

    static void setLevel(Level level);

    static void setName(std::string_view name);

    // Chooses how the platform log writes each line: as text, or as one JSON object per line with the time, the level, the name of the log and the message, which the sink of the host and the log files keep as text.
    static void setFormat(Format format);

    static void addFileSink(std::string_view path, bool rotating);

    static void line(std::string_view message);

    static void error(std::string_view message);

    static void failure(std::string_view what) noexcept;
};

} // namespace varn::log
