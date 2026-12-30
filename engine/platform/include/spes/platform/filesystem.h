#pragma once

#include <memory_resource>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "spes/core/result.h"
#include "spes/core/types.h"

namespace spes {

// One entry of a directory listing. `name` is the file name only (no directory prefix),
// UTF-8 encoded.
struct FileEntry {
    std::string name;
    bool isDirectory = false;
    bool isRegularFile = false;
};

// Paths are UTF-8 on all platforms (including Windows, where this is not the native
// encoding -- the implementation converts). Relative paths are relative to currentDirectory().

bool pathExists(std::string_view path);

// Size in bytes. Fails with NotFound for a missing path and IoError for a directory.
Result<u64> fileSizeBytes(std::string_view path);

// Raw modification timestamp from the filesystem clock (opaque units, comparable for equality and
// ordering). Used by the gameplay hot-reload poller; fails with NotFound for a missing path.
Result<u64> fileModifiedTime(std::string_view path);

// Reads a whole file into `outData`, replacing its previous contents. The caller owns the
// buffer (and its pmr resource) so lifetimes stay obvious: construct it with an engine
// AllocatorResource to allocate through an engine Allocator (see docs/core-conventions.md).
// Returning a pmr container by value here would be a lifetime bug -- the resource wrapper
// would die at the end of this call while the returned buffer still pointed at it.
// Fails with NotFound for a missing file.
Result<void> readFileBytes(std::string_view path, std::pmr::vector<u8>& outData);

// Reads a whole file as text. The contents are not validated as UTF-8; use
// spes/core/string_util.h isValidUtf8() when the source is untrusted.
Result<std::string> readFileText(std::string_view path);

// Writes a whole file, replacing it if it exists. Parent directories are created as needed.
Result<void> writeFileBytes(std::string_view path, std::span<const u8> data);
Result<void> writeFileText(std::string_view path, std::string_view data);

// Creates the directory and any missing parents. Succeeds silently if it already exists.
Result<void> createDirectories(std::string_view path);

// Lists one directory level (not recursive), sorted by entry name.
Result<std::vector<FileEntry>> listDirectory(std::string_view path);

// The process working directory, as an absolute UTF-8 path.
Result<std::string> currentDirectory();

// The directory containing the running executable (no trailing separator).
Result<std::string> executableDirectory();

// Writable application-private directory: SDL's internal storage path on Android, and the
// executable directory on desktop. Use this instead of currentDirectory() for save data.
Result<std::string> writableDataDirectory();

// Reads a file bundled with the application. On Android this opens the APK's assets through
// SDL_IOFromFile(); on desktop it searches `<executable>/assets`, `<executable>`,
// `<cwd>/assets`, `<cwd>`, and finally the given path as-is. Returns NotFound when absent.
Result<std::vector<u8>> readAssetBytes(std::string_view path);

// Renames/moves a path atomically when source and destination are on the same filesystem.
// Replaces an existing destination file where the platform allows it.
Result<void> renameFile(std::string_view source, std::string_view destination);

// Removes a file or an empty directory. Returns NotFound for a missing path.
Result<void> removeFile(std::string_view path);

}  // namespace spes
