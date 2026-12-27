#pragma once

#include "spes/core/result.h"

namespace spes::runtime {

// Cross-platform shared-library loader. On POSIX it uses dlopen(path, RTLD_NOW | RTLD_LOCAL):
// unresolved symbols fail immediately at load time rather than at the first call, and the library's
// symbols do not enter the global namespace (so two versions loaded during a reload cannot collide).
// On Windows it uses LoadLibraryW() with UTF-8 -> UTF-16 conversion.
class DynamicLibrary {
public:
    DynamicLibrary() = default;
    ~DynamicLibrary();

    DynamicLibrary(DynamicLibrary&& other) noexcept;
    DynamicLibrary& operator=(DynamicLibrary&& other) noexcept;
    DynamicLibrary(const DynamicLibrary&) = delete;
    DynamicLibrary& operator=(const DynamicLibrary&) = delete;

    static Result<DynamicLibrary> open(const char* path);
    void* symbol(const char* name) const;
    bool isOpen() const { return m_handle != nullptr; }
    void close();

private:
    explicit DynamicLibrary(void* handle) : m_handle(handle) {}

    void* m_handle = nullptr;
};

}  // namespace spes::runtime
