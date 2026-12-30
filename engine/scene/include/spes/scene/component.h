#pragma once

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "spes/core/assert.h"
#include "spes/core/memory_resource.h"
#include "spes/core/result.h"
#include "spes/core/types.h"
#include "spes/scene/entity.h"

namespace spes::scene {

using ComponentId = u32;
inline constexpr ComponentId kInvalidComponentId = 0xFFFFFFFFu;

// Type-erased storage used by World so the component registry can serialize every component type
// without virtual components. `ComponentStorage<T>` is the typed sparse-set implementation.
class ComponentStorageBase {
public:
    virtual ~ComponentStorageBase() = default;

    virtual const char* name() const = 0;
    virtual u32 version() const = 0;
    virtual usize size() const = 0;
    virtual u32 stride() const = 0;
    virtual const Entity* entities() const = 0;
    virtual bool has(Entity entity) const = 0;
    virtual bool remove(Entity entity) = 0;
    virtual bool hasFieldLayout() const = 0;  // true for runtime-registered dynamic components
    virtual u8* getBytes(Entity entity) = 0;
    virtual const u8* getBytes(Entity entity) const = 0;
    virtual u8* addBytes(Entity entity, const void* data) = 0;
    virtual void clear() = 0;
    // Appends "<name> <serialized fields>" for `entity` if present.
    virtual void serializeEntity(Entity entity, std::string& out) const = 0;
    virtual Result<void> deserializeEntity(Entity entity, std::span<const std::string_view> fields) = 0;
};

// Specialize for each C++ component type: `name`, `version`, `serialize(value)` -> string of fields,
// and `deserialize(fields)` -> Result<T>. Field tokens are whitespace-separated; strings must not
// contain whitespace.
template <typename T> struct ComponentTraits;

// Sparse-set storage: dense Entity/component arrays plus a sparse index array mapping entity index to
// denseIndex + 1 (0 = absent). Dense arrays make system iteration linear; sparse lookup is O(1).
template <typename T> class ComponentStorage final : public ComponentStorageBase {
public:
    explicit ComponentStorage(std::pmr::memory_resource* resource)
        : m_entities(resource), m_data(resource), m_sparse(resource) {}

    const char* name() const override { return ComponentTraits<T>::name; }
    u32 version() const override { return ComponentTraits<T>::version; }
    usize size() const override { return m_data.size(); }
    u32 stride() const override { return static_cast<u32>(sizeof(T)); }
    const Entity* entities() const override { return m_entities.data(); }
    bool hasFieldLayout() const override { return false; }
    u8* getBytes(Entity entity) override {
        T* value = get(entity);
        return reinterpret_cast<u8*>(value);
    }
    const u8* getBytes(Entity entity) const override {
        const T* value = get(entity);
        return reinterpret_cast<const u8*>(value);
    }
    u8* addBytes(Entity entity, const void* data) override {
        return reinterpret_cast<u8*>(&add(entity, data != nullptr ? *static_cast<const T*>(data) : T{}));
    }
    void clear() override {
        m_entities.clear();
        m_data.clear();
        std::fill(m_sparse.begin(), m_sparse.end(), 0u);
    }

    bool has(Entity entity) const override { return denseIndexFor(entity) != kNoIndex; }

    T* get(Entity entity) {
        const u32 dense = denseIndexFor(entity);
        return dense == kNoIndex ? nullptr : &m_data[dense];
    }
    const T* get(Entity entity) const {
        const u32 dense = denseIndexFor(entity);
        return dense == kNoIndex ? nullptr : &m_data[dense];
    }

    T& add(Entity entity, T value = {}) {
        SPES_ASSERT(entity.isValid(), "cannot add a component to an invalid entity");
        SPES_ASSERT(!has(entity), "entity already has this component");
        if (m_sparse.size() <= entity.index) {
            m_sparse.resize(static_cast<usize>(entity.index) + 1u, 0u);
        }
        const u32 dense = static_cast<u32>(m_data.size());
        m_sparse[entity.index] = dense + 1u;
        m_entities.push_back(entity);
        m_data.push_back(std::move(value));
        return m_data.back();
    }

    bool remove(Entity entity) override {
        const u32 dense = denseIndexFor(entity);
        if (dense == kNoIndex) {
            return false;
        }
        const u32 last = static_cast<u32>(m_data.size()) - 1u;
        if (dense != last) {
            m_entities[dense] = m_entities[last];
            m_data[dense] = std::move(m_data[last]);
            m_sparse[m_entities[dense].index] = dense + 1u;
        }
        m_entities.pop_back();
        m_data.pop_back();
        m_sparse[entity.index] = 0u;
        return true;
    }

    template <typename Fn> void forEach(Fn&& fn) {
        for (usize i = 0; i < m_data.size(); ++i) {
            fn(m_entities[i], m_data[i]);
        }
    }
    template <typename Fn> void forEach(Fn&& fn) const {
        for (usize i = 0; i < m_data.size(); ++i) {
            fn(m_entities[i], m_data[i]);
        }
    }

    void serializeEntity(Entity entity, std::string& out) const override {
        const u32 denseIndex = denseIndexFor(entity);
        SPES_ASSERT(denseIndex != kNoIndex, "serializeEntity called for an entity without this component");
        out += name();
        out += ' ';
        out += ComponentTraits<T>::serialize(m_data[static_cast<usize>(denseIndex)]);
        out += '\n';
    }

    Result<void> deserializeEntity(Entity entity, std::span<const std::string_view> fields) override {
        Result<T> value = ComponentTraits<T>::deserialize(fields);
        if (!value) {
            return value.error();
        }
        add(entity, std::move(value.value()));
        return {};
    }

private:
    static constexpr u32 kNoIndex = 0xFFFFFFFFu;

    u32 denseIndexFor(Entity entity) const {
        if (!entity.isValid() || entity.index >= m_sparse.size()) {
            return kNoIndex;
        }
        const u32 densePlusOne = m_sparse[entity.index];
        if (densePlusOne == 0u || static_cast<usize>(densePlusOne - 1u) >= m_entities.size()) {
            return kNoIndex;
        }
        return m_entities[densePlusOne - 1u] == entity ? densePlusOne - 1u : kNoIndex;
    }

    std::pmr::vector<Entity> m_entities;
    std::pmr::vector<T> m_data;
    std::pmr::vector<u32> m_sparse;
};

// Runtime-registered plain-data component described by its fields. Used for gameplay components
// registered through the C ABI; serialization stays in the host so scene files are uniform.
enum class FieldType : u8 { Float = 0, UInt32 = 1 };

struct ComponentField {
    const char* name = "";
    FieldType type = FieldType::Float;
    u16 offset = 0;
};

struct DynamicComponentDesc {
    const char* name = "";
    u32 version = 1;
    u32 sizeBytes = 0;
    std::span<const ComponentField> fields;
};

inline bool parseFloat(std::string_view token, f32& out) {
    if (token.empty()) {
        return false;
    }
    // Floating-point std::from_chars is not available in every Android NDK libc++ version;
    // strtof handles the same decimal syntax on a null-terminated copy.
    const std::string text(token);
    char* end = nullptr;
    errno = 0;
    const f32 value = std::strtof(text.c_str(), &end);
    if (end != text.c_str() + text.size() || !std::isfinite(value) || errno == ERANGE) {
        return false;
    }
    out = value;
    return true;
}

inline bool parseUInt(std::string_view token, u32& out) {
    u32 value = 0;
    const char* begin = token.data();
    const char* end = begin + token.size();
    const auto result = std::from_chars(begin, end, value);
    if (result.ec != std::errc{} || result.ptr != end) {
        return false;
    }
    out = value;
    return true;
}

// Formats a float deterministically for the scene text format.
inline void appendFloat(std::string& out, f32 value) {
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%.9g", static_cast<double>(value));
    out += buffer;
}

// Splits a component's field line into whitespace-separated tokens.
inline void splitTokens(std::string_view line, std::vector<std::string_view>& out) {
    out.clear();
    usize pos = 0;
    while (pos < line.size()) {
        while (pos < line.size() && (line[pos] == ' ' || line[pos] == '\t')) {
            ++pos;
        }
        const usize begin = pos;
        while (pos < line.size() && line[pos] != ' ' && line[pos] != '\t') {
            ++pos;
        }
        if (pos > begin) {
            out.push_back(line.substr(begin, pos - begin));
        }
    }
}

}  // namespace spes::scene
