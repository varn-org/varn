#include "varn/socket/SocketTransport.h"

#include <memory>
#include <string>

namespace varn::socket
{

std::shared_ptr<ConnectAttempt> SocketTransport::connectAsync(varn::runtime::Scheduler& /*scheduler*/, const std::string& /*host*/, int /*port*/, int /*timeoutMs*/, std::size_t /*maxQueuedBytes*/, ConnectCallback callback)
{
    callback(nullptr, Error{varn::runtime::FailureCode::Unavailable, "The socket module is not available in this build."});
    return std::make_shared<SettledConnectAttempt>();
}

std::shared_ptr<ConnectAttempt> SocketTransport::connectTlsAsync(varn::runtime::Scheduler& /*scheduler*/, const std::string& /*host*/, int /*port*/, int /*timeoutMs*/, bool /*verify*/, std::size_t /*maxQueuedBytes*/, ConnectCallback callback)
{
    callback(nullptr, Error{varn::runtime::FailureCode::Unavailable, "The socket module is not available in this build."});
    return std::make_shared<SettledConnectAttempt>();
}

void SocketTransport::connectUnixAsync(varn::runtime::Scheduler& /*scheduler*/, const std::string& /*path*/, std::size_t /*maxQueuedBytes*/, ConnectCallback callback)
{
    callback(nullptr, Error{varn::runtime::FailureCode::Unavailable, "The socket module is not available in this build."});
}

void SocketTransport::listenAsync(varn::runtime::Scheduler& /*scheduler*/, const std::string& /*host*/, int /*port*/, const TcpListenOptions& /*options*/, ListenCallback callback)
{
    callback(nullptr, Error{varn::runtime::FailureCode::Unavailable, "The socket module is not available in this build."});
}

void SocketTransport::listenUnixAsync(varn::runtime::Scheduler& /*scheduler*/, const std::string& /*path*/, int /*backlog*/, std::size_t /*maxQueuedBytes*/, ListenCallback callback)
{
    callback(nullptr, Error{varn::runtime::FailureCode::Unavailable, "The socket module is not available in this build."});
}

void SocketTransport::bindUdpAsync(varn::runtime::Scheduler& /*scheduler*/, const std::string& /*host*/, int /*port*/, std::size_t /*maxQueuedBytes*/, BindCallback callback)
{
    callback(nullptr, Error{varn::runtime::FailureCode::Unavailable, "The socket module is not available in this build."});
}

void SocketTransport::resolveAsync(varn::runtime::Scheduler& /*scheduler*/, const std::string& /*host*/, ResolveCallback callback)
{
    callback(false, {}, Error{varn::runtime::FailureCode::Unavailable, "The socket module is not available in this build."});
}

} // namespace varn::socket
