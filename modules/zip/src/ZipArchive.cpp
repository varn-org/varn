#include "varn/zip/ZipArchive.h"

#include "varn/zip/ZipPath.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#if defined(VARN_HAVE_LIBZIP) && VARN_HAVE_LIBZIP
#include <zip.h>
#endif

namespace varn::zip
{

#if defined(VARN_HAVE_LIBZIP) && VARN_HAVE_LIBZIP

namespace fs = std::filesystem;

namespace
{
struct ZipDiscarder
{
    void operator()(zip_t* archive) const { zip_discard(archive); }
};

struct ZipFileCloser
{
    void operator()(zip_file_t* file) const { zip_fclose(file); }
};

using ZipHandle = std::unique_ptr<zip_t, ZipDiscarder>;
using ZipFileHandle = std::unique_ptr<zip_file_t, ZipFileCloser>;

// Owns the folder an extraction writes into and removes it with whatever it holds unless the extraction moved it into place.
class StagingFolder
{
public:
    explicit StagingFolder(fs::path location)
        : folder(std::move(location))
    {
    }

    ~StagingFolder()
    {
        std::error_code ec;
        if (!folder.empty())
        {
            fs::remove_all(folder, ec);
        }
    }

    StagingFolder(const StagingFolder&) = delete;
    StagingFolder& operator=(const StagingFolder&) = delete;

    const fs::path& path() const { return folder; }
    void release() { folder.clear(); }

private:
    fs::path folder;
};

// Checks, writes and places the entries of one archive.
class ZipExtraction
{
public:
    struct Entry
    {
        zip_uint64_t index;
        std::string name;
        std::uint64_t size;
    };

    static std::vector<Entry> checkedEntries(zip_t* archive);
    static fs::path destinationPath(const std::string& destination);
    static fs::path createStaging(const fs::path& destination);
    static void writeEntries(zip_t* archive, const std::vector<Entry>& entries, const fs::path& root);
    static void writeEntry(zip_t* archive, const Entry& entry, const fs::path& target);
    static void merge(const fs::path& staging, const fs::path& destination);

private:
    // Bounds the entry count and the total size the entries declare against zip bombs.
    static constexpr zip_uint64_t kMaxEntries = 100000;
    static constexpr std::uint64_t kMaxTotalBytes = 2ull * 1024 * 1024 * 1024;
};

// Answers every entry once its name, its containment and its declared size passed, so a refused archive writes nothing.
std::vector<ZipExtraction::Entry> ZipExtraction::checkedEntries(zip_t* archive)
{
    const zip_int64_t count = zip_get_num_entries(archive, 0);
    if (count < 0)
    {
        throw std::runtime_error("The archive directory could not be read.");
    }

    if (static_cast<zip_uint64_t>(count) > kMaxEntries)
    {
        throw std::runtime_error("The archive holds " + std::to_string(count) + " entries, more than the limit of " + std::to_string(kMaxEntries) + ".");
    }

    std::vector<Entry> entries;
    entries.reserve(static_cast<std::size_t>(count));
    std::uint64_t total = 0;
    for (zip_uint64_t i = 0; i < static_cast<zip_uint64_t>(count); ++i)
    {
        zip_stat_t stat;
        zip_stat_init(&stat);
        const bool known = zip_stat_index(archive, i, ZIP_FL_ENC_GUESS, &stat) == 0 && (stat.valid & ZIP_STAT_NAME) != 0 && (stat.valid & ZIP_STAT_SIZE) != 0;
        if (!known)
        {
            throw std::runtime_error("The entry at index " + std::to_string(i) + " could not be read.");
        }

        const std::string name(stat.name);
        if (name.empty())
        {
            throw std::runtime_error("The archive holds an entry without a name.");
        }

        if (!ZipPath::entryPathSafe(name))
        {
            throw std::runtime_error("The entry \"" + ZipPath::printable(name) + "\" would leave the destination folder.");
        }

        if (stat.size > kMaxTotalBytes - total)
        {
            throw std::runtime_error("The entries of the archive declare more than the limit of 2 GiB.");
        }

        total += stat.size;
        entries.push_back({i, name, stat.size});
    }

    return entries;
}

// Answers the absolute destination with its symbolic links resolved, creating the folder that will hold it.
fs::path ZipExtraction::destinationPath(const std::string& destination)
{
    fs::path target = fs::absolute(ZipPath::toPath(destination)).lexically_normal();
    if (!target.has_filename())
    {
        target = target.parent_path();
    }

    if (fs::exists(target))
    {
        target = fs::canonical(target);
        if (!fs::is_directory(target))
        {
            throw std::runtime_error("The destination \"" + destination + "\" is not a folder.");
        }

        return target;
    }

    fs::create_directories(target.parent_path());
    return fs::canonical(target.parent_path()) / target.filename();
}

// Creates a new folder beside the destination, on the same file system, so it can be renamed into place.
fs::path ZipExtraction::createStaging(const fs::path& destination)
{
    std::random_device device;
    constexpr int kAttempts = 16;
    for (int attempt = 0; attempt < kAttempts; ++attempt)
    {
        std::ostringstream name;
        name << "." << ZipPath::fromPath(destination.filename()) << ".extracting-" << std::hex << device();
        const fs::path staging = destination.parent_path() / ZipPath::toPath(name.str());
        if (fs::create_directory(staging))
        {
            return staging;
        }
    }

    throw std::runtime_error("A folder for the extraction could not be created beside the destination.");
}

void ZipExtraction::writeEntries(zip_t* archive, const std::vector<Entry>& entries, const fs::path& root)
{
    for (const Entry& entry : entries)
    {
        try
        {
            writeEntry(archive, entry, root / ZipPath::toPath(entry.name));
        }
        catch (const fs::filesystem_error&)
        {
            throw std::runtime_error("The entry \"" + ZipPath::printable(entry.name) + "\" could not be written.");
        }
    }
}

void ZipExtraction::writeEntry(zip_t* archive, const Entry& entry, const fs::path& target)
{
    if (entry.name.back() == '/')
    {
        fs::create_directories(target);
        return;
    }

    fs::create_directories(target.parent_path());
    ZipFileHandle file(zip_fopen_index(archive, entry.index, 0));
    if (!file)
    {
        throw std::runtime_error("The entry \"" + ZipPath::printable(entry.name) + "\" could not be opened.");
    }

    std::ofstream out(target, std::ios::binary);
    if (!out)
    {
        throw std::runtime_error("The entry \"" + ZipPath::printable(entry.name) + "\" could not be created.");
    }

    // Holds each entry to the size it declared, which the archive as a whole was checked against.
    char buffer[8192];
    std::uint64_t written = 0;
    while (true)
    {
        const zip_int64_t read = zip_fread(file.get(), buffer, sizeof(buffer));
        if (read < 0)
        {
            throw std::runtime_error("The entry \"" + ZipPath::printable(entry.name) + "\" could not be read from the archive.");
        }

        if (read == 0)
        {
            break;
        }

        written += static_cast<std::uint64_t>(read);
        if (written > entry.size)
        {
            throw std::runtime_error("The entry \"" + ZipPath::printable(entry.name) + "\" expands beyond the size it declares.");
        }

        out.write(buffer, static_cast<std::streamsize>(read));
    }

    out.flush();
    if (!out)
    {
        throw std::runtime_error("The entry \"" + ZipPath::printable(entry.name) + "\" could not be fully written.");
    }
}

// Moves the staged entries into an existing destination after checking that none replaces a symbolic link or changes a file into a folder.
void ZipExtraction::merge(const fs::path& staging, const fs::path& destination)
{
    std::vector<std::pair<fs::path, fs::path>> moves;
    for (auto it = fs::recursive_directory_iterator(staging); it != fs::recursive_directory_iterator(); ++it)
    {
        const fs::path relative = it->path().lexically_relative(staging);
        const fs::path target = destination / relative;
        const fs::file_status status = fs::symlink_status(target);
        if (!fs::exists(status))
        {
            moves.emplace_back(it->path(), target);
            it.disable_recursion_pending();
            continue;
        }

        const std::string name = ZipPath::printable(ZipPath::fromPath(relative.generic_u8string()));
        if (fs::is_symlink(status))
        {
            throw std::runtime_error("The entry \"" + name + "\" would replace a symbolic link in the destination folder.");
        }

        const bool directory = it->is_directory();
        if (directory && fs::is_directory(status))
        {
            continue;
        }

        if (directory || fs::is_directory(status))
        {
            throw std::runtime_error("The entry \"" + name + "\" would replace a " + (directory ? "file" : "folder") + " in the destination folder.");
        }

        moves.emplace_back(it->path(), target);
    }

    for (const auto& [from, to] : moves)
    {
        fs::rename(from, to);
    }
}
} // namespace

bool ZipArchive::available()
{
    return true;
}

// Extracts into a new folder beside the destination and moves it into place only once every entry was written, so a failure leaves the destination as it was.
void ZipArchive::extract(const std::string& path, const std::string& destination)
{
    int err = 0;
    ZipHandle za(zip_open(path.c_str(), ZIP_RDONLY, &err));
    if (!za)
    {
        throw std::runtime_error("The archive could not be opened.");
    }

    const std::vector<ZipExtraction::Entry> entries = ZipExtraction::checkedEntries(za.get());

    fs::path target;
    fs::path stagingPath;
    try
    {
        target = ZipExtraction::destinationPath(destination);
        stagingPath = ZipExtraction::createStaging(target);
    }
    catch (const fs::filesystem_error&)
    {
        throw std::runtime_error("The destination \"" + destination + "\" could not be prepared.");
    }

    StagingFolder staging(stagingPath);
    ZipExtraction::writeEntries(za.get(), entries, staging.path());

    try
    {
        if (!fs::exists(fs::symlink_status(target)))
        {
            fs::rename(staging.path(), target);
            staging.release();
            return;
        }

        ZipExtraction::merge(staging.path(), target);
    }
    catch (const fs::filesystem_error&)
    {
        throw std::runtime_error("The extracted entries could not be moved into \"" + destination + "\".");
    }
}

void ZipArchive::create(const std::string& path, const std::vector<Source>& sources)
{
    int err = 0;
    ZipHandle za(zip_open(path.c_str(), ZIP_CREATE | ZIP_TRUNCATE, &err));
    if (!za)
    {
        throw std::runtime_error("The archive could not be created.");
    }

    for (const Source& source : sources)
    {
        if (!ZipPath::entryPathSafe(source.entry))
        {
            throw std::runtime_error("An entry name is unsafe.");
        }

        if (!fs::is_regular_file(ZipPath::toPath(source.file)))
        {
            throw std::runtime_error("A source path is not a regular file.");
        }

        zip_source_t* s = zip_source_file(za.get(), source.file.c_str(), 0, 0);
        if (!s)
        {
            throw std::runtime_error("A source file could not be read.");
        }

        const zip_int64_t idx = zip_file_add(za.get(), source.entry.c_str(), s, ZIP_FL_ENC_UTF_8);
        if (idx < 0)
        {
            zip_source_free(s);
            throw std::runtime_error("An entry could not be added to the archive.");
        }
    }

    if (zip_close(za.get()) != 0)
    {
        throw std::runtime_error("The archive could not be closed after creation.");
    }

    za.release();
}

// Answers every entry with its sizes and whether extracting it would be refused, without refusing the archive.
std::vector<ZipArchive::Entry> ZipArchive::list(const std::string& path)
{
    int err = 0;
    ZipHandle za(zip_open(path.c_str(), ZIP_RDONLY, &err));
    if (!za)
    {
        throw std::runtime_error("The archive could not be opened.");
    }

    const zip_int64_t count = zip_get_num_entries(za.get(), 0);
    if (count < 0)
    {
        throw std::runtime_error("The archive directory could not be read.");
    }

    std::vector<Entry> entries;
    entries.reserve(static_cast<std::size_t>(count));
    for (zip_uint64_t i = 0; i < static_cast<zip_uint64_t>(count); ++i)
    {
        zip_stat_t stat;
        zip_stat_init(&stat);
        if (zip_stat_index(za.get(), i, ZIP_FL_ENC_GUESS, &stat) != 0 || (stat.valid & ZIP_STAT_NAME) == 0)
        {
            throw std::runtime_error("The entry at index " + std::to_string(i) + " could not be read.");
        }

        const std::string name(stat.name);
        const std::uint64_t size = (stat.valid & ZIP_STAT_SIZE) != 0 ? stat.size : 0;
        const std::uint64_t compressedSize = (stat.valid & ZIP_STAT_COMP_SIZE) != 0 ? stat.comp_size : 0;
        const bool unsafe = !ZipPath::entryPathSafe(name);
        entries.push_back({name, size, compressedSize, unsafe});
    }

    return entries;
}

#else

bool ZipArchive::available()
{
    return false;
}

std::vector<ZipArchive::Entry> ZipArchive::list(const std::string& /*path*/)
{
    throw std::runtime_error("The zip module is not available in this build.");
}

void ZipArchive::extract(const std::string& /*path*/, const std::string& /*destination*/)
{
    throw std::runtime_error("The zip module is not available in this build.");
}

void ZipArchive::create(const std::string& /*path*/, const std::vector<Source>& /*sources*/)
{
    throw std::runtime_error("The zip module is not available in this build.");
}

#endif

} // namespace varn::zip
