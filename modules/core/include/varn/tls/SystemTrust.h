#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

struct ssl_ctx_st;
struct ssl_st;
struct x509_st;
struct x509_store_ctx_st;

namespace varn::tls
{

class TrustCheck;

class SystemTrust
{
public:
    SystemTrust() = delete;

    // Makes a client context trust what the system trusts, or the bundle that `CaBundle` names for a host that ships its own.
    static void install(ssl_ctx_st* context);

#if !defined(_WIN32)
    // Reads every certificate in the files of a folder, whatever the files are called, but those that the folder of removed certificates holds too. A damaged file is left out. The caller owns the certificates.
    static std::vector<x509_st*> readFolder(const std::string& folder, const std::string& removed);
#endif

private:
#if defined(__APPLE__)
    static int verifyBySystem(x509_store_ctx_st* store, void* user);
#endif
#if !defined(_WIN32)
    static int verifyByFolder(x509_store_ctx_st* store, void* user);
    static std::vector<x509_st*> readFiles(const std::string& folder);
    static std::string findRemovedFolder();
#endif
    static TrustCheck* findCheck(x509_store_ctx_st* store);
};

// Lets the handshake of one session wait while a worker does what the trust of the system takes, such as reading its roots or asking it about a chain, so the thread of the session never does. A session without one does it at once, on its own thread.
class TrustCheck
{
    friend class SystemTrust;

public:
    TrustCheck();
    ~TrustCheck();

    TrustCheck(const TrustCheck&) = delete;
    TrustCheck& operator=(const TrustCheck&) = delete;

    // The session keeps no hold of the check, which has to outlive it.
    void attach(ssl_st* session);

    // The work that a paused handshake waits for, which any thread runs once and which outlives the check. The handshake then goes on with the next `SSL_do_handshake`.
    std::function<void()> takeWork();

private:
    struct State;

    static int getIndex();

    // Pauses the handshake for the work and answers whether the work is still to be done.
    bool waitFor(ssl_st* session, std::function<void(State&)> work);

    std::shared_ptr<State> state;
};

} // namespace varn::tls
