#pragma once

#include <span>

#include "spes/core/types.h"

namespace spes::rhi {

// ---- Formats -----------------------------------------------------------------------------------

// Texture/vertex formats understood by the RHI. Backend-specific formats stay out of this list;
// a backend that cannot provide a format fails resource creation with Unsupported.
enum class Format : u8 {
    Undefined = 0,
    R8G8B8A8_UNorm,
    R8G8B8A8_Srgb,
    B8G8R8A8_UNorm,
    B8G8R8A8_Srgb,
    R16G16B16A16_Sfloat,
    R32G32B32A32_Sfloat,
    R8_UNorm,
    R16_Sfloat,
    R32_Sfloat,
    R32G32_Sfloat,
    D16_UNorm,
    D24_UNorm_S8_UInt,
    D32_Sfloat,
    Count,
};

// Bytes occupied by one texel (single sample). Returns 0 for Undefined.
usize formatBlockSize(Format format);

bool formatIsDepthStencil(Format format);

struct Extent2D {
    u32 width = 0;
    u32 height = 0;

    constexpr bool operator==(const Extent2D&) const = default;
};

struct Color {
    f32 r = 0.0f;
    f32 g = 0.0f;
    f32 b = 0.0f;
    f32 a = 1.0f;
};

// ---- Usage flags ---------------------------------------------------------------------------------

enum class BufferUsage : u8 {
    None = 0,
    Vertex = 1u << 0,
    Index = 1u << 1,
    Uniform = 1u << 2,
    Storage = 1u << 3,
    CopySource = 1u << 4,
    CopyDestination = 1u << 5,
    Indirect = 1u << 6,
};

enum class TextureUsage : u8 {
    None = 0,
    Sampled = 1u << 0,
    StorageImage = 1u << 1,
    CopySource = 1u << 2,
    CopyDestination = 1u << 3,
    ColorAttachment = 1u << 4,
    DepthAttachment = 1u << 5,
};

enum class ShaderStage : u8 {
    None = 0,
    Vertex = 1u << 0,
    Fragment = 1u << 1,
    Compute = 1u << 2,
};

inline constexpr u8 flagsToBits(u8 value) {
    return value;
}

template <typename Flags> constexpr u8 combineFlags(Flags a, Flags b) {
    return static_cast<u8>(static_cast<u8>(a) | static_cast<u8>(b));
}

template <typename Flags> constexpr bool hasFlag(u8 flags, Flags flag) {
    return (flags & static_cast<u8>(flag)) != 0;
}

// ---- Resource descriptors ------------------------------------------------------------------------

struct BufferDesc {
    u64 size = 0;
    u8 usage = static_cast<u8>(BufferUsage::CopySource) | static_cast<u8>(BufferUsage::CopyDestination);
    bool cpuWritable = false;  // memory is host-visible; writeBuffer() may be used
    bool cpuReadable = false;  // memory is host-visible; readBuffer() may be used
    const char* debugName = nullptr;
};

struct TextureDesc {
    Format format = Format::Undefined;
    u32 width = 0;
    u32 height = 0;
    u32 depth = 1;
    u32 mipLevels = 1;
    u32 arrayLayers = 1;
    u8 usage = static_cast<u8>(TextureUsage::Sampled) | static_cast<u8>(TextureUsage::CopyDestination);
    const char* debugName = nullptr;
};

enum class Filter : u8 {
    Nearest,
    Linear,
};

enum class AddressMode : u8 {
    Repeat,
    MirroredRepeat,
    ClampToEdge,
};

struct SamplerDesc {
    Filter magFilter = Filter::Linear;
    Filter minFilter = Filter::Linear;
    AddressMode addressU = AddressMode::Repeat;
    AddressMode addressV = AddressMode::Repeat;
    AddressMode addressW = AddressMode::Repeat;
    f32 maxAnisotropy = 1.0f;
};

// ---- Handles -------------------------------------------------------------------------------------
//
// Handles are small copyable tokens owned by the Device that created them. They stay valid
// until the matching destroy call (or device destruction). Using a handle on a different
// device, or after destruction, is a programming error: backends log and ignore it in
// release builds and assert in debug builds. The default handle (id 0) is always invalid.

#define SPES_RHI_HANDLE(Name)                                                                                \
    struct Name {                                                                                            \
        u64 id = 0;                                                                                          \
        constexpr bool isValid() const { return id != 0; }                                                   \
        constexpr explicit operator bool() const { return isValid(); }                                       \
        constexpr bool operator==(const Name&) const = default;                                              \
    }

SPES_RHI_HANDLE(BufferHandle);
SPES_RHI_HANDLE(TextureHandle);
SPES_RHI_HANDLE(SwapchainHandle);
SPES_RHI_HANDLE(SamplerHandle);
SPES_RHI_HANDLE(PipelineHandle);
SPES_RHI_HANDLE(CommandListHandle);
SPES_RHI_HANDLE(FenceHandle);
SPES_RHI_HANDLE(DescriptorSetLayoutHandle);
SPES_RHI_HANDLE(DescriptorSetHandle);

#undef SPES_RHI_HANDLE

// ---- Swapchain -----------------------------------------------------------------------------------

enum class PresentMode : u8 {
    Fifo,       // vsync (always available in Vulkan)
    Mailbox,    // triple-buffered, low latency (falls back to Fifo when unavailable)
    Immediate,  // no vsync, tearing possible (falls back to Fifo when unavailable)
};

struct SwapchainDesc {
    // Backend-interpreted native window token. The Vulkan backend expects the SDL_Window*
    // obtained from platform Window::sdlHandle().
    void* nativeWindow = nullptr;
    u32 width = 0;  // 0 = take the window's current size
    u32 height = 0;
    Format preferredFormat = Format::B8G8R8A8_Srgb;
    PresentMode presentMode = PresentMode::Fifo;
    const char* debugName = nullptr;
};

// ---- Pipelines -----------------------------------------------------------------------------------

enum class VertexInputRate : u8 {
    PerVertex,
    PerInstance,
};

struct VertexBufferLayout {
    u32 binding = 0;
    u32 stride = 0;
    VertexInputRate inputRate = VertexInputRate::PerVertex;
};

struct VertexAttribute {
    u32 location = 0;
    u32 binding = 0;
    Format format = Format::Undefined;
    u32 offset = 0;
};

enum class DescriptorType : u8 {
    UniformBuffer,
    StorageBuffer,
    CombinedImageSampler,
};

struct DescriptorBindingDesc {
    u32 binding = 0;
    DescriptorType type = DescriptorType::UniformBuffer;
    u32 count = 1;
    u8 stages = static_cast<u8>(ShaderStage::Vertex);  // ShaderStage flags
};

// Graphics pipeline creation. Rendering state that is fixed for v1 (documented in
// docs/rhi.md): triangle list topology, CCW front face with back-face culling, no blending,
// dynamic viewport/scissor set from the render target size when rendering begins, depth test
// (less-or-equal, depth write on) enabled exactly when depthAttachmentFormat is set.
struct GraphicsPipelineDesc {
    std::span<const u8> vertexShaderSpirv;
    std::span<const u8> fragmentShaderSpirv;

    std::span<const VertexAttribute> attributes;
    std::span<const VertexBufferLayout> vertexBuffers;

    // Single descriptor set (binding set 0), created by the backend from these bindings and
    // owned by the pipeline. Descriptor sets for it are created with createDescriptorSet()
    // using descriptorLayout() of the resulting pipeline -- see Device.
    std::span<const DescriptorBindingDesc> descriptorBindings;

    u32 pushConstantBytes = 0;
    u8 pushConstantStages = 0;  // ShaderStage flags; required when pushConstantBytes > 0

    Format colorAttachmentFormat = Format::Undefined;
    Format depthAttachmentFormat = Format::Undefined;
    const char* debugName = nullptr;
};

// ---- Rendering -----------------------------------------------------------------------------------

enum class LoadOp : u8 {
    Load,
    Clear,
    DontCare,
};

enum class StoreOp : u8 {
    Store,
    DontCare,
};

struct ColorAttachment {
    TextureHandle texture;
    LoadOp loadOp = LoadOp::Clear;
    StoreOp storeOp = StoreOp::Store;
    Color clearColor;
};

struct DepthAttachment {
    TextureHandle texture;
    LoadOp loadOp = LoadOp::Clear;
    StoreOp storeOp = StoreOp::DontCare;
    f32 clearDepth = 1.0f;
};

struct RenderingDesc {
    std::span<const ColorAttachment> colorAttachments;
    const DepthAttachment* depthAttachment = nullptr;
};

enum class IndexType : u8 {
    Uint16,
    Uint32,
};

}  // namespace spes::rhi
