#include "varn/log/JsonLine.h"
#include "varn/log/Log.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

namespace varn::log
{

class StdoutBridge
{
public:
    static const char* levelTag(Level level)
    {
        switch (level)
        {
        case Level::Debug:
            return "DEBUG";
        case Level::Info:
            return "INFO";
        case Level::Warn:
            return "WARN";
        case Level::Error:
            return "ERROR";
        }

        throw std::runtime_error("The log level is unknown.");
    }

    static std::mutex& mutex()
    {
        // Guards the sink shared by worker threads and the loop thread.
        static std::mutex sink;
        return sink;
    }

    static std::atomic<int>& minLevel()
    {
        static std::atomic<int> level{static_cast<int>(Level::Debug)};
        return level;
    }

    static std::ofstream& file()
    {
        static std::ofstream stream;
        return stream;
    }

    static Log::Sink& hostSink()
    {
        static Log::Sink sink;
        return sink;
    }

    static std::atomic<Format>& format()
    {
        static std::atomic<Format> value{Format::Text};
        return value;
    }

    // The name of the log, which a line of the format `Json` carries, guarded by the mutex of the sink.
    static std::string& name()
    {
        static std::string value = "app";
        return value;
    }

    // The terminal writes the line in the format of the log, while the file and the sink of the host keep the text.
    static void deliver(Level level, std::optional<Level> tag, std::string_view message, const std::string& rendered, bool diagnostic)
    {
        Log::Sink sink;
        {
            std::lock_guard<std::mutex> lock(mutex());
            sink = hostSink();

            std::string json;
            if (format().load(std::memory_order_relaxed) == Format::Json)
            {
                json = JsonLine::render(std::chrono::system_clock::now(), tag, name(), message);
            }

            const std::string& terminal = json.empty() ? rendered : json;
            std::ostream& out = diagnostic ? std::cerr : std::cout;
            out.write(terminal.data(), static_cast<std::streamsize>(terminal.size()));
            out << '\n'
                << std::flush;

            std::ofstream& sinkFile = file();
            if (sinkFile.is_open())
            {
                sinkFile.write(rendered.data(), static_cast<std::streamsize>(rendered.size()));
                sinkFile << '\n'
                         << std::flush;
            }
        }

        if (sink)
        {
            sink(level, rendered);
        }
    }
};

void Log::emit(Level level, std::string_view message)
{
    if (static_cast<int>(level) < StdoutBridge::minLevel().load())
    {
        return;
    }

    std::string rendered;
    rendered += '[';
    rendered += StdoutBridge::levelTag(level);
    rendered += "] ";
    rendered.append(message);

    StdoutBridge::deliver(level, level, message, rendered, level >= Level::Warn);
}

// A printed line carries no tag, so a pipe reads exactly what the script wrote.
void Log::output(std::string_view message)
{
    StdoutBridge::deliver(Level::Info, std::nullopt, message, std::string(message), false);
}

void Log::setSink(Sink sink)
{
    std::lock_guard<std::mutex> lock(StdoutBridge::mutex());
    StdoutBridge::hostSink() = std::move(sink);
}

void Log::setLevel(Level level)
{
    StdoutBridge::minLevel().store(static_cast<int>(level));
}

// A terminal has no platform log to name, so the name only reaches the lines of the format `Json`.
void Log::setName(std::string_view name)
{
    std::lock_guard<std::mutex> lock(StdoutBridge::mutex());
    StdoutBridge::name() = std::string(name);
}

void Log::setFormat(Format format)
{
    StdoutBridge::format().store(format, std::memory_order_relaxed);
}

void Log::addFileSink(std::string_view path, bool rotating)
{
    if (rotating)
    {
        throw std::runtime_error("A rotating log file is not available in this build.");
    }

    // The folders above the file are created the way the file sinks of the other driver create them.
    const std::filesystem::path target(std::u8string(path.begin(), path.end()));
    std::error_code ec;
    if (target.has_parent_path())
    {
        std::filesystem::create_directories(target.parent_path(), ec);
    }

    if (ec)
    {
        throw std::runtime_error("The log file could not be opened: " + ec.message() + ".");
    }

    // Close any previous sink and clear stale error state so a second call reliably reopens.
    std::lock_guard<std::mutex> lock(StdoutBridge::mutex());
    std::ofstream& file = StdoutBridge::file();
    if (file.is_open())
    {
        file.close();
    }

    file.clear();
    file.open(target, std::ios::out | std::ios::app | std::ios::binary);
    if (!file.is_open())
    {
        throw std::runtime_error("The log file could not be opened.");
    }
}

} // namespace varn::log
