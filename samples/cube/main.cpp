// Grid of spinning textured cubes with reverse-Z depth testing and GPU frustum culling: end-to-end
// test of the RHI (compute, indirect draws, bindless samplers/textures, mipmaps), the render graph,
// and the render module.
//
//   spes_sample_cube [--frames=N] [--validation] [--dump-graph] [--backend=vulkan|metal]
//
//   --frames=N     render N frames with a deterministic orbiting camera, resizing halfway, then exit
//   --validation   enable backend validation; validation errors make the exit code non-zero
//   --backend=...  override the platform default backend (Metal on macOS, Vulkan elsewhere)
//   --dump-graph   print the render graph's debug description for the first frame
//
// Controls (when --frames is not set): WASD to move, hold right mouse button and drag to look,
// Shift to sprint, 'G' toggles GPU frustum culling, Esc to quit. On Android the sample uses a
// fixed orbit camera and loads its SPIR-V shaders from the APK assets.
//
// Exit codes: 0 success, 1 failure, 77 skipped (no window system or no Vulkan device; set
// SPES_REQUIRE_GPU=1 to make that a failure).
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "../common/fly_camera.h"

#include "spes/core/log.h"
#include "spes/core/memory_resource.h"
#include "spes/core/platform.h"
#include "spes/platform/filesystem.h"
#include "spes/platform/input.h"
#include "spes/platform/platform.h"
#include "spes/rhi/shader_metadata.h"
#include "spes/rhi_backend/device_factory.h"

#if defined(SPES_PLATFORM_ANDROID)
// Renames main() to SDL_main(), which is called by SDLActivity on Android.
#include <SDL3/SDL_main.h>
#endif
#include "spes/platform/timing.h"
#include "spes/platform/window.h"
#include "spes/render/camera.h"
#include "spes/render/checkerboard.h"
#include "spes/render/frustum_culling.h"
#include "spes/render/gpu_instances.h"
#include "spes/render/mesh.h"
#include "spes/render/render_graph.h"
#include "spes/render/render_shaders.h"
#include "spes/render/upload.h"
#include "spes/render/vertex.h"
#include "spes/rhi_vulkan/vulkan_device.h"

using namespace spes;

namespace {

constexpr int kExitSkipped = 77;
constexpr u32 kCheckerSize = 256;
constexpr u32 kCheckerCells = 8;
constexpr u32 kGridColumns = 64;
constexpr u32 kGridRows = 64;
constexpr f32 kGridSpacing = 0.9f;
constexpr u32 kCubeCount = kGridColumns * kGridRows;  // 4096 instances

// Matches the 80-byte push constant block in samples/cube/shaders/mesh_instanced.slang.
struct CubeInstancePushConstants {
    Vec4 viewProjCols[4];
    u32 textureIndex = rhi::kInvalidBindlessIndex;
    u32 samplerIndex = rhi::kInvalidBindlessIndex;
    u32 instanceBufferIndex = rhi::kInvalidBindlessIndex;
    u32 pad = 0;
};
static_assert(sizeof(CubeInstancePushConstants) == 80, "unexpected push constant size");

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

#if !defined(SPES_PLATFORM_ANDROID)
Result<rhi::ShaderHandle> loadSampleShader(rhi::Device& device, const std::string& base,
                                           const char* debugName) {
    std::vector<u8> code;
    if (!rhi::readShaderModule(base, code)) {
        return makeError(ErrorCode::IoError, "cannot read the compiled shader");
    }
    return device.createShader({.code = reinterpret_cast<const u32*>(code.data()),
                                .codeSizeBytes = code.size(),
                                .computeThreadGroupSize = rhi::readComputeThreadGroupSize(base),
                                .debugName = debugName});
}
#endif

#if defined(SPES_PLATFORM_ANDROID)
bool loadAssetSpirv(const char* path, std::vector<u32>& code) {
    const Result<std::vector<u8>> bytes = readAssetBytes(path);
    if (!bytes) {
        SPES_LOG_ERROR("sample", "cannot read the asset %s: %s", path, bytes.error().message);
        return false;
    }
    const std::vector<u8>& data = bytes.value();
    if (data.empty() || data.size() % sizeof(u32) != 0) {
        return false;
    }
    code.resize(data.size() / sizeof(u32));
    std::memcpy(code.data(), data.data(), data.size());
    return true;
}
#endif

}  // namespace

int main(int argc, char** argv) {
    u32 maxFrames = 0;  // 0 = run until the window is closed
    bool validation = false;
    bool dumpGraph = false;
    const char* backend = nullptr;
    for (int i = 1; i < argc; ++i) {
        if (std::strncmp(argv[i], "--frames=", 9) == 0) {
            maxFrames = static_cast<u32>(std::strtoul(argv[i] + 9, nullptr, 10));
        } else if (std::strncmp(argv[i], "--backend=", 10) == 0) {
            backend = argv[i] + 10;
        } else if (std::strcmp(argv[i], "--validation") == 0) {
            validation = true;
        } else if (std::strcmp(argv[i], "--dump-graph") == 0) {
            dumpGraph = true;
        } else {
            std::fprintf(stderr,
                         "usage: %s [--frames=N] [--validation] [--dump-graph] "
                         "[--backend=vulkan|metal]\n",
                         argv[0]);
            return 1;
        }
    }
    const int unavailableExit = envIsSet("SPES_REQUIRE_GPU") ? 1 : kExitSkipped;

    if (const Result<void> initialized = initializePlatform(); !initialized) {
        SPES_LOG_ERROR("sample", "cannot initialize the platform: %s", initialized.error().message);
        return unavailableExit;
    }

    int exitCode = 0;
    {
        WindowConfig windowConfig;
        windowConfig.title = "Spes Engine - cube";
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
        deviceDesc.applicationName = "Spes cube sample";
        deviceDesc.enableValidation = validation;
        deviceDesc.backend = backend;
        Result<std::unique_ptr<rhi::Device>> deviceResult = rhi_backend::createDevice(deviceDesc);
        if (!deviceResult) {
            SPES_LOG_ERROR("sample", "cannot create a graphics device: %s", deviceResult.error().message);
            shutdownPlatform();
            return unavailableExit;
        }
        rhi::Device& device = *deviceResult.value();

        render::RenderGraph graph(device);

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
        rhi::SwapchainHandle swapchain = swapchainResult.value();
        const rhi::SwapchainInfo swapchainInfo = device.swapchainInfo(swapchain);

#if defined(SPES_PLATFORM_ANDROID)
        // On Android, surfaceDestroyed/surfaceCreated replace the ANativeWindow, so the
        // VkSurfaceKHR and swapchain must be destroyed and recreated (not just resized).
        auto recreateSwapchain = [&]() -> bool {
            const u32 width = static_cast<u32>(window.pixelWidth());
            const u32 height = static_cast<u32>(window.pixelHeight());
            if (width == 0 || height == 0) {
                return false;
            }
            rhi::SwapchainDesc desc;
            desc.window = toRhiWindow(window.nativeHandle());
            desc.width = width;
            desc.height = height;
            desc.debugName = "cube_android";
            const Result<rhi::SwapchainHandle> result = device.createSwapchain(desc);
            if (!result) {
                SPES_LOG_ERROR("sample", "cannot recreate the Android swapchain: %s", result.error().message);
                return false;
            }
            swapchain = result.value();
            return true;
        };
#endif

        AllocatorResource resource(defaultAllocator());
        std::vector<u32> code;
        std::vector<u32> cullCode;
#if defined(SPES_PLATFORM_ANDROID)
        if (!loadAssetSpirv("shaders/mesh_instanced.spv", code) ||
            !loadAssetSpirv("shaders/cull.spv", cullCode)) {
            exitCode = 1;
        }
#else
        const std::string shaderBase = std::string(SPES_SAMPLE_SHADER_DIR) + "/mesh_instanced";
        std::string cullBase;
#ifdef SPES_RENDER_SHADER_DIR
        cullBase = std::string(SPES_RENDER_SHADER_DIR) + "/cull";
#else
        SPES_LOG_ERROR("sample", "render shaders were not compiled (no slangc)");
        exitCode = 1;
#endif
#endif
        rhi::ShaderHandle shader;
        rhi::PipelineHandle pipeline;
        rhi::ShaderHandle cullShader;
        rhi::PipelineHandle cullPipeline;
        std::unique_ptr<render::GpuInstances> gpuInstances;
        rhi::TextureHandle checker;
        rhi::SamplerHandle sampler;
        u32 textureIndex = rhi::kInvalidBindlessIndex;
        u32 samplerIndex = rhi::kInvalidBindlessIndex;
        if (exitCode == 0) {
#if defined(SPES_PLATFORM_ANDROID)
            const Result<rhi::ShaderHandle> shaderResult =
                device.createShader({.code = code.data(), .codeSizeBytes = code.size() * sizeof(u32)});
#else
            const Result<rhi::ShaderHandle> shaderResult = loadSampleShader(device, shaderBase, "cube");
#endif
            if (!shaderResult) {
                SPES_LOG_ERROR("sample", "createShader failed: %s", shaderResult.error().message);
                exitCode = 1;
            } else {
                shader = shaderResult.value();
                rhi::GraphicsPipelineDesc pipelineDesc;
                pipelineDesc.vertexShader = shader;
                pipelineDesc.vertexEntry = "vsMain";
                pipelineDesc.fragmentShader = shader;
                pipelineDesc.fragmentEntry = "fsMain";
                pipelineDesc.colorFormats[0] = swapchainInfo.format;
                pipelineDesc.colorFormatCount = 1;
                pipelineDesc.depthFormat = rhi::Format::D32Float;
                pipelineDesc.depthTest = true;
                pipelineDesc.depthWrite = true;
                pipelineDesc.depthCompare = rhi::CompareOp::GreaterEqual;
                pipelineDesc.pushConstantBytes = sizeof(CubeInstancePushConstants);
                render::setupVertexLayout(pipelineDesc, /*includeTangent=*/false);
                const Result<rhi::PipelineHandle> pipelineResult =
                    device.createGraphicsPipeline(pipelineDesc);
                if (!pipelineResult) {
                    SPES_LOG_ERROR("sample", "createGraphicsPipeline failed: %s",
                                   pipelineResult.error().message);
                    exitCode = 1;
                } else {
                    pipeline = pipelineResult.value();
                }
            }
#if defined(SPES_PLATFORM_ANDROID)
            const Result<rhi::ShaderHandle> cullShaderResult = device.createShader(
                {.code = cullCode.data(), .codeSizeBytes = cullCode.size() * sizeof(u32)});
#else
            const Result<rhi::ShaderHandle> cullShaderResult = loadSampleShader(device, cullBase, "cull");
#endif
            if (!cullShaderResult) {
                SPES_LOG_ERROR("sample", "createShader(cull) failed: %s", cullShaderResult.error().message);
                exitCode = 1;
            } else {
                cullShader = cullShaderResult.value();
                const Result<rhi::PipelineHandle> cullResult =
                    device.createComputePipeline({.computeShader = cullShader,
                                                  .entry = "main",
                                                  .pushConstantBytes = sizeof(render::CullPushConstants),
                                                  .debugName = "gpu_frustum_cull"});
                if (!cullResult) {
                    SPES_LOG_ERROR("sample", "createComputePipeline failed: %s", cullResult.error().message);
                    exitCode = 1;
                } else {
                    cullPipeline = cullResult.value();
                }
            }

            const render::MeshData cubeData = render::createCubeMeshData(resource);
            const Result<render::Mesh> meshResult = render::uploadMesh(device, cubeData, "cube");
            if (!meshResult) {
                SPES_LOG_ERROR("sample", "uploadMesh failed: %s", meshResult.error().message);
                exitCode = 1;
            }

            const std::pmr::vector<u8> pixels =
                render::createCheckerboardPixels(kCheckerSize, kCheckerCells, resource);
            const rhi::TextureDesc textureDesc{.width = kCheckerSize,
                                               .height = kCheckerSize,
                                               .mipLevels = rhi::fullMipLevels(kCheckerSize, kCheckerSize),
                                               .format = rhi::Format::RGBA8Unorm,
                                               .usage = rhi::TextureUsage::Sampled,
                                               .debugName = "checkerboard"};
            const Result<rhi::TextureHandle> textureResult =
                render::uploadTexture(device, pixels.data(), pixels.size(), textureDesc, true);
            if (!textureResult) {
                SPES_LOG_ERROR("sample", "uploadTexture failed: %s", textureResult.error().message);
                exitCode = 1;
            } else {
                checker = textureResult.value();
                textureIndex = device.bindlessIndex(checker);
            }

            const Result<rhi::SamplerHandle> samplerResult =
                device.createSampler({.minFilter = rhi::Filter::Linear,
                                      .magFilter = rhi::Filter::Linear,
                                      .addressU = rhi::AddressMode::Repeat,
                                      .addressV = rhi::AddressMode::Repeat,
                                      .maxAnisotropy = 4.0f,
                                      .debugName = "checkerboard"});
            if (!samplerResult) {
                SPES_LOG_ERROR("sample", "createSampler failed: %s", samplerResult.error().message);
                exitCode = 1;
            } else {
                sampler = samplerResult.value();
                samplerIndex = device.bindlessIndex(sampler);
            }
            if (textureIndex == rhi::kInvalidBindlessIndex || samplerIndex == rhi::kInvalidBindlessIndex) {
                SPES_LOG_ERROR("sample", "resource has no bindless index");
                exitCode = 1;
            }

            if (exitCode == 0) {
                gpuInstances = std::make_unique<render::GpuInstances>(device, resource);
                std::array<render::MeshData, 1> meshes{cubeData};
                if (const Result<void> set = gpuInstances->setMeshes(meshes); !set) {
                    SPES_LOG_ERROR("sample", "GpuInstances::setMeshes failed: %s", set.error().message);
                    exitCode = 1;
                } else {
                    std::vector<render::GpuInstance> items;
                    items.reserve(kCubeCount);
                    for (u32 row = 0; row < kGridRows; ++row) {
                        for (u32 col = 0; col < kGridColumns; ++col) {
                            const Vec3 position(
                                (static_cast<f32>(col) - 0.5f * (kGridColumns - 1u)) * kGridSpacing, -0.5f,
                                (static_cast<f32>(row) - 0.5f * (kGridRows - 1u)) * kGridSpacing);
                            const f32 angle = static_cast<f32>((row + col) % 8u) * 0.25f;
                            const Mat4 model = translation(position) * sample::rotateY(angle) *
                                               scaling(Vec3(0.7f, 0.7f, 0.7f));
                            items.push_back(
                                render::makeGpuInstance(model, 0u, 0u, 0u, Vec3(0.0f, 0.0f, 0.0f), 0.87f));
                        }
                    }
                    if (const Result<void> up = gpuInstances->upload(items); !up) {
                        SPES_LOG_ERROR("sample", "GpuInstances::upload failed: %s", up.error().message);
                        exitCode = 1;
                    }
                }
            }
        }

        // One command list per frame in flight; the device guarantees the list for frameSlot() is idle.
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

        render::Camera camera;
        camera.position = Vec3(0.0f, 1.5f, 4.0f);
        InputState input;
        input.setViewport(window.pixelWidth(), window.pixelHeight());
        FrameTimer timer;
        u32 frame = 0;
        u32 presentFailures = 0;
        bool running = exitCode == 0;
        bool needsResize = false;
        bool resizedWindow = false;
        bool gpuCulling = true;
#if defined(SPES_PLATFORM_ANDROID)
        bool surfaceLost = false;
#endif

        while (running) {
            Event event;
            while (pollEvent(event)) {
                if (event.type == EventType::Quit || event.type == EventType::WindowCloseRequested) {
                    running = false;
                } else if (event.type == EventType::WindowResized) {
                    needsResize = true;
                    input.setViewport(event.windowWidth, event.windowHeight);
                }
#if defined(SPES_PLATFORM_ANDROID)
                if (event.type == EventType::SurfaceDestroyed) {
                    surfaceLost = true;
                    if (swapchain.isValid()) {
                        device.destroySwapchain(swapchain);
                        swapchain = {};
                    }
                } else if (event.type == EventType::SurfaceCreated ||
                           (event.type == EventType::Resumed && !swapchain.isValid())) {
                    if (recreateSwapchain()) {
                        surfaceLost = false;
                        needsResize = true;
                    } else {
                        SPES_LOG_ERROR("sample", "cannot restore the Android surface");
                        running = false;
                        exitCode = 1;
                    }
                }
#endif
                input.processEvent(event);
            }
#if defined(SPES_PLATFORM_ANDROID)
            if (input.paused() || surfaceLost || !input.surfaceAvailable() || !swapchain.isValid()) {
                sleepMilliseconds(10);
                input.endFrame();
                continue;
            }
#endif
            if (input.wasKeyPressed(KeyCode::G)) {
                gpuCulling = !gpuCulling;
            }
            if (input.quitRequested() || input.wasKeyPressed(KeyCode::Escape)) {
                running = false;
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
#if defined(SPES_PLATFORM_ANDROID)
            // Fixed orbit camera: touch controls for the fly camera are out of scope for v0.14.0.
            (void)dt;
            camera = sample::orbitCamera(time);
#else
            if (maxFrames > 0) {
                camera = sample::orbitCamera(time);
            } else {
                sample::updateFlyCamera(camera, input, dt);
            }
#endif
            input.endFrame();

            const Mat4 viewProj =
                camera.viewProjectionMatrix(static_cast<f32>(pixelWidth) / static_cast<f32>(pixelHeight));
            if (const Result<void> up = gpuInstances->upload(gpuInstances->instances()); !up) {
                SPES_LOG_ERROR("sample", "GpuInstances::upload failed: %s", up.error().message);
                exitCode = 1;
                break;
            }

            graph.beginFrame();
            const render::GraphTexture target =
                graph.importTexture("backbuffer", backbuffer.value(), rhi::ResourceState::RenderTarget);
            const rhi::TextureDesc depthDesc{.width = pixelWidth,
                                             .height = pixelHeight,
                                             .format = rhi::Format::D32Float,
                                             .usage = rhi::TextureUsage::DepthStencil};
            const render::GraphTexture depth = graph.createTexture("depth", depthDesc);

            const render::GraphBuffer gbInstances = graph.importBuffer(
                "gpu_instances", gpuInstances->instanceBuffer(), rhi::ResourceState::ShaderRead);
            const render::GraphBuffer gbMeshInfo = graph.importBuffer(
                "gpu_mesh_info", gpuInstances->meshBuffer(), rhi::ResourceState::ShaderRead);
            const rhi::ResourceState cullFinal =
                gpuCulling ? rhi::ResourceState::IndirectArgument : rhi::ResourceState::CopyDest;
            const render::GraphBuffer gbCount =
                graph.importBuffer("gpu_visible_count", gpuInstances->countBuffer(), cullFinal);
            const render::GraphBuffer gbCommands =
                graph.importBuffer("gpu_draw_commands", gpuInstances->commandBuffer(), cullFinal);

            render::CullPushConstants cullPc{};
            cullPc.instanceCount = gpuInstances->instanceCount();
            cullPc.instanceBufferIndex = gpuInstances->instanceBufferIndex();
            cullPc.meshBufferIndex = gpuInstances->meshBufferIndex();
            cullPc.commandBufferIndex = gpuInstances->commandBufferIndex();
            cullPc.countBufferIndex = gpuInstances->countBufferIndex();
            cullPc.frustum = render::FrustumCulling::extractPlanes(viewProj);
            if (gpuCulling) {
                graph.addPass(
                    "cull_clear",
                    [&](render::PassBuilder& pass) {
                        pass.write(gbCount, rhi::ResourceState::CopyDest);
                        pass.write(gbCommands, rhi::ResourceState::CopyDest);
                    },
                    [&](render::PassContext& context) {
                        context.commands.clearBuffer(gpuInstances->countBuffer(), 0);
                        context.commands.clearBuffer(gpuInstances->commandBuffer(), 0);
                    });
                const u32 groups =
                    (cullPc.instanceCount + render::kCullWorkgroupSize - 1u) / render::kCullWorkgroupSize;
                graph.addPass(
                    "cull",
                    [&](render::PassBuilder& pass) {
                        pass.read(gbInstances, rhi::ResourceState::ShaderRead);
                        pass.read(gbMeshInfo, rhi::ResourceState::ShaderRead);
                        pass.readWrite(gbCount, rhi::ResourceState::ShaderWrite);
                        pass.write(gbCommands, rhi::ResourceState::ShaderWrite);
                    },
                    [&, cullPc, groups](render::PassContext& context) {
                        context.commands.bindComputePipeline(cullPipeline);
                        context.commands.setPushConstants(&cullPc, sizeof(cullPc));
                        context.commands.dispatch(groups, 1, 1);
                    });
            }

            CubeInstancePushConstants constants{};
            for (u32 i = 0; i < 4; ++i) {
                constants.viewProjCols[i] = viewProj.cols[i];
            }
            constants.textureIndex = textureIndex;
            constants.samplerIndex = samplerIndex;
            constants.instanceBufferIndex = gpuInstances->instanceBufferIndex();
            const std::pmr::vector<u32> cpuVisible =
                gpuCulling ? std::pmr::vector<u32>(&resource)
                           : render::FrustumCulling::cullInstancesReference(gpuInstances->instances(),
                                                                            cullPc.frustum, resource);

            graph.addPass(
                "cubes",
                [&](render::PassBuilder& pass) {
                    pass.write(target);
                    pass.write(depth, rhi::ResourceState::DepthWrite);
                    if (gpuCulling) {
                        pass.read(gbCommands, rhi::ResourceState::IndirectArgument);
                        pass.read(gbCount, rhi::ResourceState::IndirectArgument);
                    }
                },
                [&](render::PassContext& context) {
                    rhi::RenderPassDesc pass;
                    pass.colorAttachmentCount = 1;
                    pass.colorAttachments[0].texture = context.texture(target);
                    pass.colorAttachments[0].clearValue[0] = 0.02f;
                    pass.colorAttachments[0].clearValue[1] = 0.03f;
                    pass.colorAttachments[0].clearValue[2] = 0.08f;
                    pass.depthAttachment.texture = context.texture(depth);
                    pass.depthAttachment.clearDepth = 0.0f;  // reverse-Z: far plane
                    context.commands.beginRendering(pass);
                    context.commands.bindPipeline(pipeline);
                    context.commands.setPushConstants(&constants, sizeof(constants));
                    const render::Mesh& merged = gpuInstances->mergedMesh();
                    context.commands.bindVertexBuffer(0, merged.vertexBuffer, 0);
                    context.commands.bindIndexBuffer(merged.indexBuffer, rhi::IndexType::Uint32, 0);
                    if (gpuCulling) {
                        constexpr u32 kStride = sizeof(rhi::DrawIndexedIndirectCommand);
                        if (device.info().drawIndirectCount) {
                            context.commands.drawIndexedIndirectCount(gpuInstances->commandBuffer(), 0,
                                                                      gpuInstances->countBuffer(), 0,
                                                                      gpuInstances->instanceCount(), kStride);
                        } else {
                            for (u32 i = 0; i < gpuInstances->instanceCount(); ++i) {
                                context.commands.drawIndexedIndirect(gpuInstances->commandBuffer(),
                                                                     static_cast<usize>(i) * kStride, 1,
                                                                     kStride);
                            }
                        }
                    } else {
                        for (u32 index : cpuVisible) {
                            context.commands.drawIndexed(merged.indexCount, 1, 0, 0, index);
                        }
                    }
                    context.commands.endRendering();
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
            const render::FrustumPlanes finalFrustum =
                render::FrustumCulling::extractPlanes(camera.viewProjectionMatrix(
                    static_cast<f32>(window.pixelWidth()) / static_cast<f32>(window.pixelHeight())));
            const std::pmr::vector<u32> visible = render::FrustumCulling::cullInstancesReference(
                gpuInstances->instances(), finalFrustum, resource);
            SPES_LOG_INFO("sample", "gpu culling=%s: %zu / %u visible instances", gpuCulling ? "on" : "off",
                          visible.size(), gpuInstances->instanceCount());
        }

        device.waitIdle();
        commandLists.clear();
        gpuInstances.reset();
        device.destroySampler(sampler);
        device.destroyTexture(checker);
        device.destroyPipeline(cullPipeline);
        device.destroyPipeline(pipeline);
        device.destroyShader(cullShader);
        device.destroyShader(shader);
        if (swapchain.isValid()) {
            device.destroySwapchain(swapchain);
        }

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
