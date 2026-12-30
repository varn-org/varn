#include "varn/socket/SocketTransport.h"

#include "PocoSocketBlocked.h"
#include "PocoSocketResolver.h"
#include "PocoSocketStream.h"
#include "PocoSocketText.h"

#include "varn/runtime/EventLoop.h"
#include "varn/runtime/FailureCode.h"
#include "varn/runtime/Scheduler.h"

#include <Poco/Net/ServerSocket.h>
#include <Poco/Net/SocketAddress.h>
#include <Poco/Net/StreamSocket.h>

#include <algorithm>
#include <cstddef>
#include <exception>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace varn::socket
{

using varn::runtime::EventLoop;
using varn::runtime::FailureCode;

namespace
{

// One connect from the lookup of its host to the settled socket, raced by its deadline when it has one.
// A host may have several addresses of which some lead nowhere, such as those of a network without a way to IPv6, so the next one starts once an attempt failed or stayed without an answer for a moment, and the first socket that connects wins.
class TcpConnectAttempt : public ConnectAttempt, public std::enable_shared_from_this<TcpConnectAttempt>
{
public:
    TcpConnectAttempt(varn::runtime::Scheduler& scheduler, const std::string& host, int port, std::size_t maxQueuedBytes, ConnectCallback callback)
        : scheduler(scheduler)
        , loop(scheduler.mainLoop())
        , maxQueuedBytes(maxQueuedBytes)
        , target(PocoSocketText::target(host, port))
        , callback(std::move(callback))
    {
    }

    // The deadline covers the lookup as well as the connect, so a slow resolver cannot hold the connect past it.
    void start(const std::string& host, int port, int timeoutMs)
    {
        auto self = shared_from_this();
        if (timeoutMs > 0)
        {
            // clang-format off
            deadline = loop.postDelayed(timeoutMs, [self]
            {
                self->expire();
            });
            // clang-format on
        }

        // clang-format off
        PocoSocketResolver::candidatesAsync(scheduler, host, port, [self](std::vector<Poco::Net::SocketAddress> found, const Error& error)
        {
            if (self->settled)
            {
                return;
            }

            if (found.empty())
            {
                self->settle(nullptr, error);
                return;
            }

            self->candidates = std::move(found);
            self->connectNext();
        });
        // clang-format on
    }

    void cancel() override
    {
        if (settled)
        {
            return;
        }

        settled = true;
        cancelTimers();
        closeAttempts();
        callback = nullptr;
    }

private:
    // The time that an address has to itself before the next one races it, as the connects of browsers give it.
    static constexpr long long kHeadStartMs = 250;

    struct Attempt
    {
        std::string target;
        Poco::Net::StreamSocket socket;
    };

    // Starts the next address, and the ones after it at once as long as they fail right away. The connect fails with the reason of its last address.
    void connectNext()
    {
        cancelTimer(headStart);
        while (next < candidates.size())
        {
            const Poco::Net::SocketAddress& address = candidates[next++];
            if (start(address))
            {
                waitForNext();
                return;
            }
        }

        if (attempts.empty())
        {
            settle(nullptr, failure);
        }
    }

    bool start(const Poco::Net::SocketAddress& address)
    {
        const std::string destination = address.toString();
        Poco::Net::StreamSocket socket;
        try
        {
            socket.connectNB(address);
        }
        catch (const std::exception& ex)
        {
            failure = PocoSocketText::connectFailure(destination, ex);
            return false;
        }

        // A platform that drops the packets of the socket records why as the connect sends them, so the connect fails with the cause instead of at its deadline.
        if (const std::string blocked = PocoSocketBlocked::reason(socket, destination); !blocked.empty())
        {
            socket.close();
            failure = Error{FailureCode::Offline, blocked};
            return false;
        }

        attempts.push_back({destination, socket});
        auto self = shared_from_this();
        // clang-format off
        loop.watchWrite(socket, [self, socket]() -> bool
        {
            self->complete(socket);
            return true;
        });
        // clang-format on
        return true;
    }

    void waitForNext()
    {
        if (next == candidates.size())
        {
            return;
        }

        auto self = shared_from_this();
        // clang-format off
        headStart = loop.postDelayed(kHeadStartMs, [self]
        {
            self->headStart = 0;
            if (!self->settled)
            {
                self->connectNext();
            }
        });
        // clang-format on
    }

    void complete(const Poco::Net::StreamSocket& socket)
    {
        if (settled)
        {
            return;
        }

        // clang-format off
        const auto found = std::find_if(attempts.begin(), attempts.end(), [&socket](const Attempt& attempt) { return attempt.socket == socket; });
        // clang-format on
        Attempt attempt = std::move(*found);
        attempts.erase(found);

        std::optional<Error> refused;
        try
        {
            if (const int code = attempt.socket.impl()->socketError(); code != 0)
            {
                refused = PocoSocketText::connectFailure(attempt.target, code);
            }
        }
        catch (const std::exception& ex)
        {
            refused = PocoSocketText::connectFailure(attempt.target, ex);
        }

        if (!refused)
        {
            closeAttempts();
            settle(std::make_shared<PocoStreamConnection>(attempt.socket, scheduler, maxQueuedBytes), Error{});
            return;
        }

        failure = *refused;
        connectNext();
    }

    void expire()
    {
        if (settled)
        {
            return;
        }

        settled = true;
        deadline = 0;
        cancelTimers();

        std::string blocked;
        for (const Attempt& attempt : attempts)
        {
            target = attempt.target;
            blocked = blocked.empty() ? PocoSocketBlocked::reason(attempt.socket, attempt.target) : blocked;
        }

        closeAttempts();
        callback(nullptr, blocked.empty() ? PocoSocketText::timedOut(target) : Error{FailureCode::Offline, blocked});
    }

    void settle(std::shared_ptr<TcpConnection> connection, const Error& error)
    {
        settled = true;
        cancelTimers();
        callback(std::move(connection), error);
    }

    void cancelTimers()
    {
        cancelTimer(deadline);
        cancelTimer(headStart);
    }

    void cancelTimer(EventLoop::TimerId& timer)
    {
        if (timer != 0)
        {
            loop.cancelTimer(timer);
            timer = 0;
        }
    }

    // Closing a socket runs the handler that watches it, which finds the connect settled.
    void closeAttempts()
    {
        settled = true;
        for (const Attempt& attempt : std::exchange(attempts, {}))
        {
            loop.closeSocket(attempt.socket);
        }
    }

    varn::runtime::Scheduler& scheduler;
    EventLoop& loop;
    std::size_t maxQueuedBytes;
    std::string target;
    ConnectCallback callback;
    std::vector<Poco::Net::SocketAddress> candidates;
    std::size_t next = 0;
    std::vector<Attempt> attempts;
    Error failure;
    EventLoop::TimerId deadline = 0;
    EventLoop::TimerId headStart = 0;
    bool settled = false;
};

class PocoTcpListen
{
public:
    // Windows lets another socket take over a port bound with `SO_REUSEADDR`, so a listener binds there with `SO_EXCLUSIVEADDRUSE`, which Poco sets when reuse is off.
#if defined(_WIN32)
    static constexpr bool kReuseAddress = false;
#else
    static constexpr bool kReuseAddress = true;
#endif
};

} // namespace

std::shared_ptr<ConnectAttempt> SocketTransport::connectAsync(varn::runtime::Scheduler& scheduler, const std::string& host, int port, int timeoutMs, std::size_t maxQueuedBytes, ConnectCallback callback)
{
    auto attempt = std::make_shared<TcpConnectAttempt>(scheduler, host, port, maxQueuedBytes, std::move(callback));
    attempt->start(host, port, timeoutMs);
    return attempt;
}

// Binds without `SO_REUSEPORT` unless asked, so a second listener on a busy port fails instead of sharing it, while `SO_REUSEADDR` on POSIX still lets a restarted program bind a port in `TIME_WAIT`.
void SocketTransport::listenAsync(varn::runtime::Scheduler& scheduler, const std::string& host, int port, const TcpListenOptions& options, ListenCallback callback)
{
#if defined(_WIN32)
    if (options.reusePort)
    {
        callback(nullptr, Error{FailureCode::Unavailable, "The option \"reusePort\" is not available on Windows."});
        return;
    }
#endif

    // clang-format off
    PocoSocketResolver::resolveAsync(scheduler, host, port, [&scheduler, options, callback = std::move(callback)](std::optional<Poco::Net::SocketAddress> address, const Error& error)
    {
        if (!address)
        {
            callback(nullptr, error);
            return;
        }

        std::shared_ptr<TcpListener> listener;
        try
        {
            Poco::Net::ServerSocket server;
            server.bind(*address, PocoTcpListen::kReuseAddress, options.reusePort);
            server.listen(options.backlog);
            listener = std::make_shared<PocoStreamListener>(std::move(server), scheduler, options.maxQueuedBytes);
        }
        catch (const std::exception& ex)
        {
            callback(nullptr, PocoSocketText::bindFailure(address->toString(), ex));
            return;
        }

        callback(std::move(listener), Error{});
    });
    // clang-format on
}

} // namespace varn::socket
