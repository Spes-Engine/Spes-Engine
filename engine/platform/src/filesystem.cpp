#include "spes/platform/filesystem.h"

#include <SDL3/SDL.h>
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <system_error>
#include <utility>

#include "spes/core/log.h"
#include "spes/core/memory.h"
#include "spes/core/memory_resource.h"
#include "spes/core/platform.h"

namespace spes {

namespace {

namespace fs = std::filesystem;

// Builds a native path from a UTF-8 string. std::filesystem::path constructed from char
// data uses the native encoding, which on Windows is not UTF-8; constructing from a
// char8_t string always interprets the bytes as UTF-8.
fs::path pathFromUtf8(std::string_view path) {
    const auto* bytes = reinterpret_cast<const char8_t*>(path.data());
    return fs::path(std::u8string(bytes, path.size()));
}

std::string utf8FromPath(const fs::path& path) {
    const std::u8string utf8 = path.u8string();
    std::string result;
    result.resize(utf8.size());
    if (!utf8.empty()) {
        std::memcpy(result.data(), utf8.data(), utf8.size());
    }
    return result;
}

Error ioError(const char* message) {
    return makeError(ErrorCode::IoError, message);
}

Error notFoundError() {
    return makeError(ErrorCode::NotFound, "path does not exist");
}

}  // namespace

bool pathExists(std::string_view path) {
    std::error_code error;
    return fs::exists(pathFromUtf8(path), error);
}

Result<u64> fileSizeBytes(std::string_view path) {
    const fs::path nativePath = pathFromUtf8(path);
    std::error_code error;
    if (!fs::exists(nativePath, error)) {
        return notFoundError();
    }
    if (fs::is_directory(nativePath, error)) {
        return ioError("path is a directory, not a file");
    }
    const std::uintmax_t size = fs::file_size(nativePath, error);
    if (error) {
        SPES_LOG_ERROR("filesystem", "failed to size '%.*s': %s", static_cast<int>(path.size()), path.data(),
                       error.message().c_str());
        return ioError("failed to determine the file size");
    }
    return static_cast<u64>(size);
}

Result<u64> fileModifiedTime(std::string_view path) {
    const fs::path nativePath = pathFromUtf8(path);
    std::error_code error;
    if (!fs::is_regular_file(nativePath, error)) {
        return error ? ioError("failed to stat file") : notFoundError();
    }
    const auto stamp = fs::last_write_time(nativePath, error);
    if (error) {
        return ioError("failed to read file modification time");
    }
    return static_cast<u64>(stamp.time_since_epoch().count());
}

Result<void> readFileBytes(std::string_view path, std::pmr::vector<u8>& outData) {
    const Result<u64> size = fileSizeBytes(path);
    if (!size) {
        return size.error();
    }
    if (size.value() > static_cast<u64>(std::numeric_limits<usize>::max())) {
        return makeError(ErrorCode::OutOfRange, "file is too large to read into memory");
    }
    const usize byteCount = static_cast<usize>(size.value());

    std::ifstream stream(pathFromUtf8(path), std::ios::binary | std::ios::ate);
    if (!stream) {
        SPES_LOG_ERROR("filesystem", "failed to open '%.*s' for reading", static_cast<int>(path.size()),
                       path.data());
        return ioError("failed to open the file for reading");
    }

    outData.resize(byteCount);
    if (byteCount > 0) {
        stream.seekg(0, std::ios::beg);
        stream.read(reinterpret_cast<char*>(outData.data()), static_cast<std::streamsize>(byteCount));
        if (!stream) {
            SPES_LOG_ERROR("filesystem", "failed to read '%.*s'", static_cast<int>(path.size()), path.data());
            return ioError("failed to read the file contents");
        }
    }
    return Result<void>{};
}

Result<std::string> readFileText(std::string_view path) {
    // The resource and buffer live long enough here: the contents are copied into the returned
    // std::string (which owns its own storage) before this function returns.
    AllocatorResource resource(defaultAllocator());
    std::pmr::vector<u8> data(&resource);
    if (const Result<void> result = readFileBytes(path, data); !result) {
        return result.error();
    }
    return std::string(reinterpret_cast<const char*>(data.data()), data.size());
}

Result<void> writeFileBytes(std::string_view path, std::span<const u8> data) {
    const fs::path nativePath = pathFromUtf8(path);

    std::error_code error;
    if (nativePath.has_parent_path()) {
        fs::create_directories(nativePath.parent_path(), error);
        if (error) {
            return ioError("failed to create the parent directories");
        }
    }

    std::ofstream stream(nativePath, std::ios::binary | std::ios::trunc);
    if (!stream) {
        SPES_LOG_ERROR("filesystem", "failed to open '%.*s' for writing", static_cast<int>(path.size()),
                       path.data());
        return ioError("failed to open the file for writing");
    }
    if (!data.empty()) {
        stream.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    }
    stream.flush();
    if (!stream) {
        return ioError("failed to write the file contents");
    }
    return Result<void>{};
}

Result<void> writeFileText(std::string_view path, std::string_view data) {
    return writeFileBytes(path, std::span<const u8>(reinterpret_cast<const u8*>(data.data()), data.size()));
}

Result<void> createDirectories(std::string_view path) {
    std::error_code error;
    fs::create_directories(pathFromUtf8(path), error);
    if (error) {
        SPES_LOG_ERROR("filesystem", "failed to create directories for '%.*s': %s",
                       static_cast<int>(path.size()), path.data(), error.message().c_str());
        return ioError("failed to create the directories");
    }
    return Result<void>{};
}

Result<std::vector<FileEntry>> listDirectory(std::string_view path) {
    const fs::path nativePath = pathFromUtf8(path);
    std::error_code error;
    if (!fs::exists(nativePath, error)) {
        return notFoundError();
    }
    if (!fs::is_directory(nativePath, error)) {
        return ioError("path is not a directory");
    }

    std::vector<FileEntry> entries;
    for (const fs::directory_entry& entry : fs::directory_iterator(nativePath, error)) {
        if (error) {
            break;
        }
        FileEntry fileEntry;
        fileEntry.name = utf8FromPath(entry.path().filename());
        fileEntry.isDirectory = entry.is_directory(error);
        fileEntry.isRegularFile = entry.is_regular_file(error);
        entries.push_back(std::move(fileEntry));
    }
    if (error) {
        return ioError("failed to list the directory");
    }

    std::sort(entries.begin(), entries.end(),
              [](const FileEntry& left, const FileEntry& right) { return left.name < right.name; });
    return entries;
}

Result<std::string> currentDirectory() {
    std::error_code error;
    const fs::path directory = fs::current_path(error);
    if (error) {
        return ioError("failed to get the current directory");
    }
    return utf8FromPath(directory);
}

Result<std::string> executableDirectory() {
    const char* basePath = SDL_GetBasePath();
    if (basePath == nullptr) {
        SPES_LOG_ERROR("filesystem", "SDL_GetBasePath failed: %s", SDL_GetError());
        return ioError("failed to determine the executable directory");
    }
    // SDL 3.4+: SDL_GetBasePath returns a cached, SDL-owned string; do not free it.
    std::string result(basePath);
    while (result.size() > 1 && (result.back() == '/' || result.back() == '\\')) {
        result.pop_back();
    }
    return result;
}

Result<std::string> writableDataDirectory() {
#if defined(SPES_PLATFORM_ANDROID)
    const char* path = SDL_GetAndroidInternalStoragePath();
    if (path == nullptr || path[0] == '\0') {
        SPES_LOG_ERROR("filesystem", "SDL_GetAndroidInternalStoragePath failed: %s", SDL_GetError());
        return ioError("failed to determine the Android internal storage path");
    }
    return std::string(path);
#else
    return executableDirectory();
#endif
}

Result<std::vector<u8>> readAssetBytes(std::string_view path) {
    if (path.empty()) {
        return makeError(ErrorCode::InvalidArgument, "asset path is empty");
    }

    std::vector<std::string> candidates;
#if defined(SPES_PLATFORM_ANDROID)
    // SDL_IOFromFile falls back to the app's APK assets directory on Android.
    candidates.emplace_back(path);
#else
    const fs::path nativePath = pathFromUtf8(path);
    if (!nativePath.is_absolute()) {
        if (const Result<std::string> exeDir = executableDirectory()) {
            candidates.push_back(exeDir.value() + "/assets/" + std::string(path));
            candidates.push_back(exeDir.value() + "/" + std::string(path));
        }
        if (const Result<std::string> cwd = currentDirectory()) {
            candidates.push_back(cwd.value() + "/assets/" + std::string(path));
            candidates.push_back(cwd.value() + "/" + std::string(path));
        }
    }
    candidates.emplace_back(path);
#endif

    for (const std::string& candidate : candidates) {
        SDL_IOStream* io = SDL_IOFromFile(candidate.c_str(), "rb");
        if (io == nullptr) {
            continue;
        }
        const Sint64 size = SDL_GetIOSize(io);
        if (size < 0) {
            SDL_CloseIO(io);
            return ioError("failed to determine the asset size");
        }
        std::vector<u8> data(static_cast<usize>(size));
        const size_t read = data.empty() ? 0 : SDL_ReadIO(io, data.data(), data.size());
        const bool closed = SDL_CloseIO(io);
        if (read != data.size() || !closed) {
            return ioError("failed to read the asset contents");
        }
        return data;
    }
    return notFoundError();
}

Result<void> renameFile(std::string_view source, std::string_view destination) {
    const fs::path sourcePath = pathFromUtf8(source);
    const fs::path destinationPath = pathFromUtf8(destination);
    std::error_code error;
    if (!fs::exists(sourcePath, error)) {
        return notFoundError();
    }
    if (destinationPath.has_parent_path()) {
        fs::create_directories(destinationPath.parent_path(), error);
        if (error) {
            return ioError("failed to create the destination parent directories");
        }
    }
    fs::rename(sourcePath, destinationPath, error);
    if (error) {
        SPES_LOG_ERROR("filesystem", "failed to rename '%.*s' -> '%.*s': %s", static_cast<int>(source.size()),
                       source.data(), static_cast<int>(destination.size()), destination.data(),
                       error.message().c_str());
        return ioError("failed to rename the path");
    }
    return Result<void>{};
}

Result<void> removeFile(std::string_view path) {
    const fs::path nativePath = pathFromUtf8(path);
    std::error_code error;
    if (!fs::exists(nativePath, error)) {
        return notFoundError();
    }
    fs::remove(nativePath, error);
    if (error) {
        SPES_LOG_ERROR("filesystem", "failed to remove '%.*s': %s", static_cast<int>(path.size()),
                       path.data(), error.message().c_str());
        return ioError("failed to remove the path");
    }
    return Result<void>{};
}

}  // namespace spes
