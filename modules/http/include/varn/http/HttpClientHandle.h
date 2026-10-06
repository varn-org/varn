#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>

namespace varn::http::client
{

class HttpClientTransfer;

class Handle
{
public:
    Handle() = default;
    explicit Handle(const std::shared_ptr<HttpClientTransfer>& transfer);

    void cancel() const;
    bool active() const;
    void release(std::size_t bytes) const;
    std::uint64_t number() const { return id; }

private:
    std::weak_ptr<HttpClientTransfer> transfer;
    std::uint64_t id = 0;
};

} // namespace varn::http::client
