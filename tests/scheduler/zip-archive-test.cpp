#include "varn/zip/ZipArchive.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

namespace varn::zip
{

namespace
{
// A new folder of the test, which removes itself with whatever the test wrote.
class TestFolder
{
public:
    TestFolder()
        : folder(std::filesystem::temp_directory_path() / ("varn-zip-" + std::to_string(std::random_device{}())))
    {
        std::filesystem::create_directory(folder);
    }

    ~TestFolder()
    {
        std::error_code ec;
        std::filesystem::remove_all(folder, ec);
    }

    TestFolder(const TestFolder&) = delete;
    TestFolder& operator=(const TestFolder&) = delete;

    std::string path(const std::string& name) const { return (folder / name).string(); }

    std::string write(const std::string& name, const std::string& content) const
    {
        std::ofstream(folder / name, std::ios::binary) << content;
        return path(name);
    }

private:
    std::filesystem::path folder;
};
} // namespace

// A source that is missing in the middle of the list fails the whole archive, which neither appears half written nor replaces the one that was there.
TEST(ZipArchive, ACreateThatFailsLeavesTheTargetAsItWas)
{
    const TestFolder folder;
    const std::string first = folder.write("first.txt", "first");
    const std::string archive = folder.path("saved.zip");
    const std::vector<ZipArchive::Source> broken{{first, "again.txt"}, {folder.path("missing.txt"), "missing.txt"}};

    EXPECT_THROW(ZipArchive::create(archive, broken), std::runtime_error);
    EXPECT_FALSE(std::filesystem::exists(archive));

    ZipArchive::create(archive, {{first, "first.txt"}});
    EXPECT_THROW(ZipArchive::create(archive, broken), std::runtime_error);

    const std::vector<ZipArchive::Entry> entries = ZipArchive::list(archive);
    ASSERT_EQ(entries.size(), 1u);
    EXPECT_EQ(entries[0].name, "first.txt");
    EXPECT_EQ(entries[0].size, 5u);
}

} // namespace varn::zip
