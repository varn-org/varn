-- The failure of a request names what happened in its code, and a request that the application itself cancelled reaches the failure handler with the code "cancelled", so a host tells it apart from an error.
local async = require("async")
local http = require("http")
local socket = require("socket")

local app = http.createApp()

app:get("/large", function(ctx)
    ctx:text(string.rep("x", 1000))
end)

app:get("/slow", function(ctx)
    async.sleep(1500):await()
    ctx:text("late")
end)

app:get("/moved", function(ctx)
    ctx:redirect("/large")
end)

local base = "http://127.0.0.1:" .. app:listen({ host = "127.0.0.1", port = 0 }).port

local function code(promise)
    local _, err, failure = promise:await()
    assert(failure == nil or failure.message == err, "The failure should carry the message of the rejection.")
    return failure and failure.code
end

async.run(function()
    local unheard = {}
    async.onFailure(function(err, _, _, kind, failure)
        -- Only the rejections that this test causes belong here, and any other failure, such as a failed assertion of the test, fails it.
        if kind ~= "rejection" then
            error(err, 0)
        end

        unheard[#unheard + 1] = kind .. " " .. tostring(failure.code) .. " " .. tostring(err)
    end)

    -- A port that nothing listens on any more.
    local closed = socket.tcp.listen("127.0.0.1", 0):await()
    local nowhere = "http://127.0.0.1:" .. closed.port .. "/"
    closed:close():await()

    local options = {
        offline = { url = nowhere },
        timeout = { url = base .. "/slow", timeoutSeconds = 0.2 },
        tooLarge = { url = base .. "/large", maxResponseBytes = 10 },
        redirect = { url = base .. "/moved", redirect = "error" },
        invalid = { url = "ftp://127.0.0.1/file" },
    }
    for expected, request in pairs(options) do
        for _, call in ipairs({ "request", "open" }) do
            -- The size of an opened response is bounded as its body arrives, so its head opens it first.
            if call == "request" or expected ~= "tooLarge" then
                local found = code(http.client[call](request))
                assert(found == expected, 'The call "' .. call .. '" should fail with "' .. expected .. '", not: ' .. tostring(found))
            end
        end
    end

    -- Two requests that nobody awaits, one alone and one inside a combinator, are cancelled by the application.
    local controller = http.client.controller()
    http.client.request({ url = base .. "/slow", controller = controller })
    async.all({ http.client.request({ url = base .. "/slow", controller = controller }) })
    async.sleep(50):await()
    controller:cancel()
    for _ = 1, 100 do
        if #unheard == 2 then
            break
        end

        async.sleep(50):await()
    end
    assert(#unheard == 2, "Both cancelled requests should reach the failure handler, not " .. #unheard .. ".")
    for _, report in ipairs(unheard) do
        assert(report == "rejection cancelled The request was cancelled.", "A cancelled request should be reported with its code, not: " .. report)
    end

    async.onFailure(nil)
    print("The \"http\" client failure code tests passed.")
end)
