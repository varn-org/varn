# 🌐 http

An in-process HTTP/1.1 server with a higher-level app framework (routing, middleware, sessions, cookies, WebSockets, SSE, security middleware), an HTTP client, and URL percent-encoding helpers.

```lua
local http = require("http")
http.createServer(function(req, res)
    res:json({ hello = req.query.name or "world" })
end):listen(3000)
```

## Capabilities

| Function | What it does |
|---|---|
| `http.createServer(handler)` | A bare HTTP/1.1 server. The `(req, res)` handler runs once per request. The method `builder:listen(port|options)` starts it, refuses an unknown option by name and answers the listening server. |
| `http.createApp()` | An application with routing, groups, middleware, named routes, constraints, sessions, cookies, body parsing, file responses, WebSockets, and SSE. |
| `server.host` / `server.port` / `server:close(options?)` | The listening server tells its host and the port it bound, port `0` included, and closes at once or once its requests finished, ending its WebSockets with code `1001`. A busy port fails with a message that names it. |
| `app:ws(path, handlers, options?)` | WebSockets with text and binary messages, close codes and reasons both ways, pings and pongs, subprotocols, and the limits `maxMessageBytes`, `maxQueuedBytes` and `pingIntervalMs`. The method `conn:send` resolves once the message left and `conn.bufferedAmount` tells what waits. |
| `ctx:write(data)` / `res:write(data)` | Streams the body as it is written, chunked or framed by a declared `Content-Length`, and resolves once the client took the data, so a handler that awaits it follows its client. |
| `http.urlEncode(text)` | Percent-encodes `text` for a URL. Every byte outside `A-Za-z0-9-_.~` becomes `%XX`. Binary-safe. |
| `http.urlDecode(text)` | Reverses it, turning `%XX` back into bytes and `+` into a space, so it also decodes form data. Binary-safe. |
| `http.cors(opts)` | CORS middleware. The option `origin` may be `"*"` or an allowlist table, with `methods` and `credentials` options. |
| `http.securityHeaders(opts)` | Sets `frameOptions`, `referrerPolicy`, `hsts`, and related security response headers. |
| `http.apiKey(opts)` | Gates routes behind an API key read from a `header`, compared in constant time against `keys`. |
| `http.rateLimit(opts)` | Throttles requests to `max` per `windowMs`, emitting throttle headers and `429` past the cap. Tracks at most `maxClients` distinct addresses so the store stays bounded. |
| `http.csrf(opts)` | Double-submit CSRF protection. Issues a session-bound token and rejects unsafe requests that lack a match. |
| `http.jwtAuth(opts)` | Verifies a `Bearer` token against `secret` and puts the decoded claims on `ctx.state.user`. |
| `http.requireAuth()` | Middleware that answers `401` unless `ctx.state.user` is set by a prior auth step. |
| `http.requireRole(role)` | Middleware that answers `401`/`403` unless the authenticated user carries `role`. |
| `http.jwt.sign(claims, secret, opts?)` | Signs a JWT (HS256) carrying `claims`. The option `opts.expiresIn` sets the `exp` claim. |
| `http.jwt.verify(token, secret, opts?)` | Verifies a JWT and returns its claims, or `nil` and the sentence that says why it was refused, such as a bad signature, an expiry or a tamper. The options `audience`, `issuer` and `leeway` add their checks. |
| `http.client.request(options)` | Sends a request from one options table (`url`, `method`, `headers`, `body`, `query`, `json`, …) and resolves to a response. |
| `http.client.get(url, options?)` | Convenience GET. Resolves to a response with `status`, `ok`, `headers`, `body`, and `json()`. |
| `http.client.post(url, options?)` | Convenience POST. The `json` option serializes the body and sets `Content-Type: application/json`. |
| `http.client.requestRaw(options)` | Low-level call resolving to a `{ status, headers, body }` table that the higher-level helpers wrap with `ok` and `json()`. |
| `http.client.stream(opts, onChunk)` | Streams a response body, invoking `onChunk` per chunk and the optional `opts.onResponse(status, headers)` once the head arrives. |
| `http.client.download(options)` | Writes the body to the file of `options.path` as it arrives, through a partial file that becomes the file only once the body is whole and goes on a failure or a cancellation, with `onProgress(received, total)` and a `resume` that continues a partial file with `Range` and `If-Range`. |
| `http.client.open(options)` | Resolves to the response once its head arrives, whose `response:read()` resolves to each chunk of the body in turn and `nil` at its end, while the chunks it has not read hold the transport back. |
| `http.client.controller()` | A controller whose `cancel()` cancels every request that names it in its option `controller`, and that cancels them as a to-be-closed variable when its scope or its task ends. |
| `bodyFile = path` | An option of every client function that streams the request body from a file instead of holding it in memory. |
| `varn::http::client::HttpClient` | The C++ client the functions above are built on, which runs on a scheduler of the runtime without Lua, `varn-runtime`. It streams the head and each piece of the body to callbacks on the loop thread, or to a `BodySink` on the thread of the transport, with one deadline, cancellation from any thread, progress, a size limit, chunks a caller releases once it consumed them, typed errors and an `HttpClientInterceptor` that sees every request before it leaves. |
| `varn::http::ReactorHttpServer` | The C++ server that `http.createServer` and `http.app` are built on, which runs on a scheduler of the runtime without Lua, `varn-runtime`, with a handler of requests and a handler of WebSockets on the loop thread. |

## Availability

The **server** and **WebSockets** are native-only on every desktop and mobile platform — a browser page cannot host a listener, so they are unavailable in wasm. The **client** works everywhere, including the browser, where it runs over the host's `fetch` and streams the body as it arrives. The **URL encode/decode** helpers work in every build, browser included. See the [platform matrix](../../docs/platform-availability.md).

## Reference and tests

- Full reference: [docs/lua-api/http.md](../../docs/lua-api/http.md)
- Tests run in CI on Linux, macOS, and Windows: [lua/tests/](lua/tests/)
