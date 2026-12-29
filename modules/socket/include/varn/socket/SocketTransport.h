#pragma once

#include "varn/socket/SocketFailure.h"

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace varn::runtime
{
class Scheduler;
}

namespace varn::socket
{

class TcpConnection;
class TcpListener;
class UdpSocket;

struct SocketEndpoint
{
    std::string host;
    std::optional<int> port;
};

struct UdpDatagram
{
    std::string data;
    std::string host;
    int port = 0;
};

struct TcpListenOptions
{
    static constexpr int kDefaultBacklog = 64;
    static constexpr std::size_t kDefaultMaxQueuedBytes = 64 * 1024 * 1024;

    int backlog = kDefaultBacklog;
    bool reusePort = false;
    std::size_t maxQueuedBytes = kDefaultMaxQueuedBytes;
};

using ConnectCallback = std::function<void(std::shared_ptr<TcpConnection> connection, const Error& error)>;
using AcceptCallback = std::function<void(std::shared_ptr<TcpConnection> connection, const Error& error)>;
using ListenCallback = std::function<void(std::shared_ptr<TcpListener> listener, const Error& error)>;
using BindCallback = std::function<void(std::shared_ptr<UdpSocket> socket, const Error& error)>;
using ResolveCallback = std::function<void(bool ok, std::vector<std::string> addresses, const Error& error)>;
using ReceiveCallback = std::function<void(bool ok, std::string data, const Error& error)>;
using SendCallback = std::function<void(bool ok, const Error& error)>;
using ReceiveFromCallback = std::function<void(bool ok, const UdpDatagram& datagram, const Error& error)>;
using ReceiveManyCallback = std::function<void(bool ok, std::vector<UdpDatagram> datagrams, const Error& error)>;

class TcpConnection
{
public:
    virtual ~TcpConnection() = default;

    virtual void receiveAsync(int maxBytes, ReceiveCallback callback) = 0;
    virtual void sendAsync(std::string data, SendCallback callback) = 0;
    // Sends now what waits, as far as the system takes it, instead of in the next poll of the loop. A driver without it sends in the next poll.
    virtual void flush() {}
    virtual void shutdownSendAsync(SendCallback callback) = 0;
    virtual void startTlsAsync(std::string host, bool verify, int timeoutMs, SendCallback callback) = 0;
    virtual void setNoDelay(bool enabled) = 0;
    virtual void setKeepAlive(bool enabled) = 0;
    virtual std::size_t pendingBytes() const = 0;
    virtual const SocketEndpoint& localEndpoint() const = 0;
    virtual const SocketEndpoint& peerEndpoint() const = 0;
    virtual void close() = 0;
};

class TcpListener
{
public:
    virtual ~TcpListener() = default;

    virtual void acceptAsync(AcceptCallback callback) = 0;
    virtual const SocketEndpoint& endpoint() const = 0;
    virtual void close() = 0;
};

class UdpSocket
{
public:
    virtual ~UdpSocket() = default;

    virtual void sendToAsync(std::string host, int port, std::string data, SendCallback callback) = 0;
    virtual void receiveFromAsync(int maxBytes, ReceiveFromCallback callback) = 0;
    virtual void sendManyAsync(std::vector<UdpDatagram> datagrams, SendCallback callback) = 0;
    virtual void receiveManyAsync(int maxDatagrams, int maxBytes, ReceiveManyCallback callback) = 0;
    virtual void connectAsync(std::string host, int port, SendCallback callback) = 0;
    virtual void sendAsync(std::string data, SendCallback callback) = 0;
    // Sends now what waits, as far as the system takes it, instead of in the next poll of the loop. A driver without it sends in the next poll.
    virtual void flush() {}
    // Asks the system to hold this many bytes of datagrams while nobody reads the socket, of which it may give less, since it bounds the buffer of every program. A driver without it keeps the buffer that the system gives.
    virtual void setReceiveBuffer(int) {}
    virtual void setBroadcast(bool enabled) = 0;
    virtual void joinGroup(const std::string& group) = 0;
    virtual void leaveGroup(const std::string& group) = 0;
    virtual const SocketEndpoint& endpoint() const = 0;
    virtual void close() = 0;
};

// A connect that its caller may give up before it settles.
class ConnectAttempt
{
public:
    virtual ~ConnectAttempt() = default;

    // Gives up a connect that has not settled, on the thread that runs or polls the loop of its scheduler: its socket closes at once and its callback never runs.
    virtual void cancel() = 0;
};

// The attempt of a connect that failed before it was returned, which drivers without a capability answer with, so there is nothing left to give up.
class SettledConnectAttempt final : public ConnectAttempt
{
public:
    void cancel() override {}
};

class SocketTransport
{
public:
    SocketTransport() = delete;

    static std::shared_ptr<ConnectAttempt> connectAsync(varn::runtime::Scheduler& scheduler, const std::string& host, int port, int timeoutMs, std::size_t maxQueuedBytes, ConnectCallback callback);
    static std::shared_ptr<ConnectAttempt> connectTlsAsync(varn::runtime::Scheduler& scheduler, const std::string& host, int port, int timeoutMs, bool verify, std::size_t maxQueuedBytes, ConnectCallback callback);
    static void connectUnixAsync(varn::runtime::Scheduler& scheduler, const std::string& path, std::size_t maxQueuedBytes, ConnectCallback callback);
    static void listenAsync(varn::runtime::Scheduler& scheduler, const std::string& host, int port, const TcpListenOptions& options, ListenCallback callback);
    static void listenUnixAsync(varn::runtime::Scheduler& scheduler, const std::string& path, int backlog, std::size_t maxQueuedBytes, ListenCallback callback);
    static void bindUdpAsync(varn::runtime::Scheduler& scheduler, const std::string& host, int port, std::size_t maxQueuedBytes, BindCallback callback);
    static void resolveAsync(varn::runtime::Scheduler& scheduler, const std::string& host, ResolveCallback callback);
};

} // namespace varn::socket
