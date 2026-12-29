#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace varn::zip
{

class ZipArchive
{
public:
    struct Entry
    {
        std::string name;
        std::uint64_t size = 0;
        std::uint64_t compressedSize = 0;
        bool unsafe = false;
    };

    struct Source
    {
        std::string file;
        std::string entry;
    };

    ZipArchive() = delete;

    static bool available();
    static std::vector<Entry> list(const std::string& path);
    static void extract(const std::string& path, const std::string& destination);
    static void create(const std::string& path, const std::vector<Source>& sources);
};

} // namespace varn::zip
