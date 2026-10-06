#include "openssl-build-paths.h"

#include <gtest/gtest.h>

#include <openssl/bio.h>
#include <openssl/crypto.h>
#include <openssl/err.h>

#include <cctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace varn::tls
{
namespace
{

class MachineFolders
{
public:
    // Every folder of the machine that the build of this tree names, as the build wrote it and as the file system resolves it.
    static std::vector<std::string> all()
    {
        std::vector<std::string> folders;
        for (const std::string_view folder : OpenSslBuildPaths::kMachineFolders)
        {
            const std::filesystem::path written(folder);
            folders.push_back(comparable(written.generic_string()));

            std::error_code error;
            const std::filesystem::path resolved = std::filesystem::weakly_canonical(written, error);
            if (!error)
                folders.push_back(comparable(resolved.generic_string()));
        }
        return folders;
    }

    // The first of the folders that a text names, or an empty string when it names none.
    static std::string namedIn(std::string_view text, const std::vector<std::string>& folders)
    {
        const std::string haystack = comparable(std::string(text));
        for (const std::string& folder : folders)
        {
            if (haystack.find(folder) != std::string::npos)
                return folder;
        }
        return {};
    }

    static std::string contents(const std::filesystem::path& path)
    {
        std::ifstream file(path, std::ios::binary);
        return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    }

private:
    // Windows spells a folder with either separator and in any case, so a text and a folder compare with forward slashes in lowercase there.
    static std::string comparable(std::string text)
    {
#if defined(_WIN32)
        for (char& c : text)
            c = c == '\\' ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
#endif
        return text;
    }
};

} // namespace

TEST(OpenSslBuild, TheLibrariesNameNoFolderOfTheMachine)
{
#if defined(_MSC_VER)
    GTEST_SKIP() << "MSVC keeps the full path of every source in the debug information of its objects and has no documented map of paths, so its libraries are checked through the record of the build alone.";
#else
    const std::vector<std::string> folders = MachineFolders::all();
    for (const std::string_view library : OpenSslBuildPaths::kLibraries)
    {
        const std::string bytes = MachineFolders::contents(std::filesystem::path(library));
        ASSERT_FALSE(bytes.empty()) << "The library \"" << library << "\" could not be read.";

        const std::string named = MachineFolders::namedIn(bytes, folders);
        EXPECT_EQ(named, "") << "The library \"" << library << "\" names the folder \"" << named << "\" of this machine.";
    }
#endif
}

TEST(OpenSslBuild, TheRecordOfTheBuildNamesNoFolderOfTheMachine)
{
    const std::vector<std::string> folders = MachineFolders::all();
    for (const int type : {OPENSSL_CFLAGS, OPENSSL_PLATFORM, OPENSSL_DIR, OPENSSL_ENGINES_DIR, OPENSSL_MODULES_DIR})
    {
        const std::string_view record = OpenSSL_version(type);
        const std::string named = MachineFolders::namedIn(record, folders);
        EXPECT_EQ(named, "") << "The record \"" << record << "\" names the folder \"" << named << "\" of this machine.";
    }
}

// Configure would take the `gcc` of the `PATH` for a target of Linux, whatever compiler builds Varn.
TEST(OpenSslBuild, TheCompilerOfTheBuildCompilesOpenSsl)
{
#if defined(_MSC_VER)
    GTEST_SKIP() << "OpenSSL finds the compiler of MSVC itself, which is the only one that Varn builds with on Windows.";
#else
    const std::string record = OpenSSL_version(OPENSSL_CFLAGS);
    EXPECT_NE(record.find(" " + std::string(OpenSslBuildPaths::kCompiler) + " "), std::string::npos) << "The record \"" << record << "\" does not name the compiler \"" << OpenSslBuildPaths::kCompiler << "\" of this build.";
#endif
}

TEST(OpenSslBuild, AnErrorNamesItsSourceFromTheRootOfTheSource)
{
#if defined(_MSC_VER)
    GTEST_SKIP() << "MSVC has no documented map of paths, so an error names its source as the makefile of OpenSSL spells it.";
#else
    const std::filesystem::path missing = std::filesystem::temp_directory_path() / "varn-openssl-build-test" / "missing.pem";
    ERR_clear_error();
    BIO* bio = BIO_new_file(missing.string().c_str(), "r");
    ASSERT_EQ(bio, nullptr);

    // The error queue owns the name of the file, so the test keeps a copy before it clears the queue.
    const char* file = nullptr;
    int line = 0;
    const unsigned long error = ERR_get_error_all(&file, &line, nullptr, nullptr, nullptr);
    const std::string source = file != nullptr ? file : "";
    ERR_clear_error();

    ASSERT_NE(error, 0ul);
    EXPECT_EQ(source, "crypto/bio/bss_file.c");
#endif
}

} // namespace varn::tls
