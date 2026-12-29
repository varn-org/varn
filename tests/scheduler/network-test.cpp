#include "varn/crypto/CryptoPrimitives.h"
#include "varn/runtime/AddressOrder.h"
#include "varn/runtime/Scheduler.h"
#include "varn/socket/SocketTransport.h"

#include <Poco/Net/DatagramSocket.h>
#include <Poco/Net/ServerSocket.h>
#include <Poco/Net/SocketAddress.h>
#include <Poco/Net/StreamSocket.h>
#include <Poco/Timespan.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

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

// What a host sent leaves with the flush, while nothing polls the loop.
TEST(NetworkWithoutLua, AFlushSendsWhatWaitsWithoutAPoll)
{
    varn::runtime::Scheduler scheduler;
    std::shared_ptr<UdpSocket> sender;
    SocketTransport::bindUdpAsync(scheduler, "127.0.0.1", 0, TcpListenOptions::kDefaultMaxQueuedBytes, [&sender](std::shared_ptr<UdpSocket> bound, const Error&)
                                  { sender = std::move(bound); });
    ASSERT_NE(sender, nullptr);

    Poco::Net::DatagramSocket receiver(Poco::Net::SocketAddress("127.0.0.1", 0), false);
    receiver.setReceiveTimeout(Poco::Timespan(2, 0));
    bool sent = false;
    sender->sendToAsync("127.0.0.1", receiver.address().port(), "state", [&sent](bool ok, const Error&)
                        { sent = ok; });
    EXPECT_FALSE(sent);
    sender->flush();
    EXPECT_TRUE(sent);
    char bytes[16] = {};
    EXPECT_EQ(receiver.receiveBytes(bytes, sizeof(bytes)), 5);

    std::shared_ptr<TcpConnection> client;
    Poco::Net::ServerSocket listener(Poco::Net::SocketAddress("127.0.0.1", 0));
    const auto attempt = SocketTransport::connectAsync(scheduler, "127.0.0.1", listener.address().port(), 5000, TcpListenOptions::kDefaultMaxQueuedBytes, [&client](std::shared_ptr<TcpConnection> connection, const Error&)
                                                       { client = std::move(connection); });
    ASSERT_TRUE(NetworkTestHelpers::pollUntil(scheduler, [&client]
                                              { return client != nullptr; }));
    Poco::Net::StreamSocket accepted = listener.acceptConnection();
    accepted.setReceiveTimeout(Poco::Timespan(2, 0));
    client->sendAsync("move", [](bool, const Error&) {});
    client->flush();
    EXPECT_EQ(accepted.receiveBytes(bytes, sizeof(bytes)), 4);
    client->close();
    sender->close();
}

// A program that stood still for a moment reads afterwards what its peers sent meanwhile, as far as the buffer that it asked for holds it.
TEST(NetworkWithoutLua, AReceiveBufferHoldsTheDatagramsOfAPause)
{
    constexpr int kDatagrams = 1000;
    varn::runtime::Scheduler scheduler;
    std::shared_ptr<UdpSocket> server;
    SocketTransport::bindUdpAsync(scheduler, "127.0.0.1", 0, TcpListenOptions::kDefaultMaxQueuedBytes, [&server](std::shared_ptr<UdpSocket> bound, const Error&)
                                  { server = std::move(bound); });
    ASSERT_NE(server, nullptr);
    server->setReceiveBuffer(1024 * 1024);

    Poco::Net::DatagramSocket players(Poco::Net::SocketAddress("127.0.0.1", 0), false);
    const Poco::Net::SocketAddress target("127.0.0.1", static_cast<Poco::UInt16>(*server->endpoint().port));
    const std::string packet(100, 'p');
    for (int index = 0; index < kDatagrams; ++index)
    {
        players.sendTo(packet.data(), static_cast<int>(packet.size()), target);
    }

    int received = 0;
    bool answered = true;
    while (answered)
    {
        answered = false;
        server->receiveManyAsync(64, 2048, [&received, &answered](bool, std::vector<UdpDatagram> datagrams, const Error&)
                                 { received += static_cast<int>(datagrams.size()); answered = true; });
        NetworkTestHelpers::pollFor(scheduler, std::chrono::milliseconds(20));
    }

    EXPECT_EQ(received, kDatagrams);
    server->close();
}

// A host whose callbacks send and flush at once, as one that answers each packet does, loses nothing: the answers arrive in their order and the receive goes on, over UDP and over TCP.
TEST(NetworkWithoutLua, AFlushInsideAReceiveCallbackKeepsTheOrder)
{
    constexpr int kPackets = 100;
    varn::runtime::Scheduler scheduler;
    std::shared_ptr<UdpSocket> server;
    SocketTransport::bindUdpAsync(scheduler, "127.0.0.1", 0, TcpListenOptions::kDefaultMaxQueuedBytes, [&server](std::shared_ptr<UdpSocket> bound, const Error&)
                                  { server = std::move(bound); });
    ASSERT_NE(server, nullptr);
    Poco::Net::DatagramSocket player(Poco::Net::SocketAddress("127.0.0.1", 0), false);
    player.setReceiveTimeout(Poco::Timespan(2, 0));
    const Poco::Net::SocketAddress target("127.0.0.1", static_cast<Poco::UInt16>(*server->endpoint().port));

    // Every callback asks for the next datagram only after it answered, so nothing watches the socket while it flushes.
    std::vector<std::string> heard;
    std::function<void()> receive = [&server, &heard, &receive]
    {
        server->receiveFromAsync(64, [&server, &heard, &receive](bool ok, const UdpDatagram& datagram, const Error&)
                                 {
                                     if (!ok)
                                     {
                                         return;
                                     }

                                     heard.push_back(datagram.data);
                                     server->sendToAsync(datagram.host, datagram.port, "re " + datagram.data, [](bool, const Error&) {});
                                     server->flush();
                                     receive(); });
    };
    receive();
    for (int index = 0; index < kPackets; ++index)
    {
        const std::string text = std::to_string(index);
        player.sendTo(text.data(), static_cast<int>(text.size()), target);
    }

    ASSERT_TRUE(NetworkTestHelpers::pollUntil(scheduler, [&heard]
                                              { return heard.size() == kPackets; }));
    char bytes[64] = {};
    for (int index = 0; index < kPackets; ++index)
    {
        const int size = player.receiveBytes(bytes, sizeof(bytes));
        EXPECT_EQ(std::string(bytes, static_cast<std::size_t>(size)), "re " + std::to_string(index));
    }

    server->close();

    std::shared_ptr<TcpConnection> client;
    Poco::Net::ServerSocket listener(Poco::Net::SocketAddress("127.0.0.1", 0));
    const auto attempt = SocketTransport::connectAsync(scheduler, "127.0.0.1", listener.address().port(), 5000, TcpListenOptions::kDefaultMaxQueuedBytes, [&client](std::shared_ptr<TcpConnection> connection, const Error&)
                                                       { client = std::move(connection); });
    ASSERT_TRUE(NetworkTestHelpers::pollUntil(scheduler, [&client]
                                              { return client != nullptr; }));
    Poco::Net::StreamSocket accepted = listener.acceptConnection();
    accepted.setReceiveTimeout(Poco::Timespan(2, 0));

    std::string echoed;
    std::string expected;
    std::function<void()> echo = [&client, &echoed, &echo]
    {
        client->receiveAsync(1, [&client, &echoed, &echo](bool ok, const std::string& data, const Error&)
                             {
                                 if (!ok || data.empty())
                                 {
                                     return;
                                 }

                                 echoed += data;
                                 client->sendAsync(data, [](bool, const Error&) {});
                                 client->flush();
                                 echo(); });
    };
    echo();
    for (int index = 0; index < kPackets; ++index)
    {
        expected.push_back(static_cast<char>('a' + index % 26));
    }

    accepted.sendBytes(expected.data(), static_cast<int>(expected.size()));
    ASSERT_TRUE(NetworkTestHelpers::pollUntil(scheduler, [&echoed, &expected]
                                              { return echoed.size() == expected.size(); }));
    std::string answered;
    while (answered.size() < expected.size())
    {
        const int size = accepted.receiveBytes(bytes, sizeof(bytes));
        ASSERT_GT(size, 0);
        answered.append(bytes, static_cast<std::size_t>(size));
    }

    EXPECT_EQ(answered, expected);
    client->close();
}

// The callback of a send that sends and flushes again never nests, however long the chain is, and one that closes the socket ends the flush that ran it.
TEST(NetworkWithoutLua, AFlushInsideASendCallbackNeverNests)
{
    constexpr int kSends = 20000;
    varn::runtime::Scheduler scheduler;
    std::shared_ptr<UdpSocket> sender;
    SocketTransport::bindUdpAsync(scheduler, "127.0.0.1", 0, TcpListenOptions::kDefaultMaxQueuedBytes, [&sender](std::shared_ptr<UdpSocket> bound, const Error&)
                                  { sender = std::move(bound); });
    ASSERT_NE(sender, nullptr);
    Poco::Net::DatagramSocket receiver(Poco::Net::SocketAddress("127.0.0.1", 0), false);
    const int port = receiver.address().port();

    int sent = 0;
    int depth = 0;
    int deepest = 0;
    std::function<void()> send = [&]
    {
        sender->sendToAsync("127.0.0.1", port, "state", [&](bool, const Error&)
                            {
                                ++depth;
                                deepest = std::max(deepest, depth);
                                if (++sent < kSends)
                                {
                                    send();
                                    sender->flush();
                                }
                                --depth; });
    };
    send();
    sender->flush();
    ASSERT_TRUE(NetworkTestHelpers::pollUntil(scheduler, [&sent]
                                              { return sent == kSends; }));
    EXPECT_EQ(deepest, 1);

    std::vector<std::string> ended;
    for (const char* name : {"first", "second", "third"})
    {
        sender->sendToAsync("127.0.0.1", port, name, [&sender, &ended, name](bool ok, const Error&)
                            {
                                ended.push_back(std::string(name) + (ok ? " sent" : " failed"));
                                if (ended.size() == 1)
                                {
                                    sender->close();
                                } });
    }

    sender->flush();
    ASSERT_TRUE(NetworkTestHelpers::pollUntil(scheduler, [&ended]
                                              { return ended.size() == 3; }));
    EXPECT_EQ(ended, (std::vector<std::string>{"first sent", "second failed", "third failed"}));
    EXPECT_NO_THROW(sender->flush());
}

// The families of a host take turns, starting with the one that the resolver of the system names first, and each keeps its order.
TEST(NetworkWithoutLua, AlternatesTheFamiliesOfAHost)
{
    struct Case
    {
        std::vector<std::string> found;
        std::vector<std::string> ordered;
    };
    const std::vector<Case> cases{
        {{}, {}},
        {{"10.0.0.1"}, {"10.0.0.1"}},
        {{"10.0.0.1", "10.0.0.2"}, {"10.0.0.1", "10.0.0.2"}},
        {{"2001:db8::1", "2001:db8::2", "2001:db8::3", "10.0.0.1", "10.0.0.2"}, {"2001:db8::1", "10.0.0.1", "2001:db8::2", "10.0.0.2", "2001:db8::3"}},
        {{"10.0.0.1", "2001:db8::1", "2001:db8::2", "2001:db8::3"}, {"10.0.0.1", "2001:db8::1", "2001:db8::2", "2001:db8::3"}},
        {{"10.0.0.1", "10.0.0.2", "2001:db8::1"}, {"10.0.0.1", "2001:db8::1", "10.0.0.2"}},
    };
    for (const Case& item : cases)
    {
        std::vector<Poco::Net::SocketAddress> found;
        for (const std::string& address : item.found)
        {
            found.emplace_back(address, static_cast<Poco::UInt16>(80));
        }

        std::vector<std::string> ordered;
        for (const Poco::Net::SocketAddress& address : varn::runtime::AddressOrder::alternate(found))
        {
            ordered.push_back(address.host().toString());
        }

        EXPECT_EQ(ordered, item.ordered);
    }
}

// The name of this machine has an address of each family, and the listener serves one of them alone.
TEST(NetworkWithoutLua, AConnectGoesOnToTheNextAddressOfAHost)
{
    for (const char* address : {"127.0.0.1", "::1"})
    {
        varn::runtime::Scheduler scheduler;
        std::shared_ptr<TcpListener> listener;
        std::shared_ptr<TcpConnection> client;
        std::string failure;
        SocketTransport::listenAsync(scheduler, address, 0, TcpListenOptions{}, [&listener](std::shared_ptr<TcpListener> opened, const Error&)
                                     { listener = std::move(opened); });

        // A machine without IPv6 has no listener there.
        if (listener == nullptr)
        {
            continue;
        }

        std::vector<std::string> addresses;
        bool answered = false;
        SocketTransport::resolveAsync(scheduler, "localhost", [&addresses, &answered](bool, std::vector<std::string> found, const Error&)
                                      { addresses = std::move(found); answered = true; });
        ASSERT_TRUE(NetworkTestHelpers::pollUntil(scheduler, [&answered]
                                                  { return answered; }));
        if (std::find(addresses.begin(), addresses.end(), address) == addresses.end())
        {
            continue;
        }

        SocketTransport::connectAsync(scheduler, "localhost", *listener->endpoint().port, 5000, TcpListenOptions::kDefaultMaxQueuedBytes, [&client, &failure](std::shared_ptr<TcpConnection> connection, const Error& error)
                                      { client = std::move(connection); failure = error.message; });
        ASSERT_TRUE(NetworkTestHelpers::pollUntil(scheduler, [&client, &failure]
                                                  { return client != nullptr || !failure.empty(); }));
        EXPECT_EQ(failure, "") << address;
        if (client != nullptr)
        {
            client->close();
        }

        listener->close();
    }
}

// A peer that is gone answers a datagram with an error of the system, which ends no receive of a socket that serves many others.
TEST(NetworkWithoutLua, ASocketStillReceivesAfterAPeerIsGone)
{
    varn::runtime::Scheduler scheduler;
    std::shared_ptr<UdpSocket> server;
    std::shared_ptr<UdpSocket> client;
    std::shared_ptr<UdpSocket> gone;
    for (std::shared_ptr<UdpSocket>* socket : {&server, &client, &gone})
    {
        SocketTransport::bindUdpAsync(scheduler, "127.0.0.1", 0, TcpListenOptions::kDefaultMaxQueuedBytes, [socket](std::shared_ptr<UdpSocket> bound, const Error&)
                                      { *socket = std::move(bound); });
        ASSERT_NE(*socket, nullptr);
    }

    const int gonePort = *gone->endpoint().port;
    gone->close();
    server->sendToAsync("127.0.0.1", gonePort, "state", [](bool, const Error&) {});
    NetworkTestHelpers::pollFor(scheduler, std::chrono::milliseconds(50));

    std::string received;
    std::string failure;
    server->receiveFromAsync(64, [&received, &failure](bool, const UdpDatagram& datagram, const Error& error)
                             { received = datagram.data; failure = error.message; });
    client->sendToAsync("127.0.0.1", *server->endpoint().port, "input", [](bool, const Error&) {});
    ASSERT_TRUE(NetworkTestHelpers::pollUntil(scheduler, [&received, &failure]
                                              { return !received.empty() || !failure.empty(); }));
    EXPECT_EQ(received, "input");
    EXPECT_EQ(failure, "");
    server->close();
    client->close();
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
