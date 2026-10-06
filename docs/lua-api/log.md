# 📝 log

Leveled logging. The functions `log.debug(...)`, `log.info(...)`, `log.warn(...)`, and `log.error(...)` each take any number of values, like `print`: they are converted with `tostring`, joined by tabs, and written as one line with the level tag.

## Structured fields

A trailing table argument is treated as structured fields and appended to the line as space-separated `key=value` pairs instead of being printed inline.

```lua
local log = require("log")

-- Renders: request done method=GET status=200 ms=12
log.info("request done", { method = "GET", status = 200, ms = 12 })
```

## `log.setLevel(level)`

Sets the runtime minimum level. The argument `level` is one of `"debug"`, `"info"`, `"warn"`, or `"error"`. Messages below the configured level are dropped. An unknown level raises an error.

```lua
log.setLevel("warn")
log.info("dropped")     -- Below the floor, never written
log.warn("kept")        -- Written
```

## `log.setFormat(format)`

Sets how the platform log writes each line, such as the terminal. The argument `format` is `"text"`, the default, or `"json"`, which writes every line as one JSON object, so a collector of logs, such as the one of a container platform, reads each field without parsing text. A record holds `time`, the time in UTC as RFC 3339 with milliseconds, `level`, `name`, the name of the log, and `message`, and a line that `print` wrote holds no `level`. Bytes of a message that are not UTF-8 become the replacement character `U+FFFD`. The files of `log.toFile` and the console of an embedding host keep the text form. An unknown format raises an error.

```lua
log.setFormat("json")
-- Writes: {"time":"2026-01-02T10:00:00.123Z","level":"info","name":"app","message":"Ready"}
log.info("Ready")
```

## `log.toFile(path[, rotating])`

Adds a file sink so logs are also written to `path` while keeping `stdout`. When `rotating` is truthy the file rotates at five megabytes keeping five files. Otherwise the file is appended to. The folders above `path` are created when they are missing. A file that cannot be opened raises an error that gives the reason, such as `The log file could not be opened: ...`. A build with the `stdout` log driver writes no rotating file, so it refuses a truthy `rotating`.

```lua
log.toFile("varn.log")          -- Append to a single file
log.toFile("varn.log", true)    -- Rotate at 5 MB, keep 5 files
```

## Examples

### Config

```lua
-- Configures the logger level adds a file sink and logs structured fields.
local log = require("log")

-- Drop anything below info for this run.
log.setLevel("info")

-- This line is below the floor so it is dropped.
log.debug("starting up")

-- Also write every line to a file alongside stdout.
log.toFile("varn.log")

-- A trailing table becomes space-separated key=value fields.
log.info("request done", { method = "GET", path = "/health", status = 200, ms = 12 })
log.warn("slow response", { path = "/report", ms = 850 })
log.error("request failed", { path = "/order", status = 500 })

print("log config example emitted (see varn.log)")
```

### Debug

```lua
-- Emits a single line at the debug level.
local log = require("log")

log.debug("debug example", "value", 1)
print("log debug example ok")
```

### Error

```lua
-- Emits a single line at the error level.
local log = require("log")

log.error("error example", "value", 4)
print("log error example ok")
```

### Info

```lua
-- Emits a single line at the info level.
local log = require("log")

log.info("info example", "value", 2)
print("log info example ok")
```

### Levels

```lua
-- Prints one line at each severity level.
local log = require("log")

log.debug("debug", "line", 1)
log.info("info", "line", 2)
log.warn("warn", "line", 3)
log.error("error", "line", 4)
print("log levels emitted (check sink: spdlog/stdout/dummy per build)")
```

### Setting the level

```lua
-- Raises the minimum level so lines below the floor are dropped.
local log = require("log")

log.setLevel("warn")
log.info("dropped")
log.warn("kept")
print("log set_level example ok")
```

### Structured

```lua
-- A trailing table is appended as space-separated key=value fields.
local log = require("log")

log.info("request done", { method = "GET", status = 200, ms = 12 })
print("log structured example ok")
```

### Rotating file sink

```lua
-- Adds a rotating file sink that rolls at 5 MB keeping 5 files.
local log = require("log")

log.toFile("varn-rotating.log", true)
log.info("rotating sink configured")
print("log to_file_rotating example ok")
```

### Warn

```lua
-- Emits a single line at the warn level.
local log = require("log")

log.warn("warn example", "value", 3)
print("log warn example ok")
```
## Under the hood

The default sink uses spdlog, and the logging backend is selected at build time. The function `setLevel` maps to spdlog's level filtering and `toFile` to its `basic_file_sink`/`rotating_file_sink`. Messages are passed to spdlog as an argument, not as a format string, so `%`- and `{}`-style content in a message is logged verbatim and never interpreted. A record is written as its time, its level in brackets and the message, such as `[2026-01-02 10:00:00.123] [info] Ready`, without the name of a logger. On Android every line goes to logcat and on iOS, iPadOS, tvOS and Mac Catalyst to the unified log, whose subsystem is the bundle identifier of the app, and both name the log `app` unless an embedding host names it with the C++ function `varn::log::Log::setName`. The C++ function `varn::log::Log::setFormat` chooses the format of `log.setFormat`, with `varn::log::Format::Json` for JSON lines, whose `name` is the name of the log on every target.
