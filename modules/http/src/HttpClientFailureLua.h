#pragma once

#include "varn/async/Promise.h"
#include "varn/http/HttpClientTypes.h"
#include "varn/runtime/FailureCode.h"

namespace varn::http::client
{

class HttpClientFailureLua
{
public:
    HttpClientFailureLua() = delete;

    static void reject(varn::async::Promise& promise, const Error& error, bool started);

private:
    static varn::runtime::FailureCode code(ErrorCode code, bool started);
};

} // namespace varn::http::client
