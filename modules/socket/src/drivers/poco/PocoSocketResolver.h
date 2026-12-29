#pragma once

#include "varn/socket/SocketFailure.h"

#include <Poco/Net/SocketAddress.h>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace varn::runtime
{
class Scheduler;
}

namespace varn::socket
{

class PocoSocketResolver
{
public:
    using AddressCallback = std::function<void(std::optional<Poco::Net::SocketAddress> address, const Error& error)>;
    using CandidatesCallback = std::function<void(std::vector<Poco::Net::SocketAddress> candidates, const Error& error)>;
    using AddressesCallback = std::function<void(std::vector<std::string> addresses, const Error& error)>;

    PocoSocketResolver() = delete;

    static bool numeric(const std::string& host);
    static void resolveAsync(varn::runtime::Scheduler& scheduler, const std::string& host, int port, AddressCallback callback);
    static std::optional<Poco::Net::SocketAddress> resolve(const std::string& host, int port, Error& error);

    // Answers every address of the host for a connect, in the order to try them: that of the resolver of the system, with its families in turns, so one family that leads nowhere holds back only every second attempt.
    static void candidatesAsync(varn::runtime::Scheduler& scheduler, const std::string& host, int port, CandidatesCallback callback);
    static void addressesAsync(varn::runtime::Scheduler& scheduler, const std::string& host, AddressesCallback callback);

private:
    static std::vector<Poco::Net::SocketAddress> candidates(const std::string& host, int port, Error& error);
    static std::vector<std::string> addresses(const std::string& host, Error& error);
    template <typename LookUp, typename Callback>
    static void lookUpAsync(varn::runtime::Scheduler& scheduler, const std::string& host, LookUp lookUp, Callback callback);
};

} // namespace varn::socket
