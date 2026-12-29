#include "HttpClientFailureLua.h"

#include "varn/runtime/FailureCode.h"

namespace varn::http::client
{

// Rejects the promise of a request with the message of its failure and the name of its code.
// A connection that ends before the head of the response arrived never reached the server, and one that ends after it was interrupted.
void HttpClientFailureLua::reject(varn::async::Promise& promise, const Error& error, bool started)
{
    promise.reject(error.message, code(error.code, started));
}

varn::runtime::FailureCode HttpClientFailureLua::code(ErrorCode code, bool started)
{
    using varn::runtime::FailureCode;

    switch (code)
    {
    case ErrorCode::Invalid:
        return FailureCode::Invalid;
    case ErrorCode::Unavailable:
        return FailureCode::Unavailable;
    case ErrorCode::Network:
        return started ? FailureCode::Interrupted : FailureCode::Offline;
    case ErrorCode::Tls:
        return FailureCode::Tls;
    case ErrorCode::Timeout:
        return FailureCode::Timeout;
    case ErrorCode::Cancelled:
        return FailureCode::Cancelled;
    case ErrorCode::TooLarge:
        return FailureCode::TooLarge;
    case ErrorCode::Redirect:
        return FailureCode::Redirect;
    case ErrorCode::Callback:
    case ErrorCode::Interceptor:
        return FailureCode::Callback;
    }

    return FailureCode::Offline;
}

} // namespace varn::http::client
