#pragma once

#include <memory_resource>
#include <string_view>
#include <vector>

#include "spes/assets/asset_database.h"
#include "spes/core/result.h"
#include "spes/render/mesh.h"
#include "spes/rhi/device.h"

namespace spes::render {

struct LoadedInstance {
    Mesh mesh;
    u32 textureIndex = rhi::kInvalidBindlessIndex;
    Mat4 world = Mat4();
};

struct LoadedModel {
    std::pmr::vector<LoadedInstance> instances;
    std::pmr::vector<rhi::TextureHandle> ownedTextures;
    std::pmr::vector<rhi::BufferHandle> ownedBuffers;
    rhi::TextureHandle fallbackTexture;
    rhi::SamplerHandle sampler;

    explicit LoadedModel(std::pmr::memory_resource* resource = std::pmr::get_default_resource())
        : instances(resource), ownedTextures(resource), ownedBuffers(resource) {}
};

Result<LoadedModel> loadModelFromDatabase(rhi::Device& device, const assets::AssetDatabase& db,
                                          assets::AssetId modelId, std::pmr::memory_resource& resource);
void destroyLoadedModel(rhi::Device& device, LoadedModel& model);

}  // namespace spes::render
