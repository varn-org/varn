# 📝 log

Leveled logging with structured fields and optional file sinks — backed by spdlog.

```lua
local log = require("log")
log.info("request done", { method = "GET", status = 200, ms = 12 })
```

## Capabilities

| Function | What it does |
|---|---|
| `log.debug(...)` | Write one line at the debug level. Values are `tostring`'d and tab-joined like `print`. |
| `log.info(...)` | Write one line at the info level. |
| `log.warn(...)` | Write one line at the warn level. |
| `log.error(...)` | Write one line at the error level. |
| structured fields | A trailing table argument is appended as space-separated `key=value` pairs instead of printed inline. |
| `log.setLevel(level)` | Set the runtime minimum level (`"debug"`, `"info"`, `"warn"`, `"error"`). Lower lines are dropped, an unknown level raises. |
| `log.setFormat(format)` | Write the lines of the platform log as text (`"text"`, the default) or as one JSON object per line (`"json"`) with the time, the level, the name of the log and the message. Files keep the text. |
| `log.toFile(path[, rotating])` | Add a file sink alongside `stdout`. A truthy `rotating` rotates at 5 MB keeping 5 files, otherwise appends. A file that cannot be opened raises an error with the reason. |

## Reference and tests

- Full reference: [docs/lua-api/log.md](../../docs/lua-api/log.md)
- Tests run in CI on Linux, macOS, and Windows: [lua/tests/](lua/tests/)
