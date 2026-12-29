#pragma once

#include "../../HttpClientPerform.h"

#include <Poco/Net/HTTPClientSession.h>
#include <Poco/Net/HTTPResponse.h>
#include <Poco/Net/SocketAddress.h>
#include <Poco/Net/StreamSocket.h>
#include <Poco/URI.h>

#include <chrono>
#include <cstdint>
#include <istream>
#include <memory>
#include <optional>
#include <ostream>
#include <string>
#include <vector>

#if defined(VARN_ENABLE_TLS)
#include <Poco/Net/Context.h>
#endif

namespace varn::http::client
{

class PocoClientExchange
{
public:
    PocoClientExchange() = delete;

    static void perform(HttpClientConnections& connections, const Poco::URI& uri, const Hop& hop, HttpClientTransfer& transfer, const HeadFn& onHead);

private:
    class Deadline;
    class Interruption;

    static std::unique_ptr<Poco::Net::HTTPClientSession> open(const Poco::URI& uri, bool verifyTls, const Deadline& deadline, HttpClientTransfer& transfer, Interruption& interruption);
    static Poco::Net::StreamSocket connect(const std::string& host, Poco::UInt16 port, const Deadline& deadline, HttpClientTransfer& transfer);
    static std::vector<Poco::Net::SocketAddress> candidates(const std::string& host, Poco::UInt16 port);
    static bool exchange(Poco::Net::HTTPClientSession& session, const Poco::URI& uri, const Hop& hop, HttpClientTransfer& transfer, const HeadFn& onHead, bool& answered);
    static void sendSource(Poco::Net::HTTPClientSession& session, std::ostream& os, const Deadline& deadline, HttpClientTransfer& transfer);
    static bool readBody(Poco::Net::HTTPClientSession& session, std::istream& rs, const Deadline& deadline, std::optional<std::uint64_t> length, HttpClientTransfer& transfer);
    static bool drain(Poco::Net::HTTPClientSession& session, std::istream& rs, const Deadline& deadline);
    static bool replayable(const Hop& hop, const HttpClientTransfer& transfer);
    static Headers collectHeaders(const Poco::Net::HTTPResponse& response);
#if defined(VARN_ENABLE_TLS)
    static Poco::Net::Context::Ptr tlsClientContext(bool verify);
    static Poco::Net::Context::Ptr createTlsClientContext(bool verify);
    static void ensureTlsClientInitialized();
#endif
};

} // namespace varn::http::client
