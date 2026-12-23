// Spinning textured cube with reverse-Z depth testing and a fly camera: end-to-end test of the RHI
// (bindless samplers/textures, mipmaps), the render graph, and the render module.
//
//   spes_sample_cube [--frames=N] [--validation] [--dump-graph]
//
//   --frames=N     render N frames with a deterministic orbiting camera, resizing halfway, then exit
//   --validation   enable the Vulkan validation layer; validation errors make the exit code non-zero
//   --dump-graph   print the render graph's debug description for the first frame
//
// Controls (when --frames is not set): WASD to move, hold right mouse button and drag to look,
// Shift to sprint, Esc to quit.
//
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

#include "spes/core/log.h"
#include "spes/core/memory_resource.h"
#include "spes/platform/input.h"
#include "spes/platform/platform.h"
#include "spes/platform/timing.h"
#include "spes/platform/window.h"
#include "spes/render/camera.h"
#include "spes/render/checkerboard.h"
#include "spes/render/mesh.h"
#include "spes/render/render_graph.h"
#include "spes/render/upload.h"
#include "spes/render/vertex.h"
#include "spes/rhi_vulkan/vulkan_device.h"

using namespace spes;

namespace {

constexpr int kExitSkipped = 77;
constexpr u32 kCheckerSize = 256;
constexpr u32 kCheckerCells = 8;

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
    case NativeWindowType::Unknown:
        break;
    }
    window.display = handle.display;
    window.window = handle.window;
    window.x11Window = handle.x11Window;
    return window;
}

bool loadSpirv(const std::string& path, std::vector<u32>& code) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file.good()) {
        return false;
    }
    const std::streamsize size = file.tellg();
    if (size <= 0 || size % 4 != 0) {
        return false;
    }
    code.resize(static_cast<usize>(size) / sizeof(u32));
    file.seekg(0);
    file.read(reinterpret_cast<char*>(code.data()), size);
    return file.good();
}

// Right-handed rotation about +Y (column-major storage).
Mat4 rotateY(f32 angle) {
    const f32 c = std::cos(angle);
    const f32 s = std::sin(angle);
    return Mat4(Vec4(c, 0.0f, -s, 0.0f), Vec4(0.0f, 1.0f, 0.0f, 0.0f), Vec4(s, 0.0f, c, 0.0f),
                Vec4(0.0f, 0.0f, 0.0f, 1.0f));
}

render::Camera orbitCamera(f32 time) {
    render::Camera camera;
    camera.position = Vec3(3.5f * std::sin(time), 1.6f, 3.5f * std::cos(time));
    const Vec3 toOrigin = normalize(-camera.position);
    camera.yaw = std::atan2(toOrigin.x, -toOrigin.z);
    camera.pitch = std::asin(toOrigin.y);
    return camera;
}

void updateFlyCamera(render::Camera& camera, const InputState& input, f32 dt) {
    if (input.isMouseButtonDown(MouseButton::Right)) {
        camera.yaw += static_cast<f32>(input.mouseDeltaX()) * 0.005f;
        camera.pitch = std::clamp(camera.pitch - static_cast<f32>(input.mouseDeltaY()) * 0.005f, -1.5f, 1.5f);
    }
    const f32 speed =
        (input.isKeyDown(KeyCode::LeftShift) || input.isKeyDown(KeyCode::RightShift)) ? 8.0f : 3.0f;
    const Vec3 forward = camera.forward();
    const Vec3 flatForward = normalize(Vec3(forward.x, 0.0f, forward.z));
    const Vec3 right = camera.right();
    Vec3 move;
    if (input.isKeyDown(KeyCode::W)) {
        move += flatForward;
    }
    if (input.isKeyDown(KeyCode::S)) {
        move -= flatForward;
    }
    if (input.isKeyDown(KeyCode::D)) {
        move += right;
    }
    if (input.isKeyDown(KeyCode::A)) {
        move -= right;
    }
    if (input.isKeyDown(KeyCode::Space)) {
        move.y += 1.0f;
    }
    if (input.isKeyDown(KeyCode::LeftControl)) {
        move.y -= 1.0f;
    }
    if (length(move) > 0.0f) {
        camera.position += normalize(move) * (speed * dt);
    }
}

}  // namespace

int main(int argc, char** argv) {
    u32 maxFrames = 0;  // 0 = run until the window is closed
    bool validation = false;
    bool dumpGraph = false;
    for (int i = 1; i < argc; ++i) {
        if (std::strncmp(argv[i], "--frames=", 9) == 0) {
            maxFrames = static_cast<u32>(std::strtoul(argv[i] + 9, nullptr, 10));
        } else if (std::strcmp(argv[i], "--validation") == 0) {
            validation = true;
        } else if (std::strcmp(argv[i], "--dump-graph") == 0) {
            dumpGraph = true;
        } else {
            std::fprintf(stderr, "usage: %s [--frames=N] [--validation] [--dump-graph]\n", argv[0]);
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

        rhi_vulkan::VulkanDeviceDesc deviceDesc;
        deviceDesc.applicationName = "Spes cube sample";
        deviceDesc.enableValidation = validation;
        Result<std::unique_ptr<rhi::Device>> deviceResult = rhi_vulkan::createVulkanDevice(deviceDesc);
        if (!deviceResult) {
            SPES_LOG_ERROR("sample", "cannot create a Vulkan device: %s", deviceResult.error().message);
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

        AllocatorResource resource(defaultAllocator());
        std::vector<u32> code;
        const std::string shaderPath = std::string(SPES_SAMPLE_SHADER_DIR) + "/mesh.spv";
        if (!loadSpirv(shaderPath, code)) {
            SPES_LOG_ERROR("sample", "cannot read the shader %s", shaderPath.c_str());
            exitCode = 1;
        }

        rhi::ShaderHandle shader;
        rhi::PipelineHandle pipeline;
        render::Mesh mesh;
        rhi::TextureHandle checker;
        rhi::SamplerHandle sampler;
        u32 textureIndex = rhi::kInvalidBindlessIndex;
        u32 samplerIndex = rhi::kInvalidBindlessIndex;
        if (exitCode == 0) {
            const Result<rhi::ShaderHandle> shaderResult =
                device.createShader({.code = code.data(), .codeSizeBytes = code.size() * sizeof(u32)});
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
                render::setupVertexLayout(pipelineDesc);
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

            const render::MeshData cubeData = render::createCubeMeshData(resource);
            const Result<render::Mesh> meshResult = render::uploadMesh(device, cubeData, "cube");
            if (!meshResult) {
                SPES_LOG_ERROR("sample", "uploadMesh failed: %s", meshResult.error().message);
                exitCode = 1;
            } else {
                mesh = meshResult.value();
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
                camera = orbitCamera(time);
            } else {
                updateFlyCamera(camera, input, dt);
            }
            input.endFrame();

            const Mat4 model = rotateY(time * 0.8f);
            const Mat4 viewProj =
                camera.viewProjectionMatrix(static_cast<f32>(pixelWidth) / static_cast<f32>(pixelHeight));
            const render::MeshPushConstants constants =
                render::makeMeshPushConstants(viewProj * model, model, textureIndex, samplerIndex);

            graph.beginFrame();
            const render::GraphTexture target =
                graph.importTexture("backbuffer", backbuffer.value(), rhi::ResourceState::RenderTarget);
            const rhi::TextureDesc depthDesc{.width = pixelWidth,
                                             .height = pixelHeight,
                                             .format = rhi::Format::D32Float,
                                             .usage = rhi::TextureUsage::DepthStencil};
            const render::GraphTexture depth = graph.createTexture("depth", depthDesc);
            graph.addPass(
                "cube",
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
                    context.commands.setPushConstants(&constants, sizeof(constants));
                    context.commands.bindVertexBuffer(0, mesh.vertexBuffer, 0);
                    context.commands.bindIndexBuffer(mesh.indexBuffer, rhi::IndexType::Uint32, 0);
                    context.commands.drawIndexed(mesh.indexCount, 1, 0, 0, 0);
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
        device.destroySampler(sampler);
        device.destroyTexture(checker);
        render::destroyMesh(device, mesh);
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
