#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory_resource>

#include "spes/core/platform.h"
#include "vulkan_internal.h"

namespace spes::rhi {

namespace vulkan {

namespace {

constexpr u32 kSpirvMagic = 0x07230203u;

VKAPI_ATTR VkBool32 VKAPI_CALL debugCallback(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                             VkDebugUtilsMessageTypeFlagsEXT /*types*/,
                                             const VkDebugUtilsMessengerCallbackDataEXT* data,
                                             void* userData) {
    if ((severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) != 0) {
        static_cast<std::atomic<u32>*>(userData)->fetch_add(1);
        SPES_LOG_ERROR(kLogCategory, "validation: %s", data->pMessage);
    } else {
        SPES_LOG_WARN(kLogCategory, "validation: %s", data->pMessage);
    }
    return VK_FALSE;
}

VkBufferUsageFlags toVkBufferUsage(BufferUsage usage) {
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
    if (hasFlag(usage, BufferUsage::CopyDest))
        flags |= VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (hasFlag(usage, BufferUsage::Indirect))
        flags |= VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
    return flags;
}

VkImageUsageFlags toVkImageUsage(TextureUsage usage) {
    VkImageUsageFlags flags = 0;
    if (hasFlag(usage, TextureUsage::Sampled))
        flags |= VK_IMAGE_USAGE_SAMPLED_BIT;
    if (hasFlag(usage, TextureUsage::RenderTarget))
        flags |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (hasFlag(usage, TextureUsage::DepthStencil))
        flags |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    if (hasFlag(usage, TextureUsage::Storage))
        flags |= VK_IMAGE_USAGE_STORAGE_BIT;
    if (hasFlag(usage, TextureUsage::CopySource))
        flags |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (hasFlag(usage, TextureUsage::CopyDest))
        flags |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    return flags;
}

VkPrimitiveTopology toVkTopology(PrimitiveTopology topology) {
    switch (topology) {
    case PrimitiveTopology::TriangleList:
        return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    case PrimitiveTopology::TriangleStrip:
        return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
    case PrimitiveTopology::LineList:
        return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
    case PrimitiveTopology::PointList:
        return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
    }
    return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
}

VkCullModeFlags toVkCullMode(CullMode mode) {
    switch (mode) {
    case CullMode::None:
        return VK_CULL_MODE_NONE;
    case CullMode::Front:
        return VK_CULL_MODE_FRONT_BIT;
    case CullMode::Back:
        return VK_CULL_MODE_BACK_BIT;
    }
    return VK_CULL_MODE_NONE;
}

VkCompareOp toVkCompareOp(CompareOp op) {
    switch (op) {
    case CompareOp::Never:
        return VK_COMPARE_OP_NEVER;
    case CompareOp::Less:
        return VK_COMPARE_OP_LESS;
    case CompareOp::Equal:
        return VK_COMPARE_OP_EQUAL;
    case CompareOp::LessEqual:
        return VK_COMPARE_OP_LESS_OR_EQUAL;
    case CompareOp::Greater:
        return VK_COMPARE_OP_GREATER;
    case CompareOp::NotEqual:
        return VK_COMPARE_OP_NOT_EQUAL;
    case CompareOp::GreaterEqual:
        return VK_COMPARE_OP_GREATER_OR_EQUAL;
    case CompareOp::Always:
        return VK_COMPARE_OP_ALWAYS;
    }
    return VK_COMPARE_OP_ALWAYS;
}

DeviceType toDeviceType(VkPhysicalDeviceType type) {
    switch (type) {
    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU:
        return DeviceType::IntegratedGpu;
    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:
        return DeviceType::DiscreteGpu;
    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:
        return DeviceType::VirtualGpu;
    case VK_PHYSICAL_DEVICE_TYPE_CPU:
        return DeviceType::Cpu;
    default:
        return DeviceType::Other;
    }
}

// Higher is better. Software renderers rank last but are still usable (CI, headless machines).
int deviceScore(VkPhysicalDeviceType type, bool preferDiscrete) {
    switch (type) {
    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:
        return preferDiscrete ? 4 : 3;
    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU:
        return preferDiscrete ? 3 : 4;
    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:
        return 2;
    case VK_PHYSICAL_DEVICE_TYPE_CPU:
        return 0;
    default:
        return 1;
    }
}

bool containsName(const std::pmr::vector<VkLayerProperties>& layers, const char* name) {
    for (const VkLayerProperties& layer : layers) {
        if (std::strcmp(layer.layerName, name) == 0) {
            return true;
        }
    }
    return false;
}

bool containsName(const std::pmr::vector<VkExtensionProperties>& extensions, const char* name) {
    for (const VkExtensionProperties& extension : extensions) {
        if (std::strcmp(extension.extensionName, name) == 0) {
            return true;
        }
    }
    return false;
}

}  // namespace

VkFormat toVkFormat(Format format) {
    switch (format) {
    case Format::Undefined:
        return VK_FORMAT_UNDEFINED;
    case Format::R8Unorm:
        return VK_FORMAT_R8_UNORM;
    case Format::RG8Unorm:
        return VK_FORMAT_R8G8_UNORM;
    case Format::RGBA8Unorm:
        return VK_FORMAT_R8G8B8A8_UNORM;
    case Format::RGBA8Srgb:
        return VK_FORMAT_R8G8B8A8_SRGB;
    case Format::BGRA8Unorm:
        return VK_FORMAT_B8G8R8A8_UNORM;
    case Format::BGRA8Srgb:
        return VK_FORMAT_B8G8R8A8_SRGB;
    case Format::R16Float:
        return VK_FORMAT_R16_SFLOAT;
    case Format::RG16Float:
        return VK_FORMAT_R16G16_SFLOAT;
    case Format::RGBA16Float:
        return VK_FORMAT_R16G16B16A16_SFLOAT;
    case Format::R32Float:
        return VK_FORMAT_R32_SFLOAT;
    case Format::RG32Float:
        return VK_FORMAT_R32G32_SFLOAT;
    case Format::RGB32Float:
        return VK_FORMAT_R32G32B32_SFLOAT;
    case Format::RGBA32Float:
        return VK_FORMAT_R32G32B32A32_SFLOAT;
    case Format::R32Uint:
        return VK_FORMAT_R32_UINT;
    case Format::D32Float:
        return VK_FORMAT_D32_SFLOAT;
    }
    return VK_FORMAT_UNDEFINED;
}

StateInfo stateInfo(ResourceState state) {
    constexpr VkPipelineStageFlags2 kShaderStages =
        VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TASK_SHADER_BIT_EXT |
        VK_PIPELINE_STAGE_2_MESH_SHADER_BIT_EXT;
    constexpr VkPipelineStageFlags2 kDepthStages =
        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;

    switch (state) {
    case ResourceState::Undefined:
        // ALL_COMMANDS (not NONE) so a transition out of Undefined also waits for whatever the submission
        // waits on, such as a swapchain image becoming available.
        return {VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_NONE, VK_IMAGE_LAYOUT_UNDEFINED};
    case ResourceState::CopySource:
        return {VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL};
    case ResourceState::CopyDest:
        return {VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL};
    case ResourceState::VertexBuffer:
        return {VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT, VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT,
                VK_IMAGE_LAYOUT_UNDEFINED};
    case ResourceState::IndexBuffer:
        return {VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT, VK_ACCESS_2_INDEX_READ_BIT, VK_IMAGE_LAYOUT_UNDEFINED};
    case ResourceState::ConstantBuffer:
        return {kShaderStages, VK_ACCESS_2_UNIFORM_READ_BIT, VK_IMAGE_LAYOUT_UNDEFINED};
    case ResourceState::ShaderRead:
        return {kShaderStages, VK_ACCESS_2_SHADER_READ_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    case ResourceState::ShaderWrite:
        return {kShaderStages, VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT,
                VK_IMAGE_LAYOUT_GENERAL};
    case ResourceState::IndirectArgument:
        // Vulkan uses DRAW_INDIRECT_BIT for both indirect draws and vkCmdDispatchIndirect.
        return {VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT, VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT,
                VK_IMAGE_LAYOUT_UNDEFINED};
    case ResourceState::RenderTarget:
        return {VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    case ResourceState::DepthWrite:
        return {kDepthStages,
                VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                    VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    case ResourceState::DepthRead:
        return {kDepthStages, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT,
                VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
    case ResourceState::Present:
        return {VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR};
    }
    return {};
}

// ---- Creation --------------------------------------------------------------------------------------

VulkanDevice::VulkanDevice()
    : m_resource(defaultAllocator()), m_buffers(&m_resource), m_textures(&m_resource),
      m_samplers(&m_resource), m_shaders(&m_resource), m_pipelines(&m_resource),
      m_freeTextureSlots(&m_resource), m_freeArraySlots(&m_resource), m_freeCubeSlots(&m_resource),
      m_freeSamplerSlots(&m_resource), m_freeBufferSlots(&m_resource), m_subviews(&m_resource),
      m_pendingTextureSlots(&m_resource), m_pendingArraySlots(&m_resource), m_pendingCubeSlots(&m_resource),
      m_pendingSamplerSlots(&m_resource), m_pendingBufferSlots(&m_resource) {}

Result<std::unique_ptr<VulkanDevice>> VulkanDevice::create(const VulkanDeviceDesc& desc) {
    std::unique_ptr<VulkanDevice> device(new VulkanDevice());
    if (Result<void> result = device->initialize(desc); !result) {
        return result.error();
    }
    return device;
}

Result<void> VulkanDevice::initialize(const VulkanDeviceDesc& desc) {
    if (volkInitialize() != VK_SUCCESS) {
        return makeError(ErrorCode::Unsupported, "no Vulkan loader found on this machine");
    }

    // Instance: validation layer (when requested and installed) and the surface extensions that let
    // swapchains present to windows (when the loader offers them).
    u32 extensionCount = 0;
    vkEnumerateInstanceExtensionProperties(nullptr, &extensionCount, nullptr);
    std::pmr::vector<VkExtensionProperties> availableExtensions(extensionCount, &m_resource);
    vkEnumerateInstanceExtensionProperties(nullptr, &extensionCount, availableExtensions.data());

    bool useValidation = false;
    if (desc.enableValidation) {
        u32 layerCount = 0;
        vkEnumerateInstanceLayerProperties(&layerCount, nullptr);
        std::pmr::vector<VkLayerProperties> layers(layerCount, &m_resource);
        vkEnumerateInstanceLayerProperties(&layerCount, layers.data());

        useValidation = containsName(layers, "VK_LAYER_KHRONOS_validation") &&
                        containsName(availableExtensions, VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
        if (!useValidation) {
            SPES_LOG_WARN(kLogCategory,
                          "validation requested but the Khronos validation layer is not installed");
        }
    }
    m_debugUtils = useValidation;

    const char* enabledExtensions[12];
    u32 enabledExtensionCount = 0;
    if (useValidation) {
        enabledExtensions[enabledExtensionCount++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
    }
    if (containsName(availableExtensions, "VK_KHR_surface")) {
        const char* platformSurfaceExtensions[] = {
            "VK_KHR_win32_surface",
            "VK_KHR_xlib_surface",
            "VK_KHR_wayland_surface",
#if defined(SPES_PLATFORM_ANDROID)
            "VK_KHR_android_surface",
#endif
        };
        u32 platformCount = 0;
        for (const char* name : platformSurfaceExtensions) {
            if (containsName(availableExtensions, name)) {
                enabledExtensions[enabledExtensionCount + 1 + platformCount] = name;
                ++platformCount;
            }
        }
        if (platformCount > 0) {
            enabledExtensions[enabledExtensionCount++] = "VK_KHR_surface";
            enabledExtensionCount += platformCount;
            m_surfaceSupported = true;
        }
    }

    VkApplicationInfo applicationInfo = makeInfo<VkApplicationInfo>(VK_STRUCTURE_TYPE_APPLICATION_INFO);
    applicationInfo.pApplicationName = desc.applicationName;
    applicationInfo.pEngineName = "Spes Engine";
    applicationInfo.apiVersion = VK_API_VERSION_1_3;

    const char* const layerNames[] = {"VK_LAYER_KHRONOS_validation"};

    VkInstanceCreateInfo instanceInfo =
        makeInfo<VkInstanceCreateInfo>(VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO);
    instanceInfo.pApplicationInfo = &applicationInfo;
    instanceInfo.enabledExtensionCount = enabledExtensionCount;
    instanceInfo.ppEnabledExtensionNames = enabledExtensions;
    if (useValidation) {
        instanceInfo.enabledLayerCount = 1;
        instanceInfo.ppEnabledLayerNames = layerNames;
    }
    if (vkCreateInstance(&instanceInfo, nullptr, &m_instance) != VK_SUCCESS) {
        return makeError(ErrorCode::Unsupported, "vkCreateInstance failed (no Vulkan 1.3 driver?)");
    }
    volkLoadInstance(m_instance);

    if (useValidation) {
        VkDebugUtilsMessengerCreateInfoEXT messengerInfo = makeInfo<VkDebugUtilsMessengerCreateInfoEXT>(
            VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT);
        messengerInfo.messageSeverity =
            VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        messengerInfo.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                                    VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                                    VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        messengerInfo.pfnUserCallback = debugCallback;
        messengerInfo.pUserData = &m_diagnosticErrors;
        vkCreateDebugUtilsMessengerEXT(m_instance, &messengerInfo, nullptr, &m_messenger);
    }

    // Physical device: Vulkan 1.3 with the features the RHI relies on, and a graphics queue.
    u32 deviceCount = 0;
    vkEnumeratePhysicalDevices(m_instance, &deviceCount, nullptr);
    if (deviceCount == 0) {
        return makeError(ErrorCode::Unsupported, "no Vulkan-capable GPU found");
    }
    std::pmr::vector<VkPhysicalDevice> candidates(deviceCount, &m_resource);
    vkEnumeratePhysicalDevices(m_instance, &deviceCount, candidates.data());

    int bestScore = -1;
    VkPhysicalDeviceProperties bestProperties{};
    for (VkPhysicalDevice candidate : candidates) {
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(candidate, &properties);
        if (properties.apiVersion < VK_API_VERSION_1_3) {
            continue;
        }

        VkPhysicalDeviceVulkan13Features features13 =
            makeInfo<VkPhysicalDeviceVulkan13Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES);
        VkPhysicalDeviceVulkan12Features features12 =
            makeInfo<VkPhysicalDeviceVulkan12Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES);
        VkPhysicalDeviceVulkan11Features features11 =
            makeInfo<VkPhysicalDeviceVulkan11Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES);
        VkPhysicalDeviceMeshShaderFeaturesEXT meshFeatures = makeInfo<VkPhysicalDeviceMeshShaderFeaturesEXT>(
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT);
        features11.pNext = &features12;
        features12.pNext = &features13;
        features13.pNext = &meshFeatures;
        VkPhysicalDeviceFeatures2 features2 =
            makeInfo<VkPhysicalDeviceFeatures2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2);
        features2.pNext = &features11;
        vkGetPhysicalDeviceFeatures2(candidate, &features2);

        u32 candidateExtCount = 0;
        vkEnumerateDeviceExtensionProperties(candidate, nullptr, &candidateExtCount, nullptr);
        std::pmr::vector<VkExtensionProperties> candidateExtensions(candidateExtCount, &m_resource);
        vkEnumerateDeviceExtensionProperties(candidate, nullptr, &candidateExtCount,
                                             candidateExtensions.data());
        const bool meshExt = containsName(candidateExtensions, VK_EXT_MESH_SHADER_EXTENSION_NAME);
        const bool meshSupported =
            meshExt && meshFeatures.taskShader == VK_TRUE && meshFeatures.meshShader == VK_TRUE;
        if (features13.dynamicRendering == VK_FALSE || features13.synchronization2 == VK_FALSE ||
            features11.shaderDrawParameters == VK_FALSE || features2.features.samplerAnisotropy == VK_FALSE ||
            features2.features.drawIndirectFirstInstance == VK_FALSE ||
            features12.runtimeDescriptorArray == VK_FALSE ||
            features12.descriptorBindingPartiallyBound == VK_FALSE ||
            features12.descriptorBindingUpdateUnusedWhilePending == VK_FALSE ||
            features12.descriptorBindingSampledImageUpdateAfterBind == VK_FALSE ||
            features12.descriptorBindingStorageBufferUpdateAfterBind == VK_FALSE ||
            features12.shaderSampledImageArrayNonUniformIndexing == VK_FALSE ||
            features12.shaderStorageBufferArrayNonUniformIndexing == VK_FALSE) {
            continue;
        }

        u32 familyCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &familyCount, nullptr);
        std::pmr::vector<VkQueueFamilyProperties> families(familyCount, &m_resource);
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &familyCount, families.data());
        bool foundFamily = false;
        u32 family = 0;
        for (u32 i = 0; i < familyCount; ++i) {
            if ((families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0) {
                foundFamily = true;
                family = i;
                break;
            }
        }
        if (!foundFamily) {
            continue;
        }

        const int score = deviceScore(properties.deviceType, desc.preferDiscreteGpu);
        if (score > bestScore) {
            bestScore = score;
            m_physicalDevice = candidate;
            m_queueFamily = family;
            bestProperties = properties;
            m_info.drawIndirectCount = features12.drawIndirectCount == VK_TRUE;
            m_info.meshShadersSupported = meshSupported;
        }
    }
    if (m_physicalDevice == VK_NULL_HANDLE) {
        return makeError(ErrorCode::Unsupported,
                         "no GPU with Vulkan 1.3 (dynamic rendering, synchronization2) was found");
    }

    std::snprintf(m_info.name, sizeof(m_info.name), "%s", bestProperties.deviceName);
    m_info.type = toDeviceType(bestProperties.deviceType);
    m_info.vendorId = bestProperties.vendorID;
    m_info.apiMajor = VK_API_VERSION_MAJOR(bestProperties.apiVersion);
    m_info.apiMinor = VK_API_VERSION_MINOR(bestProperties.apiVersion);
    m_info.apiPatch = VK_API_VERSION_PATCH(bestProperties.apiVersion);

    if (m_info.meshShadersSupported) {
        VkPhysicalDeviceMeshShaderPropertiesEXT meshProps = makeInfo<VkPhysicalDeviceMeshShaderPropertiesEXT>(
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_PROPERTIES_EXT);
        VkPhysicalDeviceProperties2 props2 =
            makeInfo<VkPhysicalDeviceProperties2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2);
        props2.pNext = &meshProps;
        vkGetPhysicalDeviceProperties2(m_physicalDevice, &props2);
        for (u32 i = 0; i < 3; ++i) {
            m_maxTaskWorkGroupCount[i] =
                std::min(meshProps.maxTaskWorkGroupCount[i], meshProps.maxMeshWorkGroupCount[i]);
        }
    }

    // Logical device.
    const f32 queuePriority = 1.0f;
    VkDeviceQueueCreateInfo queueInfo =
        makeInfo<VkDeviceQueueCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO);
    queueInfo.queueFamilyIndex = m_queueFamily;
    queueInfo.queueCount = 1;
    queueInfo.pQueuePriorities = &queuePriority;

    VkPhysicalDeviceVulkan13Features enabled13 =
        makeInfo<VkPhysicalDeviceVulkan13Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES);
    enabled13.dynamicRendering = VK_TRUE;
    enabled13.synchronization2 = VK_TRUE;
    VkPhysicalDeviceVulkan12Features enabled12 =
        makeInfo<VkPhysicalDeviceVulkan12Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES);
    enabled12.runtimeDescriptorArray = VK_TRUE;
    enabled12.descriptorBindingPartiallyBound = VK_TRUE;
    enabled12.descriptorBindingUpdateUnusedWhilePending = VK_TRUE;
    enabled12.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
    enabled12.descriptorBindingStorageBufferUpdateAfterBind = VK_TRUE;
    enabled12.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
    enabled12.shaderStorageBufferArrayNonUniformIndexing = VK_TRUE;
    enabled12.drawIndirectCount = m_info.drawIndirectCount ? VK_TRUE : VK_FALSE;
    VkPhysicalDeviceVulkan11Features enabled11 =
        makeInfo<VkPhysicalDeviceVulkan11Features>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES);
    enabled11.shaderDrawParameters = VK_TRUE;
    enabled11.pNext = &enabled12;
    enabled12.pNext = &enabled13;
    VkPhysicalDeviceMeshShaderFeaturesEXT enabledMesh = makeInfo<VkPhysicalDeviceMeshShaderFeaturesEXT>(
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT);
    if (m_info.meshShadersSupported) {
        enabledMesh.taskShader = VK_TRUE;
        enabledMesh.meshShader = VK_TRUE;
    }
    enabled13.pNext = &enabledMesh;
    VkPhysicalDeviceFeatures2 enabledFeatures =
        makeInfo<VkPhysicalDeviceFeatures2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2);
    enabledFeatures.features.samplerAnisotropy = VK_TRUE;
    enabledFeatures.features.drawIndirectFirstInstance = VK_TRUE;
    enabledFeatures.pNext = &enabled11;

    u32 deviceExtensionCount = 0;
    vkEnumerateDeviceExtensionProperties(m_physicalDevice, nullptr, &deviceExtensionCount, nullptr);
    std::pmr::vector<VkExtensionProperties> deviceExtensions(deviceExtensionCount, &m_resource);
    vkEnumerateDeviceExtensionProperties(m_physicalDevice, nullptr, &deviceExtensionCount,
                                         deviceExtensions.data());
    m_swapchainSupported =
        m_surfaceSupported && containsName(deviceExtensions, VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    const char* deviceExtensionNames[2] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME,
                                           VK_EXT_MESH_SHADER_EXTENSION_NAME};
    u32 enabledDeviceExtensionCount = 0;
    if (m_swapchainSupported) {
        deviceExtensionNames[enabledDeviceExtensionCount++] = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    }
    if (m_info.meshShadersSupported) {
        deviceExtensionNames[enabledDeviceExtensionCount++] = VK_EXT_MESH_SHADER_EXTENSION_NAME;
    }

    VkDeviceCreateInfo deviceInfo = makeInfo<VkDeviceCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO);
    deviceInfo.pNext = &enabledFeatures;
    deviceInfo.queueCreateInfoCount = 1;
    deviceInfo.pQueueCreateInfos = &queueInfo;
    deviceInfo.enabledExtensionCount = enabledDeviceExtensionCount;
    deviceInfo.ppEnabledExtensionNames = enabledDeviceExtensionCount > 0 ? deviceExtensionNames : nullptr;
    if (vkCreateDevice(m_physicalDevice, &deviceInfo, nullptr, &m_device) != VK_SUCCESS) {
        return makeError(ErrorCode::Unsupported, "vkCreateDevice failed");
    }
    volkLoadDevice(m_device);
    vkGetDeviceQueue(m_device, m_queueFamily, 0, &m_queue);

    // Memory allocator.
    VmaVulkanFunctions functions{};
    functions.vkGetInstanceProcAddr = vkGetInstanceProcAddr;
    functions.vkGetDeviceProcAddr = vkGetDeviceProcAddr;
    VmaAllocatorCreateInfo allocatorInfo{};
    allocatorInfo.physicalDevice = m_physicalDevice;
    allocatorInfo.device = m_device;
    allocatorInfo.instance = m_instance;
    allocatorInfo.pVulkanFunctions = &functions;
    allocatorInfo.vulkanApiVersion = VK_API_VERSION_1_3;
    if (vmaCreateAllocator(&allocatorInfo, &m_allocator) != VK_SUCCESS) {
        return makeError(ErrorCode::OutOfMemory, "vmaCreateAllocator failed");
    }

    // Command pool and the fence used to wait for submissions.
    VkCommandPoolCreateInfo poolInfo =
        makeInfo<VkCommandPoolCreateInfo>(VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO);
    poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    poolInfo.queueFamilyIndex = m_queueFamily;
    if (vkCreateCommandPool(m_device, &poolInfo, nullptr, &m_commandPool) != VK_SUCCESS) {
        return makeError(ErrorCode::OutOfMemory, "vkCreateCommandPool failed");
    }
    VkFenceCreateInfo fenceInfo = makeInfo<VkFenceCreateInfo>(VK_STRUCTURE_TYPE_FENCE_CREATE_INFO);
    if (vkCreateFence(m_device, &fenceInfo, nullptr, &m_submitFence) != VK_SUCCESS) {
        return makeError(ErrorCode::OutOfMemory, "vkCreateFence failed");
    }

    // Per-frame synchronization for the asynchronous frame loop. Fences start signaled so that the
    // first use of each slot does not wait.
    for (FrameSlot& slot : m_frames) {
        VkFenceCreateInfo slotFenceInfo = makeInfo<VkFenceCreateInfo>(VK_STRUCTURE_TYPE_FENCE_CREATE_INFO);
        slotFenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        VkSemaphoreCreateInfo semaphoreInfo =
            makeInfo<VkSemaphoreCreateInfo>(VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO);
        if (vkCreateFence(m_device, &slotFenceInfo, nullptr, &slot.fence) != VK_SUCCESS ||
            vkCreateSemaphore(m_device, &semaphoreInfo, nullptr, &slot.imageAvailable) != VK_SUCCESS) {
            return makeError(ErrorCode::OutOfMemory, "could not create frame synchronization objects");
        }
    }

    if (Result<void> bindless = initializeBindless(); !bindless) {
        return bindless.error();
    }

    SPES_LOG_INFO(kLogCategory, "device: %s (Vulkan %u.%u.%u)%s%s%s", m_info.name, m_info.apiMajor,
                  m_info.apiMinor, m_info.apiPatch, useValidation ? ", validation on" : "",
                  m_swapchainSupported ? ", can present" : "",
                  m_info.meshShadersSupported ? ", mesh shaders supported" : "");
    return {};
}

Result<void> VulkanDevice::initializeBindless() {
    // Set 0 holds unsized arrays of 2D sampled images (0), samplers (1), cube sampled images (2),
    // frame/storage data buffers (3), material data buffers (4), 2D-array sampled images (5,
    // e.g. shadow cascade arrays), GPU instance buffers (6), indirect command buffers (7) and
    // visible counter buffers (8) and mesh command metadata buffers (9). All bindings are partially
    // bound and update-after-bind so individual slots can be written without touching others, and are
    // shared with compute shaders.
    constexpr u32 kBindingCount = 10;
    constexpr VkShaderStageFlags kStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT |
                                           VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_TASK_BIT_EXT |
                                           VK_SHADER_STAGE_MESH_BIT_EXT;
    VkDescriptorSetLayoutBinding bindings[kBindingCount]{};
    bindings[0] = {0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, kBindlessTextureCount, kStages, nullptr};
    bindings[1] = {1, VK_DESCRIPTOR_TYPE_SAMPLER, kBindlessSamplerCount, kStages, nullptr};
    bindings[2] = {2, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, kBindlessCubeCount, kStages, nullptr};
    bindings[3] = {3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kBindlessBufferCount, kStages, nullptr};
    bindings[4] = {4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kBindlessBufferCount, kStages, nullptr};
    bindings[5] = {5, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, kBindlessArrayCount, kStages, nullptr};
    bindings[6] = {6, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kBindlessBufferCount, kStages, nullptr};
    bindings[7] = {7, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kBindlessBufferCount, kStages, nullptr};
    bindings[8] = {8, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kBindlessBufferCount, kStages, nullptr};
    bindings[9] = {9, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kBindlessBufferCount, kStages, nullptr};

    const VkDescriptorBindingFlags flags = VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT |
                                           VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT |
                                           VK_DESCRIPTOR_BINDING_UPDATE_UNUSED_WHILE_PENDING_BIT;
    VkDescriptorBindingFlags bindingFlags[kBindingCount];
    for (u32 i = 0; i < kBindingCount; ++i) {
        bindingFlags[i] = flags;
    }
    VkDescriptorSetLayoutBindingFlagsCreateInfo bindingFlagsInfo =
        makeInfo<VkDescriptorSetLayoutBindingFlagsCreateInfo>(
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO);
    bindingFlagsInfo.bindingCount = kBindingCount;
    bindingFlagsInfo.pBindingFlags = bindingFlags;

    VkDescriptorSetLayoutCreateInfo layoutInfo =
        makeInfo<VkDescriptorSetLayoutCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);
    layoutInfo.pNext = &bindingFlagsInfo;
    layoutInfo.bindingCount = kBindingCount;
    layoutInfo.pBindings = bindings;
    layoutInfo.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT;
    if (vkCreateDescriptorSetLayout(m_device, &layoutInfo, nullptr, &m_bindlessLayout) != VK_SUCCESS) {
        return makeError(ErrorCode::OutOfMemory, "vkCreateDescriptorSetLayout failed");
    }

    VkDescriptorPoolSize poolSizes[3]{};
    poolSizes[0] = {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
                    kBindlessTextureCount + kBindlessCubeCount + kBindlessArrayCount};
    poolSizes[1] = {VK_DESCRIPTOR_TYPE_SAMPLER, kBindlessSamplerCount};
    poolSizes[2] = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 6u * kBindlessBufferCount};
    VkDescriptorPoolCreateInfo poolInfo =
        makeInfo<VkDescriptorPoolCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO);
    poolInfo.flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
    poolInfo.maxSets = 1;
    poolInfo.poolSizeCount = 3;
    poolInfo.pPoolSizes = poolSizes;
    if (vkCreateDescriptorPool(m_device, &poolInfo, nullptr, &m_bindlessPool) != VK_SUCCESS) {
        return makeError(ErrorCode::OutOfMemory, "vkCreateDescriptorPool failed");
    }

    VkDescriptorSetAllocateInfo allocateInfo =
        makeInfo<VkDescriptorSetAllocateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO);
    allocateInfo.descriptorPool = m_bindlessPool;
    allocateInfo.descriptorSetCount = 1;
    allocateInfo.pSetLayouts = &m_bindlessLayout;
    if (vkAllocateDescriptorSets(m_device, &allocateInfo, &m_bindlessSet) != VK_SUCCESS) {
        return makeError(ErrorCode::OutOfMemory, "vkAllocateDescriptorSets failed");
    }
    return {};
}

u32 VulkanDevice::acquireBindlessSlot(std::pmr::vector<u32>& freeSlots, u32& highWater, u32 capacity) {
    if (!freeSlots.empty()) {
        const u32 slot = freeSlots.back();
        freeSlots.pop_back();
        return slot;
    }
    return highWater < capacity ? highWater++ : kInvalidBindlessIndex;
}

void VulkanDevice::releaseBindlessSlot(std::pmr::vector<u32>& freeSlots,
                                       std::pmr::vector<std::pair<u32, u64>>& pending, u32 slot) {
    if (slot == kInvalidBindlessIndex) {
        return;
    }
    if (m_frameSerial <= m_completedSerial) {
        freeSlots.push_back(slot);
        return;
    }
    pending.emplace_back(slot, m_frameSerial);
}

VulkanDevice::~VulkanDevice() {
    if (m_device != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(m_device);
    }
    m_completedSerial = m_frameSerial;
    flushDeletions();

    const usize leaked = m_buffers.size() + m_textures.size() + m_samplers.size() + m_shaders.size() +
                         m_pipelines.size() + m_swapchains.size();
    // Swapchain backbuffers are textures owned by their swapchain; do not count those as leaks.
    usize backbuffers = 0;
    m_swapchains.forEach(
        [&backbuffers](SwapchainHandle, SwapchainRecord& record) { backbuffers += record.imageCount; });
    if (leaked > backbuffers) {
        SPES_LOG_WARN(kLogCategory, "%zu RHI resources were still alive when the device was destroyed",
                      leaked - backbuffers);
    }
    m_swapchains.forEach(
        [this](SwapchainHandle, SwapchainRecord& record) { destroySwapchainRecord(record); });
    for (const SubresourceView& view : m_subviews) {
        vkDestroyImageView(m_device, view.view, nullptr);
    }
    m_subviews.clear();
    m_buffers.forEach([this](BufferHandle, BufferRecord& record) { destroyBufferRecord(record); });
    m_textures.forEach([this](TextureHandle, TextureRecord& record) { destroyTextureRecord(record); });
    m_samplers.forEach([this](SamplerHandle, SamplerRecord& record) {
        vkDestroySampler(m_device, record.sampler, nullptr);
    });
    m_shaders.forEach([this](ShaderHandle, ShaderRecord& record) {
        vkDestroyShaderModule(m_device, record.module, nullptr);
    });
    m_pipelines.forEach([this](PipelineHandle, PipelineRecord& record) {
        vkDestroyPipeline(m_device, record.pipeline, nullptr);
        vkDestroyPipelineLayout(m_device, record.layout, nullptr);
    });

    if (m_allocator != nullptr) {
        vmaDestroyAllocator(m_allocator);
    }
    if (m_device != VK_NULL_HANDLE) {
        for (FrameSlot& slot : m_frames) {
            if (slot.fence != VK_NULL_HANDLE) {
                vkDestroyFence(m_device, slot.fence, nullptr);
            }
            if (slot.imageAvailable != VK_NULL_HANDLE) {
                vkDestroySemaphore(m_device, slot.imageAvailable, nullptr);
            }
        }
        if (m_submitFence != VK_NULL_HANDLE) {
            vkDestroyFence(m_device, m_submitFence, nullptr);
        }
        if (m_commandPool != VK_NULL_HANDLE) {
            vkDestroyCommandPool(m_device, m_commandPool, nullptr);
        }
        if (m_bindlessPool != VK_NULL_HANDLE) {
            vkDestroyDescriptorPool(m_device, m_bindlessPool, nullptr);
        }
        if (m_bindlessLayout != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(m_device, m_bindlessLayout, nullptr);
        }
        vkDestroyDevice(m_device, nullptr);
    }
    if (m_instance != VK_NULL_HANDLE) {
        if (m_messenger != VK_NULL_HANDLE) {
            vkDestroyDebugUtilsMessengerEXT(m_instance, m_messenger, nullptr);
        }
        vkDestroyInstance(m_instance, nullptr);
    }
}

// ---- Deferred destruction --------------------------------------------------------------------------

void VulkanDevice::destroyNow(const PendingDeletion& deletion) {
    if (deletion.buffer != VK_NULL_HANDLE) {
        vmaDestroyBuffer(m_allocator, deletion.buffer, deletion.bufferAllocation);
    }
    if (deletion.view != VK_NULL_HANDLE) {
        vkDestroyImageView(m_device, deletion.view, nullptr);
    }
    for (VkImageView view : deletion.extraViews) {
        vkDestroyImageView(m_device, view, nullptr);
    }
    if (deletion.image != VK_NULL_HANDLE) {
        vmaDestroyImage(m_allocator, deletion.image, deletion.imageAllocation);
    }
    if (deletion.shader != VK_NULL_HANDLE) {
        vkDestroyShaderModule(m_device, deletion.shader, nullptr);
    }
    if (deletion.sampler != VK_NULL_HANDLE) {
        vkDestroySampler(m_device, deletion.sampler, nullptr);
    }
    if (deletion.pipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(m_device, deletion.pipeline, nullptr);
    }
    if (deletion.pipelineLayout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(m_device, deletion.pipelineLayout, nullptr);
    }
}

void VulkanDevice::retire(PendingDeletion deletion) {
    if (m_frameSerial <= m_completedSerial) {
        destroyNow(deletion);  // no frame can still be using it
        return;
    }
    deletion.serial = m_frameSerial;  // everything submitted so far must finish first
    m_deletions.push_back(deletion);
}

void VulkanDevice::flushDeletions() {
    usize kept = 0;
    for (usize i = 0; i < m_deletions.size(); ++i) {
        if (m_deletions[i].serial <= m_completedSerial) {
            destroyNow(m_deletions[i]);
        } else {
            m_deletions[kept++] = m_deletions[i];
        }
    }
    m_deletions.resize(kept);

    auto releaseSlots = [this](std::pmr::vector<std::pair<u32, u64>>& pending,
                               std::pmr::vector<u32>& freeSlots) {
        usize count = 0;
        for (usize i = 0; i < pending.size(); ++i) {
            if (pending[i].second <= m_completedSerial) {
                freeSlots.push_back(pending[i].first);
            } else {
                pending[count++] = pending[i];
            }
        }
        pending.resize(count);
    };
    releaseSlots(m_pendingTextureSlots, m_freeTextureSlots);
    releaseSlots(m_pendingArraySlots, m_freeArraySlots);
    releaseSlots(m_pendingCubeSlots, m_freeCubeSlots);
    releaseSlots(m_pendingSamplerSlots, m_freeSamplerSlots);
    releaseSlots(m_pendingBufferSlots, m_freeBufferSlots);
}

void VulkanDevice::setDebugName(VkObjectType type, u64 handle, const char* name) {
    if (!m_debugUtils || name == nullptr) {
        return;
    }
    VkDebugUtilsObjectNameInfoEXT nameInfo =
        makeInfo<VkDebugUtilsObjectNameInfoEXT>(VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT);
    nameInfo.objectType = type;
    nameInfo.objectHandle = handle;
    nameInfo.pObjectName = name;
    vkSetDebugUtilsObjectNameEXT(m_device, &nameInfo);
}

// ---- Buffers ---------------------------------------------------------------------------------------

Result<BufferHandle> VulkanDevice::createBuffer(const BufferDesc& desc) {
    if (desc.size == 0) {
        return makeError(ErrorCode::InvalidArgument, "buffer size must be greater than zero");
    }
    if (desc.usage == BufferUsage::None) {
        return makeError(ErrorCode::InvalidArgument, "buffer usage must not be empty");
    }

    VkBufferCreateInfo bufferInfo = makeInfo<VkBufferCreateInfo>(VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO);
    bufferInfo.size = desc.size;
    bufferInfo.usage = toVkBufferUsage(desc.usage);
    bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    VmaAllocationCreateInfo allocationInfo{};
    allocationInfo.usage = VMA_MEMORY_USAGE_AUTO;
    switch (desc.memory) {
    case MemoryType::GpuOnly:
        break;
    case MemoryType::Upload:
        allocationInfo.flags =
            VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        break;
    case MemoryType::Readback:
        allocationInfo.flags =
            VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        break;
    }

    BufferRecord record;
    VmaAllocationInfo resultInfo{};
    if (vmaCreateBuffer(m_allocator, &bufferInfo, &allocationInfo, &record.buffer, &record.allocation,
                        &resultInfo) != VK_SUCCESS) {
        return makeError(ErrorCode::OutOfMemory, "could not create the buffer");
    }
    record.size = desc.size;
    record.usage = desc.usage;
    record.memory = desc.memory;
    record.mapped = desc.memory == MemoryType::GpuOnly ? nullptr : resultInfo.pMappedData;
    if (hasFlag(desc.usage, BufferUsage::Storage)) {
        const u32 slot =
            acquireBindlessSlot(m_freeBufferSlots, m_bindlessBufferAllocations, kBindlessBufferCount);
        if (slot == kInvalidBindlessIndex) {
            vmaDestroyBuffer(m_allocator, record.buffer, record.allocation);
            return makeError(ErrorCode::OutOfRange, "bindless storage buffer array is full");
        }
        record.bindlessIndex = slot;
        VkDescriptorBufferInfo descriptorBuffer{};
        descriptorBuffer.buffer = record.buffer;
        descriptorBuffer.offset = 0;
        descriptorBuffer.range = VK_WHOLE_SIZE;
        // The same slot is bound at every storage-buffer binding (3, 4, 6, 7, 8, 9). A shader reads
        // only the binding that matches its data; all arrays share the same slot allocation.
        constexpr u32 kBufferBindings[] = {3, 4, 6, 7, 8, 9};
        constexpr u32 kBufferBindingCount = 6;
        VkWriteDescriptorSet writes[kBufferBindingCount]{};
        for (u32 i = 0; i < kBufferBindingCount; ++i) {
            writes[i] = makeInfo<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
            writes[i].dstSet = m_bindlessSet;
            writes[i].dstBinding = kBufferBindings[i];
            writes[i].dstArrayElement = slot;
            writes[i].descriptorCount = 1;
            writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            writes[i].pBufferInfo = &descriptorBuffer;
        }
        vkUpdateDescriptorSets(m_device, kBufferBindingCount, writes, 0, nullptr);
    }
    setDebugName(VK_OBJECT_TYPE_BUFFER, reinterpret_cast<u64>(record.buffer), desc.debugName);
    return m_buffers.add(record);
}

void VulkanDevice::destroyBufferRecord(BufferRecord& record) {
    vmaDestroyBuffer(m_allocator, record.buffer, record.allocation);
    record = BufferRecord{};
}

void VulkanDevice::destroyBuffer(BufferHandle buffer) {
    if (const BufferRecord* record = m_buffers.get(buffer); record != nullptr) {
        PendingDeletion deletion(&m_resource);
        deletion.buffer = record->buffer;
        deletion.bufferAllocation = record->allocation;
        const u32 slot = record->bindlessIndex;
        m_buffers.remove(buffer);
        releaseBindlessSlot(m_freeBufferSlots, m_pendingBufferSlots, slot);
        retire(deletion);
    }
}

void* VulkanDevice::mapBuffer(BufferHandle buffer) {
    const BufferRecord* record = m_buffers.get(buffer);
    return record != nullptr ? record->mapped : nullptr;
}

void VulkanDevice::flushBuffer(BufferHandle buffer) {
    if (const BufferRecord* record = m_buffers.get(buffer); record != nullptr && record->mapped != nullptr) {
        vmaFlushAllocation(m_allocator, record->allocation, 0, VK_WHOLE_SIZE);
    }
}

void VulkanDevice::invalidateBuffer(BufferHandle buffer) {
    if (const BufferRecord* record = m_buffers.get(buffer); record != nullptr && record->mapped != nullptr) {
        vmaInvalidateAllocation(m_allocator, record->allocation, 0, VK_WHOLE_SIZE);
    }
}

// ---- Textures --------------------------------------------------------------------------------------

Result<TextureHandle> VulkanDevice::createTexture(const TextureDesc& desc) {
    if (desc.width == 0 || desc.height == 0) {
        return makeError(ErrorCode::InvalidArgument, "texture dimensions must be greater than zero");
    }
    if (desc.format == Format::Undefined || desc.format == Format::RGB32Float) {
        return makeError(ErrorCode::InvalidArgument,
                         "texture format is undefined or not usable for textures");
    }
    if (desc.usage == TextureUsage::None) {
        return makeError(ErrorCode::InvalidArgument, "texture usage must not be empty");
    }
    const u32 maxMips = fullMipLevels(desc.width, desc.height);
    if (desc.mipLevels == 0 || desc.mipLevels > maxMips) {
        return makeError(ErrorCode::InvalidArgument, "mipLevels must be between 1 and fullMipLevels()");
    }
    if (desc.cube && (desc.width != desc.height || (desc.arrayLayers != 1 && desc.arrayLayers != 6))) {
        return makeError(ErrorCode::InvalidArgument, "cube textures must be square with 1 or 6 arrayLayers");
    }
    const u32 arrayLayers = desc.cube ? 6u : desc.arrayLayers;
    if (arrayLayers == 0 || arrayLayers > 2048u) {
        return makeError(ErrorCode::InvalidArgument, "arrayLayers must be between 1 and 2048");
    }
    const bool depth = isDepthFormat(desc.format);
    if (depth && hasFlag(desc.usage, TextureUsage::RenderTarget)) {
        return makeError(ErrorCode::InvalidArgument, "depth formats cannot be used as color render targets");
    }
    if (!depth && hasFlag(desc.usage, TextureUsage::DepthStencil)) {
        return makeError(ErrorCode::InvalidArgument,
                         "only depth formats can be used with DepthStencil usage");
    }

    VkImageCreateInfo imageInfo = makeInfo<VkImageCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO);
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.format = toVkFormat(desc.format);
    imageInfo.extent = {desc.width, desc.height, 1};
    imageInfo.mipLevels = desc.mipLevels;
    imageInfo.arrayLayers = arrayLayers;
    imageInfo.flags = desc.cube ? static_cast<VkImageCreateFlags>(VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT) : 0u;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage = toVkImageUsage(desc.usage);
    imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    VmaAllocationCreateInfo allocationInfo{};
    allocationInfo.usage = VMA_MEMORY_USAGE_AUTO;
    if (hasFlag(desc.usage, TextureUsage::RenderTarget) || hasFlag(desc.usage, TextureUsage::DepthStencil)) {
        allocationInfo.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;  // recommended for attachments
    }

    TextureRecord record;
    if (vmaCreateImage(m_allocator, &imageInfo, &allocationInfo, &record.image, &record.allocation,
                       nullptr) != VK_SUCCESS) {
        return makeError(ErrorCode::OutOfMemory,
                         "could not create the texture (unsupported format or usage?)");
    }
    record.width = desc.width;
    record.height = desc.height;
    record.mipLevels = desc.mipLevels;
    record.arrayLayers = arrayLayers;
    record.cube = desc.cube;
    record.format = desc.format;
    record.usage = desc.usage;
    record.aspect = depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;

    constexpr TextureUsage kViewUsages = TextureUsage::Sampled | TextureUsage::RenderTarget |
                                         TextureUsage::DepthStencil | TextureUsage::Storage;
    if ((desc.usage & kViewUsages) != TextureUsage::None) {
        VkImageViewCreateInfo viewInfo =
            makeInfo<VkImageViewCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO);
        viewInfo.image = record.image;
        viewInfo.viewType = desc.cube
                                ? VK_IMAGE_VIEW_TYPE_CUBE
                                : (arrayLayers > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D);
        viewInfo.format = imageInfo.format;
        viewInfo.subresourceRange = {record.aspect, 0, desc.mipLevels, 0, arrayLayers};
        if (vkCreateImageView(m_device, &viewInfo, nullptr, &record.view) != VK_SUCCESS) {
            vmaDestroyImage(m_allocator, record.image, record.allocation);
            return makeError(ErrorCode::OutOfMemory, "vkCreateImageView failed");
        }
    }
    if (hasFlag(desc.usage, TextureUsage::Sampled)) {
        // Cube maps occupy binding 2, 2D-array textures binding 5, and everything else binding 0.
        const bool isArray = !desc.cube && arrayLayers > 1;
        std::pmr::vector<u32>& freeSlots =
            desc.cube ? m_freeCubeSlots : (isArray ? m_freeArraySlots : m_freeTextureSlots);
        u32& highWater = desc.cube ? m_bindlessCubeAllocations
                                   : (isArray ? m_bindlessArrayAllocations : m_bindlessAllocations);
        const u32 capacity =
            desc.cube ? kBindlessCubeCount : (isArray ? kBindlessArrayCount : kBindlessTextureCount);
        const u32 slot = acquireBindlessSlot(freeSlots, highWater, capacity);
        if (slot == kInvalidBindlessIndex) {
            destroyTextureRecord(record);
            return makeError(ErrorCode::OutOfRange, desc.cube ? "bindless cube texture array is full"
                                                    : isArray ? "bindless 2D-array texture array is full"
                                                              : "bindless texture array is full");
        }
        if (desc.cube) {
            record.cubeBindlessIndex = slot;
        } else if (isArray) {
            record.arrayBindlessIndex = slot;
        } else {
            record.bindlessIndex = slot;
        }
        VkDescriptorImageInfo textureImageInfo{};
        textureImageInfo.imageView = record.view;
        textureImageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VkWriteDescriptorSet write = makeInfo<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
        write.dstSet = m_bindlessSet;
        write.dstBinding = desc.cube ? 2u : (isArray ? 5u : 0u);
        write.dstArrayElement = slot;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        write.pImageInfo = &textureImageInfo;
        vkUpdateDescriptorSets(m_device, 1, &write, 0, nullptr);
    }
    setDebugName(VK_OBJECT_TYPE_IMAGE, reinterpret_cast<u64>(record.image), desc.debugName);
    return m_textures.add(record);
}

void VulkanDevice::destroyTextureRecord(TextureRecord& record) {
    if (record.view != VK_NULL_HANDLE) {
        vkDestroyImageView(m_device, record.view, nullptr);
    }
    if (record.owned) {
        vmaDestroyImage(m_allocator, record.image, record.allocation);
    }
    record = TextureRecord{};
}

void VulkanDevice::destroyTexture(TextureHandle texture) {
    if (const TextureRecord* record = m_textures.get(texture); record != nullptr) {
        if (!record->owned) {
            SPES_LOG_WARN(kLogCategory,
                          "ignoring destroyTexture() on a swapchain backbuffer (the swapchain owns it)");
            return;
        }
        PendingDeletion deletion(&m_resource);
        deletion.image = record->image;
        deletion.view = record->view;
        deletion.imageAllocation = record->allocation;
        for (const SubresourceView& subview : m_subviews) {
            if (subview.texture == texture && subview.view != record->view) {
                deletion.extraViews.push_back(subview.view);
            }
        }
        m_subviews.erase(std::remove_if(m_subviews.begin(), m_subviews.end(),
                                        [texture](const SubresourceView& v) { return v.texture == texture; }),
                         m_subviews.end());
        const u32 slot = record->bindlessIndex;
        const u32 arraySlot = record->arrayBindlessIndex;
        const u32 cubeSlot = record->cubeBindlessIndex;
        m_textures.remove(texture);
        releaseBindlessSlot(m_freeTextureSlots, m_pendingTextureSlots, slot);
        releaseBindlessSlot(m_freeArraySlots, m_pendingArraySlots, arraySlot);
        releaseBindlessSlot(m_freeCubeSlots, m_pendingCubeSlots, cubeSlot);
        retire(deletion);
    }
}

// ---- Samplers ---------------------------------------------------------------------------------------

namespace {

VkFilter toVkFilter(Filter filter) {
    return filter == Filter::Nearest ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
}

VkSamplerAddressMode toVkAddressMode(AddressMode mode) {
    switch (mode) {
    case AddressMode::Repeat:
        return VK_SAMPLER_ADDRESS_MODE_REPEAT;
    case AddressMode::MirroredRepeat:
        return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    case AddressMode::ClampToEdge:
        return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    }
    return VK_SAMPLER_ADDRESS_MODE_REPEAT;
}

}  // namespace

Result<SamplerHandle> VulkanDevice::createSampler(const SamplerDesc& desc) {
    const u32 slot =
        acquireBindlessSlot(m_freeSamplerSlots, m_bindlessSamplerAllocations, kBindlessSamplerCount);
    if (slot == kInvalidBindlessIndex) {
        return makeError(ErrorCode::OutOfRange, "bindless sampler array is full");
    }

    const f32 anisotropy = desc.maxAnisotropy > 1.0f ? desc.maxAnisotropy : 1.0f;
    VkSamplerCreateInfo samplerInfo = makeInfo<VkSamplerCreateInfo>(VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO);
    samplerInfo.magFilter = toVkFilter(desc.magFilter);
    samplerInfo.minFilter = toVkFilter(desc.minFilter);
    samplerInfo.addressModeU = toVkAddressMode(desc.addressU);
    samplerInfo.addressModeV = toVkAddressMode(desc.addressV);
    samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    samplerInfo.anisotropyEnable = anisotropy > 1.0f ? VK_TRUE : VK_FALSE;
    samplerInfo.maxAnisotropy = anisotropy;
    samplerInfo.unnormalizedCoordinates = VK_FALSE;
    samplerInfo.compareEnable = VK_FALSE;
    samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    samplerInfo.minLod = 0.0f;
    samplerInfo.maxLod = VK_LOD_CLAMP_NONE;

    SamplerRecord record;
    if (vkCreateSampler(m_device, &samplerInfo, nullptr, &record.sampler) != VK_SUCCESS) {
        releaseBindlessSlot(m_freeSamplerSlots, m_pendingSamplerSlots, slot);
        return makeError(ErrorCode::OutOfMemory, "vkCreateSampler failed");
    }
    record.bindlessIndex = slot;
    setDebugName(VK_OBJECT_TYPE_SAMPLER, reinterpret_cast<u64>(record.sampler), desc.debugName);

    VkDescriptorImageInfo samplerImageInfo{};
    samplerImageInfo.sampler = record.sampler;
    VkWriteDescriptorSet write = makeInfo<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
    write.dstSet = m_bindlessSet;
    write.dstBinding = 1;
    write.dstArrayElement = slot;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
    write.pImageInfo = &samplerImageInfo;
    vkUpdateDescriptorSets(m_device, 1, &write, 0, nullptr);
    return m_samplers.add(record);
}

void VulkanDevice::destroySampler(SamplerHandle sampler) {
    if (const SamplerRecord* record = m_samplers.get(sampler); record != nullptr) {
        const VkSampler native = record->sampler;
        const u32 slot = record->bindlessIndex;
        m_samplers.remove(sampler);
        releaseBindlessSlot(m_freeSamplerSlots, m_pendingSamplerSlots, slot);
        PendingDeletion deletion(&m_resource);
        deletion.sampler = native;
        retire(deletion);
    }
}

u32 VulkanDevice::bindlessIndex(TextureHandle texture) const {
    const TextureRecord* record = m_textures.get(texture);
    if (record == nullptr) {
        return kInvalidBindlessIndex;
    }
    if (record->cube) {
        return record->cubeBindlessIndex;
    }
    return record->arrayBindlessIndex != kInvalidBindlessIndex ? record->arrayBindlessIndex
                                                               : record->bindlessIndex;
}

u32 VulkanDevice::bindlessIndex(SamplerHandle sampler) const {
    const SamplerRecord* record = m_samplers.get(sampler);
    return record != nullptr ? record->bindlessIndex : kInvalidBindlessIndex;
}

u32 VulkanDevice::bindlessIndex(BufferHandle buffer) const {
    const BufferRecord* record = m_buffers.get(buffer);
    return record != nullptr ? record->bindlessIndex : kInvalidBindlessIndex;
}

VkImageView VulkanDevice::getImageView(TextureHandle handle, u32 mipLevel, u32 arrayLayer,
                                       VkImageViewType viewType) {
    const TextureRecord* record = m_textures.get(handle);
    if (record == nullptr || mipLevel >= record->mipLevels) {
        return VK_NULL_HANDLE;
    }
    if (viewType == VK_IMAGE_VIEW_TYPE_2D && arrayLayer >= record->arrayLayers) {
        return VK_NULL_HANDLE;
    }
    if (viewType == VK_IMAGE_VIEW_TYPE_CUBE && (!record->cube || arrayLayer != 0 || record->mipLevels <= 1)) {
        return VK_NULL_HANDLE;
    }
    // A whole-resource view (all mips and layers) can reuse the record's primary view when the caller
    // asks for it explicitly; otherwise cache a view for the requested subresource.
    for (const SubresourceView& cached : m_subviews) {
        if (cached.texture == handle && cached.mipLevel == mipLevel && cached.arrayLayer == arrayLayer &&
            cached.viewType == viewType) {
            return cached.view;
        }
    }

    VkImageViewCreateInfo viewInfo =
        makeInfo<VkImageViewCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO);
    viewInfo.image = record->image;
    viewInfo.viewType = viewType;
    viewInfo.format = toVkFormat(record->format);
    viewInfo.subresourceRange.aspectMask = record->aspect;
    viewInfo.subresourceRange.baseMipLevel = mipLevel;
    viewInfo.subresourceRange.levelCount =
        (viewType == VK_IMAGE_VIEW_TYPE_CUBE && arrayLayer == 0) ? record->mipLevels - mipLevel : 1;
    viewInfo.subresourceRange.baseArrayLayer = arrayLayer;
    viewInfo.subresourceRange.layerCount =
        viewType == VK_IMAGE_VIEW_TYPE_CUBE
            ? 6
            : (viewType == VK_IMAGE_VIEW_TYPE_2D_ARRAY ? record->arrayLayers : 1);

    VkImageView view = VK_NULL_HANDLE;
    if (vkCreateImageView(m_device, &viewInfo, nullptr, &view) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    m_subviews.push_back({handle, mipLevel, arrayLayer, viewType, view});
    return view;
}

// ---- Shaders and pipelines -------------------------------------------------------------------------

Result<ShaderHandle> VulkanDevice::createShader(const ShaderDesc& desc) {
    if (desc.code == nullptr || desc.codeSizeBytes < 20 || desc.codeSizeBytes % 4 != 0) {
        return makeError(ErrorCode::InvalidArgument,
                         "shader code is missing or is not valid SPIR-V (bad size)");
    }
    if (desc.code[0] != kSpirvMagic) {
        return makeError(ErrorCode::InvalidArgument, "shader code is not SPIR-V (bad magic number)");
    }

    VkShaderModuleCreateInfo moduleInfo =
        makeInfo<VkShaderModuleCreateInfo>(VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO);
    moduleInfo.codeSize = desc.codeSizeBytes;
    moduleInfo.pCode = desc.code;
    ShaderRecord record;
    if (vkCreateShaderModule(m_device, &moduleInfo, nullptr, &record.module) != VK_SUCCESS) {
        return makeError(ErrorCode::InvalidArgument, "the driver rejected the shader module");
    }
    setDebugName(VK_OBJECT_TYPE_SHADER_MODULE, reinterpret_cast<u64>(record.module), desc.debugName);
    return m_shaders.add(record);
}

void VulkanDevice::destroyShader(ShaderHandle shader) {
    if (const ShaderRecord* record = m_shaders.get(shader); record != nullptr) {
        PendingDeletion deletion(&m_resource);
        deletion.shader = record->module;
        m_shaders.remove(shader);
        retire(deletion);
    }
}

Result<PipelineHandle> VulkanDevice::createGraphicsPipeline(const GraphicsPipelineDesc& desc) {
    const ShaderRecord* vertexShader = m_shaders.get(desc.vertexShader);
    const ShaderRecord* fragmentShader = m_shaders.get(desc.fragmentShader);
    // Depth-only pipelines (e.g. shadow cascades) need no fragment shader or color attachments.
    const bool depthOnly = desc.colorFormatCount == 0 && desc.depthFormat != Format::Undefined;
    if (vertexShader == nullptr || (!depthOnly && fragmentShader == nullptr)) {
        return makeError(ErrorCode::InvalidArgument,
                         depthOnly ? "pipeline needs a valid vertex shader"
                                   : "pipeline needs valid vertex and fragment shaders");
    }
    if (desc.vertexEntry == nullptr || (!depthOnly && desc.fragmentEntry == nullptr)) {
        return makeError(ErrorCode::InvalidArgument, "pipeline shader entry point names must not be null");
    }
    if (desc.colorFormatCount > kMaxColorAttachments || desc.vertexBindingCount > kMaxVertexBindings ||
        desc.vertexAttributeCount > kMaxVertexAttributes) {
        return makeError(ErrorCode::InvalidArgument, "pipeline description exceeds RHI limits");
    }
    if (desc.pushConstantBytes > kMaxPushConstantBytes || desc.pushConstantBytes % 4 != 0) {
        return makeError(ErrorCode::InvalidArgument, "push constant size must be a multiple of 4 and <= 128");
    }
    for (u32 i = 0; i < desc.vertexAttributeCount; ++i) {
        if (desc.vertexAttributes[i].binding >= desc.vertexBindingCount ||
            desc.vertexAttributes[i].format == Format::Undefined) {
            return makeError(ErrorCode::InvalidArgument,
                             "vertex attribute refers to a missing binding or format");
        }
    }

    // Layout: the global bindless set at set 0, plus push constants.
    VkPushConstantRange pushRange{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                                  desc.pushConstantBytes};
    VkPipelineLayoutCreateInfo layoutInfo =
        makeInfo<VkPipelineLayoutCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts = &m_bindlessLayout;
    if (desc.pushConstantBytes > 0) {
        layoutInfo.pushConstantRangeCount = 1;
        layoutInfo.pPushConstantRanges = &pushRange;
    }
    PipelineRecord record;
    if (vkCreatePipelineLayout(m_device, &layoutInfo, nullptr, &record.layout) != VK_SUCCESS) {
        return makeError(ErrorCode::OutOfMemory, "vkCreatePipelineLayout failed");
    }
    record.pushConstantBytes = desc.pushConstantBytes;
    record.pushStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertexShader->module;
    stages[0].pName = desc.vertexEntry;
    u32 stageCount = 1;
    if (!depthOnly) {
        stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = fragmentShader->module;
        stages[1].pName = desc.fragmentEntry;
        stageCount = 2;
    }

    VkVertexInputBindingDescription bindings[kMaxVertexBindings]{};
    for (u32 i = 0; i < desc.vertexBindingCount; ++i) {
        bindings[i].binding = i;
        bindings[i].stride = desc.vertexBindings[i].stride;
        bindings[i].inputRate =
            desc.vertexBindings[i].perInstance ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX;
    }
    VkVertexInputAttributeDescription attributes[kMaxVertexAttributes]{};
    for (u32 i = 0; i < desc.vertexAttributeCount; ++i) {
        attributes[i].location = desc.vertexAttributes[i].location;
        attributes[i].binding = desc.vertexAttributes[i].binding;
        attributes[i].format = toVkFormat(desc.vertexAttributes[i].format);
        attributes[i].offset = desc.vertexAttributes[i].offset;
    }
    VkPipelineVertexInputStateCreateInfo vertexInput = makeInfo<VkPipelineVertexInputStateCreateInfo>(
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO);
    vertexInput.vertexBindingDescriptionCount = desc.vertexBindingCount;
    vertexInput.pVertexBindingDescriptions = bindings;
    vertexInput.vertexAttributeDescriptionCount = desc.vertexAttributeCount;
    vertexInput.pVertexAttributeDescriptions = attributes;

    VkPipelineInputAssemblyStateCreateInfo inputAssembly = makeInfo<VkPipelineInputAssemblyStateCreateInfo>(
        VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO);
    inputAssembly.topology = toVkTopology(desc.topology);

    VkPipelineViewportStateCreateInfo viewport =
        makeInfo<VkPipelineViewportStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO);
    viewport.viewportCount = 1;
    viewport.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo raster = makeInfo<VkPipelineRasterizationStateCreateInfo>(
        VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO);
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = toVkCullMode(desc.cullMode);
    raster.frontFace = desc.frontFace == FrontFace::CounterClockwise ? VK_FRONT_FACE_COUNTER_CLOCKWISE
                                                                     : VK_FRONT_FACE_CLOCKWISE;
    raster.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo multisample = makeInfo<VkPipelineMultisampleStateCreateInfo>(
        VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO);
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo depthStencil = makeInfo<VkPipelineDepthStencilStateCreateInfo>(
        VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO);
    depthStencil.depthTestEnable = desc.depthTest ? VK_TRUE : VK_FALSE;
    depthStencil.depthWriteEnable = desc.depthWrite ? VK_TRUE : VK_FALSE;
    depthStencil.depthCompareOp = toVkCompareOp(desc.depthCompare);

    VkPipelineColorBlendAttachmentState blendAttachments[kMaxColorAttachments]{};
    VkFormat colorFormats[kMaxColorAttachments]{};
    for (u32 i = 0; i < desc.colorFormatCount; ++i) {
        colorFormats[i] = toVkFormat(desc.colorFormats[i]);
        blendAttachments[i].colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                             VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        if (desc.blendEnable) {
            blendAttachments[i].blendEnable = VK_TRUE;
            blendAttachments[i].srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
            blendAttachments[i].dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            blendAttachments[i].colorBlendOp = VK_BLEND_OP_ADD;
            blendAttachments[i].srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            blendAttachments[i].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            blendAttachments[i].alphaBlendOp = VK_BLEND_OP_ADD;
        }
    }
    VkPipelineColorBlendStateCreateInfo blend = makeInfo<VkPipelineColorBlendStateCreateInfo>(
        VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO);
    blend.attachmentCount = desc.colorFormatCount;
    blend.pAttachments = blendAttachments;

    const VkDynamicState dynamicStates[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic =
        makeInfo<VkPipelineDynamicStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO);
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = dynamicStates;

    VkPipelineRenderingCreateInfo rendering =
        makeInfo<VkPipelineRenderingCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO);
    rendering.colorAttachmentCount = desc.colorFormatCount;
    rendering.pColorAttachmentFormats = colorFormats;
    rendering.depthAttachmentFormat = toVkFormat(desc.depthFormat);

    VkGraphicsPipelineCreateInfo pipelineInfo =
        makeInfo<VkGraphicsPipelineCreateInfo>(VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO);
    pipelineInfo.pNext = &rendering;
    pipelineInfo.stageCount = stageCount;
    pipelineInfo.pStages = stages;
    pipelineInfo.pVertexInputState = &vertexInput;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState = &viewport;
    pipelineInfo.pRasterizationState = &raster;
    pipelineInfo.pMultisampleState = &multisample;
    pipelineInfo.pDepthStencilState = &depthStencil;
    pipelineInfo.pColorBlendState = &blend;
    pipelineInfo.pDynamicState = &dynamic;
    pipelineInfo.layout = record.layout;

    if (vkCreateGraphicsPipelines(m_device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &record.pipeline) !=
        VK_SUCCESS) {
        vkDestroyPipelineLayout(m_device, record.layout, nullptr);
        return makeError(ErrorCode::InvalidArgument, "could not create the graphics pipeline");
    }
    setDebugName(VK_OBJECT_TYPE_PIPELINE, reinterpret_cast<u64>(record.pipeline), desc.debugName);
    return m_pipelines.add(record);
}

Result<PipelineHandle> VulkanDevice::createComputePipeline(const ComputePipelineDesc& desc) {
    const ShaderRecord* computeShader = m_shaders.get(desc.computeShader);
    if (computeShader == nullptr || desc.entry == nullptr) {
        return makeError(ErrorCode::InvalidArgument,
                         "compute pipeline needs a valid compute shader and entry point name");
    }
    if (desc.pushConstantBytes > kMaxPushConstantBytes || desc.pushConstantBytes % 4 != 0) {
        return makeError(ErrorCode::InvalidArgument, "push constant size must be a multiple of 4 and <= 128");
    }

    VkPushConstantRange pushRange{VK_SHADER_STAGE_COMPUTE_BIT, 0, desc.pushConstantBytes};
    VkPipelineLayoutCreateInfo layoutInfo =
        makeInfo<VkPipelineLayoutCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts = &m_bindlessLayout;
    if (desc.pushConstantBytes > 0) {
        layoutInfo.pushConstantRangeCount = 1;
        layoutInfo.pPushConstantRanges = &pushRange;
    }
    PipelineRecord record;
    record.kind = PipelineKind::Compute;
    record.pushConstantBytes = desc.pushConstantBytes;
    record.pushStages = VK_SHADER_STAGE_COMPUTE_BIT;
    if (vkCreatePipelineLayout(m_device, &layoutInfo, nullptr, &record.layout) != VK_SUCCESS) {
        return makeError(ErrorCode::OutOfMemory, "vkCreatePipelineLayout failed");
    }

    VkPipelineShaderStageCreateInfo stage =
        makeInfo<VkPipelineShaderStageCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO);
    stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    stage.module = computeShader->module;
    stage.pName = desc.entry;

    VkComputePipelineCreateInfo pipelineInfo =
        makeInfo<VkComputePipelineCreateInfo>(VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO);
    pipelineInfo.stage = stage;
    pipelineInfo.layout = record.layout;
    if (vkCreateComputePipelines(m_device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &record.pipeline) !=
        VK_SUCCESS) {
        vkDestroyPipelineLayout(m_device, record.layout, nullptr);
        return makeError(ErrorCode::InvalidArgument, "could not create the compute pipeline");
    }
    setDebugName(VK_OBJECT_TYPE_PIPELINE, reinterpret_cast<u64>(record.pipeline), desc.debugName);
    return m_pipelines.add(record);
}

Result<PipelineHandle> VulkanDevice::createMeshPipeline(const MeshPipelineDesc& desc) {
    if (!m_info.meshShadersSupported) {
        return makeError(ErrorCode::Unsupported, "mesh shaders are not supported by this device");
    }
    const ShaderRecord* taskShader = desc.taskShader.isValid() ? m_shaders.get(desc.taskShader) : nullptr;
    if (desc.taskShader.isValid() && (taskShader == nullptr || desc.taskEntry == nullptr)) {
        return makeError(ErrorCode::InvalidArgument, "mesh pipeline task shader or entry is invalid");
    }
    const ShaderRecord* meshShader = m_shaders.get(desc.meshShader);
    const ShaderRecord* fragmentShader =
        desc.fragmentShader.isValid() ? m_shaders.get(desc.fragmentShader) : nullptr;
    const bool depthOnly = desc.colorFormatCount == 0 && desc.depthFormat != Format::Undefined;
    if (meshShader == nullptr || desc.meshEntry == nullptr ||
        (!depthOnly && (fragmentShader == nullptr || desc.fragmentEntry == nullptr))) {
        return makeError(ErrorCode::InvalidArgument,
                         "mesh pipeline needs a valid mesh shader and fragment shader unless "
                         "depth-only, with non-null entry names");
    }
    if (desc.colorFormatCount > kMaxColorAttachments) {
        return makeError(ErrorCode::InvalidArgument, "mesh pipeline exceeds color attachment limit");
    }
    if (desc.pushConstantBytes > kMaxPushConstantBytes || desc.pushConstantBytes % 4 != 0) {
        return makeError(ErrorCode::InvalidArgument, "push constant size must be a multiple of 4 and <= 128");
    }

    constexpr VkShaderStageFlags kPushStages =
        VK_SHADER_STAGE_TASK_BIT_EXT | VK_SHADER_STAGE_MESH_BIT_EXT | VK_SHADER_STAGE_FRAGMENT_BIT;
    VkPushConstantRange pushRange{kPushStages, 0, desc.pushConstantBytes};
    VkPipelineLayoutCreateInfo layoutInfo =
        makeInfo<VkPipelineLayoutCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts = &m_bindlessLayout;
    if (desc.pushConstantBytes > 0) {
        layoutInfo.pushConstantRangeCount = 1;
        layoutInfo.pPushConstantRanges = &pushRange;
    }
    PipelineRecord record;
    record.kind = PipelineKind::Mesh;
    record.pushConstantBytes = desc.pushConstantBytes;
    record.pushStages = kPushStages;
    if (vkCreatePipelineLayout(m_device, &layoutInfo, nullptr, &record.layout) != VK_SUCCESS) {
        return makeError(ErrorCode::OutOfMemory, "vkCreatePipelineLayout failed");
    }

    VkPipelineShaderStageCreateInfo stages[3]{};
    u32 stageCount = 0;
    if (taskShader != nullptr) {
        stages[stageCount] =
            makeInfo<VkPipelineShaderStageCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO);
        stages[stageCount].stage = VK_SHADER_STAGE_TASK_BIT_EXT;
        stages[stageCount].module = taskShader->module;
        stages[stageCount].pName = desc.taskEntry;
        ++stageCount;
    }
    stages[stageCount] =
        makeInfo<VkPipelineShaderStageCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO);
    stages[stageCount].stage = VK_SHADER_STAGE_MESH_BIT_EXT;
    stages[stageCount].module = meshShader->module;
    stages[stageCount].pName = desc.meshEntry;
    ++stageCount;
    if (!depthOnly) {
        stages[stageCount] =
            makeInfo<VkPipelineShaderStageCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO);
        stages[stageCount].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[stageCount].module = fragmentShader->module;
        stages[stageCount].pName = desc.fragmentEntry;
        ++stageCount;
    }

    VkPipelineVertexInputStateCreateInfo vertexInput = makeInfo<VkPipelineVertexInputStateCreateInfo>(
        VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO);
    VkPipelineInputAssemblyStateCreateInfo inputAssembly = makeInfo<VkPipelineInputAssemblyStateCreateInfo>(
        VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO);
    inputAssembly.topology = toVkTopology(desc.topology);

    VkPipelineViewportStateCreateInfo viewport =
        makeInfo<VkPipelineViewportStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO);
    viewport.viewportCount = 1;
    viewport.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo raster = makeInfo<VkPipelineRasterizationStateCreateInfo>(
        VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO);
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = toVkCullMode(desc.cullMode);
    raster.frontFace = desc.frontFace == FrontFace::CounterClockwise ? VK_FRONT_FACE_COUNTER_CLOCKWISE
                                                                     : VK_FRONT_FACE_CLOCKWISE;
    raster.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo multisample = makeInfo<VkPipelineMultisampleStateCreateInfo>(
        VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO);
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo depthStencil = makeInfo<VkPipelineDepthStencilStateCreateInfo>(
        VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO);
    depthStencil.depthTestEnable = desc.depthTest ? VK_TRUE : VK_FALSE;
    depthStencil.depthWriteEnable = desc.depthWrite ? VK_TRUE : VK_FALSE;
    depthStencil.depthCompareOp = toVkCompareOp(desc.depthCompare);

    VkPipelineColorBlendAttachmentState blendAttachments[kMaxColorAttachments]{};
    VkFormat colorFormats[kMaxColorAttachments]{};
    for (u32 i = 0; i < desc.colorFormatCount; ++i) {
        colorFormats[i] = toVkFormat(desc.colorFormats[i]);
        blendAttachments[i].colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                             VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        if (desc.blendEnable) {
            blendAttachments[i].blendEnable = VK_TRUE;
            blendAttachments[i].srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
            blendAttachments[i].dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            blendAttachments[i].colorBlendOp = VK_BLEND_OP_ADD;
            blendAttachments[i].srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            blendAttachments[i].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            blendAttachments[i].alphaBlendOp = VK_BLEND_OP_ADD;
        }
    }
    VkPipelineColorBlendStateCreateInfo blend = makeInfo<VkPipelineColorBlendStateCreateInfo>(
        VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO);
    blend.attachmentCount = desc.colorFormatCount;
    blend.pAttachments = blendAttachments;

    const VkDynamicState dynamicStates[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic =
        makeInfo<VkPipelineDynamicStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO);
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = dynamicStates;

    VkPipelineRenderingCreateInfo rendering =
        makeInfo<VkPipelineRenderingCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO);
    rendering.colorAttachmentCount = desc.colorFormatCount;
    rendering.pColorAttachmentFormats = colorFormats;
    rendering.depthAttachmentFormat = toVkFormat(desc.depthFormat);

    VkGraphicsPipelineCreateInfo pipelineInfo =
        makeInfo<VkGraphicsPipelineCreateInfo>(VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO);
    pipelineInfo.pNext = &rendering;
    pipelineInfo.stageCount = stageCount;
    pipelineInfo.pStages = stages;
    pipelineInfo.pVertexInputState = &vertexInput;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState = &viewport;
    pipelineInfo.pRasterizationState = &raster;
    pipelineInfo.pMultisampleState = &multisample;
    pipelineInfo.pDepthStencilState = &depthStencil;
    pipelineInfo.pColorBlendState = &blend;
    pipelineInfo.pDynamicState = &dynamic;
    pipelineInfo.layout = record.layout;

    if (vkCreateGraphicsPipelines(m_device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &record.pipeline) !=
        VK_SUCCESS) {
        vkDestroyPipelineLayout(m_device, record.layout, nullptr);
        return makeError(ErrorCode::InvalidArgument, "could not create the mesh pipeline");
    }
    setDebugName(VK_OBJECT_TYPE_PIPELINE, reinterpret_cast<u64>(record.pipeline), desc.debugName);
    return m_pipelines.add(record);
}

void VulkanDevice::destroyPipeline(PipelineHandle pipeline) {
    if (const PipelineRecord* record = m_pipelines.get(pipeline); record != nullptr) {
        PendingDeletion deletion(&m_resource);
        deletion.pipeline = record->pipeline;
        deletion.pipelineLayout = record->layout;
        m_pipelines.remove(pipeline);
        retire(deletion);
    }
}

// ---- Commands and submission -----------------------------------------------------------------------

std::unique_ptr<VulkanCommandList> VulkanDevice::allocateCommandList() {
    VkCommandBufferAllocateInfo allocateInfo =
        makeInfo<VkCommandBufferAllocateInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO);
    allocateInfo.commandPool = m_commandPool;
    allocateInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocateInfo.commandBufferCount = 1;
    VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
    if (vkAllocateCommandBuffers(m_device, &allocateInfo, &commandBuffer) != VK_SUCCESS) {
        return nullptr;
    }
    return std::make_unique<VulkanCommandList>(*this, commandBuffer);
}

Result<std::unique_ptr<CommandList>> VulkanDevice::createCommandList() {
    std::unique_ptr<VulkanCommandList> list = allocateCommandList();
    if (list == nullptr) {
        return makeError(ErrorCode::OutOfMemory, "vkAllocateCommandBuffers failed");
    }
    std::unique_ptr<CommandList> result = std::move(list);
    return result;
}

Result<void> VulkanDevice::submit(CommandList& commands) {
    // Command lists come from this backend, so the downcast is safe (the engine builds without RTTI).
    auto& list = static_cast<VulkanCommandList&>(commands);
    if (!list.isRecordingFinished()) {
        return makeError(ErrorCode::InvalidArgument,
                         "submit() needs a command list that was ended with end()");
    }
    if (list.errorCount() > 0) {
        return makeError(ErrorCode::InvalidArgument, "the command list contains recording errors");
    }

    VkCommandBufferSubmitInfo commandInfo =
        makeInfo<VkCommandBufferSubmitInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO);
    commandInfo.commandBuffer = list.commandBuffer();
    VkSubmitInfo2 submitInfo = makeInfo<VkSubmitInfo2>(VK_STRUCTURE_TYPE_SUBMIT_INFO_2);
    submitInfo.commandBufferInfoCount = 1;
    submitInfo.pCommandBufferInfos = &commandInfo;

    if (vkQueueSubmit2(m_queue, 1, &submitInfo, m_submitFence) != VK_SUCCESS) {
        return makeError(ErrorCode::Unknown, "vkQueueSubmit2 failed");
    }
    const VkResult waitResult = vkWaitForFences(m_device, 1, &m_submitFence, VK_TRUE, UINT64_MAX);
    vkResetFences(m_device, 1, &m_submitFence);
    if (waitResult != VK_SUCCESS) {
        return makeError(ErrorCode::Unknown, "waiting for the GPU failed (device lost?)");
    }
    return {};
}

void VulkanDevice::waitIdle() {
    vkDeviceWaitIdle(m_device);
    m_completedSerial = m_frameSerial;
    flushDeletions();
}

}  // namespace vulkan

}  // namespace spes::rhi

namespace spes::rhi_vulkan {

Result<std::unique_ptr<rhi::Device>> createVulkanDevice(const VulkanDeviceDesc& desc) {
    Result<std::unique_ptr<rhi::vulkan::VulkanDevice>> created = rhi::vulkan::VulkanDevice::create(desc);
    if (!created) {
        return created.error();
    }
    std::unique_ptr<rhi::Device> device = std::move(created.value());
    return device;
}

}  // namespace spes::rhi_vulkan
