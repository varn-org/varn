#pragma once

#include "varn/http/HttpClient.h"
#include "varn/http/HttpClientInterceptor.h"
#include "varn/http/HttpClientTypes.h"
#include "varn/runtime/EventLoop.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace varn::runtime
{
class Scheduler;
class TaskPool;
}

namespace varn::http::client
{

class HttpClientTransfer : public std::enable_shared_from_this<HttpClientTransfer>
{
public:
    HttpClientTransfer(varn::runtime::Scheduler& scheduler, Request request, HttpClient::Callbacks callbacks);

    HttpClientTransfer(const HttpClientTransfer&) = delete;
    HttpClientTransfer& operator=(const HttpClientTransfer&) = delete;

    const Request& request() const { return wanted; }
    std::uint64_t number() const { return id; }
    bool intercepted(const std::string& header) const;
    varn::runtime::EventLoop& loop() const;
    varn::runtime::TaskPool& pool() const;
    std::chrono::steady_clock::time_point deadline() const { return end; }
    bool halted() const { return stopping.load(std::memory_order_acquire); }
    bool settled() const { return claimed.load(std::memory_order_acquire); }
    bool releasedByCaller() const { return callerReleases; }

    void begin();
    [[nodiscard]] bool prepare(const std::shared_ptr<HttpClientInterceptor>& hook);
    void cancel();
    void abandon();

    [[nodiscard]] bool setInterrupt(std::function<void()> interrupt);
    void clearInterrupt();
    void setFlow(std::function<void()> pause, std::function<void()> resume);
    void clearFlow();

    [[nodiscard]] bool head(ResponseHead head);
    [[nodiscard]] bool deliver(const char* data, std::size_t length);
    std::size_t readBody(char* buffer, std::size_t capacity);
    void succeed();
    void fail(Error error);
    void release(std::size_t length);
    Error timeoutError() const;

private:
    static Headers combined(Headers headers);
    static std::uint64_t nextNumber();
    void answer(HttpClientInterceptor::Answer answer);
    void tellInterceptor(const HttpClient::Callbacks& done, const std::optional<Error>& error);
    [[nodiscard]] bool sink(const char* data, std::size_t length);
    void postProgress();
    Error tooLargeError() const;
    void halt(Error error, bool notify);
    void failCallback(Error error);
    void settle(std::optional<Error> error);
    void complete(const std::optional<Error>& error, bool notify);
    void awaitRoom();
    bool skipping() const;
    template <typename Work>
    void invoke(const Work& work);

    varn::runtime::Scheduler& scheduler;
    Request wanted;
    HttpClient::Callbacks callbacks;
    std::uint64_t id = nextNumber();
    std::shared_ptr<HttpClientInterceptor> interceptor;
    std::vector<std::string> interceptedHeaders;
    std::optional<ResponseHead> answered;
    bool callerReleases = false;
    std::chrono::steady_clock::time_point end;
    varn::runtime::EventLoop::TimerId timer = 0;
    std::atomic<bool> stopping{false};
    std::atomic<bool> claimed{false};
    std::atomic<bool> abandoned{false};
    bool finished = false;
    std::optional<Error> callbackFailure;

    std::mutex interruptMutex;
    std::function<void()> interrupter;

    std::mutex flowMutex;
    std::condition_variable room;
    std::size_t inflight = 0;
    bool paused = false;
    std::function<void()> pauseFlow;
    std::function<void()> resumeFlow;

    std::uint64_t received = 0;
    std::atomic<std::uint64_t> sunk{0};
    std::atomic<bool> progressPending{false};
    std::uint64_t sent = 0;
    std::optional<std::uint64_t> total;
};

} // namespace varn::http::client
