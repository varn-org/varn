#include "varn/socket/SocketTransport.h"

#include "PocoSocketStream.h"
#include "PocoSocketText.h"
#include "TlsSession.h"

#include "varn/runtime/EventLoop.h"
#include "varn/runtime/FailureCode.h"
#include "varn/runtime/Scheduler.h"

#include <algorithm>
#include <chrono>
#include <climits>
#include <cstdint>
#include <deque>
#include <exception>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

namespace varn::socket
{

using varn::runtime::EventLoop;
using varn::runtime::FailureCode;

// Runs TLS on the loop thread over the plain socket the loop already watches, so a receive and a send are in flight at once and no thread waits on the peer.
class TlsStream final : public SecureLayer
{
public:
    TlsStream(PocoStreamConnection& owner, std::string host, bool verify)
        : owner(owner)
        , host(std::move(host))
        , session(this->host, verify)
    {
    }

    // Starts the handshake, which fails and closes the connection once it runs past its deadline when it has one.
    void start(int timeoutMs, SendCallback callback)
    {
        handshakeDone = std::move(callback);
        if (timeoutMs > 0)
        {
            auto keep = owner.shared_from_this();
            // clang-format off
            deadline = owner.loop.postDelayed(timeoutMs, [this, keep, timeoutMs]
            {
                expire(timeoutMs);
            });
            // clang-format on
        }

        advanceHandshake();
    }

    void receive(int maxBytes, ReceiveCallback callback) override
    {
        if (!failure.empty())
        {
            callback(false, std::string(), failure);
            return;
        }

        if (ended)
        {
            callback(true, std::string(), Error{});
            return;
        }

        receives.push_back({maxBytes, std::move(callback)});

        if (established)
        {
            serveReceives();
        }
    }

    void send(std::string data, SendCallback callback) override
    {
        if (!failure.empty())
        {
            owner.unqueue(data.size());
            callback(false, failure);
            return;
        }

        if (!established)
        {
            held.push_back({false, std::move(data), std::move(callback)});
            return;
        }

        encrypt(std::move(data), std::move(callback));
    }

    void shutdownSend(SendCallback callback) override
    {
        if (!failure.empty())
        {
            callback(false, failure);
            return;
        }

        if (!established)
        {
            held.push_back({true, std::string(), std::move(callback)});
            return;
        }

        endSession(std::move(callback));
    }

    // A close waits for nothing, so the end of the session goes out only as far as the socket takes it at once.
    void close() override
    {
        if (!established || !failure.empty() || closeNotified)
        {
            return;
        }

        closeNotified = true;
        session.closeNotify();
        collect();

        try
        {
            while (cipherOffset < cipher.size())
            {
                const int wrote = owner.socket.sendBytes(cipher.data() + cipherOffset, chunkAt(cipherOffset));
                if (wrote <= 0)
                {
                    return;
                }

                cipherOffset += static_cast<std::size_t>(wrote);
            }
        }
        catch (const std::exception&)
        {
        }
    }

private:
    struct PendingReceive
    {
        int maxBytes;
        ReceiveCallback callback;
    };

    struct HeldSend
    {
        bool shutdown;
        std::string data;
        SendCallback callback;
    };

    struct InflightSend
    {
        std::uint64_t end;
        std::size_t plainBytes;
        bool shutdown;
        SendCallback callback;
    };

    static constexpr std::size_t kRawReadBytes = 64 * 1024;
    static constexpr std::size_t kCompactBytes = 64 * 1024;

    // The handshake goes on once a worker found out what the system says about the certificate. No read waits meanwhile, so nothing else drives the handshake, and a connection that closed meanwhile is answered here. The connection owns this stream for good, so holding it keeps both.
    void waitForTrust()
    {
        auto keep = owner.shared_from_this();
        EventLoop* loop = &owner.loop;
        // clang-format off
        owner.workers.post([this, keep = std::move(keep), loop, work = session.takeTrustWork()]() mutable
        {
            work();
            loop->post([this, keep = std::move(keep)]
            {
                if (owner.closed)
                {
                    failAll(owner.closeError());
                }
                else if (failure.empty())
                {
                    advanceHandshake();
                }
            });
        });
        // clang-format on
    }

    void advanceHandshake()
    {
        const TlsSession::Status status = session.handshake();
        collect();
        flush();

        if (status == TlsSession::Status::NeedsInput)
        {
            readRaw();
            return;
        }

        if (status == TlsSession::Status::NeedsTrust)
        {
            waitForTrust();
            return;
        }

        if (status != TlsSession::Status::Ready)
        {
            const std::string reason = status == TlsSession::Status::Closed ? "the peer closed the connection" : session.failure();
            failAll(PocoSocketText::failure(FailureCode::Tls, "The TLS handshake with " + host + " failed", std::runtime_error(reason)));
            return;
        }

        established = true;
        cancelDeadline();
        auto done = std::move(handshakeDone);
        handshakeDone = nullptr;
        done(true, Error{});

        std::deque<HeldSend> waiting = std::move(held);
        held.clear();
        for (auto& pending : waiting)
        {
            if (pending.shutdown)
            {
                shutdownSend(std::move(pending.callback));
                continue;
            }

            send(std::move(pending.data), std::move(pending.callback));
        }

        serveReceives();
    }

    void serveReceives()
    {
        while (!receives.empty() && failure.empty())
        {
            const int capped = std::min(receives.front().maxBytes, kMaxReceiveBytes);
            char* space = owner.receiveSpace(capped);
            const TlsSession::ReadResult result = session.read(space, static_cast<std::size_t>(capped));
            collect();
            flush();

            if (result.status == TlsSession::Status::NeedsInput)
            {
                readRaw();
                return;
            }

            if (result.status == TlsSession::Status::Failed)
            {
                failAll(sessionFailure("The receive from " + owner.peerText + " failed"));
                return;
            }

            PendingReceive served = std::move(receives.front());
            receives.pop_front();

            if (result.status == TlsSession::Status::Closed)
            {
                ended = true;
                served.callback(true, std::string(), Error{});
                continue;
            }

            served.callback(true, std::string(space, result.bytes), Error{});
        }
    }

    void encrypt(std::string data, SendCallback callback)
    {
        if (!session.write(data))
        {
            owner.unqueue(data.size());
            const Error error = sessionFailure("The send to " + owner.peerText + " failed");
            callback(false, error);
            failAll(error);
            return;
        }

        collect();
        inflight.push_back({produced, data.size(), false, std::move(callback)});
        flush();
        settleFlushed();
    }

    void endSession(SendCallback callback)
    {
        session.closeNotify();
        closeNotified = true;
        collect();
        inflight.push_back({produced, 0, true, std::move(callback)});
        flush();
        settleFlushed();
    }

    void collect()
    {
        if (session.pendingCipher() == 0)
        {
            return;
        }

        const std::string taken = session.takeCipher();
        if (cipherOffset >= kCompactBytes)
        {
            cipher.erase(0, cipherOffset);
            cipherOffset = 0;
        }

        cipher.append(taken);
        produced += taken.size();
    }

    int chunkAt(std::size_t offset) const
    {
        return static_cast<int>(std::min(cipher.size() - offset, static_cast<std::size_t>(INT_MAX)));
    }

    void readRaw()
    {
        if (reading)
        {
            return;
        }

        reading = true;
        auto keep = owner.shared_from_this();
        // clang-format off
        owner.loop.watchRead(owner.socket, [this, keep]() -> bool
        {
            return onReadable();
        });
        // clang-format on
    }

    bool onReadable()
    {
        if (owner.closed)
        {
            reading = false;
            failAll(owner.closeError());
            return true;
        }

        if (!rawBuffer)
        {
            rawBuffer = std::make_unique_for_overwrite<char[]>(kRawReadBytes);
        }

        try
        {
            const int received = owner.socket.receiveBytes(rawBuffer.get(), static_cast<int>(kRawReadBytes));
            if (received < 0)
            {
                return false;
            }

            if (received == 0)
            {
                session.receiveEnd();
            }
            else
            {
                session.receiveCipher(rawBuffer.get(), static_cast<std::size_t>(received));
            }
        }
        catch (const std::exception& ex)
        {
            reading = false;
            failAll(established ? PocoSocketText::failure(FailureCode::Closed, "The receive from " + owner.peerText + " failed", ex) : PocoSocketText::failure(FailureCode::Tls, "The TLS handshake with " + host + " failed", ex));
            return true;
        }

        reading = false;

        if (established)
        {
            serveReceives();
            return true;
        }

        advanceHandshake();
        return true;
    }

    void flush()
    {
        if (writing || cipherOffset == cipher.size())
        {
            return;
        }

        writing = true;
        auto keep = owner.shared_from_this();
        // clang-format off
        owner.loop.watchWrite(owner.socket, [this, keep]() -> bool
        {
            return onWritable();
        });
        // clang-format on
    }

    bool onWritable()
    {
        if (owner.closed)
        {
            writing = false;
            failAll(owner.closeError());
            return true;
        }

        Error error;
        bool blocked = false;
        try
        {
            while (cipherOffset < cipher.size())
            {
                const int wrote = owner.socket.sendBytes(cipher.data() + cipherOffset, chunkAt(cipherOffset));
                if (wrote < 0)
                {
                    blocked = true;
                    break;
                }

                if (wrote == 0)
                {
                    error = Error{FailureCode::Closed, "The connection to " + owner.peerText + " was closed before all data was sent."};
                    break;
                }

                cipherOffset += static_cast<std::size_t>(wrote);
                flushed += static_cast<std::uint64_t>(wrote);
            }
        }
        catch (const std::exception& ex)
        {
            error = PocoSocketText::failure(FailureCode::Closed, "The send to " + owner.peerText + " failed", ex);
        }

        // The callbacks run only once the guard of the I/O ended, so a callback that fails is never called again with that failure.
        if (blocked)
        {
            settleFlushed();
            return false;
        }

        if (!error.empty())
        {
            writing = false;
            failAll(error);
            return true;
        }

        cipher.clear();
        cipherOffset = 0;
        writing = false;
        settleFlushed();
        return true;
    }

    void settleFlushed()
    {
        while (!inflight.empty() && inflight.front().end <= flushed)
        {
            InflightSend done = std::move(inflight.front());
            inflight.pop_front();
            owner.unqueue(done.plainBytes);

            Error error;
            if (done.shutdown)
            {
                try
                {
                    owner.socket.shutdownSend();
                }
                catch (const std::exception& ex)
                {
                    error = PocoSocketText::failure(FailureCode::Closed, "The shutdown of " + owner.peerText + " failed", ex);
                }
            }

            done.callback(error.empty(), error);
        }
    }

    // Fails a handshake that ran past its deadline and closes the connection, which a half-finished handshake left unusable.
    void expire(int timeoutMs)
    {
        deadline = 0;
        if (established || !failure.empty())
        {
            return;
        }

        failAll(Error{FailureCode::Timeout, "The TLS handshake with " + host + " did not finish within " + std::to_string(timeoutMs) + " ms."});
        owner.expire();
    }

    void cancelDeadline()
    {
        if (deadline != 0)
        {
            owner.loop.cancelTimer(deadline);
            deadline = 0;
        }
    }

    // A peer that left without ending the session closed the connection, and any other failure is one of the session itself.
    Error sessionFailure(const std::string& subject) const
    {
        return PocoSocketText::failure(session.cutShort() ? FailureCode::Closed : FailureCode::Tls, subject, std::runtime_error(session.failure()));
    }

    // Every later operation answers the same failure.
    void failAll(const Error& error)
    {
        if (failure.empty())
        {
            failure = error;
        }

        cancelDeadline();
        if (handshakeDone)
        {
            auto done = std::move(handshakeDone);
            handshakeDone = nullptr;
            done(false, failure);
        }

        std::deque<PendingReceive> waitingReceives = std::move(receives);
        receives.clear();
        for (auto& pending : waitingReceives)
        {
            pending.callback(false, std::string(), failure);
        }

        std::deque<HeldSend> waitingHeld = std::move(held);
        held.clear();
        for (auto& pending : waitingHeld)
        {
            owner.unqueue(pending.data.size());
            pending.callback(false, failure);
        }

        std::deque<InflightSend> waitingInflight = std::move(inflight);
        inflight.clear();
        for (auto& pending : waitingInflight)
        {
            owner.unqueue(pending.plainBytes);
            pending.callback(false, failure);
        }
    }

    PocoStreamConnection& owner;
    std::string host;
    TlsSession session;
    SendCallback handshakeDone;
    std::deque<PendingReceive> receives;
    std::deque<HeldSend> held;
    std::deque<InflightSend> inflight;
    std::string cipher;
    std::size_t cipherOffset = 0;
    std::uint64_t produced = 0;
    std::uint64_t flushed = 0;
    std::unique_ptr<char[]> rawBuffer;
    Error failure;
    EventLoop::TimerId deadline = 0;
    bool established = false;
    bool ended = false;
    bool closeNotified = false;
    bool reading = false;
    bool writing = false;
};

// Starts TLS on the plain connection, which a receive of the plain stream still waiting would break, since it would take the answer of the server to the handshake.
void PocoStreamConnection::startTlsAsync(std::string host, bool verify, int timeoutMs, SendCallback callback)
{
    if (closed)
    {
        callback(false, closeError());
        return;
    }

    if (secure)
    {
        callback(false, Error{FailureCode::Invalid, "The socket already runs TLS."});
        return;
    }

    if (plainReceives > 0)
    {
        callback(false, Error{FailureCode::Invalid, "TLS cannot start while a receive waits on the socket. Await every receive before calling \"startTls\"."});
        return;
    }

    std::shared_ptr<TlsStream> stream;
    try
    {
        stream = std::make_shared<TlsStream>(*this, host, verify);
    }
    catch (const std::exception& ex)
    {
        callback(false, PocoSocketText::failure(FailureCode::Tls, "The TLS handshake with " + host + " failed", ex));
        return;
    }

    secure = stream;
    stream->start(timeoutMs, std::move(callback));
}

namespace
{

// The deadline covers the plain connect and the handshake together, so the handshake itself runs without one of its own.
class TlsConnectAttempt : public ConnectAttempt, public std::enable_shared_from_this<TlsConnectAttempt>
{
public:
    TlsConnectAttempt(EventLoop& loop, std::string host, int timeoutMs, bool verify, ConnectCallback callback)
        : loop(loop)
        , host(std::move(host))
        , timeoutMs(timeoutMs)
        , verify(verify)
        , started(std::chrono::steady_clock::now())
        , callback(std::move(callback))
    {
    }

    void start(varn::runtime::Scheduler& scheduler, int port, std::size_t maxQueuedBytes)
    {
        auto self = shared_from_this();
        // clang-format off
        plain = SocketTransport::connectAsync(scheduler, host, port, timeoutMs, maxQueuedBytes, [self](std::shared_ptr<TcpConnection> connection, const Error& error)
        {
            self->plain.reset();
            if (!connection)
            {
                self->callback(nullptr, error);
                return;
            }

            self->handshake(std::move(connection));
        });
        // clang-format on
    }

    // The plain connect is given up while it runs, and the connection once the handshake started.
    void cancel() override
    {
        if (settled)
        {
            return;
        }

        settled = true;
        if (deadline != 0)
        {
            loop.cancelTimer(deadline);
            deadline = 0;
        }

        if (plain)
        {
            plain->cancel();
            plain.reset();
        }

        if (connection)
        {
            connection->close();
            connection.reset();
        }

        callback = nullptr;
    }

private:
    void handshake(std::shared_ptr<TcpConnection> opened)
    {
        connection = std::move(opened);
        auto self = shared_from_this();

        if (timeoutMs > 0)
        {
            const auto spent = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
            const long long remaining = std::max<long long>(1, timeoutMs - spent);
            // clang-format off
            deadline = loop.postDelayed(remaining, [self]
            {
                self->expire();
            });
            // clang-format on
        }

        // clang-format off
        connection->startTlsAsync(host, verify, 0, [self](bool ok, const Error& error)
        {
            self->settle(ok, error);
        });
        // clang-format on
    }

    void settle(bool ok, const Error& error)
    {
        if (settled)
        {
            return;
        }

        settled = true;

        if (deadline != 0)
        {
            loop.cancelTimer(deadline);
        }

        auto established = std::move(connection);
        if (!ok)
        {
            established->close();
            callback(nullptr, error);
            return;
        }

        callback(std::move(established), Error{});
    }

    void expire()
    {
        if (settled)
        {
            return;
        }

        settled = true;
        deadline = 0;
        connection->close();
        connection.reset();
        callback(nullptr, Error{FailureCode::Timeout, "The TLS handshake with " + host + " did not finish within " + std::to_string(timeoutMs) + " ms."});
    }

    EventLoop& loop;
    std::string host;
    int timeoutMs;
    bool verify;
    std::chrono::steady_clock::time_point started;
    ConnectCallback callback;
    std::shared_ptr<ConnectAttempt> plain;
    std::shared_ptr<TcpConnection> connection;
    EventLoop::TimerId deadline = 0;
    bool settled = false;
};

} // namespace

std::shared_ptr<ConnectAttempt> SocketTransport::connectTlsAsync(varn::runtime::Scheduler& scheduler, const std::string& host, int port, int timeoutMs, bool verify, std::size_t maxQueuedBytes, ConnectCallback callback)
{
    auto attempt = std::make_shared<TlsConnectAttempt>(scheduler.mainLoop(), host, timeoutMs, verify, std::move(callback));
    attempt->start(scheduler, port, maxQueuedBytes);
    return attempt;
}

} // namespace varn::socket
