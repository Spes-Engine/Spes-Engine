#pragma once

#include <array>
#include <cstring>
#include <span>
#include <string>
#include <string_view>

#include "spes/core/result.h"
#include "spes/math/quat.h"
#include "spes/math/vec.h"
#include "spes/scene/component.h"

namespace spes::scene {

// Built-in component set for v0.11.0. All components are plain data with no virtuals or inheritance.
struct Name {
    char value[64] = {};

    void set(std::string_view text) {
        const usize count = std::min(text.size(), sizeof(value) - 1u);
        std::memcpy(value, text.data(), count);
        value[count] = '\0';
    }
    std::string_view view() const { return std::string_view(value, std::strlen(value)); }
};

struct Transform {
    Vec3 position{0.0f, 0.0f, 0.0f};
    Quat rotation{};
    Vec3 scale{1.0f, 1.0f, 1.0f};
};

// `meshId` and `materialId` are stable numeric asset identities resolved by the host (the editor maps
// 0..2 to its built-in cube/sphere/plane meshes and a default PBR material).
struct MeshRenderer {
    u32 meshId = 0;
    u32 materialId = 0;
};

// `direction` points toward the light.
struct DirectionalLight {
    Vec3 direction{0.45f, 0.72f, 0.52f};
    Vec3 color{1.0f, 0.96f, 0.9f};
    f32 intensity = 2.5f;
};

template <> struct ComponentTraits<Name> {
    static constexpr const char* name = "Name";
    static constexpr u32 version = 1;

    static std::string serialize(const Name& value) { return std::string(value.view()); }
    static Result<Name> deserialize(std::span<const std::string_view> fields) {
        if (fields.size() != 1u || fields[0].empty()) {
            return makeError(ErrorCode::InvalidData, "Name expects one non-empty token");
        }
        Name out;
        out.set(fields[0]);
        return out;
    }
};

template <> struct ComponentTraits<Transform> {
    static constexpr const char* name = "Transform";
    static constexpr u32 version = 1;

    static std::string serialize(const Transform& value) {
        std::string out;
        appendFloat(out, value.position.x);
        out += ' ';
        appendFloat(out, value.position.y);
        out += ' ';
        appendFloat(out, value.position.z);
        for (f32 component : {value.rotation.x, value.rotation.y, value.rotation.z, value.rotation.w,
                              value.scale.x, value.scale.y, value.scale.z}) {
            out += ' ';
            appendFloat(out, component);
        }
        return out;
    }
    static Result<Transform> deserialize(std::span<const std::string_view> fields) {
        if (fields.size() != 10u) {
            return makeError(ErrorCode::InvalidData, "Transform expects 10 floats");
        }
        f32 values[10];
        for (usize i = 0; i < 10u; ++i) {
            if (!parseFloat(fields[i], values[i])) {
                return makeError(ErrorCode::InvalidData, "invalid float in Transform");
            }
        }
        return Transform{.position = Vec3(values[0], values[1], values[2]),
                         .rotation = Quat(values[3], values[4], values[5], values[6]),
                         .scale = Vec3(values[7], values[8], values[9])};
    }
};

template <> struct ComponentTraits<MeshRenderer> {
    static constexpr const char* name = "MeshRenderer";
    static constexpr u32 version = 1;

    static std::string serialize(const MeshRenderer& value) {
        return std::to_string(value.meshId) + " " + std::to_string(value.materialId);
    }
    static Result<MeshRenderer> deserialize(std::span<const std::string_view> fields) {
        if (fields.size() != 2u) {
            return makeError(ErrorCode::InvalidData, "MeshRenderer expects two integers");
        }
        u32 values[2];
        for (usize i = 0; i < 2u; ++i) {
            if (!parseUInt(fields[i], values[i])) {
                return makeError(ErrorCode::InvalidData, "invalid integer in MeshRenderer");
            }
        }
        return MeshRenderer{.meshId = values[0], .materialId = values[1]};
    }
};

template <> struct ComponentTraits<DirectionalLight> {
    static constexpr const char* name = "DirectionalLight";
    static constexpr u32 version = 1;

    static std::string serialize(const DirectionalLight& value) {
        std::string out;
        for (f32 component : {value.direction.x, value.direction.y, value.direction.z, value.color.x,
                              value.color.y, value.color.z, value.intensity}) {
            if (!out.empty()) {
                out += ' ';
            }
            appendFloat(out, component);
        }
        return out;
    }
    static Result<DirectionalLight> deserialize(std::span<const std::string_view> fields) {
        if (fields.size() != 7u) {
            return makeError(ErrorCode::InvalidData, "DirectionalLight expects 7 floats");
        }
        f32 values[7];
        for (usize i = 0; i < 7u; ++i) {
            if (!parseFloat(fields[i], values[i])) {
                return makeError(ErrorCode::InvalidData, "invalid float in DirectionalLight");
            }
        }
        return DirectionalLight{.direction = Vec3(values[0], values[1], values[2]),
                                .color = Vec3(values[3], values[4], values[5]),
                                .intensity = values[6]};
    }
};

}  // namespace spes::scene
