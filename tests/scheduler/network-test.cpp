#include "varn/crypto/CryptoPrimitives.h"
#include "varn/runtime/Scheduler.h"
#include "varn/socket/SocketTransport.h"

#include <gtest/gtest.h>

#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <tuple>

namespace varn::socket
{

namespace
{

class NetworkTestHelpers
{
public:
    // Polls the scheduler on this thread until the condition holds, and answers false once a bound that no healthy run reaches passed.
    static bool pollUntil(varn::runtime::Scheduler& scheduler, const std::function<bool()>& condition)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!condition())
        {
            if (std::chrono::steady_clock::now() >= deadline)
            {
                return false;
            }

            std::ignore = scheduler.poll();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return true;
    }

    // Polls for a while, long enough for the loop to see a connection or bytes that already arrived.
    static void pollFor(varn::runtime::Scheduler& scheduler, std::chrono::milliseconds span)
    {
        const auto deadline = std::chrono::steady_clock::now() + span;
        while (std::chrono::steady_clock::now() < deadline)
        {
            std::ignore = scheduler.poll();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
};

// A program without Lua connects to a listener of its own on the loopback address and sends it bytes, with every callback on the loop thread.
TEST(NetworkWithoutLua, ExchangesBytesOverALoopbackConnection)
{
    varn::runtime::Scheduler scheduler;
    const auto loopThread = std::this_thread::get_id();

    std::shared_ptr<TcpListener> listener;
    // clang-format off
    SocketTransport::listenAsync(scheduler, "127.0.0.1", 0, TcpListenOptions{}, [&listener](std::shared_ptr<TcpListener> opened, const Error& error)
    {
        EXPECT_EQ(error.message, "");
        listener = std::move(opened);
    });
    // clang-format on
    ASSERT_NE(listener, nullptr);
    ASSERT_TRUE(listener->endpoint().port.has_value());

    std::shared_ptr<TcpConnection> accepted;
    // clang-format off
    listener->acceptAsync([&accepted, loopThread](std::shared_ptr<TcpConnection> connection, const Error& error)
    {
        EXPECT_EQ(error.message, "");
        EXPECT_EQ(std::this_thread::get_id(), loopThread);
        accepted = std::move(connection);
    });
    // clang-format on

    std::shared_ptr<TcpConnection> client;
    // clang-format off
    SocketTransport::connectAsync(scheduler, "127.0.0.1", *listener->endpoint().port, 5000, TcpListenOptions::kDefaultMaxQueuedBytes, [&client, loopThread](std::shared_ptr<TcpConnection> connection, const Error& error)
    {
        EXPECT_EQ(error.message, "");
        EXPECT_EQ(std::this_thread::get_id(), loopThread);
        client = std::move(connection);
    });
    ASSERT_TRUE(NetworkTestHelpers::pollUntil(scheduler, [&client, &accepted] { return client != nullptr && accepted != nullptr; }));
    // clang-format on

    bool sent = false;
    // clang-format off
    client->sendAsync("hello", [&sent](bool ok, const Error& error)
    {
        EXPECT_TRUE(ok) << error.message;
        sent = true;
    });
    // clang-format on

    std::string received;
    // clang-format off
    accepted->receiveAsync(5, [&received](bool ok, std::string data, const Error&)
    {
        EXPECT_TRUE(ok);
        received = std::move(data);
    });
    ASSERT_TRUE(NetworkTestHelpers::pollUntil(scheduler, [&sent, &received] { return sent && !received.empty(); }));
    // clang-format on
    EXPECT_EQ(received, "hello");

    client->close();
    accepted->close();
    listener->close();
}

// A program may open a listener and give it up while it still starts, before its first poll, and the loop keeps serving the sockets that come after it.
TEST(NetworkWithoutLua, AListenerThatClosesBeforeTheFirstPollLeavesTheLoop)
{
    varn::runtime::Scheduler scheduler;

    std::shared_ptr<TcpListener> abandoned;
    // clang-format off
    SocketTransport::listenAsync(scheduler, "127.0.0.1", 0, TcpListenOptions{}, [&abandoned](std::shared_ptr<TcpListener> opened, const Error& error)
    {
        EXPECT_EQ(error.message, "");
        abandoned = std::move(opened);
    });
    // clang-format on
    ASSERT_NE(abandoned, nullptr);
    abandoned->acceptAsync([](std::shared_ptr<TcpConnection>, const Error&) {});
    abandoned->close();

    std::shared_ptr<TcpListener> listener;
    // clang-format off
    SocketTransport::listenAsync(scheduler, "127.0.0.1", 0, TcpListenOptions{}, [&listener](std::shared_ptr<TcpListener> opened, const Error& error)
    {
        EXPECT_EQ(error.message, "");
        listener = std::move(opened);
    });
    // clang-format on
    ASSERT_NE(listener, nullptr);
    ASSERT_TRUE(listener->endpoint().port.has_value());

    std::shared_ptr<TcpConnection> accepted;
    listener->acceptAsync([&accepted](std::shared_ptr<TcpConnection> connection, const Error&)
                          { accepted = std::move(connection); });

    std::shared_ptr<TcpConnection> client;
    // clang-format off
    SocketTransport::connectAsync(scheduler, "127.0.0.1", *listener->endpoint().port, 5000, TcpListenOptions::kDefaultMaxQueuedBytes, [&client](std::shared_ptr<TcpConnection> connection, const Error& error)
    {
        EXPECT_EQ(error.message, "");
        client = std::move(connection);
    });
    EXPECT_TRUE(NetworkTestHelpers::pollUntil(scheduler, [&client, &accepted] { return client != nullptr && accepted != nullptr; }));
    // clang-format on

    listener->close();
}

// A caller that gives up a connect in the middle of its TLS handshake closes the socket at once, and the callback of the connect never runs.
TEST(NetworkWithoutLua, ACancelledConnectClosesItsSocketAndNeverCallsBack)
{
    varn::runtime::Scheduler scheduler;

    std::shared_ptr<TcpListener> listener;
    // clang-format off
    SocketTransport::listenAsync(scheduler, "127.0.0.1", 0, TcpListenOptions{}, [&listener](std::shared_ptr<TcpListener> opened, const Error& error)
    {
        EXPECT_EQ(error.message, "");
        listener = std::move(opened);
    });
    // clang-format on
    ASSERT_NE(listener, nullptr);
    ASSERT_TRUE(listener->endpoint().port.has_value());

    std::shared_ptr<TcpConnection> accepted;
    listener->acceptAsync([&accepted](std::shared_ptr<TcpConnection> connection, const Error&)
                          { accepted = std::move(connection); });

    bool calledBack = false;
    // clang-format off
    const std::shared_ptr<ConnectAttempt> attempt = SocketTransport::connectTlsAsync(scheduler, "127.0.0.1", *listener->endpoint().port, 5000, true, TcpListenOptions::kDefaultMaxQueuedBytes, [&calledBack](std::shared_ptr<TcpConnection>, const Error&)
    {
        calledBack = true;
    });
    // clang-format on
    ASSERT_TRUE(NetworkTestHelpers::pollUntil(scheduler, [&accepted]
                                              { return accepted != nullptr; }));

    // The server reads the hello of the client and then the end of the stream, which only the cancel brings, long before the deadline of the handshake.
    bool ended = false;
    std::function<void()> read;
    // clang-format off
    read = [&accepted, &ended, &read]
    {
        accepted->receiveAsync(4096, [&ended, &read](bool ok, std::string data, const Error&)
        {
            if (!ok || data.empty())
            {
                ended = true;
                return;
            }

            read();
        });
    };
    // clang-format on
    read();
    NetworkTestHelpers::pollFor(scheduler, std::chrono::milliseconds(20));
    EXPECT_FALSE(ended);

    attempt->cancel();
    ASSERT_TRUE(NetworkTestHelpers::pollUntil(scheduler, [&ended]
                                              { return ended; }));
    NetworkTestHelpers::pollFor(scheduler, std::chrono::milliseconds(20));
    EXPECT_FALSE(calledBack);

    accepted->close();
    listener->close();
}

// A program without Lua takes the digests and the Base64 of the crypto primitives, such as the SHA-1 that the accept key of a WebSocket handshake needs.
TEST(NetworkWithoutLua, DigestsAndEncodesWithTheCryptoPrimitives)
{
    using varn::crypto::CryptoPrimitives;

    EXPECT_EQ(CryptoPrimitives::digest("SHA1", "abc", true), "a9993e364706816aba3e25717850c26c9cd0d89d");

    const std::string key = "dGhlIHNhbXBsZSBub25jZQ==";
    const std::string digest = CryptoPrimitives::digest("SHA1", key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11", false);
    EXPECT_EQ(CryptoPrimitives::base64Encode(digest, false, true), "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");
    EXPECT_EQ(CryptoPrimitives::randomBytes(16).size(), 16u);
}

} // namespace

} // namespace varn::socket
