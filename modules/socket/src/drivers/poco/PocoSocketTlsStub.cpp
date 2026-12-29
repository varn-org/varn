#include "varn/socket/SocketTransport.h"

#include "PocoSocketStream.h"

#include <memory>
#include <string>

namespace varn::socket
{

std::shared_ptr<ConnectAttempt> SocketTransport::connectTlsAsync(varn::runtime::Scheduler& /*scheduler*/, const std::string& /*host*/, int /*port*/, int /*timeoutMs*/, bool /*verify*/, std::size_t /*maxQueuedBytes*/, ConnectCallback callback)
{
    callback(nullptr, Error{varn::runtime::FailureCode::Unavailable, "TLS support was not enabled in this build."});
    return std::make_shared<SettledConnectAttempt>();
}

void PocoStreamConnection::startTlsAsync(std::string /*host*/, bool /*verify*/, int /*timeoutMs*/, SendCallback callback)
{
    callback(false, Error{varn::runtime::FailureCode::Unavailable, "TLS support was not enabled in this build."});
}

} // namespace varn::socket
