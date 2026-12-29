-- The failure of a socket names what happened in its code: "cancelled" for a close of the application itself, which no handler shows as an error, "closed" for a peer that left, and the codes of a connection that never opened.
local async = require("async")
local socket = require("socket")

local host = "127.0.0.1"

async.run(function()
    -- The calls that wait when the application closes their socket or listener, and the ones after it, end by its own decision.
    local listener = socket.tcp.listen(host, 0):await()
    local conn = socket.tcp.connect(host, listener.port):await()
    local peer = listener:accept():await()
    local accept = listener:accept()
    local receive = peer:receive()
    peer:close():await()
    for name, promise in pairs({ receive = receive, send = peer:send("late"), setNoDelay = peer:setNoDelay(true) }) do
        local _, err, failure = promise:await()
        assert(failure and failure.code == "cancelled" and failure.message == err, 'The call "' .. name .. '" on a socket the application closed should be cancelled, not: ' .. tostring(failure and failure.code))
    end

    -- The peer left, so the sends of the other side fail with a close that the application did not make.
    local lost
    for _ = 1, 200 do
        local _, _, failure = conn:send("into the void"):await()
        if failure then
            lost = failure
            break
        end

        async.sleep(5):await()
    end
    assert(lost and lost.code == "closed", 'A send to a peer that left should fail with "closed", not: ' .. tostring(lost and lost.code))
    conn:close():await()

    -- A second listener on the port of the first is told apart from every other failure.
    local _, _, busy = socket.tcp.listen(host, listener.port):await()
    assert(busy and busy.code == "addressInUse", 'A busy port should fail with "addressInUse", not: ' .. tostring(busy and busy.code))

    local port = listener.port
    listener:close():await()
    local _, _, stopped = accept:await()
    assert(stopped and stopped.code == "cancelled", 'An accept of a listener the application closed should be cancelled, not: ' .. tostring(stopped and stopped.code))

    -- Nothing listens on the port any more, so the connect never reaches a server.
    local _, _, refused = socket.tcp.connect(host, port):await()
    assert(refused and refused.code == "offline", 'A refused connection should fail with "offline", not: ' .. tostring(refused and refused.code))

    print("The \"socket\" failure code tests passed.")
end)
