#pragma once

#include "varn/http/HttpClientTypes.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace varn::http::client
{

class HttpClientInterceptor
{
public:
    struct Answer
    {
        ResponseHead head;
        std::string body;
    };

    struct Outcome
    {
        std::optional<ResponseHead> head;
        std::string_view body;
        std::optional<Error> error;
    };

    virtual ~HttpClientInterceptor() = default;

    // Whether a request that is sent now has to pass, which any thread may ask, so a request that nothing waits for leaves at once.
    virtual bool intercepts() const = 0;

    // Runs on the loop thread before the request leaves, and changes it or answers it without a server.
    // The number is the one of the handle of the request, and what this throws fails the request with the code `Interceptor` and its message.
    virtual std::optional<Answer> prepare(std::uint64_t number, Request& request) = 0;

    // Runs on the loop thread once a request that `prepare` saw ended, before the completion of its caller, with the request as it left.
    // The outcome holds the head once it arrived, the error of a request that failed, and the body of one that did not where the caller gathered it whole.
    virtual void complete(std::uint64_t number, const Request& request, const Outcome& outcome) = 0;
};

} // namespace varn::http::client
