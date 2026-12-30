#pragma once

#include "varn/tls/SystemTrust.h"

#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

struct bio_st;
struct ssl_st;

namespace varn::socket
{

class TlsSession
{
public:
    enum class Status
    {
        Ready,
        NeedsInput,
        NeedsTrust,
        Closed,
        Failed
    };

    struct ReadResult
    {
        Status status;
        std::size_t bytes;
    };

    TlsSession(const std::string& host, bool verify);

    TlsSession(const TlsSession&) = delete;
    TlsSession& operator=(const TlsSession&) = delete;

    void receiveCipher(const char* data, std::size_t size);
    void receiveEnd();
    Status handshake();

    // The work that a handshake which needs the trust of the system waits for, for a worker. The next `handshake` goes on after it.
    std::function<void()> takeTrustWork() { return check.takeWork(); }

    ReadResult read(char* buffer, std::size_t size);
    bool write(std::string_view plaintext);
    void closeNotify();
    std::size_t pendingCipher() const;
    std::string takeCipher();
    const std::string& failure() const { return error; }
    bool cutShort() const { return ended; }

private:
    struct SslRelease
    {
        void operator()(ssl_st* session) const;
    };

    struct BioRelease
    {
        void operator()(bio_st* buffer) const;
    };

    Status fail(int result);

    bool verify;
    varn::tls::TrustCheck check;
    std::unique_ptr<ssl_st, SslRelease> ssl;
    bio_st* input = nullptr;
    bio_st* output = nullptr;
    std::string error;
    bool ended = false;
};

} // namespace varn::socket
