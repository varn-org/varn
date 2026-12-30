#include "HttpText.h"
#include "varn/http/HttpTypes.h"
#include "varn/http/drivers/reactor/ReactorHttpServer.h"
#include "varn/runtime/Scheduler.h"

#include <Poco/Net/SocketAddress.h>
#include <Poco/Net/StreamSocket.h>
#include <Poco/Timespan.h>

#include <gtest/gtest.h>

#if !defined(_WIN32)
#include <unistd.h>
#endif

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace varn::http
{

namespace
{

// Drives a server on the loop of a scheduler, with no Lua linked, from the test thread while a blocking client talks to it from another thread.
class HttpServerTest : public ::testing::Test
{
protected:
    struct Frame
    {
        int opcode = -1;
        std::string payload;
    };

    // Records what the connection of a WebSocket test reported, all of it on the loop thread.
    struct WsRecord
    {
        std::shared_ptr<WebSocketConnection> conn;
        std::vector<std::pair<std::string, bool>> messages;
        std::vector<std::string> pongs;
        int closeCode = 0;
        std::string closeReason;
        bool closed = false;
    };

    static HttpServerOptions localOptions()
    {
        HttpServerOptions options;
        options.host = "127.0.0.1";
        options.port = 0;
        return options;
    }

    bool pumpUntil(const std::function<bool()>& condition, std::chrono::milliseconds limit = std::chrono::seconds(10))
    {
        const auto end = std::chrono::steady_clock::now() + limit;
        while (!condition())
        {
            if (std::chrono::steady_clock::now() >= end)
            {
                return false;
            }

            scheduler.poll();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }

        return true;
    }

    template <typename T>
    bool pumpFor(std::future<T>& future, std::chrono::milliseconds limit = std::chrono::seconds(10))
    {
        // clang-format off
        return pumpUntil([&future]
        {
            return future.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready;
        }, limit);
        // clang-format on
    }

    void idle(std::chrono::milliseconds length)
    {
        // clang-format off
        pumpUntil([] { return false; }, length);
        // clang-format on
    }

    static Poco::Net::StreamSocket connect(int port)
    {
        Poco::Net::StreamSocket socket(Poco::Net::SocketAddress("127.0.0.1", static_cast<Poco::UInt16>(port)));
        socket.setReceiveTimeout(Poco::Timespan(10, 0));
        return socket;
    }

    // Sends the bytes and reads until the head of an answer arrived, or until the server closed when asked to.
    static std::string exchange(Poco::Net::StreamSocket& socket, const std::string& bytes, bool untilClosed)
    {
        socket.sendBytes(bytes.data(), static_cast<int>(bytes.size()));

        std::string answer;
        char buffer[65536];
        while (untilClosed || answer.find("\r\n\r\n") == std::string::npos)
        {
            const int received = socket.receiveBytes(buffer, sizeof(buffer));
            if (received <= 0)
            {
                break;
            }

            answer.append(buffer, static_cast<std::size_t>(received));
        }

        return answer;
    }

    // Reads until the text arrived, keeping what came with it, and answers false once the server closed first.
    static bool readUntil(Poco::Net::StreamSocket& socket, std::string& buffer, const std::string& text)
    {
        char chunk[65536];
        while (buffer.find(text) == std::string::npos)
        {
            const int received = socket.receiveBytes(chunk, sizeof(chunk));
            if (received <= 0)
            {
                return false;
            }

            buffer.append(chunk, static_cast<std::size_t>(received));
        }

        return true;
    }

    static void sendText(Poco::Net::StreamSocket& socket, const std::string& text)
    {
        socket.sendBytes(text.data(), static_cast<int>(text.size()));
    }

    static std::size_t count(const std::string& text, const std::string& part)
    {
        std::size_t found = 0;
        for (std::size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + part.size()))
        {
            ++found;
        }

        return found;
    }

    static std::string get(int port, const std::string& path)
    {
        Poco::Net::StreamSocket socket = connect(port);
        return exchange(socket, "GET " + path + " HTTP/1.1\r\nHost: test\r\nConnection: close\r\n\r\n", true);
    }

    // Builds a client frame masked with a zero key, which leaves the payload as it is.
    static std::string clientFrame(int opcode, const std::string& payload)
    {
        std::string frame;
        frame.push_back(static_cast<char>(0x80 | opcode));
        if (payload.size() < 126)
        {
            frame.push_back(static_cast<char>(0x80 | payload.size()));
        }
        else
        {
            frame.push_back(static_cast<char>(0x80 | 126));
            frame.push_back(static_cast<char>((payload.size() >> 8) & 0xFF));
            frame.push_back(static_cast<char>(payload.size() & 0xFF));
        }

        frame.append(4, '\0');
        frame += payload;
        return frame;
    }

    static void sendFrame(Poco::Net::StreamSocket& socket, int opcode, const std::string& payload)
    {
        const std::string frame = clientFrame(opcode, payload);
        socket.sendBytes(frame.data(), static_cast<int>(frame.size()));
    }

    static bool readExactly(Poco::Net::StreamSocket& socket, std::string& buffer, std::size_t size)
    {
        char chunk[65536];
        while (buffer.size() < size)
        {
            const int received = socket.receiveBytes(chunk, sizeof(chunk));
            if (received <= 0)
            {
                return false;
            }

            buffer.append(chunk, static_cast<std::size_t>(received));
        }

        return true;
    }

    // Reads one server frame, keeping what follows it in the buffer, and answers an opcode of -1 once the server closed.
    static Frame readFrame(Poco::Net::StreamSocket& socket, std::string& buffer)
    {
        if (!readExactly(socket, buffer, 2))
        {
            return {};
        }

        std::size_t length = static_cast<unsigned char>(buffer[1]) & 0x7F;
        std::size_t offset = 2;
        if (length == 126)
        {
            if (!readExactly(socket, buffer, 4))
            {
                return {};
            }

            length = (static_cast<std::size_t>(static_cast<unsigned char>(buffer[2])) << 8) | static_cast<unsigned char>(buffer[3]);
            offset = 4;
        }
        else if (length == 127)
        {
            if (!readExactly(socket, buffer, 10))
            {
                return {};
            }

            length = 0;
            for (std::size_t i = 2; i < 10; ++i)
            {
                length = (length << 8) | static_cast<unsigned char>(buffer[i]);
            }

            offset = 10;
        }

        if (!readExactly(socket, buffer, offset + length))
        {
            return {};
        }

        Frame frame{static_cast<unsigned char>(buffer[0]) & 0x0F, buffer.substr(offset, length)};
        buffer.erase(0, offset + length);
        return frame;
    }

    static int closeCode(const Frame& frame)
    {
        return (static_cast<unsigned char>(frame.payload[0]) << 8) | static_cast<unsigned char>(frame.payload[1]);
    }

    // Opens a WebSocket and leaves in the buffer what followed the head of the answer.
    static Poco::Net::StreamSocket openWebSocket(int port, std::string& buffer)
    {
        Poco::Net::StreamSocket socket = connect(port);
        const std::string head = exchange(socket, "GET /ws HTTP/1.1\r\nHost: test\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n", false);
        if (head.find(" 101 ") == std::string::npos)
        {
            throw std::runtime_error("The handshake did not switch protocols.");
        }

        buffer = head.substr(head.find("\r\n\r\n") + 4);
        return socket;
    }

    // Starts a server whose WebSocket route accepts with the options and records what its connection reports.
    std::unique_ptr<ReactorHttpServer> webSocketServer(WebSocketOptions settings, const std::shared_ptr<WsRecord>& record)
    {
        // clang-format off
        // The callbacks reach the record weakly, since the record holds the connection and the connection holds its callbacks.
        std::weak_ptr<WsRecord> weak = record;
        auto onWebSocket = [settings, weak](const HttpRequest&, std::shared_ptr<WebSocketConnection> conn)
        {
            if (auto owner = weak.lock())
            {
                owner->conn = conn;
            }

            conn->accept(settings);
            conn->onMessage([weak](const std::string& message, bool binary)
            {
                if (auto owner = weak.lock())
                {
                    owner->messages.emplace_back(message, binary);
                }
            });
            conn->onPong([weak](const std::string& payload)
            {
                if (auto owner = weak.lock())
                {
                    owner->pongs.push_back(payload);
                }
            });
            conn->onClose([weak](int code, const std::string& reason)
            {
                if (auto owner = weak.lock())
                {
                    owner->closed = true;
                    owner->closeCode = code;
                    owner->closeReason = reason;
                }
            });
        };
        // clang-format on

        auto server = std::make_unique<ReactorHttpServer>(scheduler, localOptions(), HttpHandler{}, std::move(onWebSocket));
        server->start();
        return server;
    }

    // A folder of its own under the temporary folder of the system, removed with the test.
    struct ScratchFolder
    {
        ScratchFolder()
            : path(std::filesystem::temp_directory_path() / ("varn-http-server-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())))
        {
            std::filesystem::create_directories(path);
        }

        ~ScratchFolder()
        {
            std::error_code ignored;
            std::filesystem::permissions(path, std::filesystem::perms::owner_all, std::filesystem::perm_options::add, ignored);
            for (const auto& entry : std::filesystem::directory_iterator(path, ignored))
            {
                std::filesystem::permissions(entry.path(), std::filesystem::perms::owner_all, std::filesystem::perm_options::add, ignored);
            }

            std::filesystem::remove_all(path, ignored);
        }

        void write(const std::string& name, const std::string& text) const
        {
            std::ofstream(path / name, std::ios::binary) << text;
        }

        std::filesystem::path path;
    };

    // Requests a path from a server of static files, with the headers given, and answers the whole answer.
    static std::string getWith(int port, const std::string& path, const std::string& headers)
    {
        Poco::Net::StreamSocket socket = connect(port);
        return exchange(socket, "GET " + path + " HTTP/1.1\r\nHost: test\r\n" + headers + "Connection: close\r\n\r\n", true);
    }

    std::unique_ptr<ReactorHttpServer> staticServer(const std::filesystem::path& folder, bool listing)
    {
        HttpServerOptions options = localOptions();
        options.servePublic = true;
        options.publicDir = folder.string();
        options.directoryListing = listing;
        auto server = std::make_unique<ReactorHttpServer>(scheduler, options, HttpHandler{});
        server->start();
        return server;
    }

    varn::runtime::Scheduler scheduler;
};

} // namespace

TEST_F(HttpServerTest, BindsPortZeroAndTellsTheBoundPort)
{
    // clang-format off
    ReactorHttpServer server(scheduler, localOptions(), [](HttpRequest, std::shared_ptr<HttpResponse> response)
    {
        response->end("bound");
    });
    // clang-format on
    server.start();
    ASSERT_GT(server.port(), 0);
    EXPECT_EQ(server.host(), "127.0.0.1");

    const int port = server.port();
    auto answer = std::async(std::launch::async, [port]
                             { return get(port, "/"); });
    ASSERT_TRUE(pumpFor(answer));
    EXPECT_NE(answer.get().find("\r\n\r\nbound"), std::string::npos);
}

TEST_F(HttpServerTest, RefusesABusyPortWithAMessageThatNamesIt)
{
    ReactorHttpServer first(scheduler, localOptions(), HttpHandler{});
    first.start();

    HttpServerOptions taken = localOptions();
    taken.port = first.port();
    ReactorHttpServer second(scheduler, taken, HttpHandler{});
    try
    {
        second.start();
        FAIL() << "A second server on a busy port must fail.";
    }
    catch (const std::runtime_error& error)
    {
        EXPECT_NE(std::string(error.what()).find("The address 127.0.0.1:" + std::to_string(first.port()) + " is already in use."), std::string::npos) << error.what();
    }
}

TEST_F(HttpServerTest, SharesAPortWhenBothServersAskTo)
{
    HttpServerOptions shared = localOptions();
    shared.reusePort = true;
    ReactorHttpServer first(scheduler, shared, HttpHandler{});
    first.start();

    shared.port = first.port();
    ReactorHttpServer second(scheduler, shared, HttpHandler{});
    EXPECT_NO_THROW(second.start());
    EXPECT_EQ(second.port(), first.port());
}

TEST_F(HttpServerTest, AnswersGatewayTimeoutPastTheRequestDeadline)
{
    HttpServerOptions options = localOptions();
    options.requestTimeoutMs = 100;
    std::shared_ptr<HttpResponse> held;
    // clang-format off
    ReactorHttpServer server(scheduler, options, [&held](HttpRequest, std::shared_ptr<HttpResponse> response)
    {
        held = std::move(response);
    });
    // clang-format on
    server.start();

    const int port = server.port();
    auto answer = std::async(std::launch::async, [port]
                             { return get(port, "/"); });
    ASSERT_TRUE(pumpFor(answer));
    EXPECT_EQ(answer.get().rfind("HTTP/1.1 504", 0), 0u);

    // The handler that answers late finds its response ended.
    ASSERT_TRUE(held);
    EXPECT_TRUE(held->ended());
    held->end("late");
}

TEST_F(HttpServerTest, AnswersPayloadTooLargeFromTheHeadAndLetsTheClientGo)
{
    HttpServerOptions options = localOptions();
    options.maxRequestBodyBytes = 1024;
    bool handled = false;
    // clang-format off
    ReactorHttpServer server(scheduler, options, [&handled](HttpRequest, std::shared_ptr<HttpResponse> response)
    {
        handled = true;
        response->end("read");
    });
    // clang-format on
    server.start();

    const int port = server.port();
    // clang-format off
    auto answer = std::async(std::launch::async, [port]
    {
        Poco::Net::StreamSocket socket = connect(port);
        const auto started = std::chrono::steady_clock::now();
        std::string text = exchange(socket, "POST / HTTP/1.1\r\nHost: test\r\nContent-Length: 104857600\r\n\r\n", true);
        const auto waited = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started);
        return std::make_pair(text, waited);
    });
    // clang-format on
    ASSERT_TRUE(pumpFor(answer));

    const auto [text, waited] = answer.get();
    EXPECT_EQ(text.rfind("HTTP/1.1 413", 0), 0u) << text;
    EXPECT_NE(text.find("Connection: close"), std::string::npos);
    EXPECT_LT(waited.count(), 5000);
    EXPECT_FALSE(handled);
}

TEST_F(HttpServerTest, GracefulCloseWaitsForTheRequestInFlight)
{
    std::shared_ptr<HttpResponse> held;
    // clang-format off
    ReactorHttpServer server(scheduler, localOptions(), [&held](HttpRequest, std::shared_ptr<HttpResponse> response)
    {
        held = std::move(response);
    });
    // clang-format on
    server.start();

    const int port = server.port();
    auto answer = std::async(std::launch::async, [port]
                             { return get(port, "/"); });
    ASSERT_TRUE(pumpUntil([&held]
                          { return held != nullptr; }));

    bool closed = false;
    server.close(true, 5000, [&closed]
                 { closed = true; });
    idle(std::chrono::milliseconds(100));
    EXPECT_FALSE(closed);

    held->end("finished");
    ASSERT_TRUE(pumpUntil([&closed]
                          { return closed; }));
    ASSERT_TRUE(pumpFor(answer));
    EXPECT_NE(answer.get().find("\r\n\r\nfinished"), std::string::npos);

    // clang-format off
    auto refused = std::async(std::launch::async, [port]
    {
        try
        {
            connect(port);
            return false;
        }
        catch (const Poco::Exception&)
        {
            return true;
        }
    });
    // clang-format on
    ASSERT_TRUE(pumpFor(refused));
    EXPECT_TRUE(refused.get());
}

TEST_F(HttpServerTest, CloseWithoutGraceDropsTheRequestInFlight)
{
    std::shared_ptr<HttpResponse> held;
    // clang-format off
    ReactorHttpServer server(scheduler, localOptions(), [&held](HttpRequest, std::shared_ptr<HttpResponse> response)
    {
        held = std::move(response);
    });
    // clang-format on
    server.start();

    const int port = server.port();
    auto answer = std::async(std::launch::async, [port]
                             { return get(port, "/"); });
    ASSERT_TRUE(pumpUntil([&held]
                          { return held != nullptr; }));

    bool closed = false;
    server.close(false, 5000, [&closed]
                 { closed = true; });
    ASSERT_TRUE(pumpUntil([&closed]
                          { return closed; }, std::chrono::seconds(1)));
    ASSERT_TRUE(pumpFor(answer));
    EXPECT_EQ(answer.get(), "");
}

TEST_F(HttpServerTest, GracefulCloseEndsAtItsDeadline)
{
    std::shared_ptr<HttpResponse> held;
    // clang-format off
    ReactorHttpServer server(scheduler, localOptions(), [&held](HttpRequest, std::shared_ptr<HttpResponse> response)
    {
        held = std::move(response);
    });
    // clang-format on
    server.start();

    const int port = server.port();
    auto answer = std::async(std::launch::async, [port]
                             { return get(port, "/"); });
    ASSERT_TRUE(pumpUntil([&held]
                          { return held != nullptr; }));

    bool closed = false;
    const auto started = std::chrono::steady_clock::now();
    server.close(true, 100, [&closed]
                 { closed = true; });
    ASSERT_TRUE(pumpUntil([&closed]
                          { return closed; }, std::chrono::seconds(3)));
    EXPECT_GE(std::chrono::steady_clock::now() - started, std::chrono::milliseconds(90));
    ASSERT_TRUE(pumpFor(answer));
}

TEST_F(HttpServerTest, CloseSaysGoingAwayToEveryWebSocket)
{
    auto record = std::make_shared<WsRecord>();
    auto server = webSocketServer({}, record);

    const int port = server->port();
    // clang-format off
    auto frame = std::async(std::launch::async, [port]
    {
        std::string buffer;
        Poco::Net::StreamSocket socket = openWebSocket(port, buffer);
        return readFrame(socket, buffer);
    });
    // clang-format on
    ASSERT_TRUE(pumpUntil([&record]
                          { return record->conn != nullptr; }));

    bool closed = false;
    server->close(false, 5000, [&closed]
                  { closed = true; });
    ASSERT_TRUE(pumpUntil([&closed]
                          { return closed; }));
    ASSERT_TRUE(pumpFor(frame));

    const Frame goodbye = frame.get();
    ASSERT_EQ(goodbye.opcode, 0x8);
    EXPECT_EQ(closeCode(goodbye), 1001);
    EXPECT_TRUE(record->closed);
    EXPECT_EQ(record->closeCode, 1001);
}

TEST_F(HttpServerTest, WebSocketKeepsBinaryMessagesBinary)
{
    auto record = std::make_shared<WsRecord>();
    auto server = webSocketServer({}, record);

    const int port = server->port();
    const std::string bytes("\x00\x01\xFF", 3);
    std::promise<Frame> echoed;
    auto echo = echoed.get_future();
    std::promise<void> sent;
    auto ready = sent.get_future().share();
    // clang-format off
    std::thread client([port, bytes, &echoed, ready]
    {
        std::string buffer;
        Poco::Net::StreamSocket socket = openWebSocket(port, buffer);
        sendFrame(socket, 0x2, bytes);
        ready.wait();
        echoed.set_value(readFrame(socket, buffer));
    });
    // clang-format on

    ASSERT_TRUE(pumpUntil([&record]
                          { return !record->messages.empty(); }));
    EXPECT_EQ(record->messages[0].first, bytes);
    EXPECT_TRUE(record->messages[0].second);

    bool delivered = false;
    record->conn->send(std::make_shared<const std::string>(record->messages[0].first), true, [&delivered](bool done)
                       { delivered = done; });
    sent.set_value();
    ASSERT_TRUE(pumpFor(echo));
    client.join();

    const Frame frame = echo.get();
    EXPECT_EQ(frame.opcode, 0x2);
    EXPECT_EQ(frame.payload, bytes);
    ASSERT_TRUE(pumpUntil([&delivered]
                          { return delivered; }));
}

TEST_F(HttpServerTest, WebSocketClosesTextThatIsNotUtf8With1007)
{
    auto record = std::make_shared<WsRecord>();
    auto server = webSocketServer({}, record);

    const int port = server->port();
    // clang-format off
    auto frame = std::async(std::launch::async, [port]
    {
        std::string buffer;
        Poco::Net::StreamSocket socket = openWebSocket(port, buffer);
        sendFrame(socket, 0x1, "\xC3\x28");
        return readFrame(socket, buffer);
    });
    // clang-format on
    ASSERT_TRUE(pumpFor(frame));

    const Frame goodbye = frame.get();
    ASSERT_EQ(goodbye.opcode, 0x8);
    EXPECT_EQ(closeCode(goodbye), 1007);
    ASSERT_TRUE(pumpUntil([&record]
                          { return record->closed; }));
    EXPECT_EQ(record->closeCode, 1007);
    EXPECT_TRUE(record->messages.empty());
}

TEST_F(HttpServerTest, WebSocketReportsTheCloseOfThePeerWithItsCodeAndReason)
{
    auto record = std::make_shared<WsRecord>();
    auto server = webSocketServer({}, record);

    const int port = server->port();
    // clang-format off
    auto frame = std::async(std::launch::async, [port]
    {
        std::string buffer;
        Poco::Net::StreamSocket socket = openWebSocket(port, buffer);
        sendFrame(socket, 0x8, std::string("\x0F\xA2", 2) + "later");
        return readFrame(socket, buffer);
    });
    // clang-format on
    ASSERT_TRUE(pumpFor(frame));

    const Frame answer = frame.get();
    ASSERT_EQ(answer.opcode, 0x8);
    EXPECT_EQ(closeCode(answer), 4002);
    ASSERT_TRUE(pumpUntil([&record]
                          { return record->closed; }));
    EXPECT_EQ(record->closeCode, 4002);
    EXPECT_EQ(record->closeReason, "later");
}

TEST_F(HttpServerTest, WebSocketClosesWithTheCodeAndReasonTheServerChose)
{
    auto record = std::make_shared<WsRecord>();
    auto server = webSocketServer({}, record);

    const int port = server->port();
    // clang-format off
    auto frame = std::async(std::launch::async, [port]
    {
        std::string buffer;
        Poco::Net::StreamSocket socket = openWebSocket(port, buffer);
        return readFrame(socket, buffer);
    });
    // clang-format on
    ASSERT_TRUE(pumpUntil([&record]
                          { return record->conn != nullptr; }));
    record->conn->close(4000, "done");
    ASSERT_TRUE(pumpFor(frame));

    const Frame goodbye = frame.get();
    ASSERT_EQ(goodbye.opcode, 0x8);
    EXPECT_EQ(closeCode(goodbye), 4000);
    EXPECT_EQ(goodbye.payload.substr(2), "done");
    ASSERT_TRUE(pumpUntil([&record]
                          { return record->closed; }));
    EXPECT_EQ(record->closeCode, 4000);
    EXPECT_EQ(record->closeReason, "done");
}

// A client that has not heard the close goes on sending, and a server that closed its socket on those bytes would answer them with a reset, which takes the close from a client on Windows.
TEST_F(HttpServerTest, WebSocketCloseReachesAClientThatStillSends)
{
    struct End
    {
        Frame goodbye;
        bool clean = false;
    };

    auto record = std::make_shared<WsRecord>();
    auto server = webSocketServer({}, record);

    const int port = server->port();
    std::promise<void> closes;
    // clang-format off
    auto heard = std::async(std::launch::async, [port, told = closes.get_future()]() mutable
    {
        std::string buffer;
        Poco::Net::StreamSocket socket = openWebSocket(port, buffer);
        told.wait();
        for (int i = 0; i < 20; ++i)
        {
            sendText(socket, "move");
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }

        End end;
        end.goodbye = readFrame(socket, buffer);
        char rest = 0;
        end.clean = socket.receiveBytes(&rest, 1) == 0;
        return end;
    });
    // clang-format on
    ASSERT_TRUE(pumpUntil([&record]
                          { return record->conn != nullptr; }));
    record->conn->close(4000, "full");
    ASSERT_TRUE(pumpUntil([&record]
                          { return record->closed; }));
    closes.set_value();
    ASSERT_TRUE(pumpFor(heard));

    const End end = heard.get();
    ASSERT_EQ(end.goodbye.opcode, 0x8);
    EXPECT_EQ(closeCode(end.goodbye), 4000);
    EXPECT_EQ(end.goodbye.payload.substr(2), "full");
    EXPECT_TRUE(end.clean);
}

TEST_F(HttpServerTest, AnAnswerThatEndsTheConnectionReachesAClientThatStillSends)
{
    // clang-format off
    ReactorHttpServer server(scheduler, localOptions(), [](HttpRequest, std::shared_ptr<HttpResponse> response)
    {
        response->end("whole");
    });
    // clang-format on
    server.start();

    const int port = server.port();
    // clang-format off
    auto answer = std::async(std::launch::async, [port]
    {
        Poco::Net::StreamSocket socket = connect(port);
        const std::string request = "GET / HTTP/1.1\r\nHost: test\r\nConnection: close\r\n\r\n";
        const std::string rest(200 * 1024, 'x');
        socket.sendBytes(request.data(), static_cast<int>(request.size()));
        for (int i = 0; i < 4; ++i)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            socket.sendBytes(rest.data(), static_cast<int>(rest.size()));
        }

        return exchange(socket, "x", true);
    });
    // clang-format on
    ASSERT_TRUE(pumpFor(answer));
    EXPECT_TRUE(answer.get().ends_with("whole"));
}

// A client that hears the close and stays, whether it sends or not, holds the socket of the server only for the bound.
TEST_F(HttpServerTest, AClientThatNeverClosesLosesItsConnectionAtTheBound)
{
    auto record = std::make_shared<WsRecord>();
    auto server = webSocketServer({}, record);

    const int port = server->port();
    // clang-format off
    auto held = std::async(std::launch::async, [port]
    {
        std::string buffer;
        Poco::Net::StreamSocket socket = openWebSocket(port, buffer);
        readFrame(socket, buffer);
        const auto start = std::chrono::steady_clock::now();
        try
        {
            while (std::chrono::steady_clock::now() - start < std::chrono::seconds(8))
            {
                sendText(socket, "still here");
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
        }
        catch (const Poco::Exception&)
        {
        }

        return std::chrono::steady_clock::now() - start;
    });
    // clang-format on
    ASSERT_TRUE(pumpUntil([&record]
                          { return record->conn != nullptr; }));
    record->conn->close(4000, "done");
    ASSERT_TRUE(pumpFor(held));

    const std::chrono::steady_clock::duration length = held.get();
    EXPECT_GE(length, std::chrono::milliseconds(1500));
    EXPECT_LT(length, std::chrono::seconds(5));
}

// A program that quits ends its loop right after its server, and its clients still hear why.
TEST_F(HttpServerTest, AClientThatStillSendsHearsTheCloseOfAServerWhoseLoopEnds)
{
    auto own = std::make_unique<varn::runtime::Scheduler>();
    std::shared_ptr<WebSocketConnection> open;
    // clang-format off
    auto onRequest = [](HttpRequest, std::shared_ptr<HttpResponse>) {};
    auto onWebSocket = [&open](const HttpRequest&, std::shared_ptr<WebSocketConnection> connection)
    {
        connection->accept({});
        open = std::move(connection);
    };
    auto server = std::make_unique<ReactorHttpServer>(*own, localOptions(), onRequest, onWebSocket);
    server->start();

    const int port = server->port();
    std::promise<void> ready;
    auto opened = ready.get_future();
    auto heard = std::async(std::launch::async, [port, &ready]
    {
        std::string buffer;
        Poco::Net::StreamSocket socket = openWebSocket(port, buffer);
        ready.set_value();
        for (int i = 0; i < 30; ++i)
        {
            sendText(socket, "move");
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }

        return readFrame(socket, buffer);
    });
    // clang-format on
    const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (opened.wait_for(std::chrono::milliseconds(1)) != std::future_status::ready && std::chrono::steady_clock::now() < limit)
    {
        own->poll();
    }

    ASSERT_NE(open, nullptr);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    open->close(1001, "The server closed.");
    open.reset();
    server->close(false, 0, [] {});
    server.reset();
    own->stop();

    const auto ending = std::chrono::steady_clock::now();
    own.reset();
    EXPECT_LT(std::chrono::steady_clock::now() - ending, std::chrono::seconds(4));

    const Frame goodbye = heard.get();
    ASSERT_EQ(goodbye.opcode, 0x8);
    EXPECT_EQ(closeCode(goodbye), 1001);
    EXPECT_EQ(goodbye.payload.substr(2), "The server closed.");
}

// The clients that never close share one bound, however many they are, and a server without clients ends at once.
TEST_F(HttpServerTest, ALoopThatEndsWaitsOnceForEveryClientThatNeverCloses)
{
    // clang-format off
    const auto measureEnd = [](std::size_t clients)
    {
        auto own = std::make_unique<varn::runtime::Scheduler>();
        std::vector<std::shared_ptr<WebSocketConnection>> open;
        auto onRequest = [](HttpRequest, std::shared_ptr<HttpResponse>) {};
        auto onWebSocket = [&open](const HttpRequest&, std::shared_ptr<WebSocketConnection> connection)
        {
            connection->accept({});
            open.push_back(std::move(connection));
        };
        auto server = std::make_unique<ReactorHttpServer>(*own, localOptions(), onRequest, onWebSocket);
        server->start();

        const int port = server->port();
        std::vector<Poco::Net::StreamSocket> sockets;
        for (std::size_t i = 0; i < clients; ++i)
        {
            auto opening = std::async(std::launch::async, [port]
            {
                std::string buffer;
                return openWebSocket(port, buffer);
            });
            while (opening.wait_for(std::chrono::milliseconds(1)) != std::future_status::ready)
            {
                own->poll();
            }

            sockets.push_back(opening.get());
        }

        const auto ending = std::chrono::steady_clock::now();
        open.clear();
        server->close(false, 0, [] {});
        server.reset();
        own->stop();
        own.reset();
        return std::chrono::steady_clock::now() - ending;
    };
    // clang-format on
    EXPECT_LT(measureEnd(0), std::chrono::seconds(1));

    const std::chrono::steady_clock::duration held = measureEnd(3);
    EXPECT_GE(held, std::chrono::milliseconds(1500));
    EXPECT_LT(held, std::chrono::milliseconds(3500));
}

TEST_F(HttpServerTest, WebSocketPingsAndHearsThePong)
{
    auto record = std::make_shared<WsRecord>();
    auto server = webSocketServer({}, record);

    const int port = server->port();
    // clang-format off
    auto frame = std::async(std::launch::async, [port]
    {
        std::string buffer;
        Poco::Net::StreamSocket socket = openWebSocket(port, buffer);
        Frame ping = readFrame(socket, buffer);
        sendFrame(socket, 0xA, ping.payload);
        return ping;
    });
    // clang-format on
    ASSERT_TRUE(pumpUntil([&record]
                          { return record->conn != nullptr; }));
    record->conn->ping("probe");
    ASSERT_TRUE(pumpFor(frame));

    const Frame ping = frame.get();
    EXPECT_EQ(ping.opcode, 0x9);
    EXPECT_EQ(ping.payload, "probe");
    ASSERT_TRUE(pumpUntil([&record]
                          { return !record->pongs.empty(); }));
    EXPECT_EQ(record->pongs[0], "probe");
}

TEST_F(HttpServerTest, WebSocketDropsAPeerThatAnswersNoPing)
{
    WebSocketOptions settings;
    settings.pingIntervalMs = 50;
    auto record = std::make_shared<WsRecord>();
    auto server = webSocketServer(settings, record);

    const int port = server->port();
    // clang-format off
    auto frames = std::async(std::launch::async, [port]
    {
        std::string buffer;
        Poco::Net::StreamSocket socket = openWebSocket(port, buffer);
        std::vector<Frame> seen;
        for (Frame frame = readFrame(socket, buffer); frame.opcode != -1; frame = readFrame(socket, buffer))
        {
            seen.push_back(frame);
        }

        return seen;
    });
    // clang-format on
    ASSERT_TRUE(pumpFor(frames));

    const std::vector<Frame> seen = frames.get();
    ASSERT_EQ(seen.size(), 1u);
    EXPECT_EQ(seen[0].opcode, 0x9);
    ASSERT_TRUE(pumpUntil([&record]
                          { return record->closed; }));
    EXPECT_EQ(record->closeCode, 1006);
    EXPECT_NE(record->closeReason.find("did not answer"), std::string::npos);
}

TEST_F(HttpServerTest, WebSocketClosesPastTheMessageLimitWith1009)
{
    WebSocketOptions settings;
    settings.maxMessageBytes = 8;
    auto record = std::make_shared<WsRecord>();
    auto server = webSocketServer(settings, record);

    const int port = server->port();
    // clang-format off
    auto frame = std::async(std::launch::async, [port]
    {
        std::string buffer;
        Poco::Net::StreamSocket socket = openWebSocket(port, buffer);
        sendFrame(socket, 0x1, "12345678");
        sendFrame(socket, 0x1, "123456789");
        return readFrame(socket, buffer);
    });
    // clang-format on
    ASSERT_TRUE(pumpFor(frame));

    const Frame goodbye = frame.get();
    ASSERT_EQ(goodbye.opcode, 0x8);
    EXPECT_EQ(closeCode(goodbye), 1009);
    ASSERT_TRUE(pumpUntil([&record]
                          { return record->closed; }));
    ASSERT_EQ(record->messages.size(), 1u);
    EXPECT_EQ(record->messages[0].first, "12345678");
}

TEST_F(HttpServerTest, WebSocketQueueCountsPayloadsAndDropsAPeerPastItsLimit)
{
    WebSocketOptions settings;
    settings.maxQueuedBytes = 4096;
    auto record = std::make_shared<WsRecord>();
    auto server = webSocketServer(settings, record);

    const int port = server->port();
    std::promise<void> release;
    auto released = release.get_future().share();
    // clang-format off
    auto frames = std::async(std::launch::async, [port, released]
    {
        std::string buffer;
        Poco::Net::StreamSocket socket = openWebSocket(port, buffer);
        released.wait();
        std::vector<Frame> seen;
        for (Frame frame = readFrame(socket, buffer); frame.opcode != -1; frame = readFrame(socket, buffer))
        {
            seen.push_back(frame);
        }

        return seen;
    });
    // clang-format on
    ASSERT_TRUE(pumpUntil([&record]
                          { return record->conn != nullptr; }));

    // A message of exactly the limit fits an empty queue, since the head of its frame does not count.
    std::vector<int> outcomes;
    // clang-format off
    const auto track = [&outcomes]
    {
        const std::size_t slot = outcomes.size();
        outcomes.push_back(-1);
        return [&outcomes, slot](bool sent) { outcomes[slot] = sent ? 1 : 0; };
    };
    // clang-format on
    record->conn->send(std::make_shared<const std::string>(4096, 'a'), false, track());
    EXPECT_EQ(record->conn->bufferedAmount(), 4096u);
    ASSERT_TRUE(pumpUntil([&outcomes]
                          { return outcomes[0] != -1; }));
    EXPECT_EQ(outcomes[0], 1);
    EXPECT_EQ(record->conn->bufferedAmount(), 0u);

    // Sends nobody waits for fill the queue, and the one past the limit drops the peer with every send still waiting.
    record->conn->send(std::make_shared<const std::string>(2048, 'b'), false, track());
    record->conn->send(std::make_shared<const std::string>(2048, 'c'), false, track());
    EXPECT_EQ(record->conn->bufferedAmount(), 4096u);
    record->conn->send(std::make_shared<const std::string>(1, 'd'), false, track());

    EXPECT_TRUE(record->closed);
    EXPECT_EQ(record->closeCode, 1006);
    EXPECT_NE(record->closeReason.find("stopped reading"), std::string::npos);
    EXPECT_EQ(outcomes, (std::vector<int>{1, 0, 0, 0}));
    EXPECT_EQ(record->conn->bufferedAmount(), 0u);

    release.set_value();
    ASSERT_TRUE(pumpFor(frames));
    const std::vector<Frame> seen = frames.get();
    ASSERT_EQ(seen.size(), 1u);
    EXPECT_EQ(seen[0].payload.size(), 4096u);
}

TEST_F(HttpServerTest, AnswersEachRequestOnceAfterAStreamOnAKeptConnection)
{
    std::vector<std::pair<std::string, std::shared_ptr<HttpResponse>>> held;
    // clang-format off
    ReactorHttpServer server(scheduler, localOptions(), [&held](HttpRequest request, std::shared_ptr<HttpResponse> response)
    {
        held.emplace_back(request.path, std::move(response));
    });
    // clang-format on
    server.start();

    const int port = server.port();
    std::promise<void> chunkArrived;
    auto chunkSeen = chunkArrived.get_future();
    std::promise<void> firstHeld;
    auto oneHeld = firstHeld.get_future().share();
    // clang-format off
    auto answers = std::async(std::launch::async, [port, &chunkArrived, oneHeld]
    {
        Poco::Net::StreamSocket socket = connect(port);
        std::string buffer;
        sendText(socket, "GET /stream HTTP/1.1\r\nHost: test\r\n\r\n");
        readUntil(socket, buffer, "1\r\na\r\n");
        chunkArrived.set_value();
        readUntil(socket, buffer, "0\r\n\r\n");
        sendText(socket, "GET /one HTTP/1.1\r\nHost: test\r\n\r\n");
        oneHeld.wait();
        sendText(socket, "GET /two HTTP/1.1\r\nHost: test\r\n\r\n");
        readUntil(socket, buffer, "two-done");
        return buffer;
    });
    // clang-format on

    // The stream sends a part and waits, so the server watches the connection while it streams, and only then ends.
    ASSERT_TRUE(pumpUntil([&held]
                          { return held.size() == 1; }));
    held[0].second->write("a", nullptr);
    ASSERT_TRUE(pumpFor(chunkSeen));
    held[0].second->end(std::string());
    ASSERT_TRUE(pumpUntil([&held]
                          { return held.size() == 2; }));
    firstHeld.set_value();

    // The request that follows waits for the answer in flight, and nothing answers it twice.
    idle(std::chrono::milliseconds(200));
    ASSERT_EQ(held.size(), 2u);
    EXPECT_EQ(held[1].first, "/one");

    held[1].second->end("one-done");
    ASSERT_TRUE(pumpUntil([&held]
                          { return held.size() == 3; }));
    EXPECT_EQ(held[2].first, "/two");
    held[2].second->end("two-done");
    ASSERT_TRUE(pumpFor(answers));

    const std::string text = answers.get();
    EXPECT_LT(text.find("one-done"), text.find("two-done"));
    idle(std::chrono::milliseconds(100));
    EXPECT_EQ(held.size(), 3u);
}

TEST_F(HttpServerTest, KeepsARequestThatArrivesWhileAStreamRuns)
{
    std::vector<std::pair<std::string, std::shared_ptr<HttpResponse>>> held;
    // clang-format off
    ReactorHttpServer server(scheduler, localOptions(), [&held](HttpRequest request, std::shared_ptr<HttpResponse> response)
    {
        held.emplace_back(request.path, std::move(response));
    });
    // clang-format on
    server.start();

    const int port = server.port();
    std::promise<void> written;
    auto pipelined = written.get_future().share();
    // clang-format off
    auto answers = std::async(std::launch::async, [port, pipelined]
    {
        Poco::Net::StreamSocket socket = connect(port);
        std::string buffer;
        sendText(socket, "GET /stream HTTP/1.1\r\nHost: test\r\n\r\n");
        readUntil(socket, buffer, "1\r\na\r\n");
        sendText(socket, "GET /during HTTP/1.1\r\nHost: test\r\n\r\n");
        pipelined.wait();
        readUntil(socket, buffer, "during-done");
        return buffer;
    });
    // clang-format on

    ASSERT_TRUE(pumpUntil([&held]
                          { return held.size() == 1; }));
    held[0].second->write("a", nullptr);
    idle(std::chrono::milliseconds(200));
    written.set_value();
    EXPECT_EQ(held.size(), 1u);

    held[0].second->end(std::string());
    ASSERT_TRUE(pumpUntil([&held]
                          { return held.size() == 2; }));
    EXPECT_EQ(held[1].first, "/during");
    held[1].second->end("during-done");
    ASSERT_TRUE(pumpFor(answers));
    EXPECT_NE(answers.get().find("during-done"), std::string::npos);
}

TEST_F(HttpServerTest, DecodesAChunkedBodyOfTinyChunksWithLongExtensions)
{
    std::vector<std::string> bodies;
    // clang-format off
    ReactorHttpServer server(scheduler, localOptions(), [&bodies](HttpRequest request, std::shared_ptr<HttpResponse> response)
    {
        bodies.push_back(request.body);
        response->end("got " + request.path);
    });
    // clang-format on
    server.start();

    // Each byte of the body travels in a chunk of its own behind an extension far longer than it, and the request behind it shares the connection.
    std::string body;
    std::string upload = "POST /upload HTTP/1.1\r\nHost: test\r\nTransfer-Encoding: chunked\r\n\r\n";
    const std::string extension = ";note=" + std::string(4000, 'x');
    for (int i = 0; i < 2000; ++i)
    {
        const char byte = static_cast<char>('a' + i % 26);
        body += byte;
        upload += "1" + extension + "\r\n" + byte + "\r\n";
    }

    upload += "0\r\n\r\nGET /next HTTP/1.1\r\nHost: test\r\nConnection: close\r\n\r\n";

    const int port = server.port();
    // clang-format off
    auto answer = std::async(std::launch::async, [port, upload]
    {
        Poco::Net::StreamSocket socket = connect(port);
        for (std::size_t sent = 0; sent < upload.size(); sent += 1500)
        {
            sendText(socket, upload.substr(sent, 1500));
        }

        std::string buffer;
        readUntil(socket, buffer, "got /next");
        return buffer;
    });
    // clang-format on
    ASSERT_TRUE(pumpFor(answer, std::chrono::seconds(30)));

    ASSERT_EQ(bodies.size(), 2u);
    EXPECT_EQ(bodies[0], body);
    EXPECT_TRUE(bodies[1].empty());
    EXPECT_NE(answer.get().find("got /upload"), std::string::npos);
}

TEST_F(HttpServerTest, KeepsOneHeaderPerNameAndFramesTheResponseItself)
{
    // clang-format off
    ReactorHttpServer server(scheduler, localOptions(), [](HttpRequest, std::shared_ptr<HttpResponse> response)
    {
        response->setHeader("content-type", "text/first");
        response->setHeader("Content-Type", "text/second");
        response->setHeader("Connection", "upgrade");
        response->setHeader("Transfer-Encoding", "gzip");
        response->addHeader("Content-Length", "99");
        response->end("framed");
    });
    // clang-format on
    server.start();

    const int port = server.port();
    auto answer = std::async(std::launch::async, [port]
                             { return get(port, "/"); });
    ASSERT_TRUE(pumpFor(answer));

    const std::string text = answer.get();
    const std::string lowered = HttpText::toLower(text);
    EXPECT_EQ(count(lowered, "\r\ncontent-type: "), 1u) << text;
    EXPECT_NE(text.find("Content-Type: text/second\r\n"), std::string::npos) << text;
    EXPECT_EQ(count(lowered, "\r\nconnection: "), 1u) << text;
    EXPECT_NE(text.find("Connection: close\r\n"), std::string::npos) << text;
    EXPECT_EQ(lowered.find("transfer-encoding"), std::string::npos) << text;
    EXPECT_EQ(count(lowered, "\r\ncontent-length: "), 1u) << text;
    EXPECT_NE(text.find("Content-Length: 6\r\n"), std::string::npos) << text;
}

TEST_F(HttpServerTest, RefusesAStatusOutsideTheRangeOfHttp)
{
    std::string refusal;
    // clang-format off
    ReactorHttpServer server(scheduler, localOptions(), [&refusal](HttpRequest, std::shared_ptr<HttpResponse> response)
    {
        try
        {
            response->setStatus(42);
        }
        catch (const std::invalid_argument& error)
        {
            refusal = error.what();
        }

        response->end("kept");
    });
    // clang-format on
    server.start();

    const int port = server.port();
    auto answer = std::async(std::launch::async, [port]
                             { return get(port, "/"); });
    ASSERT_TRUE(pumpFor(answer));
    EXPECT_EQ(answer.get().rfind("HTTP/1.1 200", 0), 0u);
    EXPECT_EQ(refusal, "The status 42 is not an HTTP status, which runs from 100 to 599.");
}

TEST_F(HttpServerTest, KeepsAnUploadThatStillArrivesPastTheIdleTimeout)
{
    HttpServerOptions options = localOptions();
    options.keepAliveTimeoutSeconds = 1;
    // clang-format off
    ReactorHttpServer server(scheduler, options, [](HttpRequest request, std::shared_ptr<HttpResponse> response)
    {
        response->end("received " + request.body);
    });
    // clang-format on
    server.start();

    // The body arrives a byte at a time for far longer than the timeout, while no wait between two bytes reaches it.
    const int port = server.port();
    // clang-format off
    auto answer = std::async(std::launch::async, [port]
    {
        Poco::Net::StreamSocket socket = connect(port);
        sendText(socket, "POST / HTTP/1.1\r\nHost: test\r\nContent-Length: 5\r\nConnection: close\r\n\r\n");
        for (const char byte : std::string("hello"))
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            sendText(socket, std::string(1, byte));
        }

        std::string buffer;
        readUntil(socket, buffer, "received hello");
        return buffer;
    });
    // clang-format on
    ASSERT_TRUE(pumpFor(answer));
    EXPECT_NE(answer.get().find("received hello"), std::string::npos);
}

TEST_F(HttpServerTest, StillClosesAHeadThatNeverEnds)
{
    HttpServerOptions options = localOptions();
    options.keepAliveTimeoutSeconds = 1;
    ReactorHttpServer server(scheduler, options, HttpHandler{});
    server.start();

    // A head that keeps trickling never counts as progress, so the connection closes once the head took longer than the timeout.
    const int port = server.port();
    // clang-format off
    auto closed = std::async(std::launch::async, [port]
    {
        Poco::Net::StreamSocket socket = connect(port);
        const auto started = std::chrono::steady_clock::now();
        sendText(socket, "GET / HTTP/1.1\r\n");

        // The server closes the connection under the sends, which then fail.
        try
        {
            for (int i = 0; i < 20; ++i)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                sendText(socket, "X: y\r\n");
            }

            std::string buffer;
            readUntil(socket, buffer, "never");
        }
        catch (const Poco::Exception&)
        {
        }

        return std::chrono::steady_clock::now() - started;
    });
    // clang-format on
    ASSERT_TRUE(pumpFor(closed));
    EXPECT_LT(closed.get(), std::chrono::seconds(4));
}

TEST_F(HttpServerTest, IgnoresARangeItCannotReadAndRefusesOneThatMissesTheFile)
{
    ScratchFolder folder;
    folder.write("asset.txt", "0123456789");
    auto server = staticServer(folder.path, false);
    const int port = server->port();

    // clang-format off
    auto answers = std::async(std::launch::async, [port]
    {
        return std::vector<std::string>{
            getWith(port, "/asset.txt", "Range: items=0-1\r\n"),
            getWith(port, "/asset.txt", "Range: bytes=5-2\r\n"),
            getWith(port, "/asset.txt", "Range: bytes=2-4\r\n"),
            getWith(port, "/asset.txt", "Range: bytes=20-\r\n"),
        };
    });
    // clang-format on
    ASSERT_TRUE(pumpFor(answers));

    const std::vector<std::string> texts = answers.get();
    EXPECT_EQ(texts[0].rfind("HTTP/1.1 200", 0), 0u) << texts[0];
    EXPECT_NE(texts[0].find("\r\n\r\n0123456789"), std::string::npos);
    EXPECT_EQ(texts[1].rfind("HTTP/1.1 200", 0), 0u) << texts[1];
    EXPECT_EQ(texts[2].rfind("HTTP/1.1 206", 0), 0u) << texts[2];
    EXPECT_NE(texts[2].find("\r\n\r\n234"), std::string::npos);
    EXPECT_EQ(texts[3].rfind("HTTP/1.1 416", 0), 0u) << texts[3];
    EXPECT_NE(texts[3].find("Content-Range: bytes */10\r\n"), std::string::npos);
}

#if !defined(_WIN32)
TEST_F(HttpServerTest, AnswersAFolderItCannotListWithAnError)
{
    if (::geteuid() == 0)
    {
        GTEST_SKIP() << "The superuser reads every folder, so no folder fails to list.";
    }

    ScratchFolder folder;
    std::filesystem::create_directory(folder.path / "sealed");
    std::filesystem::permissions(folder.path / "sealed", std::filesystem::perms::none);
    auto server = staticServer(folder.path, true);

    const int port = server->port();
    auto answer = std::async(std::launch::async, [port]
                             { return get(port, "/sealed/"); });
    ASSERT_TRUE(pumpFor(answer));

    const std::string text = answer.get();
    EXPECT_EQ(text.rfind("HTTP/1.1 500", 0), 0u) << text;
    EXPECT_NE(text.find("The folder could not be listed."), std::string::npos);
}
#endif

TEST_F(HttpServerTest, CompressesOnlyForAClientThatWeighsGzipAboveZero)
{
    // clang-format off
    ReactorHttpServer server(scheduler, localOptions(), [](HttpRequest, std::shared_ptr<HttpResponse> response)
    {
        response->setHeader("Content-Type", "text/plain");
        response->end(std::string(4096, 'z'));
    });
    // clang-format on
    server.start();

    const int port = server.port();
    // clang-format off
    auto answers = std::async(std::launch::async, [port]
    {
        return std::vector<std::string>{
            getWith(port, "/", "Accept-Encoding: gzip;q=0\r\n"),
            getWith(port, "/", "Accept-Encoding: br, *;q=0\r\n"),
            getWith(port, "/", "Accept-Encoding: gzip;q=0.5\r\n"),
            getWith(port, "/", "Accept-Encoding: br, *\r\n"),
        };
    });
    // clang-format on
    ASSERT_TRUE(pumpFor(answers));

    const std::vector<std::string> texts = answers.get();
    EXPECT_EQ(texts[0].find("Content-Encoding: gzip"), std::string::npos);
    EXPECT_EQ(texts[1].find("Content-Encoding: gzip"), std::string::npos);
    EXPECT_NE(texts[2].find("Content-Encoding: gzip"), std::string::npos);
    EXPECT_NE(texts[3].find("Content-Encoding: gzip"), std::string::npos);
}

#if !defined(VARN_ENABLE_TLS)
TEST_F(HttpServerTest, RefusesTlsInABuildWithoutIt)
{
    HttpServerOptions options = localOptions();
    options.tls = true;
    ReactorHttpServer server(scheduler, options, HttpHandler{});
    try
    {
        server.start();
        FAIL() << "A build without TLS must not serve the option \"tls\" in plaintext.";
    }
    catch (const std::runtime_error& error)
    {
        EXPECT_NE(std::string(error.what()).find("This build has no TLS"), std::string::npos) << error.what();
    }
}
#endif

} // namespace varn::http
