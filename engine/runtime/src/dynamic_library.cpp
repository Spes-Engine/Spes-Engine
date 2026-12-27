#include "spes/runtime/dynamic_library.h"

#include <cstring>
#include <string>
#include <vector>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include "spes/core/log.h"

namespace spes::runtime {

namespace {

#if defined(_WIN32)
std::wstring widePath(const char* path) {
    const int length = MultiByteToWideChar(CP_UTF8, 0, path, -1, nullptr, 0);
    if (length <= 0) {
        return {};
    }
    std::wstring result(static_cast<usize>(length - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, path, -1, result.data(), length);
    return result;
}
#endif

}  // namespace

DynamicLibrary::~DynamicLibrary() {
    close();
}

DynamicLibrary::DynamicLibrary(DynamicLibrary&& other) noexcept : m_handle(other.m_handle) {
    other.m_handle = nullptr;
}

DynamicLibrary& DynamicLibrary::operator=(DynamicLibrary&& other) noexcept {
    if (this != &other) {
        close();
        m_handle = other.m_handle;
        other.m_handle = nullptr;
    }
    return *this;
}

Result<DynamicLibrary> DynamicLibrary::open(const char* path) {
    if (path == nullptr || path[0] == '\0') {
        return makeError(ErrorCode::InvalidArgument, "empty dynamic library path");
    }
#if defined(_WIN32)
    HMODULE handle = LoadLibraryW(widePath(path).c_str());
    if (handle == nullptr) {
        SPES_LOG_ERROR("hot-reload", "LoadLibraryW failed for '%s' (error %lu)", path,
                       static_cast<unsigned long>(GetLastError()));
        return makeError(ErrorCode::NotFound, "could not load gameplay library");
    }
#else
    // RTLD_NOW | RTLD_LOCAL: fail fast on unresolved symbols and keep module symbols private so a
    // reloaded copy does not shadow the currently running one.
    void* handle = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (handle == nullptr) {
        SPES_LOG_ERROR("hot-reload", "dlopen failed for '%s': %s", path, dlerror());
        return makeError(ErrorCode::NotFound, "could not load gameplay library");
    }
#endif
    return DynamicLibrary(handle);
}

void* DynamicLibrary::symbol(const char* name) const {
    if (m_handle == nullptr || name == nullptr) {
        return nullptr;
    }
#if defined(_WIN32)
    return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(m_handle), name));
#else
    dlerror();
    return dlsym(m_handle, name);
#endif
}

void DynamicLibrary::close() {
    if (m_handle == nullptr) {
        return;
    }
#if defined(_WIN32)
    FreeLibrary(static_cast<HMODULE>(m_handle));
#else
    dlclose(m_handle);
#endif
    m_handle = nullptr;
}

}  // namespace spes::runtime
