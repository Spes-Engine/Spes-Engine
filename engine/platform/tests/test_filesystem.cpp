#include <doctest.h>

#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

#include "spes/core/memory.h"
#include "spes/core/memory_resource.h"
#include "spes/platform/filesystem.h"
#include "spes/platform/timing.h"

using namespace spes;

namespace {

// A unique temporary directory that removes itself on destruction.
struct TempDirectory {
    TempDirectory() {
        // Tick stamps can repeat (coarse timers, leftovers from a crashed run), so claim the
        // first name that does not exist yet instead of trusting the stamp alone.
        const u64 stamp = nowMonotonicNanoseconds();
        for (int attempt = 0; attempt < 1000; ++attempt) {
            const std::string name =
                "spes_platform_tests_" + std::to_string(stamp) + "_" + std::to_string(attempt);
            const std::filesystem::path candidate = std::filesystem::temp_directory_path() / name;
            std::error_code error;
            if (std::filesystem::create_directory(candidate, error)) {
                path = candidate;
                return;
            }
        }
        path = std::filesystem::temp_directory_path() / "spes_platform_tests_fallback";
    }
    ~TempDirectory() {
        std::error_code error;
        std::filesystem::remove_all(path, error);
    }

    std::filesystem::path path;
    std::string file(const char* name) const { return (path / name).string(); }
};

}  // namespace

TEST_CASE("writing and reading back text and binary files") {
    TempDirectory temp;
    SystemAllocator system;

    const std::string textPath = temp.file("hello.txt");
    REQUIRE_FALSE(pathExists(textPath));

    const Result<void> written = writeFileText(textPath, "hello spes\n");
    REQUIRE(written);
    CHECK(pathExists(textPath));

    const Result<u64> size = fileSizeBytes(textPath);
    REQUIRE(size);
    CHECK(size.value() == 11);

    const Result<std::string> text = readFileText(textPath);
    REQUIRE(text);
    CHECK(text.value() == "hello spes\n");

    const std::vector<u8> bytes{0, 1, 2, 0, 255, 42};
    const std::string binaryPath = temp.file("data.bin");
    REQUIRE(writeFileBytes(binaryPath, bytes));

    AllocatorResource resource(system);
    std::pmr::vector<u8> read(&resource);
    REQUIRE(readFileBytes(binaryPath, read));
    CHECK(read.size() == bytes.size());
    CHECK(std::equal(read.begin(), read.end(), bytes.begin()));

    // Overwriting replaces the previous contents.
    REQUIRE(writeFileText(textPath, "x"));
    const Result<std::string> replaced = readFileText(textPath);
    REQUIRE(replaced);
    CHECK(replaced.value() == "x");
}

TEST_CASE("missing files and directories report errors instead of partial results") {
    TempDirectory temp;

    const std::string missing = temp.file("missing.txt");
    CHECK_FALSE(pathExists(missing));
    CHECK_FALSE(fileSizeBytes(missing));
    CHECK(fileSizeBytes(missing).error().code == ErrorCode::NotFound);
    CHECK_FALSE(readFileText(missing));
    CHECK(readFileText(missing).error().code == ErrorCode::NotFound);
    std::pmr::vector<u8> buffer;
    CHECK_FALSE(readFileBytes(missing, buffer));

    CHECK_FALSE(listDirectory(missing));
    CHECK(listDirectory(missing).error().code == ErrorCode::NotFound);

    // A directory is not a readable file.
    CHECK_FALSE(fileSizeBytes(temp.path.string()));
    CHECK_FALSE(writeFileText(temp.path.string(), "nope"));
    CHECK_FALSE(listDirectory(temp.file("hello.txt")));
}

TEST_CASE("directories can be created, nested files written, and listings read") {
    TempDirectory temp;

    const std::string nested = temp.file("a/b/c");
    REQUIRE(createDirectories(nested));
    REQUIRE(createDirectories(nested));  // already exists: still success

    // writeFileBytes creates missing parent directories itself.
    REQUIRE(writeFileText(temp.file("x/y/nested.txt"), "deep"));
    REQUIRE(writeFileText(temp.file("top.txt"), "top"));

    const Result<std::vector<FileEntry>> listing = listDirectory(temp.path.string());
    REQUIRE(listing);
    REQUIRE(listing.value().size() == 3);
    // Sorted by name: "a" (created above), "top.txt", "x".
    CHECK(listing.value()[0].name == "a");
    CHECK(listing.value()[0].isDirectory);
    CHECK(listing.value()[1].name == "top.txt");
    CHECK(listing.value()[1].isRegularFile);
    CHECK_FALSE(listing.value()[1].isDirectory);
    CHECK(listing.value()[2].name == "x");
    CHECK(listing.value()[2].isDirectory);

    const Result<std::vector<FileEntry>> nestedListing = listDirectory(temp.file("x/y"));
    REQUIRE(nestedListing);
    REQUIRE(nestedListing.value().size() == 1);
    CHECK(nestedListing.value()[0].name == "nested.txt");

    const Result<std::string> readBack = readFileText(temp.file("x/y/nested.txt"));
    REQUIRE(readBack);
    CHECK(readBack.value() == "deep");
}

TEST_CASE("current and executable directories are absolute and non-empty") {
    const Result<std::string> current = currentDirectory();
    REQUIRE(current);
    REQUIRE_FALSE(current.value().empty());
    const bool absolutePath =
        current.value().front() == '/' || (current.value().size() > 1 && current.value()[1] == ':');
    CHECK(absolutePath);

    const Result<std::string> executable = executableDirectory();
    REQUIRE(executable);
    REQUIRE_FALSE(executable.value().empty());
    CHECK(executable.value().back() != '/');
    CHECK(executable.value().back() != '\\');
}
TEST_CASE("rename and remove files") {
    TempDirectory temp;
    const std::string source = temp.file("a.txt");
    const std::string renamed = temp.file("b.txt");
    REQUIRE(writeFileText(source, "data"));

    REQUIRE(renameFile(source, renamed));
    CHECK_FALSE(pathExists(source));
    CHECK(pathExists(renamed));
    const Result<std::string> text = readFileText(renamed);
    REQUIRE(text);
    CHECK(text.value() == "data");

    REQUIRE(removeFile(renamed));
    CHECK_FALSE(pathExists(renamed));
    CHECK_FALSE(removeFile(renamed));
    CHECK_FALSE(renameFile(source, renamed));
}
