#include "varn/crypto/CryptoPrimitives.h"

namespace varn::crypto
{

// The comparison needs no driver, so every build shares this one and an external driver leaves it out.
// Texts of different lengths are unequal. The time depends on the length of the shorter text and never on what the texts hold, so it tells nothing about a secret but its length.
bool CryptoPrimitives::equals(std::string_view a, std::string_view b)
{
    std::size_t diff = a.size() ^ b.size();
    const std::size_t common = a.size() < b.size() ? a.size() : b.size();
    for (std::size_t i = 0; i < common; ++i)
    {
        diff |= static_cast<std::size_t>(static_cast<unsigned char>(a[i]) ^ static_cast<unsigned char>(b[i]));
    }

    return diff == 0;
}

} // namespace varn::crypto
