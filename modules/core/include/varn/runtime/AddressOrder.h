#pragma once

#include <algorithm>
#include <cstddef>
#include <vector>

namespace varn::runtime
{

// The order in which a connect tries the addresses of a host.
class AddressOrder
{
public:
    AddressOrder() = delete;

    // Puts the families in turns, starting with the one of the first address, and keeps the order of the resolver of the system within each, so a family that leads nowhere holds back only every second attempt.
    template <typename Address>
    static std::vector<Address> alternate(const std::vector<Address>& addresses)
    {
        std::vector<Address> preferred;
        std::vector<Address> others;
        for (const Address& address : addresses)
        {
            (address.family() == addresses.front().family() ? preferred : others).push_back(address);
        }

        std::vector<Address> ordered;
        ordered.reserve(addresses.size());
        for (std::size_t index = 0; index < std::max(preferred.size(), others.size()); ++index)
        {
            if (index < preferred.size())
            {
                ordered.push_back(preferred[index]);
            }

            if (index < others.size())
            {
                ordered.push_back(others[index]);
            }
        }

        return ordered;
    }
};

} // namespace varn::runtime
