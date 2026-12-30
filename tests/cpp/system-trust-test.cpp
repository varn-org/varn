#include "drivers/poco/TlsSession.h"
#include "varn/runtime/Scheduler.h"
#include "varn/socket/SocketTransport.h"
#include "varn/tls/SystemTrust.h"

#include <gtest/gtest.h>

#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace
{

using varn::socket::TlsSession;
using varn::tls::SystemTrust;

using Key = std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)>;
using Certificate = std::unique_ptr<X509, decltype(&X509_free)>;

struct Identity
{
    Certificate certificate;
    Key key;
};

// Runs in a program of its own, since a process reads the roots that it trusts once.
class SystemTrustTest : public ::testing::Test
{
protected:
    static constexpr long kHour = 3600;

    static void SetUpTestSuite()
    {
        folder = std::filesystem::temp_directory_path() / ("varn-trust-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(folder / "roots");
        std::filesystem::create_directories(folder / "removed");
        root = new Identity(issue("The Known Authority", nullptr, true, kHour));
        middle = new Identity(issue("The Office Of The Known Authority", root, true, kHour));
        stranger = new Identity(issue("The Unknown Authority", nullptr, true, kHour));

        // Android names the file of a root after a hash that OpenSSL no longer looks for.
        write(folder / "roots" / "6187b673.0", root->certificate.get());
        std::ofstream(folder / "roots" / "damaged.0") << "-----BEGIN CERTIFICATE-----\nnothing\n-----END CERTIFICATE-----\n";
        setenv("SSL_CERT_FILE", (folder / "roots").c_str(), 1);
    }

    static void TearDownTestSuite()
    {
        delete root;
        delete middle;
        delete stranger;
        std::error_code ec;
        std::filesystem::remove_all(folder, ec);
    }

    // Issues a certificate of the name for the seconds from now on, which may lie in the past, signed by the issuer or by itself.
    static Identity issue(const std::string& name, const Identity* issuer, bool authority, long seconds)
    {
        Identity made{Certificate(X509_new(), &X509_free), Key(EVP_EC_gen("P-256"), &EVP_PKEY_free)};
        X509* certificate = made.certificate.get();
        static long serial = 1;
        X509_set_version(certificate, X509_VERSION_3);
        ASN1_INTEGER_set(X509_get_serialNumber(certificate), serial++);
        X509_gmtime_adj(X509_getm_notBefore(certificate), -2 * kHour);
        X509_gmtime_adj(X509_getm_notAfter(certificate), seconds);
        X509_set_pubkey(certificate, made.key.get());
        X509_NAME* subject = X509_get_subject_name(certificate);
        X509_NAME_add_entry_by_txt(subject, "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char*>(name.c_str()), -1, -1, 0);
        X509_set_issuer_name(certificate, issuer != nullptr ? X509_get_subject_name(issuer->certificate.get()) : subject);
        extend(certificate, NID_basic_constraints, authority ? "critical,CA:TRUE" : "critical,CA:FALSE");
        if (!authority)
        {
            extend(certificate, NID_subject_alt_name, "DNS:" + name);
        }

        EXPECT_NE(X509_sign(certificate, issuer != nullptr ? issuer->key.get() : made.key.get(), EVP_sha256()), 0);
        return made;
    }

    static void extend(X509* certificate, int kind, const std::string& value)
    {
        const std::unique_ptr<X509_EXTENSION, decltype(&X509_EXTENSION_free)> extension(X509V3_EXT_conf_nid(nullptr, nullptr, kind, value.c_str()), &X509_EXTENSION_free);
        ASSERT_TRUE(extension);
        ASSERT_EQ(X509_add_ext(certificate, extension.get(), -1), 1);
    }

    static void write(const std::filesystem::path& file, X509* certificate)
    {
        const std::unique_ptr<BIO, decltype(&BIO_free)> output(BIO_new_file(file.string().c_str(), "w"), &BIO_free);
        ASSERT_TRUE(output);
        ASSERT_EQ(PEM_write_bio_X509(output.get(), certificate), 1);
    }

    // Connects a client that expects "play.test" to a server with the identity and answers "ready" or why the client refused it. The work for the trust runs on a thread of its own, as a worker runs it.
    static std::string connect(const Identity& identity, const std::vector<X509*>& chain = {})
    {
        const std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)> context(SSL_CTX_new(TLS_server_method()), &SSL_CTX_free);
        SSL_CTX_use_certificate(context.get(), identity.certificate.get());
        SSL_CTX_use_PrivateKey(context.get(), identity.key.get());
        for (X509* certificate : chain)
        {
            SSL_CTX_add1_chain_cert(context.get(), certificate);
        }

        const std::unique_ptr<SSL, decltype(&SSL_free)> server(SSL_new(context.get()), &SSL_free);
        BIO* input = BIO_new(BIO_s_mem());
        BIO* output = BIO_new(BIO_s_mem());
        BIO_set_mem_eof_return(input, -1);
        SSL_set_bio(server.get(), input, output);
        SSL_set_accept_state(server.get());

        TlsSession client("play.test", true);
        for (int turn = 0; turn < 20; ++turn)
        {
            const TlsSession::Status status = client.handshake();
            if (status == TlsSession::Status::Ready)
            {
                return "ready";
            }

            if (status == TlsSession::Status::NeedsTrust)
            {
                std::function<void()> work = client.takeTrustWork();
                EXPECT_TRUE(work);
                EXPECT_EQ(client.handshake(), TlsSession::Status::NeedsTrust);
                std::thread(work).join();
                continue;
            }

            if (status != TlsSession::Status::NeedsInput)
            {
                return client.failure();
            }

            const std::string sent = client.takeCipher();
            BIO_write(input, sent.data(), static_cast<int>(sent.size()));
            SSL_do_handshake(server.get());
            std::string answer(BIO_ctrl_pending(output), '\0');
            BIO_read(output, answer.data(), static_cast<int>(answer.size()));
            client.receiveCipher(answer.data(), answer.size());
        }

        return "The handshake never ended.";
    }

    // Runs the loop until the condition holds, or for the time at most, and answers whether it held.
    static bool pollUntil(varn::runtime::Scheduler& scheduler, std::chrono::milliseconds time, const std::function<bool()>& condition)
    {
        const auto deadline = std::chrono::steady_clock::now() + time;
        while (!condition() && std::chrono::steady_clock::now() < deadline)
        {
            scheduler.poll();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }

        return condition();
    }

    static inline std::filesystem::path folder;
    static inline Identity* root = nullptr;
    static inline Identity* middle = nullptr;
    static inline Identity* stranger = nullptr;
};

// Comes first, since the roots are read only once and the handshake waits for that alone.
TEST_F(SystemTrustTest, ACloseWhileTheTrustIsReadAnswersTheHandshake)
{
    const Identity identity = issue("play.test", root, false, kHour);
    const std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)> context(SSL_CTX_new(TLS_server_method()), &SSL_CTX_free);
    SSL_CTX_use_certificate(context.get(), identity.certificate.get());
    SSL_CTX_use_PrivateKey(context.get(), identity.key.get());
    const std::unique_ptr<BIO, decltype(&BIO_free_all)> listener(BIO_new_accept("127.0.0.1:0"), &BIO_free_all);
    ASSERT_TRUE(listener);
    ASSERT_EQ(BIO_do_accept(listener.get()), 1);
    const int port = std::stoi(BIO_get_accept_port(listener.get()));

    varn::runtime::Scheduler::Options options;
    options.ioThreads = 1;
    varn::runtime::Scheduler scheduler(options);
    std::shared_ptr<varn::socket::TcpConnection> connection;
    // clang-format off
    const auto attempt = varn::socket::SocketTransport::connectAsync(scheduler, "127.0.0.1", port, 5000, varn::socket::TcpListenOptions::kDefaultMaxQueuedBytes, [&connection](std::shared_ptr<varn::socket::TcpConnection> made, const varn::socket::Error&)
    {
        connection = std::move(made);
    });
    ASSERT_TRUE(pollUntil(scheduler, std::chrono::seconds(5), [&connection] { return connection != nullptr; }));

    std::thread server([&listener, &context]
    {
        BIO_do_accept(listener.get());
        const std::unique_ptr<SSL, decltype(&SSL_free)> session(SSL_new(context.get()), &SSL_free);
        BIO* accepted = BIO_pop(listener.get());
        SSL_set_bio(session.get(), accepted, accepted);
        SSL_accept(session.get());
    });

    // The one worker is busy, so the work for the trust waits behind it until the connection closed.
    std::promise<void> gate;
    scheduler.ioPool().post([opened = gate.get_future().share()] { opened.wait(); });
    int answers = 0;
    bool connected = false;
    connection->startTlsAsync("play.test", true, 0, [&answers, &connected](bool ok, const varn::socket::Error&)
    {
        ++answers;
        connected = ok;
    });
    pollUntil(scheduler, std::chrono::milliseconds(300), [] { return false; });
    EXPECT_EQ(answers, 0);
    connection->close();
    gate.set_value();
    EXPECT_TRUE(pollUntil(scheduler, std::chrono::seconds(5), [&answers] { return answers > 0; }));
    pollUntil(scheduler, std::chrono::milliseconds(50), [] { return false; });
    EXPECT_EQ(answers, 1);
    EXPECT_FALSE(connected);
    connection.reset();
    server.join();
    // clang-format on
}

TEST_F(SystemTrustTest, TrustsARootWhateverItsFileIsCalled)
{
    EXPECT_EQ(connect(issue("play.test", root, false, kHour)), "ready");
    EXPECT_EQ(connect(issue("play.test", middle, false, kHour), {middle->certificate.get()}), "ready");
}

TEST_F(SystemTrustTest, RefusesEveryCertificateThatDoesNotFit)
{
    EXPECT_EQ(connect(issue("other.test", root, false, kHour)), "hostname mismatch");
    EXPECT_EQ(connect(issue("play.test", root, false, -kHour)), "certificate has expired");
    EXPECT_EQ(connect(issue("play.test", stranger, false, kHour)), "unable to get local issuer certificate");
    EXPECT_EQ(connect(issue("play.test", stranger, false, kHour), {stranger->certificate.get()}), "self-signed certificate in certificate chain");

    // A server that leaves out the certificate between its own and the root proves nothing.
    EXPECT_EQ(connect(issue("play.test", middle, false, kHour)), "unable to get local issuer certificate");
}

TEST_F(SystemTrustTest, LeavesOutTheRootsThatThePersonRemoved)
{
    const std::filesystem::path both = folder / "both";
    std::filesystem::create_directories(both);
    write(both / "first.0", root->certificate.get());
    write(both / "second.0", stranger->certificate.get());
    write(folder / "removed" / "first.0", root->certificate.get());

    const std::vector<X509*> kept = SystemTrust::readFolder(both.string(), (folder / "removed").string());
    ASSERT_EQ(kept.size(), 1U);
    EXPECT_EQ(X509_cmp(kept.front(), stranger->certificate.get()), 0);
    X509_free(kept.front());
}

} // namespace
