// Draws a colored triangle in a window: the end-to-end test of platform window, RHI device, swapchain, and
// the frame loop.
//
//   spes_sample_triangle [--frames=N] [--validation] [--dump-graph] [--backend=vulkan|metal]
//
//   --frames=N     render N frames, resizing the window halfway, then exit (used by the smoke test)
//   --validation   enable backend validation; validation errors make the exit code non-zero
//   --backend=...  override the platform default backend (Metal on macOS, Vulkan elsewhere)
//   --dump-graph   print the render graph's debug description for the first frame
//
// Exit codes: 0 success, 1 failure, 77 skipped (no window system or no Vulkan device; set
// SPES_REQUIRE_GPU=1 to make that a failure).
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "spes/core/log.h"
#include "spes/platform/input.h"
#include "spes/platform/platform.h"
#include "spes/platform/window.h"
#include "spes/render/render_graph.h"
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
        windowConfig.title = "Spes Engine - triangle";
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
        deviceDesc.applicationName = "Spes triangle sample";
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

        const std::string shaderBase = std::string(SPES_SAMPLE_SHADER_DIR) + "/triangle";

        rhi::ShaderHandle shader;
        rhi::PipelineHandle pipeline;
        if (exitCode == 0) {
            Result<rhi::ShaderHandle> shaderResult = loadSampleShader(device, shaderBase);
            if (!shaderResult) {
                SPES_LOG_ERROR("sample", "createShader failed: %s", shaderResult.error().message);
                exitCode = 1;
            } else {
                shader = shaderResult.value();
                rhi::GraphicsPipelineDesc pipelineDesc;
                pipelineDesc.vertexShader = shader;
                pipelineDesc.fragmentShader = shader;
                pipelineDesc.cullMode = rhi::CullMode::None;
                pipelineDesc.colorFormats[0] = swapchainInfo.format;
                pipelineDesc.colorFormatCount = 1;
                Result<rhi::PipelineHandle> pipelineResult = device.createGraphicsPipeline(pipelineDesc);
                if (!pipelineResult) {
                    SPES_LOG_ERROR("sample", "createGraphicsPipeline failed: %s",
                                   pipelineResult.error().message);
                    exitCode = 1;
                } else {
                    pipeline = pipelineResult.value();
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
            }
            if (!running) {
                break;
            }

            const u32 pixelWidth = static_cast<u32>(window.pixelWidth());
            const u32 pixelHeight = static_cast<u32>(window.pixelHeight());
            if (pixelWidth == 0 || pixelHeight == 0) {  // minimized
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                continue;
            }
            if (needsResize) {
                needsResize = false;
                if (const Result<void> resized = device.resizeSwapchain(swapchain, pixelWidth, pixelHeight);
                    !resized) {
                    SPES_LOG_WARN("sample", "resize skipped: %s", resized.error().message);
                    continue;
                }
            }

            Result<rhi::TextureHandle> backbuffer = device.beginFrame(swapchain);
            if (!backbuffer) {
                if (backbuffer.error().code == ErrorCode::OutOfDate) {
                    needsResize = true;
                    continue;
                }
                SPES_LOG_ERROR("sample", "beginFrame failed: %s", backbuffer.error().message);
                exitCode = 1;
                break;
            }

            // The render graph owns the barriers: the pass only declares that it writes the backbuffer.
            const f32 t = static_cast<f32>(frame) / 60.0f;
            graph.beginFrame();
            const render::GraphTexture target =
                graph.importTexture("backbuffer", backbuffer.value(), rhi::ResourceState::RenderTarget);
            graph.addPass(
                "triangle", [&](render::PassBuilder& builder) { builder.write(target); },
                [&](render::PassContext& context) {
                    rhi::RenderPassDesc pass;
                    pass.colorAttachmentCount = 1;
                    pass.colorAttachments[0].texture = context.texture(target);
                    pass.colorAttachments[0].clearValue[0] = 0.02f;
                    pass.colorAttachments[0].clearValue[1] = 0.03f + 0.02f * std::sin(t);
                    pass.colorAttachments[0].clearValue[2] = 0.08f;
                    context.commands.beginRendering(pass);
                    context.commands.bindPipeline(pipeline);
                    context.commands.draw(3, 1, 0, 0);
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
