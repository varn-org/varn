-- A response whose peer closes cleanly before the length its head declared fails the request, the plain one and the streamed one alike, instead of passing as a whole body.
local async = require("async")
local http = require("http")
local socket = require("socket")

local host = "127.0.0.1"

-- Answers each connection with a head that declares a hundred bytes, sends ten of them and closes.
local function serve(listener)
    for _ = 1, 2 do
        local client = listener:accept():await()
        local request = ""
        while not request:find("\r\n\r\n", 1, true) do
            local chunk = client:receive(4096):await()
            assert(chunk and #chunk > 0, "The request closed before its head was whole.")
            request = request .. chunk
        end

        client:send("HTTP/1.1 200 OK\r\nContent-Length: 100\r\nConnection: close\r\n\r\n0123456789"):await()
        client:close():await()
    end

    listener:close():await()
end

async.run(function()
    local listener = socket.tcp.listen(host, 0):await()
    local base = "http://" .. host .. ":" .. listener.port
    async.spawn(function()
        serve(listener)
    end)

    local answer, err = http.client.request({ url = base .. "/short", timeoutSeconds = 10 }):await()
    assert(answer == nil, "A body shorter than its length must fail the request.")
    assert(tostring(err):find("ended before it was whole", 1, true), "Unexpected failure: " .. tostring(err))

    local pieces = ""
    local streamed
    streamed, err = http.client.stream({ url = base .. "/short", timeoutSeconds = 10 }, function(piece)
        pieces = pieces .. piece
    end):await()
    assert(streamed == nil, "A streamed body shorter than its length must fail the stream.")
    assert(tostring(err):find("ended before it was whole", 1, true), "Unexpected failure: " .. tostring(err))
    assert(pieces == "0123456789", "The bytes that arrived before the end must reach the stream, not " .. pieces .. ".")

    print("The \"http\" client short body tests passed.")
end)
