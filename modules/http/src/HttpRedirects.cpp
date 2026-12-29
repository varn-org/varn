#include "HttpRedirects.h"

#include "HttpClientFailure.h"
#include "HttpClientRules.h"
#include "HttpClientTransfer.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <exception>
#include <optional>
#include <utility>

namespace varn::http::client
{
namespace
{

class RedirectHelpers
{
public:
    RedirectHelpers() = delete;

    static std::string lowered(std::string text)
    {
        std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c)
                       { return static_cast<char>(std::tolower(c)); });

        return text;
    }

    // Answers the scheme and authority of a URL, which is what one origin is compared to another by.
    static std::string originOf(const std::string& url)
    {
        const std::size_t scheme = url.find("://");
        if (scheme == std::string::npos)
        {
            return {};
        }

        const std::size_t path = url.find_first_of("/?#", scheme + 3);
        return lowered(path == std::string::npos ? url : url.substr(0, path));
    }

    // Answers whether a location names a scheme, letters and digits in front of its first colon, so an address that its path or its query holds never counts as its own.
    static bool namesScheme(const std::string& location)
    {
        const std::size_t colon = location.find(':');
        if (colon == std::string::npos || colon == 0 || std::isalpha(static_cast<unsigned char>(location.front())) == 0)
        {
            return false;
        }

        // clang-format off
        return std::all_of(location.begin(), location.begin() + static_cast<std::ptrdiff_t>(colon), [](unsigned char c) { return std::isalnum(c) != 0 || c == '+' || c == '-' || c == '.'; });
        // clang-format on
    }

    // Answers a URL with its query and fragment taken off, which a relative location replaces.
    static std::string withoutQuery(const std::string& url)
    {
        const std::size_t cut = url.find_first_of("?#");
        return cut == std::string::npos ? url : url.substr(0, cut);
    }

    static void erase(Headers& headers, const std::string& name)
    {
        const std::string wanted = lowered(name);

        // clang-format off
        headers.erase(std::remove_if(headers.begin(), headers.end(), [&](const auto& header) { return lowered(header.first) == wanted; }), headers.end());
        // clang-format on
    }

    // Answers whether a redirect turns what was asked into a plain read of somewhere else, which a 303, a 301 and a 302 do for anything but a GET or a HEAD, as the fetch standard settled.
    // A GET or a HEAD stays what it was, and a 307 and a 308 exist precisely to keep the method and the body.
    static bool becomesGet(int status, const std::string& method)
    {
        const bool rewrites = status == 301 || status == 302 || status == 303;
        return rewrites && method != "GET" && method != "HEAD";
    }
};

} // namespace

bool HttpRedirects::moved(int status)
{
    return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

std::string HttpRedirects::locationOf(const Headers& headers, const std::string& base)
{
    for (const auto& header : headers)
    {
        if (RedirectHelpers::lowered(header.first) == "location" && !header.second.empty())
        {
            return resolve(base, header.second);
        }
    }

    return {};
}

std::string HttpRedirects::resolve(const std::string& base, const std::string& location)
{
    if (RedirectHelpers::namesScheme(location))
    {
        return location;
    }

    const std::string origin = RedirectHelpers::originOf(base);

    if (origin.empty())
    {
        return location;
    }

    // A location beginning with two slashes keeps the scheme and names a host of its own.
    if (location.rfind("//", 0) == 0)
    {
        const std::size_t scheme = base.find("://");
        return base.substr(0, scheme + 1) + location;
    }

    if (location.rfind('/', 0) == 0)
    {
        return origin + location;
    }

    // Anything else stands beside whatever the request already named.
    const std::string trimmed = RedirectHelpers::withoutQuery(base);
    const std::size_t slash = trimmed.find_last_of('/');

    if (slash == std::string::npos || slash < origin.size())
    {
        return origin + "/" + location;
    }

    // A location that is only a query keeps the whole path that the request named.
    if (location.front() == '?')
    {
        return trimmed + location;
    }

    return trimmed.substr(0, slash + 1) + location;
}

bool HttpRedirects::sameOrigin(const std::string& first, const std::string& second)
{
    return RedirectHelpers::originOf(first) == RedirectHelpers::originOf(second);
}

// Runs a transfer on the thread of a pool and follows the redirects its responses ask for, above the driver so every target answers the same way, and ends it with what the last hop answered, so no failure of a transport escapes the job of the pool.
void HttpRedirects::run(HttpClientConnections& connections, HttpClientTransfer& transfer)
{
    try
    {
        follow(connections, transfer);
        transfer.succeed();
    }
    catch (const HttpClientFailure& failure)
    {
        transfer.fail(failure.error());
    }
    catch (const std::exception& failure)
    {
        transfer.fail(Error{ErrorCode::Network, failure.what()});
    }
    catch (...)
    {
        transfer.fail(Error{ErrorCode::Network, "The request failed with a non-standard error."});
    }
}

void HttpRedirects::follow(HttpClientConnections& connections, HttpClientTransfer& transfer)
{
    // Each hop of the chain carries the body of the transfer until a redirect turns it into a plain read.
    const Request& request = transfer.request();
    Hop hop{request.method, request.url, request.headers, true};

    for (int count = 0;; ++count)
    {
        std::optional<ResponseHead> pointer;

        // A redirect's own body is nothing a caller asked for, so it is swallowed rather than delivered, and a redirect naming nowhere is the answer itself.
        // clang-format off
        const HeadFn answered = [&](ResponseHead& head)
        {
            head.url = hop.url;
            if (request.redirects != RedirectPolicy::Manual && moved(head.status) && !locationOf(head.headers, hop.url).empty())
            {
                pointer = std::move(head);
                return false;
            }

            return transfer.head(std::move(head));
        };
        // clang-format on

        HttpClientPerform::perform(connections, hop, transfer, answered);

        if (!pointer)
        {
            return;
        }

        if (request.redirects == RedirectPolicy::Error)
        {
            throw HttpClientFailure(ErrorCode::Redirect, "The request was redirected and redirects were refused.");
        }

        if (count == request.maxRedirects)
        {
            throw HttpClientFailure(ErrorCode::Redirect, "The request was redirected more times than it was allowed to be.");
        }

        // A location may name anything, so each hop is held to the rules of the first before any driver sees it.
        const std::string next = locationOf(pointer->headers, hop.url);
        if (const std::optional<Error> refused = HttpClientRules::urlRefusal(next))
        {
            throw HttpClientFailure(refused->code, refused->message);
        }

        // Credentials belong to the host they were meant for, so they do not travel to another one, and neither does a header of an interceptor, which may be a credential under any name.
        if (!sameOrigin(hop.url, next))
        {
            RedirectHelpers::erase(hop.headers, "authorization");
            RedirectHelpers::erase(hop.headers, "cookie");
            RedirectHelpers::erase(hop.headers, "proxy-authorization");

            // clang-format off
            hop.headers.erase(std::remove_if(hop.headers.begin(), hop.headers.end(), [&transfer](const auto& header) { return transfer.intercepted(header.first); }), hop.headers.end());
            // clang-format on
        }

        if (RedirectHelpers::becomesGet(pointer->status, hop.method))
        {
            hop.method = "GET";
            hop.withBody = false;
            RedirectHelpers::erase(hop.headers, "content-length");
            RedirectHelpers::erase(hop.headers, "content-type");
        }

        // A body that streams from the caller was read once and cannot be read again for the next hop.
        if (hop.withBody && request.bodySource)
        {
            throw HttpClientFailure(ErrorCode::Redirect, "The request body streams from \"bodySource\" and cannot be sent again to follow a redirect.");
        }

        hop.url = next;
    }
}

} // namespace varn::http::client
