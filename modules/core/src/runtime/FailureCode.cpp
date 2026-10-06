#include "varn/runtime/FailureCode.h"

namespace varn::runtime
{

// Answers the name a script reads as the `code` of a failure, the one list that every module of the network and the deadline of the combinators share.
std::string_view FailureCodes::name(FailureCode code)
{
    switch (code)
    {
    case FailureCode::Invalid:
        return "invalid";
    case FailureCode::Unavailable:
        return "unavailable";
    case FailureCode::AddressInUse:
        return "addressInUse";
    case FailureCode::Offline:
        return "offline";
    case FailureCode::Interrupted:
        return "interrupted";
    case FailureCode::Tls:
        return "tls";
    case FailureCode::Timeout:
        return "timeout";
    case FailureCode::Cancelled:
        return "cancelled";
    case FailureCode::Closed:
        return "closed";
    case FailureCode::TooLarge:
        return "tooLarge";
    case FailureCode::Redirect:
        return "redirect";
    case FailureCode::Callback:
        return "callback";
    }

    return "";
}

} // namespace varn::runtime
