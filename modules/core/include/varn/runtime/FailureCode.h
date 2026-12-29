#pragma once

#include <string_view>

namespace varn::runtime
{

enum class FailureCode
{
    Invalid,
    Unavailable,
    AddressInUse,
    Offline,
    Interrupted,
    Tls,
    Timeout,
    Cancelled,
    Closed,
    TooLarge,
    Redirect,
    Callback,
};

class FailureCodes
{
public:
    FailureCodes() = delete;

    static std::string_view name(FailureCode code);
};

} // namespace varn::runtime
