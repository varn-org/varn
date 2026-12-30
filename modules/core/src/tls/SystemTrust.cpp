#include "varn/tls/SystemTrust.h"

#include "varn/tls/CaBundle.h"

// OpenSSL undefines the names of `wincrypt.h` that collide with its own only when it is included after it.
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <wincrypt.h>
#endif

#if defined(__APPLE__)
#include <Security/Security.h>
#endif

#if defined(__ANDROID__)
#include <unistd.h>
#endif

#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace varn::tls
{

// What the worker finds out, which the session reads only after the worker is done.
struct TrustCheck::State
{
    std::function<void(State&)> work;
    bool asked = false;
    std::atomic<bool> done{false};
    int verdict = X509_V_ERR_CERT_REJECTED;
};

TrustCheck::TrustCheck()
    : state(std::make_shared<State>())
{
}

TrustCheck::~TrustCheck() = default;

void TrustCheck::attach(ssl_st* session)
{
    if (SSL_set_ex_data(session, getIndex(), this) != 1)
    {
        throw std::runtime_error("The check of the certificate could not be prepared.");
    }
}

// The place among the extra data of a session that no other code uses.
int TrustCheck::getIndex()
{
    static const int index = SSL_get_ex_new_index(0, nullptr, nullptr, nullptr, nullptr);
    return index;
}

std::function<void()> TrustCheck::takeWork()
{
    std::function<void(State&)> work = std::exchange(state->work, nullptr);
    if (!work)
    {
        return nullptr;
    }

    // clang-format off
    return [state = state, work = std::move(work)]
    {
        try
        {
            work(*state);
        }
        catch (const std::exception&)
        {
            // The certificate stays refused, as it is before anyone judged it, and the handshake goes on to say so.
        }

        state->done.store(true, std::memory_order_release);
    };
    // clang-format on
}

bool TrustCheck::waitFor(ssl_st* session, std::function<void(State&)> work)
{
    if (state->done.load(std::memory_order_acquire))
    {
        return false;
    }

    // A handshake that something else drives on meanwhile, such as a packet that arrives again, asks for no second work.
    if (!state->asked)
    {
        state->asked = true;
        state->work = std::move(work);
    }

    SSL_set_retry_verify(session);
    return true;
}

TrustCheck* SystemTrust::findCheck(X509_STORE_CTX* store)
{
    auto* session = static_cast<SSL*>(X509_STORE_CTX_get_ex_data(store, SSL_get_ex_data_X509_STORE_CTX_idx()));
    return session != nullptr ? static_cast<TrustCheck*>(SSL_get_ex_data(session, TrustCheck::getIndex())) : nullptr;
}

// The bundled OpenSSL ships no trust store, so a context verifies against what the system trusts: the bundle or the folder of roots on POSIX, the system itself on Apple platforms and the root store of Windows.
#if defined(_WIN32)
void SystemTrust::install(ssl_ctx_st* context)
{
    HCERTSTORE system = CertOpenSystemStoreW(0, L"ROOT");
    if (system == nullptr)
    {
        throw std::runtime_error("The trusted root certificates of Windows could not be opened: " + std::system_category().message(static_cast<int>(GetLastError())) + ".");
    }

    X509_STORE* store = SSL_CTX_get_cert_store(context);
    int added = 0;
    for (PCCERT_CONTEXT certificate = CertEnumCertificatesInStore(system, nullptr); certificate != nullptr; certificate = CertEnumCertificatesInStore(system, certificate))
    {
        const unsigned char* der = certificate->pbCertEncoded;
        X509* parsed = d2i_X509(nullptr, &der, static_cast<long>(certificate->cbCertEncoded));
        if (parsed == nullptr)
        {
            continue;
        }

        if (X509_STORE_add_cert(store, parsed) == 1)
        {
            ++added;
        }

        X509_free(parsed);
    }

    CertCloseStore(system, 0);
    ERR_clear_error();

    if (added == 0)
    {
        throw std::runtime_error("No trusted root certificate was found in the system store of Windows.");
    }
}
#else
void SystemTrust::install(ssl_ctx_st* context)
{
    const std::string& bundle = CaBundle::resolve();

#if defined(__APPLE__)
    // Apple platforms let no app read the roots of the system, so the system itself judges every chain, unless the host ships a bundle of its own.
    if (bundle.empty())
    {
        SSL_CTX_set_cert_verify_callback(context, &SystemTrust::verifyBySystem, nullptr);
        return;
    }
#endif

    if (bundle.empty())
    {
        throw std::runtime_error("No CA trust store was found for certificate verification: " + CaBundle::describeSearch() + ".");
    }

    std::error_code ec;
    if (std::filesystem::is_directory(bundle, ec))
    {
        SSL_CTX_set_cert_verify_callback(context, &SystemTrust::verifyByFolder, nullptr);
        return;
    }

    if (SSL_CTX_load_verify_locations(context, bundle.c_str(), nullptr) == 1)
    {
        return;
    }

    char reason[256] = {};
    ERR_error_string_n(ERR_get_error(), reason, sizeof(reason));
    ERR_clear_error();
    throw std::runtime_error("The CA trust store \"" + bundle + "\" could not be loaded: " + reason + ".");
}

namespace
{

// The roots of the folder that `CaBundle` names, read once for the process, which other threads may still use at its exit.
class FolderRoots
{
public:
    // clang-format off
    static STACK_OF(X509)* find() { return roots.load(std::memory_order_acquire); }
    // clang-format on

    static void read(const std::string& folder, const std::string& removed)
    {
        const std::scoped_lock lock(mutex);
        if (find() != nullptr)
        {
            return;
        }

        const std::vector<X509*> found = SystemTrust::readFolder(folder, removed);
        STACK_OF(X509)* stack = found.empty() ? nullptr : sk_X509_new_reserve(nullptr, static_cast<int>(found.size()));
        for (X509* root : found)
        {
            if (stack == nullptr || sk_X509_push(stack, root) == 0)
            {
                X509_free(root);
            }
        }

        roots.store(stack, std::memory_order_release);
    }

private:
    static inline std::mutex& mutex = *new std::mutex();
    static inline std::atomic<STACK_OF(X509)*> roots{nullptr};
};

} // namespace

// The chain and the name are checked as ever, by OpenSSL, against the roots of the folder alone. OpenSSL by itself would find a root only in a file named after its own hash of the name, while Android names its files after an older hash.
int SystemTrust::verifyByFolder(X509_STORE_CTX* store, void*)
{
    X509_STORE_CTX_set_error(store, X509_V_ERR_UNABLE_TO_GET_ISSUER_CERT_LOCALLY);
    try
    {
        TrustCheck* check = findCheck(store);
        if (FolderRoots::find() == nullptr && check != nullptr)
        {
            auto* session = static_cast<SSL*>(X509_STORE_CTX_get_ex_data(store, SSL_get_ex_data_X509_STORE_CTX_idx()));
            // clang-format off
            const bool waits = check->waitFor(session, [](TrustCheck::State&)
            {
                FolderRoots::read(CaBundle::resolve(), findRemovedFolder());
            });
            // clang-format on

            if (waits)
            {
                return 1;
            }
        }
        else if (check == nullptr)
        {
            FolderRoots::read(CaBundle::resolve(), findRemovedFolder());
        }
    }
    catch (const std::exception&)
    {
        // No root is known then, so the certificate stays untrusted with the error set above.
    }

    STACK_OF(X509)* roots = FolderRoots::find();
    if (roots == nullptr)
    {
        return 0;
    }

    X509_STORE_CTX_set_error(store, X509_V_OK);
    X509_STORE_CTX_set0_trusted_stack(store, roots);
    return X509_verify_cert(store);
}

std::vector<X509*> SystemTrust::readFolder(const std::string& folder, const std::string& removed)
{
    std::vector<X509*> roots = readFiles(folder);
    const std::vector<X509*> refused = removed.empty() ? std::vector<X509*>() : readFiles(removed);

    // clang-format off
    std::erase_if(roots, [&refused](X509* root)
    {
        const bool gone = std::any_of(refused.begin(), refused.end(), [root](X509* other) { return X509_cmp(root, other) == 0; });
        if (gone)
        {
            X509_free(root);
        }

        return gone;
    });
    // clang-format on

    for (X509* root : refused)
    {
        X509_free(root);
    }

    return roots;
}

// The certificates of a file end with an error that says it holds no more, as those of a damaged file do.
std::vector<X509*> SystemTrust::readFiles(const std::string& folder)
{
    std::vector<X509*> read;
    std::error_code ec;
    for (std::filesystem::directory_iterator entry(folder, ec); !ec && entry != std::filesystem::directory_iterator(); entry.increment(ec))
    {
        const std::unique_ptr<BIO, decltype(&BIO_free)> file(BIO_new_file(entry->path().c_str(), "r"), &BIO_free);
        while (X509* certificate = file ? PEM_read_bio_X509(file.get(), nullptr, nullptr, nullptr) : nullptr)
        {
            read.push_back(certificate);
        }
    }

    ERR_clear_error();
    return read;
}

// The settings of Android let a person turn off a root of the system, whose copy then stands in a folder of that person. The certificates that a person added stay out, as Android keeps them out of an app that does not ask for them.
std::string SystemTrust::findRemovedFolder()
{
#if defined(__ANDROID__)
    constexpr uid_t kIdsOfAPerson = 100000;
    const char* data = std::getenv("ANDROID_DATA");
    return std::string(data != nullptr ? data : "/data") + "/misc/user/" + std::to_string(getuid() / kIdsOfAPerson) + "/cacerts-removed";
#else
    return std::string();
#endif
}
#endif

#if defined(__APPLE__)
namespace
{

template <typename Reference>
class AppleObject
{
public:
    explicit AppleObject(Reference reference) noexcept
        : reference(reference)
    {
    }

    ~AppleObject()
    {
        if (reference != nullptr)
        {
            CFRelease(reference);
        }
    }

    AppleObject(const AppleObject&) = delete;
    AppleObject& operator=(const AppleObject&) = delete;

    Reference get() const { return reference; }

private:
    Reference reference;
};

// What a connection asks the system: the whole chain that the server sent and the name or the address that it has to belong to.
class AppleTrust
{
public:
    explicit AppleTrust(X509_STORE_CTX* store)
        : selfSigned(X509_self_signed(X509_STORE_CTX_get0_cert(store), 0) == 1)
    {
        add(X509_STORE_CTX_get0_cert(store));
        STACK_OF(X509)* sent = X509_STORE_CTX_get0_untrusted(store);
        for (int index = 0; index < sk_X509_num(sent); ++index)
        {
            if (sk_X509_value(sent, index) != X509_STORE_CTX_get0_cert(store))
            {
                add(sk_X509_value(sent, index));
            }
        }

        X509_VERIFY_PARAM* expected = X509_STORE_CTX_get0_param(store);
        if (const char* host = X509_VERIFY_PARAM_get0_host(expected, 0); host != nullptr)
        {
            name = host;
            return;
        }

        char* address = X509_VERIFY_PARAM_get1_ip_asc(expected);
        name = address != nullptr ? address : "";
        OPENSSL_free(address);
    }

    // The system judges by the rules it gives every app and asks no network, since the connection waits for the answer.
    int judge() const
    {
        const AppleObject<CFMutableArrayRef> certificates(CFArrayCreateMutable(kCFAllocatorDefault, 0, &kCFTypeArrayCallBacks));
        for (const std::string& der : chain)
        {
            const AppleObject<CFDataRef> data(CFDataCreate(kCFAllocatorDefault, reinterpret_cast<const UInt8*>(der.data()), static_cast<CFIndex>(der.size())));
            const AppleObject<SecCertificateRef> certificate(data.get() != nullptr ? SecCertificateCreateWithData(kCFAllocatorDefault, data.get()) : nullptr);
            if (certificate.get() == nullptr || certificates.get() == nullptr)
            {
                return X509_V_ERR_CERT_REJECTED;
            }

            CFArrayAppendValue(certificates.get(), certificate.get());
        }

        const AppleObject<CFStringRef> host(name.empty() ? nullptr : CFStringCreateWithCString(kCFAllocatorDefault, name.c_str(), kCFStringEncodingUTF8));
        const AppleObject<SecPolicyRef> policy(SecPolicyCreateSSL(true, host.get()));
        SecTrustRef made = nullptr;
        if (chain.empty() || (!name.empty() && host.get() == nullptr) || policy.get() == nullptr || SecTrustCreateWithCertificates(certificates.get(), policy.get(), &made) != errSecSuccess)
        {
            return X509_V_ERR_CERT_REJECTED;
        }

        const AppleObject<SecTrustRef> trust(made);
        if (SecTrustSetNetworkFetchAllowed(trust.get(), false) != errSecSuccess)
        {
            return X509_V_ERR_CERT_REJECTED;
        }

        CFErrorRef reason = nullptr;
        const bool trusted = SecTrustEvaluateWithError(trust.get(), &reason);
        const AppleObject<CFErrorRef> refusal(reason);
        if (trusted)
        {
            return X509_V_OK;
        }

        return refusal.get() != nullptr ? toVerifyError(CFErrorGetCode(refusal.get())) : X509_V_ERR_CERT_REJECTED;
    }

private:
    void add(const X509* certificate)
    {
        unsigned char* der = nullptr;
        const int size = certificate != nullptr ? i2d_X509(certificate, &der) : 0;
        chain.emplace_back(reinterpret_cast<const char*>(der), size > 0 ? static_cast<std::size_t>(size) : 0);
        OPENSSL_free(der);
    }

    int toVerifyError(CFIndex code) const
    {
        switch (code)
        {
        case errSecHostNameMismatch:
            return X509_V_ERR_HOSTNAME_MISMATCH;
        case errSecCertificateExpired:
            return X509_V_ERR_CERT_HAS_EXPIRED;
        case errSecCertificateNotValidYet:
            return X509_V_ERR_CERT_NOT_YET_VALID;
        case errSecCertificateRevoked:
            return X509_V_ERR_CERT_REVOKED;
        case errSecNotTrusted:
        case errSecCreateChainFailed:
            return selfSigned ? X509_V_ERR_DEPTH_ZERO_SELF_SIGNED_CERT : X509_V_ERR_UNABLE_TO_GET_ISSUER_CERT_LOCALLY;
        default:
            return X509_V_ERR_CERT_REJECTED;
        }
    }

    bool selfSigned;
    std::vector<std::string> chain;
    std::string name;
};

} // namespace

int SystemTrust::verifyBySystem(X509_STORE_CTX* store, void*)
{
    int verdict = X509_V_ERR_CERT_REJECTED;
    try
    {
        const auto question = std::make_shared<const AppleTrust>(store);
        if (TrustCheck* check = findCheck(store); check != nullptr)
        {
            auto* session = static_cast<SSL*>(X509_STORE_CTX_get_ex_data(store, SSL_get_ex_data_X509_STORE_CTX_idx()));
            // clang-format off
            const bool waits = check->waitFor(session, [question](TrustCheck::State& state)
            {
                state.verdict = question->judge();
            });
            // clang-format on

            if (waits)
            {
                X509_STORE_CTX_set_error(store, verdict);
                return 1;
            }

            verdict = check->state->verdict;
        }
        else
        {
            verdict = question->judge();
        }
    }
    catch (const std::exception&)
    {
        // The certificate stays refused, as it is before anyone judged it.
    }

    X509_STORE_CTX_set_error(store, verdict);
    return verdict == X509_V_OK ? 1 : 0;
}
#endif

} // namespace varn::tls
