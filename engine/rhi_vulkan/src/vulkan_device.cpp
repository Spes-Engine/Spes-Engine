#include "spes/rhi_vulkan/vulkan_device.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "spes/core/assert.h"
#include "spes/core/log.h"

#define VK_NO_PROTOTYPES
#include <volk.h>

namespace spes::rhi_vulkan {
namespace {

using namespace spes::rhi;

constexpr const char* kLog = "rhi.vk";

const char* vkResultName(VkResult r) {
    switch (r) {
    case VK_SUCCESS:
        return "VK_SUCCESS";
    case VK_ERROR_OUT_OF_HOST_MEMORY:
        return "VK_ERROR_OUT_OF_HOST_MEMORY";
    case VK_ERROR_OUT_OF_DEVICE_MEMORY:
        return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
    case VK_ERROR_INITIALIZATION_FAILED:
        return "VK_ERROR_INITIALIZATION_FAILED";
    case VK_ERROR_DEVICE_LOST:
        return "VK_ERROR_DEVICE_LOST";
    case VK_ERROR_LAYER_NOT_PRESENT:
        return "VK_ERROR_LAYER_NOT_PRESENT";
    case VK_ERROR_EXTENSION_NOT_PRESENT:
        return "VK_ERROR_EXTENSION_NOT_PRESENT";
    case VK_ERROR_FEATURE_NOT_PRESENT:
        return "VK_ERROR_FEATURE_NOT_PRESENT";
    case VK_ERROR_INCOMPATIBLE_DRIVER:
        return "VK_ERROR_INCOMPATIBLE_DRIVER";
    case VK_ERROR_SURFACE_LOST_KHR:
        return "VK_ERROR_SURFACE_LOST_KHR";
    case VK_ERROR_OUT_OF_DATE_KHR:
        return "VK_ERROR_OUT_OF_DATE_KHR";
    case VK_SUBOPTIMAL_KHR:
        return "VK_SUBOPTIMAL_KHR";
    default:
        return "VK_ERROR";
    }
}

Error vkErr(VkResult r, const char* context) {
    SPES_LOG_ERROR(kLog, "%s failed: %s (%d)", context, vkResultName(r), static_cast<int>(r));
    if (r == VK_ERROR_OUT_OF_HOST_MEMORY || r == VK_ERROR_OUT_OF_DEVICE_MEMORY) {
        return makeError(ErrorCode::OutOfMemory, context);
    }
    if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR || r == VK_ERROR_SURFACE_LOST_KHR) {
        return makeError(ErrorCode::IoError, context);
    }
    return makeError(ErrorCode::Unknown, context);
}

VkBufferUsageFlags toVkBufferUsage(u8 usage) {
    VkBufferUsageFlags flags = 0;
    if (hasFlag(usage, BufferUsage::Vertex))
        flags |= VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    if (hasFlag(usage, BufferUsage::Index))
        flags |= VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
    if (hasFlag(usage, BufferUsage::Uniform))
        flags |= VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
    if (hasFlag(usage, BufferUsage::Storage))
        flags |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    if (hasFlag(usage, BufferUsage::CopySource))
        flags |= VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    if (hasFlag(usage, BufferUsage::CopyDestination))
        flags |= VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (hasFlag(usage, BufferUsage::Indirect))
        flags |= VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
    return flags;
}

struct BufferResource {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    u64 size = 0;
    bool hostVisible = false;
    void* mapped = nullptr;
};

struct CommandListResource {
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    std::unique_ptr<CommandList> impl;
};

template <typename T, typename HandleT> class SlotMap {
public:
    HandleT add(T value) {
        if (!m_free.empty()) {
            const u32 index = m_free.back();
            m_free.pop_back();
            m_slots[index] = std::move(value);
            m_alive[index] = 1;
            HandleT h{};
            h.id = static_cast<u64>(index) + 1;
            return h;
        }
        m_slots.push_back(std::move(value));
        m_alive.push_back(1);
        HandleT h{};
        h.id = static_cast<u64>(m_slots.size());
        return h;
    }
    T* get(HandleT handle) {
        if (!handle.isValid())
            return nullptr;
        const u32 index = static_cast<u32>(handle.id - 1);
        if (index >= m_slots.size() || m_alive[index] == 0)
            return nullptr;
        return &m_slots[index];
    }
    const T* get(HandleT handle) const {
        if (!handle.isValid())
            return nullptr;
        const u32 index = static_cast<u32>(handle.id - 1);
        if (index >= m_slots.size() || m_alive[index] == 0)
            return nullptr;
        return &m_slots[index];
    }
    template <typename Fn> void forEachAlive(Fn&& fn) {
        for (u32 i = 0; i < static_cast<u32>(m_slots.size()); ++i) {
            if (m_alive[i] != 0)
                fn(m_slots[i]);
        }
    }
    void remove(HandleT handle) {
        if (!handle.isValid())
            return;
        const u32 index = static_cast<u32>(handle.id - 1);
        if (index >= m_slots.size() || m_alive[index] == 0)
            return;
        m_slots[index] = T{};
        m_alive[index] = 0;
        m_free.push_back(index);
    }

private:
    std::vector<T> m_slots;
    std::vector<u8> m_alive;
    std::vector<u32> m_free;
};

class VulkanDevice;

class VulkanCommandList final : public CommandList {
public:
    VulkanCommandList(VulkanDevice* device, VkCommandBuffer cmd) : m_device(device), m_cmd(cmd) {}
    void begin() override;
    void end() override;
    void copyToBuffer(BufferHandle destination, u64 dstOffset, std::span<const std::byte> data) override;
    void beginRendering(const RenderingDesc&) override { notImplemented("beginRendering"); }
    void endRendering() override { notImplemented("endRendering"); }
    void bindPipeline(PipelineHandle) override { notImplemented("bindPipeline"); }
    void bindVertexBuffer(u32, BufferHandle, u64) override { notImplemented("bindVertexBuffer"); }
    void bindIndexBuffer(BufferHandle, u64, IndexType) override { notImplemented("bindIndexBuffer"); }
    void bindDescriptorSet(u32, DescriptorSetHandle) override { notImplemented("bindDescriptorSet"); }
    void pushConstants(u8, u32, std::span<const std::byte>) override { notImplemented("pushConstants"); }
    void draw(u32, u32, u32, u32) override { notImplemented("draw"); }
    void drawIndexed(u32, u32, u32, i32, u32) override { notImplemented("drawIndexed"); }

    VkCommandBuffer native() const { return m_cmd; }
    bool isRecording() const { return m_recording; }
    void markSubmitted() { m_recording = false; }

private:
    static void notImplemented(const char* what) {
        SPES_LOG_WARN(kLog, "%s not implemented in this RHI bring-up step", what);
    }

    VulkanDevice* m_device = nullptr;
    VkCommandBuffer m_cmd = VK_NULL_HANDLE;
    bool m_recording = false;
};

class VulkanDevice final : public Device {
public:
    VulkanDevice() = default;
    ~VulkanDevice() override { shutdown(); }
    VulkanDevice(const VulkanDevice&) = delete;
    VulkanDevice& operator=(const VulkanDevice&) = delete;

    Result<void> init(const VulkanDeviceDesc& desc) {
        if (volkInitialize() != VK_SUCCESS) {
            return makeError(ErrorCode::Unsupported, "Vulkan loader not found (volkInitialize failed)");
        }

        VkApplicationInfo app{};
        app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
        app.pApplicationName = desc.appName ? desc.appName : "Spes";
        app.applicationVersion = VK_MAKE_API_VERSION(0, 0, 1, 0);
        app.pEngineName = "Spes";
        app.engineVersion = VK_MAKE_API_VERSION(0, 0, 3, 0);
        app.apiVersion = VK_API_VERSION_1_2;

        std::vector<const char*> extensions;
        // Surface/swapchain extensions are added when swapchain support lands (Phase B step 2+).
        // Keep instance creation minimal so device/buffer/command-list bring-up works headless.

        std::vector<const char*> layers;
        if (desc.enableValidation && hasLayer("VK_LAYER_KHRONOS_validation")) {
            layers.push_back("VK_LAYER_KHRONOS_validation");
            if (hasInstanceExtension(VK_EXT_DEBUG_UTILS_EXTENSION_NAME)) {
                extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
                m_debugUtilsEnabled = true;
            }
        }

        VkInstanceCreateInfo ici{};
        ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        ici.pApplicationInfo = &app;
        ici.enabledExtensionCount = static_cast<u32>(extensions.size());
        ici.ppEnabledExtensionNames = extensions.empty() ? nullptr : extensions.data();
        ici.enabledLayerCount = static_cast<u32>(layers.size());
        ici.ppEnabledLayerNames = layers.empty() ? nullptr : layers.data();

        VkResult r = vkCreateInstance(&ici, nullptr, &m_instance);
        if (r != VK_SUCCESS)
            return vkErr(r, "vkCreateInstance");
        volkLoadInstance(m_instance);

        if (m_debugUtilsEnabled)
            setupDebugMessenger();

        r = pickPhysicalDevice();
        if (r != VK_SUCCESS) {
            return makeError(ErrorCode::Unsupported, "no suitable Vulkan GPU found");
        }
        r = createLogicalDevice();
        if (r != VK_SUCCESS)
            return vkErr(r, "vkCreateDevice");
        volkLoadDevice(m_device);

        vkGetDeviceQueue(m_device, m_graphicsQueueFamily, 0, &m_graphicsQueue);
        SPES_LOG_INFO(kLog, "Vulkan device ready (%s)", m_deviceName.c_str());
        return Result<void>{};
    }

    // ---- RHI: buffers ----
    Result<BufferHandle> createBuffer(const BufferDesc& desc) override {
        std::scoped_lock lock(m_mutex);
        if (desc.size == 0)
            return makeError(ErrorCode::InvalidArgument, "buffer size must be > 0");
        BufferResource out{};
        out.size = desc.size;
        out.hostVisible = desc.cpuWritable || desc.cpuReadable;

        VkBufferCreateInfo bci{};
        bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bci.size = desc.size;
        bci.usage = toVkBufferUsage(desc.usage);
        bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        VkResult r = vkCreateBuffer(m_device, &bci, nullptr, &out.buffer);
        if (r != VK_SUCCESS)
            return vkErr(r, "vkCreateBuffer");

        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(m_device, out.buffer, &req);

        VkMemoryPropertyFlags wanted =
            out.hostVisible ? (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)
                            : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
        u32 memType = findMemoryType(req.memoryTypeBits, wanted);
        if (memType == UINT32_MAX && out.hostVisible) {
            // host-visible was already requested; nothing else to try
        }
        if (memType == UINT32_MAX && !out.hostVisible) {
            memType = findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                             VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            out.hostVisible = (memType != UINT32_MAX);
        }
        if (memType == UINT32_MAX) {
            vkDestroyBuffer(m_device, out.buffer, nullptr);
            return makeError(ErrorCode::Unsupported, "no suitable memory type for buffer");
        }

        VkMemoryAllocateInfo mai{};
        mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        mai.allocationSize = req.size;
        mai.memoryTypeIndex = memType;
        r = vkAllocateMemory(m_device, &mai, nullptr, &out.memory);
        if (r != VK_SUCCESS) {
            vkDestroyBuffer(m_device, out.buffer, nullptr);
            return vkErr(r, "vkAllocateMemory");
        }
        r = vkBindBufferMemory(m_device, out.buffer, out.memory, 0);
        if (r != VK_SUCCESS) {
            vkFreeMemory(m_device, out.memory, nullptr);
            vkDestroyBuffer(m_device, out.buffer, nullptr);
            return vkErr(r, "vkBindBufferMemory");
        }

        if (out.hostVisible) {
            r = vkMapMemory(m_device, out.memory, 0, desc.size, 0, &out.mapped);
            if (r != VK_SUCCESS) {
                vkFreeMemory(m_device, out.memory, nullptr);
                vkDestroyBuffer(m_device, out.buffer, nullptr);
                return vkErr(r, "vkMapMemory");
            }
        }
        return m_buffers.add(out);
    }

    void destroyBuffer(BufferHandle handle) override {
        std::scoped_lock lock(m_mutex);
        BufferResource* b = m_buffers.get(handle);
        if (b == nullptr)
            return;
        destroyBufferResource(*b);
        m_buffers.remove(handle);
    }

    Result<void> writeBuffer(BufferHandle handle, u64 offset, std::span<const std::byte> data) override {
        std::scoped_lock lock(m_mutex);
        BufferResource* b = m_buffers.get(handle);
        if (b == nullptr)
            return makeError(ErrorCode::NotFound, "unknown buffer");
        if (!b->hostVisible || b->mapped == nullptr)
            return makeError(ErrorCode::Unsupported, "buffer is not CPU-writable");
        if (offset + data.size() > b->size)
            return makeError(ErrorCode::OutOfRange, "buffer write out of range");
        std::memcpy(static_cast<std::byte*>(b->mapped) + static_cast<size_t>(offset), data.data(),
                    data.size());
        return Result<void>{};
    }

    // ---- RHI: textures/samplers/pipelines (next step) ----
    Result<TextureHandle> createTexture(const TextureDesc&) override {
        return makeError(ErrorCode::Unsupported, "texture creation not implemented yet");
    }
    void destroyTexture(TextureHandle) override {}
    Result<SamplerHandle> createSampler(const SamplerDesc&) override {
        return makeError(ErrorCode::Unsupported, "sampler not implemented yet");
    }
    void destroySampler(SamplerHandle) override {}
    Result<PipelineHandle> createGraphicsPipeline(const GraphicsPipelineDesc&) override {
        return makeError(ErrorCode::Unsupported, "graphics pipeline not implemented yet");
    }
    void destroyPipeline(PipelineHandle) override {}
    DescriptorSetLayoutHandle descriptorLayout(PipelineHandle) const override { return {}; }
    Result<DescriptorSetHandle> createDescriptorSet(DescriptorSetLayoutHandle) override {
        return makeError(ErrorCode::Unsupported, "descriptor sets not implemented yet");
    }
    void destroyDescriptorSet(DescriptorSetHandle) override {}
    void writeDescriptorBuffer(DescriptorSetHandle, u32, BufferHandle) override {}
    void writeDescriptorTexture(DescriptorSetHandle, u32, TextureHandle, SamplerHandle) override {}

    // ---- RHI: swapchain (next step) ----
    Result<SwapchainHandle> createSwapchain(const SwapchainDesc&) override {
        return makeError(ErrorCode::Unsupported, "swapchain not implemented yet");
    }
    void destroySwapchain(SwapchainHandle) override {}
    Result<void> resizeSwapchain(SwapchainHandle, u32, u32) override {
        return makeError(ErrorCode::Unsupported, "swapchain not implemented yet");
    }
    Format swapchainFormat(SwapchainHandle) const override { return Format::Undefined; }
    Extent2D swapchainExtent(SwapchainHandle) const override { return {}; }
    Result<TextureHandle> acquireNextImage(SwapchainHandle) override {
        return makeError(ErrorCode::Unsupported, "swapchain not implemented yet");
    }
    Result<void> present(SwapchainHandle) override {
        return makeError(ErrorCode::Unsupported, "swapchain not implemented yet");
    }

    // ---- RHI: commands ----
    Result<CommandListHandle> createCommandList() override {
        std::scoped_lock lock(m_mutex);
        CommandListResource cl{};
        VkCommandPoolCreateInfo pci{};
        pci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        pci.queueFamilyIndex = m_graphicsQueueFamily;
        pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        VkResult r = vkCreateCommandPool(m_device, &pci, nullptr, &cl.pool);
        if (r != VK_SUCCESS)
            return vkErr(r, "vkCreateCommandPool");

        VkCommandBufferAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        ai.commandPool = cl.pool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        r = vkAllocateCommandBuffers(m_device, &ai, &cl.cmd);
        if (r != VK_SUCCESS) {
            vkDestroyCommandPool(m_device, cl.pool, nullptr);
            return vkErr(r, "vkAllocateCommandBuffers");
        }
        cl.impl = std::make_unique<VulkanCommandList>(this, cl.cmd);
        return m_commandLists.add(std::move(cl));
    }

    void destroyCommandList(CommandListHandle handle) override {
        std::scoped_lock lock(m_mutex);
        CommandListResource* cl = m_commandLists.get(handle);
        if (cl == nullptr)
            return;
        if (cl->pool != VK_NULL_HANDLE)
            vkDestroyCommandPool(m_device, cl->pool, nullptr);
        m_commandLists.remove(handle);
    }

    CommandList* commandList(CommandListHandle handle) override {
        std::scoped_lock lock(m_mutex);
        CommandListResource* cl = m_commandLists.get(handle);
        return cl ? cl->impl.get() : nullptr;
    }

    const CommandList* commandList(CommandListHandle handle) const override {
        std::scoped_lock lock(m_mutex);
        const CommandListResource* cl = m_commandLists.get(handle);
        return cl ? cl->impl.get() : nullptr;
    }

    Result<void> submit(CommandListHandle handle) override {
        std::scoped_lock lock(m_mutex);
        CommandListResource* cl = m_commandLists.get(handle);
        if (cl == nullptr || !cl->impl)
            return makeError(ErrorCode::NotFound, "unknown command list");
        auto* impl = static_cast<VulkanCommandList*>(cl->impl.get());
        if (impl->isRecording())
            return makeError(ErrorCode::InvalidArgument, "command list is still recording");

        VkCommandBuffer cmd = cl->cmd;
        VkSubmitInfo si{};
        si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cmd;
        VkResult r = vkQueueSubmit(m_graphicsQueue, 1, &si, VK_NULL_HANDLE);
        if (r != VK_SUCCESS)
            return vkErr(r, "vkQueueSubmit");
        impl->markSubmitted();
        return Result<void>{};
    }

    Result<void> waitIdle() override {
        std::scoped_lock lock(m_mutex);
        if (m_device == VK_NULL_HANDLE)
            return Result<void>{};
        VkResult r = vkDeviceWaitIdle(m_device);
        if (r != VK_SUCCESS)
            return vkErr(r, "vkDeviceWaitIdle");
        return Result<void>{};
    }

    // internal helpers for command list impl
    BufferResource* getBuffer(BufferHandle h) { return m_buffers.get(h); }
    VkDevice vkDevice() const { return m_device; }
    std::mutex& mutex() { return m_mutex; }

private:
    static bool hasLayer(const char* name) {
        u32 count = 0;
        if (vkEnumerateInstanceLayerProperties(&count, nullptr) != VK_SUCCESS)
            return false;
        std::vector<VkLayerProperties> props(count);
        if (vkEnumerateInstanceLayerProperties(&count, props.data()) != VK_SUCCESS)
            return false;
        for (const auto& p : props)
            if (std::strcmp(p.layerName, name) == 0)
                return true;
        return false;
    }

    static bool hasInstanceExtension(const char* name) {
        u32 count = 0;
        if (vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr) != VK_SUCCESS)
            return false;
        std::vector<VkExtensionProperties> props(count);
        if (vkEnumerateInstanceExtensionProperties(nullptr, &count, props.data()) != VK_SUCCESS)
            return false;
        for (const auto& p : props)
            if (std::strcmp(p.extensionName, name) == 0)
                return true;
        return false;
    }

    void setupDebugMessenger() {
        auto create = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(m_instance, "vkCreateDebugUtilsMessengerEXT"));
        if (create == nullptr)
            return;
        VkDebugUtilsMessengerCreateInfoEXT ci{};
        ci.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
        ci.messageSeverity =
            VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        ci.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                         VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                         VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        ci.pfnUserCallback = [](VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                VkDebugUtilsMessageTypeFlagsEXT,
                                const VkDebugUtilsMessengerCallbackDataEXT* data, void*) -> VkBool32 {
            if (severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
                SPES_LOG_ERROR(kLog, "[vk] %s", data->pMessage ? data->pMessage : "(null)");
            } else {
                SPES_LOG_WARN(kLog, "[vk] %s", data->pMessage ? data->pMessage : "(null)");
            }
            return VK_FALSE;
        };
        (void)create(m_instance, &ci, nullptr, &m_debugMessenger);
        m_destroyDebugMessenger = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(m_instance, "vkDestroyDebugUtilsMessengerEXT"));
    }

    VkResult pickPhysicalDevice() {
        u32 count = 0;
        VkResult r = vkEnumeratePhysicalDevices(m_instance, &count, nullptr);
        if (r != VK_SUCCESS || count == 0)
            return r != VK_SUCCESS ? r : VK_ERROR_INITIALIZATION_FAILED;
        std::vector<VkPhysicalDevice> devices(count);
        r = vkEnumeratePhysicalDevices(m_instance, &count, devices.data());
        if (r != VK_SUCCESS)
            return r;

        int bestScore = -1;
        for (VkPhysicalDevice pd : devices) {
            VkPhysicalDeviceProperties props{};
            vkGetPhysicalDeviceProperties(pd, &props);

            u32 qCount = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(pd, &qCount, nullptr);
            std::vector<VkQueueFamilyProperties> qprops(qCount);
            vkGetPhysicalDeviceQueueFamilyProperties(pd, &qCount, qprops.data());
            int graphicsQueue = -1;
            for (u32 i = 0; i < qCount; ++i) {
                if ((qprops[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0) {
                    graphicsQueue = static_cast<int>(i);
                    break;
                }
            }
            if (graphicsQueue < 0)
                continue;

            int score = (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU)     ? 1000
                        : (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) ? 100
                                                                                       : 10;
            if (score > bestScore) {
                bestScore = score;
                m_physicalDevice = pd;
                m_graphicsQueueFamily = static_cast<u32>(graphicsQueue);
                m_deviceName = props.deviceName;
            }
        }
        return (m_physicalDevice != VK_NULL_HANDLE) ? VK_SUCCESS : VK_ERROR_INITIALIZATION_FAILED;
    }

    VkResult createLogicalDevice() {
        const float priority = 1.0f;
        VkDeviceQueueCreateInfo qci{};
        qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        qci.queueFamilyIndex = m_graphicsQueueFamily;
        qci.queueCount = 1;
        qci.pQueuePriorities = &priority;

        // Swapchain extension is needed for later steps; enable when available.
        std::vector<const char*> extensions;
        u32 extCount = 0;
        vkEnumerateDeviceExtensionProperties(m_physicalDevice, nullptr, &extCount, nullptr);
        std::vector<VkExtensionProperties> extProps(extCount);
        vkEnumerateDeviceExtensionProperties(m_physicalDevice, nullptr, &extCount, extProps.data());
        const auto hasExt = [&](const char* name) {
            for (const auto& e : extProps)
                if (std::strcmp(e.extensionName, name) == 0)
                    return true;
            return false;
        };
        if (hasExt(VK_KHR_SWAPCHAIN_EXTENSION_NAME))
            extensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
        // portability subset for MoltenVK (harmless elsewhere if absent)
        if (hasExt("VK_KHR_portability_subset"))
            extensions.push_back("VK_KHR_portability_subset");

        VkPhysicalDeviceFeatures features{};
        VkDeviceCreateInfo dci{};
        dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        dci.queueCreateInfoCount = 1;
        dci.pQueueCreateInfos = &qci;
        dci.enabledExtensionCount = static_cast<u32>(extensions.size());
        dci.ppEnabledExtensionNames = extensions.empty() ? nullptr : extensions.data();
        dci.pEnabledFeatures = &features;
        return vkCreateDevice(m_physicalDevice, &dci, nullptr, &m_device);
    }

    u32 findMemoryType(u32 typeFilter, VkMemoryPropertyFlags properties) const {
        VkPhysicalDeviceMemoryProperties memProps{};
        vkGetPhysicalDeviceMemoryProperties(m_physicalDevice, &memProps);
        for (u32 i = 0; i < memProps.memoryTypeCount; ++i) {
            if ((typeFilter & (1u << i)) != 0 &&
                (memProps.memoryTypes[i].propertyFlags & properties) == properties) {
                return i;
            }
        }
        return UINT32_MAX;
    }

    void destroyBufferResource(BufferResource& b) {
        if (b.buffer != VK_NULL_HANDLE)
            vkDestroyBuffer(m_device, b.buffer, nullptr);
        if (b.memory != VK_NULL_HANDLE) {
            if (b.mapped != nullptr)
                vkUnmapMemory(m_device, b.memory);
            vkFreeMemory(m_device, b.memory, nullptr);
        }
        b = {};
    }

    void shutdown() {
        if (m_device != VK_NULL_HANDLE) {
            vkDeviceWaitIdle(m_device);
        }
        for (u32 i = 0; i < 4096; ++i) {
            CommandListHandle h{};
            h.id = static_cast<u64>(i) + 1;
            CommandListResource* cl = m_commandLists.get(h);
            if (cl != nullptr) {
                if (cl->pool != VK_NULL_HANDLE)
                    vkDestroyCommandPool(m_device, cl->pool, nullptr);
                m_commandLists.remove(h);
            }
        }
        for (u32 i = 0; i < 4096; ++i) {
            BufferHandle h{};
            h.id = static_cast<u64>(i) + 1;
            BufferResource* b = m_buffers.get(h);
            if (b != nullptr) {
                destroyBufferResource(*b);
                m_buffers.remove(h);
            }
        }
        if (m_device != VK_NULL_HANDLE) {
            vkDestroyDevice(m_device, nullptr);
            m_device = VK_NULL_HANDLE;
        }
        if (m_debugMessenger != VK_NULL_HANDLE && m_destroyDebugMessenger != nullptr) {
            m_destroyDebugMessenger(m_instance, m_debugMessenger, nullptr);
            m_debugMessenger = VK_NULL_HANDLE;
        }
        if (m_instance != VK_NULL_HANDLE) {
            vkDestroyInstance(m_instance, nullptr);
            m_instance = VK_NULL_HANDLE;
        }
    }

    VkInstance m_instance = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT m_debugMessenger = VK_NULL_HANDLE;
    PFN_vkDestroyDebugUtilsMessengerEXT m_destroyDebugMessenger = nullptr;
    bool m_debugUtilsEnabled = false;
    VkPhysicalDevice m_physicalDevice = VK_NULL_HANDLE;
    VkDevice m_device = VK_NULL_HANDLE;
    VkQueue m_graphicsQueue = VK_NULL_HANDLE;
    u32 m_graphicsQueueFamily = 0;
    std::string m_deviceName;

    mutable std::mutex m_mutex;
    SlotMap<BufferResource, BufferHandle> m_buffers;
    SlotMap<CommandListResource, CommandListHandle> m_commandLists;
};

void VulkanCommandList::begin() {
    if (m_recording)
        return;
    vkResetCommandBuffer(m_cmd, 0);
    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(m_cmd, &bi) != VK_SUCCESS) {
        SPES_LOG_ERROR(kLog, "vkBeginCommandBuffer failed");
        return;
    }
    m_recording = true;
}

void VulkanCommandList::end() {
    if (!m_recording)
        return;
    vkEndCommandBuffer(m_cmd);
    m_recording = false;
}

void VulkanCommandList::copyToBuffer(BufferHandle destination, u64 dstOffset,
                                     std::span<const std::byte> data) {
    if (!m_recording || data.empty())
        return;
    // lock device while touching resources
    std::scoped_lock lock(m_device->mutex());
    BufferResource* dst = m_device->getBuffer(destination);
    if (dst == nullptr) {
        SPES_LOG_WARN(kLog, "copyToBuffer: unknown destination buffer");
        return;
    }
    if (dstOffset + data.size() > dst->size) {
        SPES_LOG_WARN(kLog, "copyToBuffer: out of range");
        return;
    }
    if (dst->hostVisible && dst->mapped != nullptr) {
        std::memcpy(static_cast<std::byte*>(dst->mapped) + static_cast<size_t>(dstOffset), data.data(),
                    data.size());
        return;
    }
    // Device-local path not implemented in this bring-up step.
    SPES_LOG_WARN(kLog, "copyToBuffer to device-local buffer not implemented yet");
}

}  // namespace

Result<std::unique_ptr<spes::rhi::Device>> createVulkanDevice(const VulkanDeviceDesc& desc) {
    auto dev = std::make_unique<VulkanDevice>();
    auto r = dev->init(desc);
    if (!r)
        return r.error();
    return std::unique_ptr<spes::rhi::Device>(std::move(dev));
}

}  // namespace spes::rhi_vulkan
