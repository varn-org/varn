#pragma once

#include "varn/runtime/FailureCode.h"
#include "varn/socket/SocketTransport.h"

#include <Poco/Net/SocketAddress.h>

#include <cstddef>
#include <exception>
#include <string>

namespace varn::socket
{

class PocoSocketText
{
public:
    PocoSocketText() = delete;

    static constexpr const char* kSocketClosed = "The socket was closed.";

    static SocketEndpoint endpoint(const Poco::Net::SocketAddress& address);
    static std::string describe(const SocketEndpoint& endpoint);
    static std::string target(const std::string& host, int port);
    static Error socketClosed();
    static Error listenerClosed();
    static Error failure(varn::runtime::FailureCode code, const std::string& subject, const std::exception& error);
    static Error datagramFailure(const std::string& subject, const std::exception& error);
    static Error queueFull(std::size_t queued, std::size_t bytes, std::size_t limit);
    static Error timedOut(const std::string& address);
    static Error bindFailure(const std::string& address, const std::exception& error);
    static Error connectFailure(const std::string& address, const std::exception& error);
    static Error connectFailure(const std::string& address, int code);
    static Error resolveFailure(const std::string& host, const std::exception& error);

private:
    static std::string describe(const std::string& subject, const std::exception& error);
    static std::string systemFailure(const std::string& subject, int code);
    static std::string clause(std::string text);
};

} // namespace varn::socket
