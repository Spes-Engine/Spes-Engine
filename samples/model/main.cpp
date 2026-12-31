// Imported glTF model rendered through the asset database and render module.
//
//   spes_sample_model --assets=<root> --model=<name> [--frames=N] [--validation] [--dump-graph]
//                     [--backend=vulkan|metal]
//
//   --assets=<root>  asset database root created by spes_assetc import
//   --model=<name>   model asset name (for example "test_quad.model")
//   --frames=N       render N frames with a deterministic orbiting camera, resizing halfway, then exit
//   --validation     enable backend validation; validation errors make the exit code non-zero
//   --backend=...    override the platform default backend (Metal on macOS, Vulkan elsewhere)
//   --dump-graph     print the render graph's debug description for the first frame
//
// Controls (when --frames is not set): the fly camera from samples/common/fly_camera.h.
// Exit codes: 0 success, 1 failure, 77 skipped (no window system or no Vulkan device; set
// SPES_REQUIRE_GPU=1 to make that a failure).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "../common/fly_camera.h"

#include "spes/assets/asset_database.h"
#include "spes/core/log.h"
#include "spes/core/memory_resource.h"
#include "spes/platform/input.h"
#include "spes/platform/platform.h"
#include "spes/platform/timing.h"
#include "spes/platform/window.h"
#include "spes/render/model_loader.h"
#include "spes/render/render_graph.h"
#include "spes/render/vertex.h"
#include "spes/rhi/shader_metadata.h"
#include "spes/rhi_backend/device_factory.h"
#include "spes/rhi_vulkan/vulkan_device.h"

using namespace spes;

namespace {

constexpr int kExitSkipped = 77;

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

Result<rhi::ShaderHandle> loadSampleShader(rhi::Device& device, const std::string& base) {
    std::vector<u8> code;
    if (!rhi::readShaderModule(base, code)) {
        return makeError(ErrorCode::IoError, "cannot read the compiled shader");
    }
    return device.createShader({.code = reinterpret_cast<const u32*>(code.data()),
                                .codeSizeBytes = code.size(),
                                .computeThreadGroupSize = rhi::readComputeThreadGroupSize(base)});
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

}  // namespace

int main(int argc, char** argv) {
    std::string assetsRoot;
    std::string modelName;
    u32 maxFrames = 0;  // 0 = run until the window is closed
    bool validation = false;
    bool dumpGraph = false;
    const char* backend = nullptr;
    for (int i = 1; i < argc; ++i) {
        if (std::strncmp(argv[i], "--assets=", 9) == 0) {
            assetsRoot = argv[i] + 9;
        } else if (std::strncmp(argv[i], "--model=", 8) == 0) {
            modelName = argv[i] + 8;
        } else if (std::strncmp(argv[i], "--frames=", 9) == 0) {
            maxFrames = static_cast<u32>(std::strtoul(argv[i] + 9, nullptr, 10));
        } else if (std::strncmp(argv[i], "--backend=", 10) == 0) {
            backend = argv[i] + 10;
        } else if (std::strcmp(argv[i], "--validation") == 0) {
            validation = true;
        } else if (std::strcmp(argv[i], "--dump-graph") == 0) {
            dumpGraph = true;
        } else {
            std::fprintf(stderr,
                         "usage: %s --assets=<root> --model=<name> [--frames=N] "
                         "[--validation] [--dump-graph] [--backend=vulkan|metal]\n",
                         argv[0]);
            return 1;
        }
    }
    if (assetsRoot.empty() || modelName.empty()) {
        std::fprintf(stderr,
                     "usage: %s --assets=<root> --model=<name> [--frames=N] "
                     "[--validation] [--dump-graph] [--backend=vulkan|metal]\n",
                     argv[0]);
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
        assets::AssetDatabase db(assetsRoot, &resource);
        if (const Result<void> loaded = db.loadManifest(); !loaded) {
            SPES_LOG_ERROR("sample", "cannot load manifest: %s", loaded.error().message);
            shutdownPlatform();
            return 1;
        }
        const assets::AssetRecord* modelRecord = db.findByName(modelName);
        if (modelRecord == nullptr || modelRecord->type != assets::AssetType::Model) {
            SPES_LOG_ERROR("sample", "model asset not found: %s", modelName.c_str());
            shutdownPlatform();
            return 1;
        }

        WindowConfig windowConfig;
        windowConfig.title = "Spes Engine - model";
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
        deviceDesc.applicationName = "Spes model sample";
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
        const rhi::SwapchainHandle swapchain = swapchainResult.value();
        const rhi::SwapchainInfo swapchainInfo = device.swapchainInfo(swapchain);

        const std::string shaderBase = std::string(SPES_SAMPLE_SHADER_DIR) + "/mesh";

        rhi::ShaderHandle shader;
        rhi::PipelineHandle pipeline;
        render::LoadedModel loaded(&resource);
        u32 samplerIndex = rhi::kInvalidBindlessIndex;
        if (exitCode == 0) {
            const Result<rhi::ShaderHandle> shaderResult = loadSampleShader(device, shaderBase);
            if (!shaderResult) {
                SPES_LOG_ERROR("sample", "createShader failed: %s", shaderResult.error().message);
                exitCode = 1;
            } else {
                shader = shaderResult.value();
                rhi::GraphicsPipelineDesc pipelineDesc;
                pipelineDesc.vertexShader = shader;
                pipelineDesc.fragmentShader = shader;
                pipelineDesc.colorFormats[0] = swapchainInfo.format;
                pipelineDesc.colorFormatCount = 1;
                pipelineDesc.depthFormat = rhi::Format::D32Float;
                pipelineDesc.depthTest = true;
                pipelineDesc.depthWrite = true;
                pipelineDesc.depthCompare = rhi::CompareOp::GreaterEqual;
                pipelineDesc.pushConstantBytes = sizeof(render::MeshPushConstants);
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

            auto loadedResult = render::loadModelFromDatabase(device, db, modelRecord->id, resource);
            if (!loadedResult) {
                SPES_LOG_ERROR("sample", "loadModelFromDatabase failed: %s", loadedResult.error().message);
                exitCode = 1;
            } else {
                loaded = std::move(loadedResult.value());
                samplerIndex = device.bindlessIndex(loaded.sampler);
                if (samplerIndex == rhi::kInvalidBindlessIndex) {
                    SPES_LOG_ERROR("sample", "sampler has no bindless index");
                    exitCode = 1;
                }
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

        assets::ModelAsset modelData(&resource);
        if (exitCode == 0) {
            auto decoded = db.loadModel(modelRecord->id);
            if (!decoded) {
                SPES_LOG_ERROR("sample", "loadModel failed: %s", decoded.error().message);
                exitCode = 1;
            } else {
                modelData = std::move(decoded.value());
            }
        }

        render::Camera camera;
        camera.position = Vec3(0.0f, 1.5f, 4.0f);
        InputState input;
        FrameTimer timer;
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
                camera = modelOrbitCamera(time, modelData.bounds);
            } else {
                sample::updateFlyCamera(camera, input, dt);
            }
            input.endFrame();

            const Mat4 viewProj =
                camera.viewProjectionMatrix(static_cast<f32>(pixelWidth) / static_cast<f32>(pixelHeight));

            graph.beginFrame();
            const render::GraphTexture target =
                graph.importTexture("backbuffer", backbuffer.value(), rhi::ResourceState::RenderTarget);
            const rhi::TextureDesc depthDesc{.width = pixelWidth,
                                             .height = pixelHeight,
                                             .format = rhi::Format::D32Float,
                                             .usage = rhi::TextureUsage::DepthStencil};
            const render::GraphTexture depth = graph.createTexture("depth", depthDesc);
            graph.addPass(
                "model",
                [&](render::PassBuilder& pass) {
                    pass.write(target);
                    pass.write(depth, rhi::ResourceState::DepthWrite);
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
                    for (const render::LoadedInstance& inst : loaded.instances) {
                        const render::MeshPushConstants constants = render::makeMeshPushConstants(
                            viewProj * inst.world, inst.world, inst.textureIndex, samplerIndex);
                        context.commands.setPushConstants(&constants, sizeof(constants));
                        context.commands.bindVertexBuffer(0, inst.mesh.vertexBuffer, 0);
                        context.commands.bindIndexBuffer(inst.mesh.indexBuffer, rhi::IndexType::Uint32, 0);
                        context.commands.drawIndexed(inst.mesh.indexCount, 1, 0, 0, 0);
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

        device.waitIdle();
        commandLists.clear();
        render::destroyLoadedModel(device, loaded);
        device.destroyPipeline(pipeline);
        device.destroyShader(shader);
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
