#include "spes/render/model_loader.h"

#include <cstring>
#include <span>
#include <unordered_map>
#include <vector>

#include "spes/render/upload.h"

namespace spes::render {
namespace {

Mat4 matFromColumnMajor16(const f32 m[16]) {
    return Mat4(Vec4(m[0], m[1], m[2], m[3]), Vec4(m[4], m[5], m[6], m[7]), Vec4(m[8], m[9], m[10], m[11]),
                Vec4(m[12], m[13], m[14], m[15]));
}

}  // namespace

Result<LoadedModel> loadModelFromDatabase(rhi::Device& device, const assets::AssetDatabase& db,
                                          assets::AssetId modelId, std::pmr::memory_resource& resource) {
    auto modelR = db.loadModel(modelId);
    if (!modelR) {
        return modelR.error();
    }
    const assets::ModelAsset& model = modelR.value();

    LoadedModel loaded(&resource);
    const u8 white[4] = {255, 255, 255, 255};
    auto fallback = uploadTexture(device, white, sizeof(white),
                                  {.width = 1,
                                   .height = 1,
                                   .format = rhi::Format::RGBA8Unorm,
                                   .usage = rhi::TextureUsage::Sampled,
                                   .debugName = "fallback_white"},
                                  false);
    if (!fallback) {
        return fallback.error();
    }
    loaded.fallbackTexture = fallback.value();

    auto samplerR = device.createSampler({.minFilter = rhi::Filter::Linear,
                                          .magFilter = rhi::Filter::Linear,
                                          .addressU = rhi::AddressMode::Repeat,
                                          .addressV = rhi::AddressMode::Repeat,
                                          .maxAnisotropy = 4.0f,
                                          .debugName = "model"});
    if (!samplerR) {
        device.destroyTexture(loaded.fallbackTexture);
        return samplerR.error();
    }
    loaded.sampler = samplerR.value();

    std::unordered_map<assets::AssetId, Mesh> meshCache;
    std::unordered_map<assets::AssetId, rhi::TextureHandle> textureCache;

    auto cleanup = [&]() {
        for (auto& kv : meshCache) {
            destroyMesh(device, kv.second);
        }
        for (auto& kv : textureCache) {
            device.destroyTexture(kv.second);
        }
        device.destroySampler(loaded.sampler);
        device.destroyTexture(loaded.fallbackTexture);
        loaded = LoadedModel(&resource);
    };

    for (const assets::ModelInstance& inst : model.instances) {
        LoadedInstance out;
        out.world = matFromColumnMajor16(inst.world);

        auto meshIt = meshCache.find(inst.mesh);
        if (meshIt == meshCache.end()) {
            auto meshAssetR = db.loadMesh(inst.mesh);
            if (!meshAssetR) {
                cleanup();
                return meshAssetR.error();
            }
            MeshData data(&resource);
            data.vertices.reserve(meshAssetR.value().vertices.size());
            for (const auto& v : meshAssetR.value().vertices) {
                data.vertices.push_back(Vertex{v.position, v.normal, v.uv, v.tangent});
            }
            data.indices = meshAssetR.value().indices;
            data.meshlets = meshAssetR.value().meshlets;
            data.meshletVertices = meshAssetR.value().meshletVertices;
            data.meshletTriangles = meshAssetR.value().meshletTriangles;
            auto uploaded = uploadMesh(device, data, "model");
            if (!uploaded) {
                cleanup();
                return uploaded.error();
            }
            meshIt = meshCache.emplace(inst.mesh, uploaded.value()).first;
        }
        out.mesh = meshIt->second;

        rhi::TextureHandle texHandle = loaded.fallbackTexture;
        if (inst.material != 0) {
            auto matR = db.loadMaterial(inst.material);
            if (!matR) {
                cleanup();
                return matR.error();
            }
            const assets::AssetId texId = matR.value().baseColorTexture;
            if (texId != 0) {
                auto texIt = textureCache.find(texId);
                if (texIt == textureCache.end()) {
                    auto texR = db.loadTexture(texId);
                    if (!texR) {
                        cleanup();
                        return texR.error();
                    }
                    const assets::TextureAsset& tex = texR.value();
                    const rhi::Format fmt = tex.format == assets::TexturePixelFormat::RGBA8Srgb
                                                ? rhi::Format::RGBA8Srgb
                                                : rhi::Format::RGBA8Unorm;
                    std::vector<std::span<const u8>> mipViews;
                    mipViews.reserve(tex.mips.size());
                    for (const auto& mip : tex.mips) {
                        mipViews.emplace_back(mip.pixels.data(), mip.pixels.size());
                    }
                    auto uploadedTex = uploadTextureMips(device, mipViews,
                                                         {.width = tex.mips[0].width,
                                                          .height = tex.mips[0].height,
                                                          .mipLevels = static_cast<u32>(tex.mips.size()),
                                                          .format = fmt,
                                                          .usage = rhi::TextureUsage::Sampled,
                                                          .debugName = "model_tex"});
                    if (!uploadedTex) {
                        cleanup();
                        return uploadedTex.error();
                    }
                    texIt = textureCache.emplace(texId, uploadedTex.value()).first;
                }
                texHandle = texIt->second;
            }
        }
        out.textureIndex = device.bindlessIndex(texHandle);
        loaded.instances.push_back(out);
    }

    // transfer ownership
    for (auto& kv : meshCache) {
        loaded.ownedBuffers.push_back(kv.second.vertexBuffer);
        loaded.ownedBuffers.push_back(kv.second.indexBuffer);
    }
    for (auto& kv : textureCache) {
        loaded.ownedTextures.push_back(kv.second);
    }
    return loaded;
}

void destroyLoadedModel(rhi::Device& device, LoadedModel& model) {
    for (rhi::TextureHandle t : model.ownedTextures) {
        device.destroyTexture(t);
    }
    for (rhi::BufferHandle b : model.ownedBuffers) {
        device.destroyBuffer(b);
    }
    if (model.sampler.isValid()) {
        device.destroySampler(model.sampler);
    }
    if (model.fallbackTexture.isValid()) {
        device.destroyTexture(model.fallbackTexture);
    }
    model = LoadedModel(model.instances.get_allocator().resource());
}

}  // namespace spes::render
