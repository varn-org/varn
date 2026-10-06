#pragma once

#include "varn/runtime/Failure.h"

#include <stdexcept>
#include <utility>

namespace varn::socket
{

using Error = varn::runtime::Failure;

class SocketFailure : public std::runtime_error
{
public:
    explicit SocketFailure(Error error)
        : std::runtime_error(error.message)
        , failure(std::move(error))
    {
    }

    const Error& error() const { return failure; }

private:
    Error failure;
};

} // namespace varn::socket
