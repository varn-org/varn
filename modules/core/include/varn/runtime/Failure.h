#pragma once

#include "varn/runtime/FailureCode.h"

#include <string>

namespace varn::runtime
{

struct Failure
{
    FailureCode code = FailureCode::Closed;
    std::string message;

    bool empty() const { return message.empty(); }
};

} // namespace varn::runtime
