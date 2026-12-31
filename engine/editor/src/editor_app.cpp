#include "spes/editor/editor_app.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "imgui.h"

#include "spes/core/log.h"
#include "spes/core/memory_resource.h"
#include "spes/editor/editor.h"
#include "spes/editor/gizmo.h"
#include "spes/editor/imgui_renderer.h"
#include "spes/platform/filesystem.h"
#include "spes/platform/input.h"
#include "spes/platform/platform.h"
#include "spes/platform/timing.h"
#include "spes/platform/window.h"
#include "spes/render/ibl.h"
#include "spes/render/mesh.h"
#include "spes/render/pbr_renderer.h"
#include "spes/render/pbr_types.h"
#include "spes/render/upload.h"
#include "spes/rhi_backend/device_factory.h"
#include "spes/runtime/gameplay_host.h"
#include "spes/runtime/gameplay_module.h"
#include "spes/scene/scene_file.h"
#include "spes/scene/world.h"

namespace spes::editor {

namespace {

constexpr int kExitSkipped = 77;
constexpr f32 kFixedDt = 1.0f / 60.0f;

#ifndef SPES_EDITOR_GAMEPLAY_PATH
#define SPES_EDITOR_GAMEPLAY_PATH ""
#endif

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

LogBuffer g_logBuffer;
void logSink(LogLevel level, const char* category, const char* message, void*) {
    g_logBuffer.append(level, category, message);
}

struct Options {
    std::string scenePath = "editor_scene.txt";
    std::string gameplayPath = SPES_EDITOR_GAMEPLAY_PATH;
    u32 maxFrames = 0;
    bool validation = false;
    const char* backend = nullptr;
};

Options parseOptions(int argc, char** argv) {
    Options options;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg.rfind("--scene=", 0) == 0) {
            options.scenePath = arg.substr(8);
        } else if (arg.rfind("--gameplay=", 0) == 0) {
            options.gameplayPath = arg.substr(11);
        } else if (arg.rfind("--frames=", 0) == 0) {
            const char* value = arg.c_str() + 9;
            char* end = nullptr;
            const long frames = std::strtol(value, &end, 10);
            options.maxFrames = end != value && frames > 0 ? static_cast<u32>(frames) : 0u;
        } else if (arg == "--validation") {
            options.validation = true;
        } else if (arg.rfind("--backend=", 0) == 0) {
            options.backend = arg.c_str() + 10;
        } else if (arg == "--help") {
            std::fputs("spes_editor [--scene=<path>] [--gameplay=<path>] [--frames=N] [--validation] "
                       "[--backend=vulkan|metal]\n",
                       stdout);
        }
    }
    return options;
}

scene::Entity addNamedMesh(scene::World& world, const char* name, Vec3 position, u32 meshId) {
    const scene::Entity entity = world.entities().create();
    scene::Name componentName;
    componentName.set(name);
    world.add<scene::Name>(entity, componentName);
    world.add<scene::Transform>(entity, {.position = position});
    world.add<scene::MeshRenderer>(entity, {.meshId = meshId, .materialId = meshId});
    return entity;
}

void createDefaultScene(scene::World& world) {
    const scene::Entity ground = addNamedMesh(world, "Ground", Vec3(0.0f, -0.5f, 0.0f), 2u);
    world.get<scene::Transform>(ground)->scale = Vec3(1.0f, 1.0f, 1.0f);
    addNamedMesh(world, "Cube", Vec3(-1.25f, 0.5f, 0.0f), 0u);
    addNamedMesh(world, "Sphere", Vec3(1.25f, 0.5f, 0.0f), 1u);
    const scene::Entity sun = world.entities().create();
    scene::Name sunName;
    sunName.set("Sun");
    world.add<scene::Name>(sun, sunName);
    world.add<scene::DirectionalLight>(sun, {});
}

struct ViewportTargets {
    rhi::TextureHandle hdrColor;
    rhi::TextureHandle depth;
    rhi::TextureHandle display;
    u32 displayIndex = rhi::kInvalidBindlessIndex;
    u32 width = 0;
    u32 height = 0;

    bool matches(u32 w, u32 h) const { return width == w && height == h && display.isValid(); }
};

Result<ViewportTargets> createViewportTargets(rhi::Device& device, u32 width, u32 height) {
    ViewportTargets targets;
    targets.width = width;
    targets.height = height;
    const rhi::TextureDesc hdrDesc{.width = width,
                                   .height = height,
                                   .format = rhi::Format::RGBA16Float,
                                   .usage = rhi::TextureUsage::RenderTarget | rhi::TextureUsage::Sampled,
                                   .debugName = "editor_hdr_color"};
    Result<rhi::TextureHandle> hdr = device.createTexture(hdrDesc);
    if (!hdr) {
        return hdr.error();
    }
    targets.hdrColor = hdr.value();
    const rhi::TextureDesc depthDesc{.width = width,
                                     .height = height,
                                     .format = rhi::Format::D32Float,
                                     .usage = rhi::TextureUsage::DepthStencil,
                                     .debugName = "editor_depth"};
    Result<rhi::TextureHandle> depth = device.createTexture(depthDesc);
    if (!depth) {
        device.destroyTexture(targets.hdrColor);
        return depth.error();
    }
    targets.depth = depth.value();
    const rhi::TextureDesc displayDesc{.width = width,
                                       .height = height,
                                       .format = rhi::Format::RGBA8Srgb,
                                       .usage = rhi::TextureUsage::RenderTarget | rhi::TextureUsage::Sampled,
                                       .debugName = "editor_viewport"};
    Result<rhi::TextureHandle> display = device.createTexture(displayDesc);
    if (!display) {
        device.destroyTexture(targets.depth);
        device.destroyTexture(targets.hdrColor);
        return display.error();
    }
    targets.display = display.value();
    targets.displayIndex = device.bindlessIndex(display.value());
    if (targets.displayIndex == rhi::kInvalidBindlessIndex) {
        device.destroyTexture(targets.display);
        device.destroyTexture(targets.depth);
        device.destroyTexture(targets.hdrColor);
        return makeError(ErrorCode::OutOfRange, "viewport texture has no bindless index");
    }
    return targets;
}

void destroyViewportTargets(rhi::Device& device, ViewportTargets& targets) {
    if (targets.display.isValid()) {
        device.destroyTexture(targets.display);
    }
    if (targets.depth.isValid()) {
        device.destroyTexture(targets.depth);
    }
    if (targets.hdrColor.isValid()) {
        device.destroyTexture(targets.hdrColor);
    }
    targets = {};
}

struct GizmoDragState {
    GizmoAxis axis = GizmoAxis::None;
    f32 startX = 0.0f;
    f32 startY = 0.0f;
    f32 originX = 0.0f;
    f32 originY = 0.0f;
    Vec3 startPosition{};
    Quat startRotation{};
    f32 startAngle = 0.0f;
    Vec2 axisScreenDir{1.0f, 0.0f};
};

}  // namespace

int runEditor(int argc, char** argv, void (*updateCamera)(render::Camera&, const InputState&, f32)) {
    const Options options = parseOptions(argc, argv);
    const int unavailableExit = envIsSet("SPES_REQUIRE_GPU") ? 1 : kExitSkipped;

    setLogSink(logSink, nullptr);
    if (const Result<void> initialized = initializePlatform(); !initialized) {
        SPES_LOG_ERROR("editor", "cannot initialize the platform: %s", initialized.error().message);
        return unavailableExit;
    }

    int exitCode = 0;
    {
        AllocatorResource resource(defaultAllocator());
        WindowConfig windowConfig;
        windowConfig.title = "Spes Engine - Editor";
        windowConfig.width = 1280;
        windowConfig.height = 720;
        windowConfig.resizable = true;
        Result<Window> windowResult = createWindow(windowConfig);
        if (!windowResult) {
            SPES_LOG_ERROR("editor", "cannot create a window: %s", windowResult.error().message);
            shutdownPlatform();
            return unavailableExit;
        }
        Window window = std::move(windowResult.value());

        rhi_backend::DeviceOptions deviceDesc;
        deviceDesc.applicationName = "Spes Editor";
        deviceDesc.enableValidation = options.validation;
        deviceDesc.backend = options.backend;
        Result<std::unique_ptr<rhi::Device>> deviceResult = rhi_backend::createDevice(deviceDesc);
        if (!deviceResult) {
            SPES_LOG_ERROR("editor", "cannot create a graphics device: %s", deviceResult.error().message);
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
            SPES_LOG_ERROR("editor", "cannot create a swapchain: %s", swapchainResult.error().message);
            shutdownPlatform();
            return unavailableExit;
        }
        const rhi::SwapchainHandle swapchain = swapchainResult.value();
        const rhi::SwapchainInfo swapchainInfo = device.swapchainInfo(swapchain);

        std::vector<std::unique_ptr<rhi::CommandList>> commandLists;
        for (u32 i = 0; i < device.framesInFlight(); ++i) {
            Result<std::unique_ptr<rhi::CommandList>> list = device.createCommandList();
            if (!list) {
                SPES_LOG_ERROR("editor", "createCommandList failed: %s", list.error().message);
                shutdownPlatform();
                return 1;
            }
            commandLists.push_back(std::move(list.value()));
        }

        Result<rhi::SamplerHandle> repeatSampler =
            device.createSampler({.minFilter = rhi::Filter::Linear,
                                  .magFilter = rhi::Filter::Linear,
                                  .addressU = rhi::AddressMode::Repeat,
                                  .addressV = rhi::AddressMode::Repeat,
                                  .maxAnisotropy = 4.0f,
                                  .debugName = "editor_material_sampler"});
        Result<rhi::SamplerHandle> clampSampler =
            device.createSampler({.minFilter = rhi::Filter::Linear,
                                  .magFilter = rhi::Filter::Linear,
                                  .addressU = rhi::AddressMode::ClampToEdge,
                                  .addressV = rhi::AddressMode::ClampToEdge,
                                  .debugName = "editor_clamp_sampler"});
        if (!repeatSampler || !clampSampler) {
            SPES_LOG_ERROR("editor", "cannot create samplers");
            shutdownPlatform();
            return 1;
        }
        const u32 materialSamplerIndex = device.bindlessIndex(repeatSampler.value());
        const u32 skySamplerIndex = device.bindlessIndex(clampSampler.value());

        Result<render::IblEnvironment> envResult =
            render::buildIblEnvironment(device, {.kind = render::IblSource::Kind::ProceduralSky});
        if (!envResult) {
            SPES_LOG_ERROR("editor", "buildIblEnvironment failed: %s", envResult.error().message);
            shutdownPlatform();
            return 1;
        }
        render::IblEnvironment environment = envResult.value();

        Result<render::Mesh> cubeResult =
            render::uploadMesh(device, render::createCubeMeshData(resource), "editor_cube");
        Result<render::Mesh> sphereResult =
            render::uploadMesh(device, render::createSphereMeshData(0.5f, 32, 24, resource), "editor_sphere");
        Result<render::Mesh> planeResult =
            render::uploadMesh(device, render::createPlaneMeshData(8.0f, resource), "editor_plane");
        if (!cubeResult || !sphereResult || !planeResult) {
            SPES_LOG_ERROR("editor", "cannot upload built-in meshes");
            shutdownPlatform();
            return 1;
        }
        render::Mesh meshes[3] = {cubeResult.value(), sphereResult.value(), planeResult.value()};

        std::vector<render::MaterialData> materials(2);
        materials[0].baseColorFactor = Vec4(0.82f, 0.82f, 0.84f, 0.5f);
        materials[0].emissiveFactorStrength = Vec4(0.0f, 0.0f, 0.0f, 1.0f);
        materials[0].params = Vec4(0.0f, 0.45f, 1.0f, static_cast<f32>(materialSamplerIndex));
        materials[1].baseColorFactor = Vec4(0.95f, 0.62f, 0.18f, 0.5f);
        materials[1].emissiveFactorStrength = Vec4(0.15f, 0.08f, 0.0f, 1.0f);
        materials[1].params = Vec4(0.0f, 0.35f, 1.0f, static_cast<f32>(materialSamplerIndex));

        Result<render::PbrRendererPtr> rendererResult =
            render::PbrRenderer::create(device, {.hdrFormat = rhi::Format::RGBA16Float,
                                                 .depthFormat = rhi::Format::D32Float,
                                                 .backbufferFormat = rhi::Format::RGBA8Srgb,
                                                 .materials = materials,
                                                 .samplerIndex = materialSamplerIndex,
                                                 .skySamplerIndex = skySamplerIndex});
        if (!rendererResult) {
            SPES_LOG_ERROR("editor", "PbrRenderer::create failed: %s", rendererResult.error().message);
            shutdownPlatform();
            return 1;
        }
        render::PbrRendererPtr renderer = std::move(rendererResult.value());

        IMGUI_CHECKVERSION();
        ImGuiContext* imguiContext = ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.Fonts->Build();
        Result<ImguiRendererPtr> imguiRendererResult = ImguiRenderer::create(device, swapchainInfo.format);
        if (!imguiRendererResult) {
            SPES_LOG_ERROR("editor", "ImguiRenderer::create failed: %s", imguiRendererResult.error().message);
            ImGui::DestroyContext(imguiContext);
            shutdownPlatform();
            return 1;
        }
        ImguiRendererPtr imguiRenderer = std::move(imguiRendererResult.value());
        if (const Result<void> fontUpload = imguiRenderer->uploadFonts(); !fontUpload) {
            SPES_LOG_ERROR("editor", "font upload failed: %s", fontUpload.error().message);
            ImGui::DestroyContext(imguiContext);
            shutdownPlatform();
            return 1;
        }

        scene::World world;
        if (pathExists(options.scenePath)) {
            if (const Result<void> loaded = scene::loadScene(world, options.scenePath); !loaded) {
                SPES_LOG_ERROR("editor", "cannot load scene '%s': %s", options.scenePath.c_str(),
                               loaded.error().message);
                exitCode = 1;
            } else {
                SPES_LOG_INFO("editor", "loaded scene '%s'", options.scenePath.c_str());
            }
        } else {
            createDefaultScene(world);
            SPES_LOG_INFO("editor", "created default scene (no '%s' yet)", options.scenePath.c_str());
        }
        scene::Entity selected;
        world.forEach<scene::MeshRenderer>([&](scene::Entity entity, const scene::MeshRenderer&) {
            if (!selected.isValid()) {
                selected = entity;
            }
        });

        runtime::GameplayHost gameplayHost(world);
        runtime::GameplayModule gameplay;
        if (!options.gameplayPath.empty()) {
            Result<runtime::GameplayModule> loaded =
                runtime::GameplayModule::load(options.gameplayPath, gameplayHost.api(), &gameplayHost);
            if (!loaded) {
                SPES_LOG_ERROR("editor", "cannot load gameplay '%s': %s", options.gameplayPath.c_str(),
                               loaded.error().message);
            } else {
                gameplay = std::move(loaded.value());
                SPES_LOG_INFO("editor", "gameplay '%s' loaded", options.gameplayPath.c_str());
            }
        }

        render::Camera camera;
        camera.position = Vec3(0.0f, 2.5f, 7.0f);
        camera.yaw = 0.0f;
        camera.pitch = -0.25f;
        InputState input;
        FrameTimer timer;
        ViewportTargets viewport;
        bool needsResize = false;
        u32 presentFailures = 0;
        u32 frame = 0;
        GizmoMode gizmoMode = GizmoMode::Translate;
        GizmoDragState drag;
        bool viewportHovered = false;
        bool viewportFocused = false;
        bool running = true;

        while (running && exitCode == 0 && (options.maxFrames == 0 || frame < options.maxFrames)) {
            Event event;
            while (pollEvent(event)) {
                if (event.type == EventType::Quit || event.type == EventType::WindowCloseRequested) {
                    running = false;
                    break;
                }
                if (event.type == EventType::WindowResized) {
                    needsResize = true;
                }
                input.processEvent(event);
                Event scaled = event;
                const f32 scaleX = window.width() > 0 ? static_cast<f32>(window.pixelWidth()) /
                                                            static_cast<f32>(window.width())
                                                      : 1.0f;
                const f32 scaleY = window.height() > 0 ? static_cast<f32>(window.pixelHeight()) /
                                                             static_cast<f32>(window.height())
                                                       : 1.0f;
                scaled.mouseX = static_cast<i32>(static_cast<f32>(event.mouseX) * scaleX);
                scaled.mouseY = static_cast<i32>(static_cast<f32>(event.mouseY) * scaleY);
                feedImguiEvent(io, scaled);
            }
            if (input.quitRequested() || (options.maxFrames == 0 && input.wasKeyPressed(KeyCode::Escape))) {
                running = false;
                break;
            }
            if (options.maxFrames == 0 && input.wasKeyPressed(KeyCode::G)) {
                gizmoMode = gizmoMode == GizmoMode::Translate ? GizmoMode::Rotate : GizmoMode::Translate;
            }

            const u32 pixelWidth = static_cast<u32>(window.pixelWidth());
            const u32 pixelHeight = static_cast<u32>(window.pixelHeight());
            if (pixelWidth == 0 || pixelHeight == 0) {
                sleepMilliseconds(10);
                input.endFrame();
                continue;
            }
            if (needsResize) {
                needsResize = false;
                if (const Result<void> resized = device.resizeSwapchain(swapchain, pixelWidth, pixelHeight);
                    !resized) {
                    SPES_LOG_WARN("editor", "resize skipped: %s", resized.error().message);
                    input.endFrame();
                    continue;
                }
            }

            const f32 dt = options.maxFrames > 0 ? kFixedDt : static_cast<f32>(std::min(timer.tick(), 0.1));
            if (options.maxFrames == 0 && (viewportFocused || viewportHovered) && updateCamera != nullptr) {
                updateCamera(camera, input, dt);
            }
            input.endFrame();

            if (gameplay.loaded()) {
                gameplay.update(dt);
                if (const Result<void> reloaded = gameplay.pollReload(dt); !reloaded) {
                    SPES_LOG_ERROR("editor", "gameplay reload failed: %s", reloaded.error().message);
                }
            }

            io.DisplaySize = ImVec2(static_cast<f32>(pixelWidth), static_cast<f32>(pixelHeight));
            io.DeltaTime = dt;
            ImGui::NewFrame();

            // Layout: left hierarchy, right properties, bottom log, center viewport.
            const f32 leftWidth = 220.0f;
            const f32 rightWidth = 300.0f;
            const f32 bottomHeight = 160.0f;
            const f32 menuHeight = 24.0f;
            const f32 viewportX = leftWidth;
            const f32 viewportY = menuHeight;
            const f32 viewportW = std::max(64.0f, static_cast<f32>(pixelWidth) - leftWidth - rightWidth);
            const f32 viewportH = std::max(64.0f, static_cast<f32>(pixelHeight) - menuHeight - bottomHeight);

            if (ImGui::BeginMainMenuBar()) {
                if (ImGui::BeginMenu("File")) {
                    if (ImGui::MenuItem("Save Scene")) {
                        const Result<void> saved = scene::saveScene(world, options.scenePath);
                        if (saved) {
                            SPES_LOG_INFO("editor", "saved scene '%s'", options.scenePath.c_str());
                        } else {
                            SPES_LOG_ERROR("editor", "save failed: %s", saved.error().message);
                        }
                    }
                    if (ImGui::MenuItem("Load Scene")) {
                        const Result<void> loaded = scene::loadScene(world, options.scenePath);
                        if (loaded) {
                            selected = {};
                            SPES_LOG_INFO("editor", "loaded scene '%s'", options.scenePath.c_str());
                        } else {
                            SPES_LOG_ERROR("editor", "load failed: %s", loaded.error().message);
                        }
                    }
                    if (ImGui::MenuItem("Exit")) {
                        running = false;
                    }
                    ImGui::EndMenu();
                }
                ImGui::EndMainMenuBar();
            }
            if (!running) {
                break;
            }

            ImGui::SetNextWindowPos(ImVec2(0.0f, menuHeight), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(leftWidth, static_cast<f32>(pixelHeight) - menuHeight),
                                     ImGuiCond_Always);
            ImGui::Begin("Hierarchy", nullptr,
                         ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse);
            const std::vector<scene::Entity> entities = world.entities().aliveEntities();
            for (const scene::Entity entity : entities) {
                const scene::Name* name = world.get<scene::Name>(entity);
                char label[96];
                std::snprintf(label, sizeof(label), "%s##%u_%u",
                              name != nullptr && !name->view().empty() ? std::string(name->view()).c_str()
                                                                       : "Entity",
                              entity.index, entity.generation);
                if (ImGui::Selectable(label, entity == selected)) {
                    selected = entity;
                }
            }
            ImGui::End();

            ImGui::SetNextWindowPos(ImVec2(viewportX, viewportY), ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(viewportW, viewportH), ImGuiCond_Always);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
            ImGui::Begin("Viewport", nullptr,
                         ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                             ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoScrollbar |
                             ImGuiWindowFlags_NoBackground);
            viewportHovered = ImGui::IsWindowHovered();
            viewportFocused = ImGui::IsWindowFocused();
            if (viewport.matches(static_cast<u32>(viewportW), static_cast<u32>(viewportH))) {
                ImGui::Image(static_cast<ImTextureID>(viewport.displayIndex), ImVec2(viewportW, viewportH));
            }

            const Mat4 viewProj = camera.viewProjectionMatrix(viewportW / viewportH);
            const Mat4 invViewProj = inverse(viewProj);
            GizmoHandle handles[3];
            if (selected.isValid()) {
                if (const scene::Transform* transform = world.get<scene::Transform>(selected)) {
                    projectGizmoHandles(*transform, viewProj, viewportX, viewportY, viewportW, viewportH,
                                        handles);
                    const Vec4 originClip = viewProj * Vec4(transform->position.x, transform->position.y,
                                                            transform->position.z, 1.0f);
                    const f32 gizmoOriginX =
                        viewportX + (originClip.x / originClip.w * 0.5f + 0.5f) * viewportW;
                    const f32 gizmoOriginY =
                        viewportY + (originClip.y / originClip.w * 0.5f + 0.5f) * viewportH;
                    const u32 axisColors[3] = {0xFF6666FFu, 0xFF66FF66u, 0xFFFF6666u};
                    ImDrawList* drawList = ImGui::GetForegroundDrawList();
                    for (u32 axis = 0; axis < 3u; ++axis) {
                        drawList->AddLine(ImVec2(gizmoOriginX, gizmoOriginY),
                                          ImVec2(handles[axis].screenX, handles[axis].screenY),
                                          axisColors[axis], 2.0f);
                    }
                }
            }

            if (options.maxFrames == 0 && viewportHovered) {
                const f32 mouseX = io.MousePos.x;
                const f32 mouseY = io.MousePos.y;
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    const GizmoAxis axis =
                        selected.isValid() ? pickGizmoAxis(handles, mouseX, mouseY, 14.0f) : GizmoAxis::None;
                    if (axis != GizmoAxis::None) {
                        drag.axis = axis;
                        drag.startX = mouseX;
                        drag.startY = mouseY;
                        if (const scene::Transform* transform = world.get<scene::Transform>(selected)) {
                            drag.startPosition = transform->position;
                            drag.startRotation = transform->rotation;
                            const Vec4 originClip =
                                viewProj * Vec4(transform->position.x, transform->position.y,
                                                transform->position.z, 1.0f);
                            drag.originX =
                                viewportX + (originClip.x / originClip.w * 0.5f + 0.5f) * viewportW;
                            drag.originY =
                                viewportY + (originClip.y / originClip.w * 0.5f + 0.5f) * viewportH;
                            drag.startAngle = std::atan2(mouseY - drag.originY, mouseX - drag.originX);
                            const u32 axisIndex = static_cast<u32>(axis) - 1u;
                            const f32 dx = handles[axisIndex].screenX - drag.originX;
                            const f32 dy = handles[axisIndex].screenY - drag.originY;
                            const f32 length = std::sqrt(dx * dx + dy * dy);
                            drag.axisScreenDir =
                                length > 1e-3f ? Vec2(dx / length, dy / length) : Vec2(1.0f, 0.0f);
                        }
                    } else {
                        const f32 ndcX = ((mouseX - viewportX) / viewportW) * 2.0f - 1.0f;
                        const f32 ndcY = ((mouseY - viewportY) / viewportH) * 2.0f - 1.0f;
                        const Ray ray = rayFromScreen(ndcX, ndcY, invViewProj, camera.position);
                        const SelectionHit hit = pickEntity(ray, world);
                        selected = hit.hit ? hit.entity : scene::Entity{};
                    }
                }
                if (drag.axis != GizmoAxis::None && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                    if (scene::Transform* transform = world.get<scene::Transform>(selected)) {
                        *transform = scene::Transform{.position = drag.startPosition,
                                                      .rotation = drag.startRotation,
                                                      .scale = transform->scale};
                        const f32 delta = gizmoMode == GizmoMode::Translate
                                              ? (mouseX - drag.startX) * drag.axisScreenDir.x +
                                                    (mouseY - drag.startY) * drag.axisScreenDir.y
                                              : (std::atan2(mouseY - drag.originY, mouseX - drag.originX) -
                                                 drag.startAngle) *
                                                    100.0f;
                        applyGizmoDrag(*transform, gizmoMode, drag.axis, delta, io.KeyShift);
                    }
                } else {
                    drag.axis = GizmoAxis::None;
                }
            }
            ImGui::End();
            ImGui::PopStyleVar();

            ImGui::SetNextWindowPos(ImVec2(static_cast<f32>(pixelWidth) - rightWidth, menuHeight),
                                    ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(rightWidth, static_cast<f32>(pixelHeight) - menuHeight),
                                     ImGuiCond_Always);
            ImGui::Begin("Properties", nullptr,
                         ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse);
            ImGui::Text("Gizmo: %s (G)", gizmoMode == GizmoMode::Translate ? "Translate" : "Rotate");
            ImGui::Text("Shift: snap to 0.25u / 15 deg");
            if (selected.isValid()) {
                if (scene::Name* name = world.get<scene::Name>(selected)) {
                    char buffer[64];
                    std::memcpy(buffer, name->value, sizeof(buffer));
                    if (ImGui::InputText("Name", buffer, sizeof(buffer))) {
                        name->set(buffer);
                    }
                }
                if (scene::Transform* transform = world.get<scene::Transform>(selected)) {
                    ImGui::DragFloat3("Position", &transform->position.x, 0.05f);
                    ImGui::DragFloat4("Rotation", &transform->rotation.x, 0.01f);
                    ImGui::DragFloat3("Scale", &transform->scale.x, 0.05f);
                }
            } else {
                ImGui::TextUnformatted("No selection");
            }
            ImGui::End();

            ImGui::SetNextWindowPos(ImVec2(0.0f, static_cast<f32>(pixelHeight) - bottomHeight),
                                    ImGuiCond_Always);
            ImGui::SetNextWindowSize(ImVec2(static_cast<f32>(pixelWidth), bottomHeight), ImGuiCond_Always);
            ImGui::Begin("Log", nullptr,
                         ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse);
            for (const std::string& line : g_logBuffer.lines()) {
                ImGui::TextUnformatted(line.c_str());
            }
            ImGui::End();

            ImGui::Render();

            const u32 vpWidth = std::max(1u, static_cast<u32>(viewportW));
            const u32 vpHeight = std::max(1u, static_cast<u32>(viewportH));
            if (!viewport.matches(vpWidth, vpHeight)) {
                destroyViewportTargets(device, viewport);
                Result<ViewportTargets> created = createViewportTargets(device, vpWidth, vpHeight);
                if (!created) {
                    SPES_LOG_ERROR("editor", "cannot create viewport targets: %s", created.error().message);
                    exitCode = 1;
                    break;
                }
                viewport = created.value();
            }

            Result<rhi::TextureHandle> backbuffer = device.beginFrame(swapchain);
            if (!backbuffer) {
                if (backbuffer.error().code == ErrorCode::OutOfDate) {
                    needsResize = true;
                    continue;
                }
                SPES_LOG_ERROR("editor", "beginFrame failed: %s", backbuffer.error().message);
                exitCode = 1;
                break;
            }

            Vec3 lightDirection(0.45f, 0.72f, 0.52f);
            Vec3 lightColor(1.0f, 0.96f, 0.9f);
            f32 lightIntensity = 2.5f;
            world.forEach<scene::DirectionalLight>([&](scene::Entity, const scene::DirectionalLight& light) {
                lightDirection = light.direction;
                lightColor = light.color;
                lightIntensity = light.intensity;
            });

            const render::FrameConstants frameConstants = render::makeFrameConstants(
                viewProj, camera.position, lightDirection, lightColor, lightIntensity, environment,
                materialSamplerIndex, skySamplerIndex, 1.0f, 0.0f, render::TonemapOperator::ACES, {},
                camera.nearPlane, rhi::kInvalidBindlessIndex, skySamplerIndex, false);
            renderer->beginFrame(frameConstants);

            rhi::CommandList& commands = *commandLists[device.frameSlot()];
            commands.begin();
            commands.transition(viewport.hdrColor, rhi::ResourceState::RenderTarget);
            commands.transition(viewport.depth, rhi::ResourceState::DepthWrite);
            renderer->beginScene(commands, viewport.hdrColor, viewport.depth);
            renderer->drawSkybox(commands, environment.environmentCube);
            world.forEach<scene::Transform, scene::MeshRenderer>(
                [&](scene::Entity entity, const scene::Transform& transform,
                    const scene::MeshRenderer& meshRenderer) {
                    const u32 meshId = std::min(2u, meshRenderer.meshId);
                    const Mat4 model = composeTRS(transform.position, transform.rotation, transform.scale);
                    const u32 materialIndex = entity == selected ? 1u : 0u;
                    renderer->drawMesh(commands, meshes[meshId], materialIndex, model);
                });
            renderer->endScene(commands);
            commands.transition(viewport.hdrColor, rhi::ResourceState::ShaderRead);
            commands.transition(viewport.display, rhi::ResourceState::RenderTarget);
            renderer->drawTonemap(commands, viewport.hdrColor, viewport.display);
            commands.transition(viewport.display, rhi::ResourceState::ShaderRead);

            commands.transition(backbuffer.value(), rhi::ResourceState::RenderTarget);
            if (const Result<void> prepared = imguiRenderer->prepare(ImGui::GetDrawData(), commands);
                !prepared) {
                SPES_LOG_ERROR("editor", "ImGui prepare failed: %s", prepared.error().message);
                exitCode = 1;
            }
            rhi::RenderPassDesc overlayPass;
            overlayPass.colorAttachmentCount = 1;
            overlayPass.colorAttachments[0].texture = backbuffer.value();
            overlayPass.colorAttachments[0].loadOp = rhi::LoadOp::Clear;
            commands.beginRendering(overlayPass);
            imguiRenderer->draw(commands);
            commands.endRendering();

            if (const Result<void> presented = device.endFrame(swapchain, commands); !presented) {
                if (presented.error().code == ErrorCode::OutOfDate) {
                    needsResize = true;
                } else {
                    SPES_LOG_ERROR("editor", "endFrame failed: %s", presented.error().message);
                    ++presentFailures;
                }
            }
            ++frame;
        }

        const u32 validationErrors = device.diagnosticErrorCount();
        SPES_LOG_INFO("editor", "rendered %u frames, %u present failures, %u validation errors", frame,
                      presentFailures, validationErrors);
        if (presentFailures > 0 || validationErrors > 0 ||
            (options.maxFrames > 0 && frame < options.maxFrames)) {
            exitCode = 1;
        }

        gameplay.unload();
        device.waitIdle();
        commandLists.clear();
        destroyViewportTargets(device, viewport);
        imguiRenderer.reset();
        ImGui::DestroyContext(imguiContext);
        renderer.reset();
        for (render::Mesh& mesh : meshes) {
            render::destroyMesh(device, mesh);
        }
        render::destroyIblEnvironment(device, environment);
        if (clampSampler) {
            device.destroySampler(clampSampler.value());
        }
        if (repeatSampler) {
            device.destroySampler(repeatSampler.value());
        }
        device.destroySwapchain(swapchain);
    }
    setLogSink(nullptr, nullptr);
    shutdownPlatform();
    return exitCode;
}

}  // namespace spes::editor
