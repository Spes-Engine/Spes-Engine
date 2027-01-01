// Physically based renderer sample: a grid of spheres (metallic across, roughness up) or an imported
// glTF model, lit by one directional light and image-based lighting, rendered into HDR and tonemapped.
//
//   spes_sample_pbr [--assets=<root> --model=<name>] [--environment=<file.hdr>]
//                   [--frames=N] [--meshlets=auto|mesh|fallback] [--validation] [--dump-graph]
//                   [--backend=vulkan|metal]
//
//   --assets / --model  load an imported glTF model instead of the default sphere grid
//   --environment       Radiance .hdr equirectangular environment (default: procedural sky)
//   --frames=N          deterministic orbit camera, resizes halfway, exits (smoke test mode)
//   --meshlets          meshlet draw path: auto (mesh shaders when supported, else fallback indirect),
//                       mesh (task+mesh shaders, requires VK_EXT_mesh_shader), fallback (compute cull
//                       + indirect draws)
//   --validation        enable backend validation
//   --backend=...       override the platform default backend (Metal on macOS, Vulkan elsewhere)
//   --dump-graph        print the render graph's debug description for the first frame
//
// Controls (when --frames is not set): the fly camera from samples/common/fly_camera.h,
// '[' / ']' adjust exposure in EV steps, 'T' cycles the tonemap operator, 'G' toggles GPU frustum
// culling (count-driven vs CPU draws), 'M' cycles the meshlet path (Auto -> ForceMesh -> ForceFallback),
// Esc quits.
// Exit codes: 0 success, 1 failure, 77 skipped (no window system or no Vulkan device; set
// SPES_REQUIRE_GPU=1 to make that a failure).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "../common/fly_camera.h"

#include "spes/assets/asset_database.h"
#include "spes/assets/hdr_image.h"
#include "spes/core/log.h"
#include "spes/core/memory_resource.h"
#include "spes/platform/input.h"
#include "spes/platform/platform.h"
#include "spes/platform/timing.h"
#include "spes/platform/window.h"
#include "spes/render/bloom.h"
#include "spes/render/frustum_culling.h"
#include "spes/render/fxaa.h"
#include "spes/render/gpu_instances.h"
#include "spes/render/ibl.h"
#include "spes/render/mesh.h"
#include "spes/render/model_loader.h"
#include "spes/render/pbr_renderer.h"
#include "spes/render/render_graph.h"
#include "spes/render/upload.h"
#include "spes/rhi_backend/device_factory.h"
#include "spes/rhi_vulkan/vulkan_device.h"

using namespace spes;

namespace {

constexpr int kExitSkipped = 77;
constexpr u32 kGridColumns = 64;
constexpr u32 kGridRows = 64;
constexpr u32 kMaterialColumns = 6;
constexpr u32 kMaterialRows = 6;
constexpr f32 kSphereRadius = 0.34f;
constexpr f32 kGridSpacing = 0.9f;
constexpr f32 kGroundHalfExtent = 40.0f;

struct DrawItem {
    Mat4 world;
    u32 meshIndex = 0;
    u32 materialIndex = 0;
    u32 flags = 0;
    Vec3 localCenter{0.0f, 0.0f, 0.0f};
    f32 localRadius = 0.0f;
};

bool envIsSet(const char* name) {
#if defined(_WIN32)
    char* value = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&value, &length, name) != 0 || value == nullptr) {
        return false;
    }
    const bool set = value[0] != '\0';
    std::free(value);
    return set;
#else
    const char* value = std::getenv(name);
    return value != nullptr && value[0] != '\0';
#endif
}

rhi::NativeWindow toRhiWindow(const NativeWindowHandle& handle) {
    rhi::NativeWindow window;
    switch (handle.type) {
    case NativeWindowType::Win32:
        window.kind = rhi::NativeWindowKind::Win32;
        break;
    case NativeWindowType::X11:
        window.kind = rhi::NativeWindowKind::X11;
        break;
    case NativeWindowType::Wayland:
        window.kind = rhi::NativeWindowKind::Wayland;
        break;
    case NativeWindowType::Android:
        window.kind = rhi::NativeWindowKind::Android;
        break;
    case NativeWindowType::Cocoa:
        window.kind = rhi::NativeWindowKind::Cocoa;
        break;
    case NativeWindowType::Unknown:
        break;
    }
    window.display = handle.display;
    window.window = handle.window;
    window.x11Window = handle.x11Window;
    return window;
}

render::Camera modelOrbitCamera(f32 time, const assets::BoundingBox& bounds) {
    const Vec3 center((bounds.min.x + bounds.max.x) * 0.5f, (bounds.min.y + bounds.max.y) * 0.5f,
                      (bounds.min.z + bounds.max.z) * 0.5f);
    const Vec3 extents(bounds.max.x - bounds.min.x, bounds.max.y - bounds.min.y, bounds.max.z - bounds.min.z);
    const f32 radius = std::max(2.0f, length(extents) * 1.2f);
    render::Camera camera = sample::orbitCamera(time, radius, center.y + extents.y * 0.2f);
    camera.position += center;
    const Vec3 toCenter = normalize(center - camera.position);
    camera.yaw = std::atan2(toCenter.x, -toCenter.z);
    camera.pitch = std::asin(toCenter.y);
    return camera;
}

Result<u32> uploadAssetTexture(rhi::Device& device, const assets::AssetDatabase& db, assets::AssetId id,
                               std::vector<rhi::TextureHandle>& ownedTextures) {
    auto loaded = db.loadTexture(id);
    if (!loaded) {
        return loaded.error();
    }
    const assets::TextureAsset& tex = loaded.value();
    if (tex.mips.empty() || tex.mips[0].pixels.empty()) {
        return makeError(ErrorCode::InvalidData, "texture asset has no mip 0 pixels");
    }
    const rhi::Format fmt = tex.format == assets::TexturePixelFormat::RGBA8Srgb ? rhi::Format::RGBA8Srgb
                                                                                : rhi::Format::RGBA8Unorm;
    std::vector<std::span<const u8>> mipViews;
    mipViews.reserve(tex.mips.size());
    for (const auto& mip : tex.mips) {
        mipViews.emplace_back(mip.pixels.data(), mip.pixels.size());
    }
    auto uploaded = render::uploadTextureMips(device, mipViews,
                                              {.width = tex.mips[0].width,
                                               .height = tex.mips[0].height,
                                               .mipLevels = static_cast<u32>(tex.mips.size()),
                                               .format = fmt,
                                               .usage = rhi::TextureUsage::Sampled,
                                               .debugName = "pbr_material_texture"});
    if (!uploaded) {
        return uploaded.error();
    }
    const u32 index = device.bindlessIndex(uploaded.value());
    if (index == rhi::kInvalidBindlessIndex) {
        device.destroyTexture(uploaded.value());
        return makeError(ErrorCode::OutOfRange, "material texture has no bindless index");
    }
    ownedTextures.push_back(uploaded.value());
    return index;
}

Result<void> buildModelMaterials(rhi::Device& device, const assets::AssetDatabase& db,
                                 const assets::ModelAsset& model, const render::LoadedModel& loaded,
                                 std::vector<render::MaterialData>& materials, std::vector<DrawItem>& items,
                                 std::vector<rhi::TextureHandle>& ownedTextures) {
    const u32 samplerIndex = device.bindlessIndex(loaded.sampler);
    if (samplerIndex == rhi::kInvalidBindlessIndex) {
        return makeError(ErrorCode::OutOfRange, "model sampler has no bindless index");
    }
    const Vec3 localCenter((model.bounds.min.x + model.bounds.max.x) * 0.5f,
                           (model.bounds.min.y + model.bounds.max.y) * 0.5f,
                           (model.bounds.min.z + model.bounds.max.z) * 0.5f);
    const f32 localRadius = length(model.bounds.max - model.bounds.min) * 0.5f;
    std::unordered_map<assets::AssetId, u32> materialSlots;
    items.reserve(model.instances.size());
    for (usize i = 0; i < model.instances.size(); ++i) {
        const assets::AssetId id = model.instances[i].material;
        u32 slot = 0;
        if (auto it = materialSlots.find(id); it != materialSlots.end()) {
            slot = it->second;
            items.push_back(
                {loaded.instances[i].world, static_cast<u32>(i), slot, 0, localCenter, localRadius});
            continue;
        }
        render::MaterialData data{};
        u32 flags = 0;
        if (id != 0) {
            auto matR = db.loadMaterial(id);
            if (!matR) {
                return matR.error();
            }
            const assets::MaterialAsset& src = matR.value();
            if (src.alphaMode == assets::AlphaMode::Blend) {
                SPES_LOG_WARN("sample", "alpha BLEND is not rendered in v0.9.0; treating as opaque");
            }
            data.baseColorFactor =
                Vec4(src.baseColorFactor.x, src.baseColorFactor.y, src.baseColorFactor.z, src.alphaCutoff);
            data.emissiveFactorStrength = Vec4(src.emissiveFactor, src.occlusionStrength);
            if (src.baseColorTexture != 0) {
                auto index = uploadAssetTexture(device, db, src.baseColorTexture, ownedTextures);
                if (!index)
                    return index.error();
                data.baseColorTexture = index.value();
            }
            if (src.metallicRoughnessTexture != 0) {
                auto index = uploadAssetTexture(device, db, src.metallicRoughnessTexture, ownedTextures);
                if (!index)
                    return index.error();
                data.metallicRoughnessTexture = index.value();
            }
            if (src.normalTexture != 0) {
                auto index = uploadAssetTexture(device, db, src.normalTexture, ownedTextures);
                if (!index)
                    return index.error();
                data.normalTexture = index.value();
            }
            if (src.occlusionTexture != 0) {
                auto index = uploadAssetTexture(device, db, src.occlusionTexture, ownedTextures);
                if (!index)
                    return index.error();
                data.occlusionTexture = index.value();
            }
            if (src.emissiveTexture != 0) {
                auto index = uploadAssetTexture(device, db, src.emissiveTexture, ownedTextures);
                if (!index)
                    return index.error();
                data.emissiveTexture = index.value();
            }
            data.params = Vec4(src.metallicFactor, src.roughnessFactor, src.normalScale,
                               static_cast<f32>(samplerIndex));
            flags = (src.alphaMode == assets::AlphaMode::Mask ? 1u : 0u) | (src.doubleSided ? 2u : 0u);
        } else {
            data.baseColorFactor = Vec4(0.8f, 0.8f, 0.8f, 0.5f);
            data.params = Vec4(0.0f, 0.5f, 1.0f, static_cast<f32>(samplerIndex));
        }
        slot = static_cast<u32>(materials.size());
        materialSlots.emplace(id, slot);
        materials.push_back(data);
        items.push_back(
            {loaded.instances[i].world, static_cast<u32>(i), slot, flags, localCenter, localRadius});
    }
    return Result<void>{};
}

}  // namespace

int main(int argc, char** argv) {
    std::string assetsRoot;
    std::string modelName;
    std::string environmentPath;
    u32 maxFrames = 0;  // 0 = run until the window is closed
    bool validation = false;
    bool dumpGraph = false;
    const char* backend = nullptr;
    render::MeshletPath meshletPath = render::MeshletPath::Auto;
    const auto meshletPathName = [](render::MeshletPath p) {
        switch (p) {
        case render::MeshletPath::Auto:
            return "auto";
        case render::MeshletPath::ForceMesh:
            return "mesh";
        case render::MeshletPath::ForceFallback:
            return "fallback";
        }
        return "auto";
    };
    for (int i = 1; i < argc; ++i) {
        if (std::strncmp(argv[i], "--assets=", 9) == 0) {
            assetsRoot = argv[i] + 9;
        } else if (std::strncmp(argv[i], "--model=", 8) == 0) {
            modelName = argv[i] + 8;
        } else if (std::strncmp(argv[i], "--environment=", 14) == 0) {
            environmentPath = argv[i] + 14;
        } else if (std::strncmp(argv[i], "--frames=", 9) == 0) {
            maxFrames = static_cast<u32>(std::strtoul(argv[i] + 9, nullptr, 10));
        } else if (std::strncmp(argv[i], "--backend=", 10) == 0) {
            backend = argv[i] + 10;
        } else if (std::strcmp(argv[i], "--validation") == 0) {
            validation = true;
        } else if (std::strcmp(argv[i], "--dump-graph") == 0) {
            dumpGraph = true;
        } else if (std::strncmp(argv[i], "--meshlets=", 11) == 0) {
            const char* value = argv[i] + 11;
            if (std::strcmp(value, "auto") == 0) {
                meshletPath = render::MeshletPath::Auto;
            } else if (std::strcmp(value, "mesh") == 0) {
                meshletPath = render::MeshletPath::ForceMesh;
            } else if (std::strcmp(value, "fallback") == 0) {
                meshletPath = render::MeshletPath::ForceFallback;
            } else {
                std::fprintf(stderr, "invalid --meshlets value '%s' (expected auto, mesh or fallback)\n",
                             value);
                return 1;
            }
        } else {
            std::fprintf(stderr,
                         "usage: %s [--assets=<root> --model=<name>] [--environment=<file.hdr>] "
                         "[--frames=N] [--meshlets=auto|mesh|fallback] [--validation] [--dump-graph] "
                         "[--backend=vulkan|metal]\n",
                         argv[0]);
            return 1;
        }
    }
    if (assetsRoot.empty() != modelName.empty()) {
        std::fprintf(stderr, "--assets and --model must be given together\n");
        return 1;
    }
    const int unavailableExit = envIsSet("SPES_REQUIRE_GPU") ? 1 : kExitSkipped;

    if (const Result<void> initialized = initializePlatform(); !initialized) {
        SPES_LOG_ERROR("sample", "cannot initialize the platform: %s", initialized.error().message);
        return unavailableExit;
    }

    int exitCode = 0;
    {
        AllocatorResource resource(defaultAllocator());
        WindowConfig windowConfig;
        windowConfig.title = "Spes Engine - PBR";
        windowConfig.width = 1280;
        windowConfig.height = 720;
        windowConfig.resizable = true;
        Result<Window> windowResult = createWindow(windowConfig);
        if (!windowResult) {
            SPES_LOG_ERROR("sample", "cannot create a window: %s", windowResult.error().message);
            shutdownPlatform();
            return unavailableExit;
        }
        Window window = std::move(windowResult.value());

        rhi_backend::DeviceOptions deviceDesc;
        deviceDesc.applicationName = "Spes PBR sample";
        deviceDesc.enableValidation = validation;
        deviceDesc.backend = backend;
        Result<std::unique_ptr<rhi::Device>> deviceResult = rhi_backend::createDevice(deviceDesc);
        if (!deviceResult) {
            SPES_LOG_ERROR("sample", "cannot create a graphics device: %s", deviceResult.error().message);
            shutdownPlatform();
            return unavailableExit;
        }
        rhi::Device& device = *deviceResult.value();

        rhi::SwapchainDesc swapchainDesc;
        swapchainDesc.window = toRhiWindow(window.nativeHandle());
        swapchainDesc.width = static_cast<u32>(window.pixelWidth());
        swapchainDesc.height = static_cast<u32>(window.pixelHeight());
        Result<rhi::SwapchainHandle> swapchainResult = device.createSwapchain(swapchainDesc);
        if (!swapchainResult) {
            SPES_LOG_ERROR("sample", "cannot create a swapchain: %s", swapchainResult.error().message);
            shutdownPlatform();
            return unavailableExit;
        }
        const rhi::SwapchainHandle swapchain = swapchainResult.value();
        const rhi::SwapchainInfo swapchainInfo = device.swapchainInfo(swapchain);

        const Result<rhi::SamplerHandle> repeatSampler =
            device.createSampler({.minFilter = rhi::Filter::Linear,
                                  .magFilter = rhi::Filter::Linear,
                                  .addressU = rhi::AddressMode::Repeat,
                                  .addressV = rhi::AddressMode::Repeat,
                                  .maxAnisotropy = 4.0f,
                                  .debugName = "pbr_material_sampler"});
        const Result<rhi::SamplerHandle> clampSampler =
            device.createSampler({.minFilter = rhi::Filter::Linear,
                                  .magFilter = rhi::Filter::Linear,
                                  .addressU = rhi::AddressMode::ClampToEdge,
                                  .addressV = rhi::AddressMode::ClampToEdge,
                                  .debugName = "pbr_environment_sampler"});
        if (!repeatSampler || !clampSampler) {
            SPES_LOG_ERROR("sample", "cannot create samplers");
            exitCode = 1;
        }

        const u32 materialSamplerIndex =
            repeatSampler ? device.bindlessIndex(repeatSampler.value()) : rhi::kInvalidBindlessIndex;
        const u32 skySamplerIndex =
            clampSampler ? device.bindlessIndex(clampSampler.value()) : rhi::kInvalidBindlessIndex;

        assets::HdrImage hdr(&resource);
        render::IblSource source{};
        if (exitCode == 0 && !environmentPath.empty()) {
            auto hdrResult = assets::loadRadianceHdr(environmentPath, resource);
            if (!hdrResult) {
                SPES_LOG_ERROR("sample", "cannot load HDR environment: %s", hdrResult.error().message);
                exitCode = 1;
            } else {
                hdr = std::move(hdrResult.value());
                source = render::IblSource{.kind = render::IblSource::Kind::EquirectHdr,
                                           .intensity = 1.0f,
                                           .width = hdr.width,
                                           .height = hdr.height,
                                           .pixels = hdr.pixels.data()};
            }
        } else {
            source = render::IblSource{.kind = render::IblSource::Kind::ProceduralSky, .intensity = 1.0f};
        }

        render::IblEnvironment environment;
        if (exitCode == 0) {
            auto envResult = render::buildIblEnvironment(device, source);
            if (!envResult) {
                SPES_LOG_ERROR("sample", "buildIblEnvironment failed: %s", envResult.error().message);
                exitCode = 1;
            } else {
                environment = envResult.value();
            }
        }

        render::Mesh sphereMesh;
        render::Mesh groundMesh;
        std::vector<render::MeshData> instanceMeshes;
        std::vector<rhi::TextureHandle> ownedTextures;
        std::vector<render::MaterialData> materials;
        std::vector<DrawItem> items;
        render::LoadedModel loaded(&resource);
        assets::ModelAsset modelData(&resource);
        assets::AssetDatabase db(assetsRoot, &resource);
        if (exitCode == 0 && modelName.empty()) {
            const render::MeshData sphereData = render::createSphereMeshData(kSphereRadius, 16, 12, resource);
            const render::MeshData groundData = render::createPlaneMeshData(kGroundHalfExtent, resource);
            instanceMeshes.push_back(groundData);
            instanceMeshes.push_back(sphereData);
            auto uploaded = render::uploadMesh(device, sphereData, "pbr_sphere");
            if (!uploaded) {
                SPES_LOG_ERROR("sample", "uploadMesh failed: %s", uploaded.error().message);
                exitCode = 1;
            } else {
                sphereMesh = uploaded.value();
            }
            auto groundUploaded = render::uploadMesh(device, groundData, "pbr_ground");
            if (!groundUploaded) {
                SPES_LOG_ERROR("sample", "uploadMesh(ground) failed: %s", groundUploaded.error().message);
                exitCode = 1;
            } else {
                groundMesh = groundUploaded.value();
            }
            materials.reserve(kMaterialRows * kMaterialColumns + 1u);
            items.reserve(static_cast<usize>(kGridColumns) * kGridRows + 1u);
            // Matte ground below the sphere grid so the sun's cascade shadows are easy to see.
            render::MaterialData ground{};
            ground.baseColorFactor = Vec4(0.38f, 0.39f, 0.42f, 1.0f);
            ground.emissiveFactorStrength = Vec4(0.0f, 0.0f, 0.0f, 1.0f);
            ground.params = Vec4(0.0f, 0.9f, 1.0f, static_cast<f32>(materialSamplerIndex));
            materials.push_back(ground);
            items.push_back({translation(Vec3(-kGroundHalfExtent * 0.5f, -4.8f, kGroundHalfExtent * 0.5f)),
                             0u, 0u, 0u, Vec3(kGroundHalfExtent * 0.5f, 0.0f, -kGroundHalfExtent * 0.5f),
                             kGroundHalfExtent * 0.72f});
            for (u32 row = 0; row < kMaterialRows; ++row) {
                const f32 roughness = 0.05f + 0.95f * static_cast<f32>(row) / (kMaterialRows - 1u);
                for (u32 col = 0; col < kMaterialColumns; ++col) {
                    const f32 metallic = static_cast<f32>(col) / (kMaterialColumns - 1u);
                    render::MaterialData mat{};
                    mat.baseColorFactor = Vec4(0.85f, 0.85f, 0.85f, 0.5f);
                    mat.emissiveFactorStrength = Vec4(0.0f, 0.0f, 0.0f, 1.0f);
                    mat.params = Vec4(metallic, roughness, 1.0f, static_cast<f32>(materialSamplerIndex));
                    materials.push_back(mat);
                }
            }
            for (u32 row = 0; row < kGridRows; ++row) {
                for (u32 col = 0; col < kGridColumns; ++col) {
                    const Vec3 position((static_cast<f32>(col) - 0.5f * (kGridColumns - 1u)) * kGridSpacing,
                                        ((static_cast<f32>(kGridRows - 1u) - static_cast<f32>(row)) -
                                         0.5f * (kGridRows - 1u)) *
                                            kGridSpacing,
                                        0.0f);
                    const u32 materialIndex =
                        1u + (row % kMaterialRows) * kMaterialColumns + (col % kMaterialColumns);
                    items.push_back({translation(position), 1u, materialIndex, 0u, Vec3(0.0f, 0.0f, 0.0f),
                                     kSphereRadius});
                }
            }
        } else if (exitCode == 0) {
            db = assets::AssetDatabase(assetsRoot, &resource);
            if (const Result<void> loadedDb = db.loadManifest(); !loadedDb) {
                SPES_LOG_ERROR("sample", "cannot load manifest: %s", loadedDb.error().message);
                exitCode = 1;
            }
            const assets::AssetRecord* modelRecord = exitCode == 0 ? db.findByName(modelName) : nullptr;
            if (exitCode == 0 && (modelRecord == nullptr || modelRecord->type != assets::AssetType::Model)) {
                SPES_LOG_ERROR("sample", "model asset not found: %s", modelName.c_str());
                exitCode = 1;
            }
            if (exitCode == 0) {
                auto modelLoaded = render::loadModelFromDatabase(device, db, modelRecord->id, resource);
                auto decoded = db.loadModel(modelRecord->id);
                if (!modelLoaded || !decoded) {
                    SPES_LOG_ERROR("sample", "cannot load model: %s",
                                   modelLoaded ? decoded.error().message : modelLoaded.error().message);
                    exitCode = 1;
                } else {
                    loaded = std::move(modelLoaded.value());
                    modelData = std::move(decoded.value());
                    if (auto built = buildModelMaterials(device, db, modelData, loaded, materials, items,
                                                         ownedTextures);
                        !built) {
                        SPES_LOG_ERROR("sample", "cannot build materials: %s", built.error().message);
                        exitCode = 1;
                    }
                    for (const assets::ModelInstance& inst : modelData.instances) {
                        auto meshAsset = db.loadMesh(inst.mesh);
                        if (!meshAsset) {
                            SPES_LOG_ERROR("sample", "cannot load instance mesh: %s",
                                           meshAsset.error().message);
                            exitCode = 1;
                            break;
                        }
                        render::MeshData data(&resource);
                        data.vertices.reserve(meshAsset.value().vertices.size());
                        for (const auto& v : meshAsset.value().vertices) {
                            data.vertices.push_back(render::Vertex{v.position, v.normal, v.uv, v.tangent});
                        }
                        data.indices = meshAsset.value().indices;
                        instanceMeshes.push_back(std::move(data));
                    }
                }
            }
        }

        // One D32Float texture array holds all four cascades (one layer per cascade). It lives
        // outside the graph so its bindless array slot stays valid across frames and resizes.
        rhi::TextureHandle shadowArray;
        u32 shadowArrayIndex = rhi::kInvalidBindlessIndex;
        if (exitCode == 0) {
            auto shadowResult =
                device.createTexture({.width = render::ShadowSettings{}.mapSize,
                                      .height = render::ShadowSettings{}.mapSize,
                                      .arrayLayers = render::kShadowCascadeCount,
                                      .format = rhi::Format::D32Float,
                                      .usage = rhi::TextureUsage::DepthStencil | rhi::TextureUsage::Sampled,
                                      .debugName = "cascaded_shadow_array"});
            if (!shadowResult) {
                SPES_LOG_ERROR("sample", "cannot create shadow array: %s", shadowResult.error().message);
                exitCode = 1;
            } else {
                shadowArray = shadowResult.value();
                shadowArrayIndex = device.bindlessIndex(shadowArray);
            }
        }

        // Persistent GPU instance/cull buffers. Instances are uploaded per frame into the active
        // FrameUploadRing-like slot so CPU writes never race with in-flight GPU reads.
        std::unique_ptr<render::GpuInstances> gpuInstances;
        if (exitCode == 0) {
            gpuInstances = std::make_unique<render::GpuInstances>(device, resource);
            if (const Result<void> set = gpuInstances->setMeshes(instanceMeshes); !set) {
                SPES_LOG_ERROR("sample", "GpuInstances::setMeshes failed: %s", set.error().message);
                exitCode = 1;
            } else {
                std::vector<render::GpuInstance> gpuItems;
                gpuItems.reserve(items.size());
                for (const DrawItem& item : items) {
                    gpuItems.push_back(render::makeGpuInstance(item.world, item.meshIndex, item.materialIndex,
                                                               item.flags, item.localCenter,
                                                               item.localRadius));
                }
                if (const Result<void> up = gpuInstances->upload(gpuItems); !up) {
                    SPES_LOG_ERROR("sample", "GpuInstances::upload failed: %s", up.error().message);
                    exitCode = 1;
                }
            }
        }

        render::PbrRendererPtr renderer;
        if (exitCode == 0) {
            render::PbrRendererDesc pbrDesc;
            pbrDesc.hdrFormat = rhi::Format::RGBA16Float;
            pbrDesc.depthFormat = rhi::Format::D32Float;
            pbrDesc.backbufferFormat = swapchainInfo.format;
            pbrDesc.materials = materials;
            pbrDesc.samplerIndex = materialSamplerIndex;
            pbrDesc.skySamplerIndex = skySamplerIndex;
            pbrDesc.options.meshletPath = meshletPath;
            auto rendererResult = render::PbrRenderer::create(device, pbrDesc);
            if (!rendererResult) {
                SPES_LOG_ERROR("sample", "PbrRenderer::create failed: %s", rendererResult.error().message);
                exitCode = 1;
            } else {
                renderer = std::move(rendererResult.value());
            }
        }

        render::BloomPtr bloom;
        render::FxaaPtr fxaa;
        if (exitCode == 0) {
            auto bloomResult = render::Bloom::create(device);
            if (!bloomResult) {
                SPES_LOG_ERROR("sample", "Bloom::create failed: %s", bloomResult.error().message);
                exitCode = 1;
            } else {
                bloom = std::move(bloomResult.value());
            }
        }
        if (exitCode == 0) {
            auto fxaaResult = render::Fxaa::create(device, swapchainInfo.format);
            if (!fxaaResult) {
                SPES_LOG_ERROR("sample", "Fxaa::create failed: %s", fxaaResult.error().message);
                exitCode = 1;
            } else {
                fxaa = std::move(fxaaResult.value());
            }
        }

        std::vector<std::unique_ptr<rhi::CommandList>> commandLists;
        for (u32 i = 0; exitCode == 0 && i < device.framesInFlight(); ++i) {
            Result<std::unique_ptr<rhi::CommandList>> created = device.createCommandList();
            if (!created) {
                SPES_LOG_ERROR("sample", "createCommandList failed: %s", created.error().message);
                exitCode = 1;
                break;
            }
            commandLists.push_back(std::move(created.value()));
        }

        render::RenderGraph graph(device);
        render::Camera camera;
        camera.position = Vec3(0.0f, 0.5f, 9.0f);
        InputState input;
        FrameTimer timer;
        f32 exposureEV = 0.0f;
        render::TonemapOperator tonemap = render::TonemapOperator::ACES;
        f32 sunAzimuth = 0.7f;
        f32 sunElevation = 0.8f;
        bool shadowDebug = false;
        bool shadowsEnabled = true;
        bool fxaaEnabled = true;
        bool gpuCulling = renderer ? renderer->gpuCulling() : false;
        u32 bloomLevel = 1;  // indices into kBloomIntensities
        constexpr f32 kBloomIntensities[] = {0.0f, 0.35f, 0.8f, 1.5f};
        render::ShadowSettings shadowSettings;
        render::BloomSettings bloomSettings;
        render::FxaaSettings fxaaSettings;
        u32 frame = 0;
        u32 presentFailures = 0;
        bool running = exitCode == 0;
        bool needsResize = false;
        bool resizedWindow = false;

        while (running) {
            Event event;
            while (pollEvent(event)) {
                if (event.type == EventType::Quit || event.type == EventType::WindowCloseRequested) {
                    running = false;
                } else if (event.type == EventType::WindowResized) {
                    needsResize = true;
                }
                input.processEvent(event);
            }
            if (input.quitRequested() || input.wasKeyPressed(KeyCode::Escape)) {
                running = false;
            }
            if (input.wasKeyPressed(KeyCode::LeftBracket)) {
                exposureEV = std::clamp(exposureEV - 0.5f, -8.0f, 8.0f);
            }
            if (input.wasKeyPressed(KeyCode::RightBracket)) {
                exposureEV = std::clamp(exposureEV + 0.5f, -8.0f, 8.0f);
            }
            if (input.wasKeyPressed(KeyCode::T)) {
                tonemap = tonemap == render::TonemapOperator::ACES ? render::TonemapOperator::Reinhard
                                                                   : render::TonemapOperator::ACES;
            }
            if (input.wasKeyPressed(KeyCode::Left)) {
                sunAzimuth -= 0.12f;
            }
            if (input.wasKeyPressed(KeyCode::Right)) {
                sunAzimuth += 0.12f;
            }
            if (input.wasKeyPressed(KeyCode::Up)) {
                sunElevation = std::clamp(sunElevation + 0.08f, 0.08f, 1.5f);
            }
            if (input.wasKeyPressed(KeyCode::Down)) {
                sunElevation = std::clamp(sunElevation - 0.08f, 0.08f, 1.5f);
            }
            if (input.wasKeyPressed(KeyCode::C)) {
                shadowDebug = !shadowDebug;
            }
            if (input.wasKeyPressed(KeyCode::V)) {
                shadowsEnabled = !shadowsEnabled;
            }
            if (input.wasKeyPressed(KeyCode::B)) {
                bloomLevel = (bloomLevel + 1u) % 4u;
                bloomSettings.intensity = kBloomIntensities[bloomLevel];
            }
            if (input.wasKeyPressed(KeyCode::F)) {
                fxaaEnabled = !fxaaEnabled;
                fxaaSettings.enabled = fxaaEnabled;
            }
            if (input.wasKeyPressed(KeyCode::G)) {
                gpuCulling = !gpuCulling;
                renderer->setGpuCulling(gpuCulling);
            }
            if (input.wasKeyPressed(KeyCode::M)) {
                const render::MeshletPath current = renderer->meshletPath();
                render::MeshletPath next = render::MeshletPath::Auto;
                if (current == render::MeshletPath::Auto) {
                    next = render::autoMeshletPathUsable(device.info()) ? render::MeshletPath::ForceMesh
                                                                        : render::MeshletPath::ForceFallback;
                } else if (current == render::MeshletPath::ForceMesh) {
                    next = render::MeshletPath::ForceFallback;
                }
                if (const Result<void> switched = renderer->setMeshletPath(next); !switched) {
                    SPES_LOG_WARN("sample", "meshlet path switch failed: %s", switched.error().message);
                } else {
                    const f32 aspect =
                        static_cast<f32>(window.pixelWidth()) /
                        static_cast<f32>(std::max<u32>(1u, static_cast<u32>(window.pixelHeight())));
                    const render::FrustumPlanes keyFrustum =
                        render::FrustumCulling::extractPlanes(camera.viewProjectionMatrix(aspect));
                    const std::pmr::vector<u32> visibleMeshlets =
                        render::FrustumCulling::cullMeshletsReference(gpuInstances->meshletCandidates(),
                                                                      camera.position, keyFrustum, resource);
                    SPES_LOG_INFO("sample",
                                  "meshlet path=%s (active %s, requested %s): %zu / %u visible "
                                  "meshlets (CPU reference)",
                                  meshletPathName(next), meshletPathName(renderer->activeMeshletPath()),
                                  meshletPathName(renderer->meshletPath()), visibleMeshlets.size(),
                                  gpuInstances->meshletCandidateCount());
                }
            }
            if (!running) {
                break;
            }

            const u32 pixelWidth = static_cast<u32>(window.pixelWidth());
            const u32 pixelHeight = static_cast<u32>(window.pixelHeight());
            if (pixelWidth == 0 || pixelHeight == 0) {  // minimized
                sleepMilliseconds(10);
                input.endFrame();
                continue;
            }
            if (needsResize) {
                needsResize = false;
                if (const Result<void> resized = device.resizeSwapchain(swapchain, pixelWidth, pixelHeight);
                    !resized) {
                    SPES_LOG_WARN("sample", "resize skipped: %s", resized.error().message);
                    input.endFrame();
                    continue;
                }
            }

            Result<rhi::TextureHandle> backbuffer = device.beginFrame(swapchain);
            if (!backbuffer) {
                if (backbuffer.error().code == ErrorCode::OutOfDate) {
                    needsResize = true;
                    input.endFrame();
                    continue;
                }
                SPES_LOG_ERROR("sample", "beginFrame failed: %s", backbuffer.error().message);
                exitCode = 1;
                break;
            }

            const f32 dt = static_cast<f32>(std::min(timer.tick(), 0.1));
            const f32 time = static_cast<f32>(frame) / 60.0f;
            if (maxFrames > 0) {
                camera = modelName.empty() ? sample::orbitCamera(time * 0.35f, 10.5f, 0.6f)
                                           : modelOrbitCamera(time, modelData.bounds);
            } else {
                sample::updateFlyCamera(camera, input, dt);
            }
            input.endFrame();

            const Mat4 viewProj =
                camera.viewProjectionMatrix(static_cast<f32>(pixelWidth) / static_cast<f32>(pixelHeight));
            const Vec3 lightDirection(std::cos(sunElevation) * std::sin(sunAzimuth), std::sin(sunElevation),
                                      std::cos(sunElevation) * std::cos(sunAzimuth));
            const render::FrameConstants frameConstants = render::makeFrameConstants(
                viewProj, camera.position, lightDirection, Vec3(1.0f, 0.96f, 0.9f), 2.5f, environment,
                materialSamplerIndex, skySamplerIndex, 1.0f, exposureEV, tonemap, shadowSettings,
                camera.nearPlane, shadowArrayIndex, skySamplerIndex, shadowsEnabled, shadowDebug);
            renderer->beginFrame(frameConstants);

            // GPU culling replaces the opaque draws of the scene pass; shadow cascades stay CPU-driven.
            auto drawOpaque = [&](rhi::CommandList& cmd, bool shadowPass) {
                if (!shadowPass && gpuCulling) {
                    return;
                }
                const auto meshFor = [&](u32 meshIndex) -> const render::Mesh& {
                    return modelName.empty() ? (meshIndex == 0u ? groundMesh : sphereMesh)
                                             : loaded.instances[meshIndex].mesh;
                };
                for (const DrawItem& item : items) {
                    const render::Mesh& mesh = meshFor(item.meshIndex);
                    if (shadowPass) {
                        renderer->drawShadowMesh(cmd, mesh, item.world);
                    } else {
                        renderer->drawMesh(cmd, mesh, item.materialIndex, item.world, item.flags);
                    }
                }
            };

            if (gpuCulling) {
                if (const Result<void> up = gpuInstances->upload(gpuInstances->instances()); !up) {
                    SPES_LOG_ERROR("sample", "GpuInstances::upload failed: %s", up.error().message);
                    exitCode = 1;
                    break;
                }
            }

            graph.beginFrame();
            const render::GraphTexture target =
                graph.importTexture("backbuffer", backbuffer.value(), rhi::ResourceState::RenderTarget);
            const render::GraphTexture shadowGraph =
                graph.importTexture("shadow_array", shadowArray, rhi::ResourceState::ShaderRead);
            const rhi::TextureDesc hdrDesc{.width = pixelWidth,
                                           .height = pixelHeight,
                                           .format = rhi::Format::RGBA16Float,
                                           .usage = rhi::TextureUsage::RenderTarget |
                                                    rhi::TextureUsage::Sampled |
                                                    rhi::TextureUsage::CopySource,
                                           .debugName = "pbr_hdr_color"};
            const render::GraphTexture hdrColor = graph.createTexture("hdr_color", hdrDesc);
            const rhi::TextureDesc depthDesc{.width = pixelWidth,
                                             .height = pixelHeight,
                                             .format = rhi::Format::D32Float,
                                             .usage = rhi::TextureUsage::DepthStencil};
            const render::GraphTexture depth = graph.createTexture("depth", depthDesc);
            const render::GraphTexture ldrColor = graph.createTexture(
                "ldr_color", {.width = pixelWidth,
                              .height = pixelHeight,
                              .format = rhi::Format::RGBA8Unorm,
                              .usage = rhi::TextureUsage::RenderTarget | rhi::TextureUsage::Sampled});
            const render::BloomTargets bloomTargets = bloom->createTargets(graph, pixelWidth, pixelHeight, 5);
            // Persistent renderer-owned buffers imported into the graph (no transient buffers in 0.12.0).
            const render::GraphBuffer gbInstances = graph.importBuffer(
                "gpu_instances", gpuInstances->instanceBuffer(), rhi::ResourceState::ShaderRead);
            const render::GraphBuffer gbMeshInfo = graph.importBuffer(
                "gpu_mesh_info", gpuInstances->meshBuffer(), rhi::ResourceState::ShaderRead);
            const rhi::ResourceState cullFinalState =
                gpuCulling ? rhi::ResourceState::IndirectArgument : rhi::ResourceState::CopyDest;
            const render::GraphBuffer gbCount =
                graph.importBuffer("gpu_visible_count", gpuInstances->countBuffer(), cullFinalState);
            const render::GraphBuffer gbCommands =
                graph.importBuffer("gpu_draw_commands", gpuInstances->commandBuffer(), cullFinalState);
            const bool meshletFallback = renderer->activeMeshletPath() == render::MeshletPath::ForceFallback;
            const rhi::ResourceState mlCullFinal =
                gpuCulling ? rhi::ResourceState::IndirectArgument : rhi::ResourceState::ShaderRead;
            const render::GraphBuffer gbMeshletCandidates = graph.importBuffer(
                "meshlet_candidates", gpuInstances->meshletCandidateBuffer(), rhi::ResourceState::ShaderRead);
            const render::GraphBuffer gbMeshletVisible =
                graph.importBuffer("meshlet_visible_indices", gpuInstances->meshletVisibleBuffer(),
                                   rhi::ResourceState::ShaderRead);
            const render::GraphBuffer gbMeshletCount =
                graph.importBuffer("meshlet_visible_count", gpuInstances->meshletCountBuffer(), mlCullFinal);
            const render::GraphBuffer gbMeshletCommands = graph.importBuffer(
                "meshlet_draw_commands", gpuInstances->meshletCommandBuffer(), mlCullFinal);
            const render::GraphBuffer gbMeshletTable = graph.importBuffer(
                "meshlet_table", gpuInstances->meshletTableBuffer(), rhi::ResourceState::ShaderRead);
            const render::GraphBuffer gbMeshletVertIdx =
                graph.importBuffer("meshlet_vert_indices", gpuInstances->meshletVertexIndexBuffer(),
                                   rhi::ResourceState::ShaderRead);
            const render::GraphBuffer gbMeshletPackedTris =
                graph.importBuffer("meshlet_packed_tris", gpuInstances->meshletPackedTriangleBuffer(),
                                   rhi::ResourceState::ShaderRead);
            const render::GraphBuffer gbMeshletSrcVerts =
                graph.importBuffer("meshlet_source_verts", gpuInstances->meshletSourceVertexBuffer(),
                                   rhi::ResourceState::ShaderRead);
            const render::FrustumPlanes frustum = render::FrustumCulling::extractPlanes(viewProj);

            for (u32 cascade = 0; cascade < render::kShadowCascadeCount; ++cascade) {
                char name[32];
                std::snprintf(name, sizeof(name), "shadowCascade%u", cascade);
                graph.addPass(
                    name,
                    [&](render::PassBuilder& pass) {
                        pass.write(shadowGraph, rhi::ResourceState::DepthWrite);
                    },
                    [&, cascade](render::PassContext& context) {
                        Mat4 lightViewProj;
                        for (u32 c = 0; c < 4; ++c) {
                            lightViewProj.cols[c] = frameConstants.cascadeViewProjCols[cascade][c];
                        }
                        renderer->beginShadowCascade(context.commands, shadowArray, cascade, lightViewProj);
                        drawOpaque(context.commands, true);
                        renderer->endShadowCascade(context.commands);
                    });
            }
            if (gpuCulling) {
                graph.addPass(
                    "cull_clear",
                    [&](render::PassBuilder& pass) {
                        pass.write(gbCount, rhi::ResourceState::CopyDest);
                        pass.write(gbCommands, rhi::ResourceState::CopyDest);
                    },
                    [&](render::PassContext& context) {
                        renderer->clearCullBuffers(context.commands, gpuInstances->countBuffer(),
                                                   gpuInstances->commandBuffer());
                    });
                graph.addPass(
                    "cull",
                    [&](render::PassBuilder& pass) {
                        pass.read(gbInstances, rhi::ResourceState::ShaderRead);
                        pass.read(gbMeshInfo, rhi::ResourceState::ShaderRead);
                        pass.readWrite(gbCount, rhi::ResourceState::ShaderWrite);
                        pass.write(gbCommands, rhi::ResourceState::ShaderWrite);
                    },
                    [&](render::PassContext& context) {
                        renderer->cullInstances(context.commands, *gpuInstances, frustum);
                    });
                graph.addPass(
                    "meshlet_cull_clear",
                    [&](render::PassBuilder& pass) {
                        pass.write(gbMeshletCount, rhi::ResourceState::CopyDest);
                        pass.write(gbMeshletCommands, rhi::ResourceState::CopyDest);
                    },
                    [&](render::PassContext& context) {
                        renderer->clearMeshletCullBuffers(context.commands, *gpuInstances);
                    });
                graph.addPass(
                    "meshlet_cull",
                    [&](render::PassBuilder& pass) {
                        pass.read(gbMeshletCandidates, rhi::ResourceState::ShaderRead);
                        pass.readWrite(gbMeshletCount, rhi::ResourceState::ShaderWrite);
                        pass.write(gbMeshletCommands, rhi::ResourceState::ShaderWrite);
                        pass.write(gbMeshletVisible, rhi::ResourceState::ShaderWrite);
                    },
                    [&](render::PassContext& context) {
                        renderer->cullMeshlets(context.commands, *gpuInstances, camera.position, frustum);
                    });
            }
            graph.addPass(
                "scene",
                [&](render::PassBuilder& pass) {
                    pass.read(shadowGraph, rhi::ResourceState::ShaderRead);
                    if (gpuCulling) {
                        if (meshletFallback) {
                            pass.read(gbMeshletCommands, rhi::ResourceState::IndirectArgument);
                            pass.read(gbMeshletCount, rhi::ResourceState::IndirectArgument);
                        } else {
                            pass.read(gbMeshletCount, rhi::ResourceState::ShaderRead);
                            pass.read(gbMeshletVisible, rhi::ResourceState::ShaderRead);
                            pass.read(gbMeshletCandidates, rhi::ResourceState::ShaderRead);
                            pass.read(gbMeshletTable, rhi::ResourceState::ShaderRead);
                            pass.read(gbMeshletVertIdx, rhi::ResourceState::ShaderRead);
                            pass.read(gbMeshletPackedTris, rhi::ResourceState::ShaderRead);
                            pass.read(gbMeshletSrcVerts, rhi::ResourceState::ShaderRead);
                            pass.read(gbInstances, rhi::ResourceState::ShaderRead);
                        }
                    }
                    pass.write(hdrColor);
                    pass.write(depth, rhi::ResourceState::DepthWrite);
                },
                [&](render::PassContext& context) {
                    renderer->beginScene(context.commands, context.texture(hdrColor), context.texture(depth));
                    renderer->drawSkybox(context.commands, environment.environmentCube);
                    if (gpuCulling) {
                        if (meshletFallback) {
                            renderer->drawMeshletsIndirect(context.commands, *gpuInstances);
                        } else {
                            renderer->drawMeshlets(context.commands, *gpuInstances);
                        }
                    } else {
                        drawOpaque(context.commands, false);
                    }
                    renderer->endScene(context.commands);
                });
            graph.addPass(
                "bloom", [&](render::PassBuilder& pass) { bloom->setupPass(pass, bloomTargets, hdrColor); },
                [&](render::PassContext& context) {
                    bloom->execute(context, hdrColor, bloomTargets, bloomSettings);
                });
            graph.addPass(
                "composite-tonemap",
                [&](render::PassBuilder& pass) {
                    pass.read(hdrColor, rhi::ResourceState::ShaderRead);
                    pass.read(bloomTargets.result, rhi::ResourceState::ShaderRead);
                    pass.write(ldrColor);
                },
                [&](render::PassContext& context) {
                    bloom->drawComposite(context.commands, context.texture(hdrColor),
                                         context.texture(bloomTargets.result), context.texture(ldrColor),
                                         bloomSettings, exposureEV, tonemap);
                });
            graph.addPass(
                "fxaa",
                [&](render::PassBuilder& pass) {
                    pass.read(ldrColor, rhi::ResourceState::ShaderRead);
                    pass.write(target);
                },
                [&](render::PassContext& context) {
                    fxaa->draw(context.commands, context.texture(ldrColor), context.texture(target),
                               pixelWidth, pixelHeight, fxaaSettings);
                });
            if (const Result<void> compiled = graph.compile(); !compiled) {
                SPES_LOG_ERROR("sample", "render graph: %s", compiled.error().message);
                exitCode = 1;
                break;
            }
            if (dumpGraph && frame == 0) {
                std::fputs(graph.dump().c_str(), stdout);
            }

            rhi::CommandList& commands = *commandLists[device.frameSlot()];
            commands.begin();
            if (const Result<void> recorded = graph.execute(commands); !recorded) {
                SPES_LOG_ERROR("sample", "render graph execute: %s", recorded.error().message);
                exitCode = 1;
            }
            if (const Result<void> presented = device.endFrame(swapchain, commands); !presented) {
                if (presented.error().code == ErrorCode::OutOfDate) {
                    needsResize = true;
                } else {
                    SPES_LOG_ERROR("sample", "endFrame failed: %s", presented.error().message);
                    ++presentFailures;
                }
            }
            ++frame;

            if (maxFrames > 0) {
                if (!resizedWindow && frame >= maxFrames / 2) {
                    resizedWindow = true;
                    window.setSize(800, 450);  // exercises the OutOfDate / resize path
                }
                if (frame >= maxFrames) {
                    break;
                }
            }
        }

        if (maxFrames > 0 && exitCode == 0) {
            const Mat4 finalViewProj = camera.viewProjectionMatrix(static_cast<f32>(window.pixelWidth()) /
                                                                   static_cast<f32>(window.pixelHeight()));
            const render::FrustumPlanes finalFrustum = render::FrustumCulling::extractPlanes(finalViewProj);
            const std::pmr::vector<u32> visible = render::FrustumCulling::cullInstancesReference(
                gpuInstances->instances(), finalFrustum, resource);
            SPES_LOG_INFO("sample", "gpu culling=%s: %zu / %u visible instances", gpuCulling ? "on" : "off",
                          visible.size(), gpuInstances->instanceCount());
            const std::pmr::vector<u32> visibleMeshlets = render::FrustumCulling::cullMeshletsReference(
                gpuInstances->meshletCandidates(), camera.position, finalFrustum, resource);
            SPES_LOG_INFO("sample", "meshlets active=%s: %zu / %u visible meshlets (CPU reference)",
                          meshletPathName(renderer->activeMeshletPath()), visibleMeshlets.size(),
                          gpuInstances->meshletCandidateCount());
        }

        device.waitIdle();
        commandLists.clear();
        gpuInstances.reset();
        fxaa.reset();
        bloom.reset();
        renderer.reset();
        render::destroyLoadedModel(device, loaded);
        render::destroyMesh(device, sphereMesh);
        render::destroyMesh(device, groundMesh);
        if (shadowArray.isValid()) {
            device.destroyTexture(shadowArray);
        }
        for (rhi::TextureHandle texture : ownedTextures) {
            device.destroyTexture(texture);
        }
        render::destroyIblEnvironment(device, environment);
        if (clampSampler)
            device.destroySampler(clampSampler.value());
        if (repeatSampler)
            device.destroySampler(repeatSampler.value());
        device.destroySwapchain(swapchain);

        const u32 validationErrors = device.diagnosticErrorCount();
        SPES_LOG_INFO("sample", "rendered %u frames, %u present failures, %u validation errors", frame,
                      presentFailures, validationErrors);
        if (presentFailures > 0 || validationErrors > 0 || (maxFrames > 0 && frame < maxFrames)) {
            exitCode = 1;
        }
    }
    shutdownPlatform();
    return exitCode;
}
