#pragma once

#include <type_traits>

#include "spes/core/types.h"

// API-agnostic types for the render hardware interface (RHI). Nothing in this module refers to a
// specific graphics API; backends (Vulkan today, Metal later) translate these descriptions.
namespace spes::rhi {

// ---- Flag enums ------------------------------------------------------------------------------------

// Enums opt in to the bit operators below by specializing EnableFlags (see BufferUsage).
template <typename EnumType> struct EnableFlags : std::false_type {};

template <typename EnumType>
    requires EnableFlags<EnumType>::value
constexpr EnumType operator|(EnumType a, EnumType b) {
    using Underlying = std::underlying_type_t<EnumType>;
    return static_cast<EnumType>(
        static_cast<Underlying>(static_cast<Underlying>(a) | static_cast<Underlying>(b)));
}

template <typename EnumType>
    requires EnableFlags<EnumType>::value
constexpr EnumType operator&(EnumType a, EnumType b) {
    using Underlying = std::underlying_type_t<EnumType>;
    return static_cast<EnumType>(
        static_cast<Underlying>(static_cast<Underlying>(a) & static_cast<Underlying>(b)));
}

template <typename EnumType>
    requires EnableFlags<EnumType>::value
constexpr EnumType& operator|=(EnumType& a, EnumType b) {
    a = a | b;
    return a;
}

// True when every bit of `flag` is set in `value`.
template <typename EnumType>
    requires EnableFlags<EnumType>::value
constexpr bool hasFlag(EnumType value, EnumType flag) {
    return (value & flag) == flag;
}

// ---- Handles ---------------------------------------------------------------------------------------

// Resources are referred to by small generational handles, not pointers. A handle whose resource was
// destroyed is detected (and rejected) instead of dangling. The default handle is invalid.
template <typename Tag> struct Handle {
    u32 index = 0;
    u32 generation = 0;  // 0 means "no resource"

    constexpr bool isValid() const { return generation != 0; }
    constexpr bool operator==(const Handle&) const = default;
};

using BufferHandle = Handle<struct BufferTag>;
using TextureHandle = Handle<struct TextureTag>;
using SamplerHandle = Handle<struct SamplerTag>;
using ShaderHandle = Handle<struct ShaderTag>;
using PipelineHandle = Handle<struct PipelineTag>;
using SwapchainHandle = Handle<struct SwapchainTag>;

// Sentinel returned by Device::bindlessIndex() for an invalid handle or a resource that is not in the
// bindless arrays (for example a texture created without TextureUsage::Sampled).
inline constexpr u32 kInvalidBindlessIndex = 0xFFFFFFFFu;

// ---- Formats ---------------------------------------------------------------------------------------

enum class Format : u8 {
    Undefined,
    R8Unorm,
    RG8Unorm,
    RGBA8Unorm,
    RGBA8Srgb,
    BGRA8Unorm,
    BGRA8Srgb,
    R16Float,
    RG16Float,
    RGBA16Float,
    R32Float,
    RG32Float,
    RGB32Float,
    RGBA32Float,
    R32Uint,
    D32Float,
};

// Bytes occupied by one texel (or one vertex attribute of this format). 0 for Undefined.
usize formatSizeBytes(Format format);
bool isDepthFormat(Format format);
bool isSrgbFormat(Format format);
const char* formatName(Format format);

// ---- Resources -------------------------------------------------------------------------------------

enum class BufferUsage : u8 {
    None = 0,
    Vertex = 1u << 0,
    Index = 1u << 1,
    Uniform = 1u << 2,
    Storage = 1u << 3,
    CopySource = 1u << 4,
    CopyDest = 1u << 5,
    Indirect = 1u << 6,
};
template <> struct EnableFlags<BufferUsage> : std::true_type {};

enum class TextureUsage : u8 {
    None = 0,
    Sampled = 1u << 0,
    RenderTarget = 1u << 1,
    DepthStencil = 1u << 2,
    Storage = 1u << 3,
    CopySource = 1u << 4,
    CopyDest = 1u << 5,
};
template <> struct EnableFlags<TextureUsage> : std::true_type {};

enum class MemoryType : u8 {
    GpuOnly,   // fastest for the GPU; not CPU accessible
    Upload,    // CPU writes, GPU reads; persistently mapped
    Readback,  // GPU writes, CPU reads; persistently mapped
};

struct BufferDesc {
    usize size = 0;
    BufferUsage usage = BufferUsage::None;
    MemoryType memory = MemoryType::GpuOnly;
    const char* debugName = nullptr;
};

struct TextureDesc {
    u32 width = 1;
    u32 height = 1;
    u32 mipLevels = 1;    // 1 = no mipmaps; fullMipLevels(width, height) generates a full chain
    u32 arrayLayers = 1;  // 6 when `cube` is true (one layer per cube face: +X, -X, +Y, -Y, +Z, -Z)
    bool cube = false;    // cube-compatible image, sampled through the cube bindless array;
                          // arrayLayers > 1 with cube == false uses the 2D-array bindless array
    Format format = Format::Undefined;
    TextureUsage usage = TextureUsage::None;
    const char* debugName = nullptr;
};

// Number of mip levels down to a 1x1 image. Returns 0 for zero dimensions.
u32 fullMipLevels(u32 width, u32 height);

enum class Filter : u8 { Nearest, Linear };
enum class AddressMode : u8 { Repeat, MirroredRepeat, ClampToEdge };

// `minFilter = Linear` enables trilinear filtering (linear mipmap filtering is always used).
// Samplers are unsized/bindless so shaders can call SampleLevel() with explicit LOD control.
struct SamplerDesc {
    Filter minFilter = Filter::Linear;
    Filter magFilter = Filter::Linear;
    AddressMode addressU = AddressMode::Repeat;
    AddressMode addressV = AddressMode::Repeat;
    f32 maxAnisotropy = 1.0f;
    const char* debugName = nullptr;
};

// How a resource is currently being used. Command lists track each resource's state and emit the
// needed barrier when you call transition(). Not every state applies to both buffers and textures.
enum class ResourceState : u8 {
    Undefined,  // contents are not preserved when leaving this state
    CopySource,
    CopyDest,
    VertexBuffer,    // buffers only
    IndexBuffer,     // buffers only
    ConstantBuffer,  // buffers only
    ShaderRead,
    ShaderWrite,
    IndirectArgument,  // buffers only: read by indirect draw/dispatch commands
    RenderTarget,      // textures only
    DepthWrite,        // textures only
    DepthRead,         // textures only
    Present,           // textures only
};

const char* resourceStateName(ResourceState state);

// ---- Shaders and pipelines -------------------------------------------------------------------------

// A shader module holding compiled code (SPIR-V for Vulkan, a .metallib for Metal). One module can
// contain several entry points; pipelines select them by name.
struct ShaderDesc {
    const u32* code = nullptr;
    usize codeSizeBytes = 0;
    // Declared compute workgroup X size from [numthreads(N, 1, 1)] (0 = backend default). Metal
    // does not encode workgroup sizes in .metallib, so the compiler writes it into a
    // <stem>.workgroup sidecar next to the module on Apple.
    u32 computeThreadGroupSize = 0;
    const char* debugName = nullptr;
};

inline constexpr u32 kMaxColorAttachments = 4;
inline constexpr u32 kMaxVertexBindings = 4;
inline constexpr u32 kMaxVertexAttributes = 16;
inline constexpr u32 kMaxPushConstantBytes = 128;

struct VertexBinding {
    u32 stride = 0;
    bool perInstance = false;
};

struct VertexAttribute {
    u32 location = 0;
    u32 binding = 0;
    Format format = Format::Undefined;
    u32 offset = 0;
};

enum class PrimitiveTopology : u8 { TriangleList, TriangleStrip, LineList, PointList };
enum class CullMode : u8 { None, Front, Back };
enum class FrontFace : u8 { CounterClockwise, Clockwise };
enum class CompareOp : u8 { Never, Less, Equal, LessEqual, Greater, NotEqual, GreaterEqual, Always };

struct GraphicsPipelineDesc {
    ShaderHandle vertexShader;
    const char* vertexEntry = "vsMain";
    ShaderHandle fragmentShader;
    const char* fragmentEntry = "fsMain";

    VertexBinding vertexBindings[kMaxVertexBindings];
    u32 vertexBindingCount = 0;
    VertexAttribute vertexAttributes[kMaxVertexAttributes];
    u32 vertexAttributeCount = 0;

    PrimitiveTopology topology = PrimitiveTopology::TriangleList;
    CullMode cullMode = CullMode::Back;
    FrontFace frontFace = FrontFace::CounterClockwise;

    bool depthTest = false;
    bool depthWrite = false;
    CompareOp depthCompare = CompareOp::GreaterEqual;  // the engine uses reverse-Z

    bool blendEnable = false;  // standard source-alpha blending on every color target

    Format colorFormats[kMaxColorAttachments];
    u32 colorFormatCount = 0;
    Format depthFormat = Format::Undefined;

    u32 pushConstantBytes = 0;  // at most kMaxPushConstantBytes, a multiple of 4
    const char* debugName = nullptr;
};

// A compute pipeline shares the global bindless set 0 with graphics pipelines, plus push constants.
struct ComputePipelineDesc {
    ShaderHandle computeShader;
    const char* entry = "main";  // Slang emits a lone compute entry point as "main" in SPIR-V
    u32 pushConstantBytes = 0;   // at most kMaxPushConstantBytes, a multiple of 4
    const char* debugName = nullptr;
};

// A mesh-shader pipeline (VK_EXT_mesh_shader): optional task shader, required mesh shader and (for
// color output) a fragment shader. Shares bindless set 0 and push constants with graphics pipelines,
// but is drawn with CommandList::drawMeshTasks() and rejects draw()/drawIndexed*() calls. Slang names
// a lone task or mesh entry point "main" in SPIR-V.
struct MeshPipelineDesc {
    ShaderHandle taskShader;  // optional; invalid handle omits the task stage
    const char* taskEntry = "main";
    ShaderHandle meshShader;
    const char* meshEntry = "main";
    ShaderHandle fragmentShader;  // optional only for depth-only pipelines
    const char* fragmentEntry = "fsMain";

    PrimitiveTopology topology = PrimitiveTopology::TriangleList;
    CullMode cullMode = CullMode::Back;
    FrontFace frontFace = FrontFace::CounterClockwise;

    bool depthTest = false;
    bool depthWrite = false;
    CompareOp depthCompare = CompareOp::GreaterEqual;  // the engine uses reverse-Z

    bool blendEnable = false;

    Format colorFormats[kMaxColorAttachments];
    u32 colorFormatCount = 0;
    Format depthFormat = Format::Undefined;

    u32 pushConstantBytes = 0;  // at most kMaxPushConstantBytes, a multiple of 4
    const char* debugName = nullptr;
};

// Vulkan-compatible 20-byte indirect index draw command written by compute shaders into an indirect
// buffer. `firstInstance` is also visible to the vertex shader as SV_InstanceID.
struct DrawIndexedIndirectCommand {
    u32 indexCount = 0;
    u32 instanceCount = 0;
    u32 firstIndex = 0;
    i32 vertexOffset = 0;
    u32 firstInstance = 0;
};
static_assert(sizeof(DrawIndexedIndirectCommand) == 20, "unexpected indirect command size");

// ---- Presentation ----------------------------------------------------------------------------------

// The operating system's handles for a window, as plain data (the platform layer provides them; the RHI
// deliberately does not depend on it). Which fields apply depends on `kind`:
//   Win32:   display = HINSTANCE, window = HWND
//   X11:     display = Display*,  x11Window = the X11 Window id
//   Wayland: display = wl_display*, window = wl_surface*
//   Android: window = ANativeWindow*
//   Cocoa:   window = NSWindow*
enum class NativeWindowKind : u8 { Unknown, Win32, X11, Wayland, Android, Cocoa };

struct NativeWindow {
    NativeWindowKind kind = NativeWindowKind::Unknown;
    void* display = nullptr;
    void* window = nullptr;
    u64 x11Window = 0;
};

struct SwapchainDesc {
    NativeWindow window;
    // Size in pixels (use the window's drawable size, not its logical size). Must be non-zero.
    u32 width = 0;
    u32 height = 0;
    // Wait for the display's refresh (no tearing). When false, presents as fast as possible.
    bool vsync = true;
    const char* debugName = nullptr;
};

struct SwapchainInfo {
    u32 width = 0;
    u32 height = 0;
    Format format = Format::Undefined;  // Undefined for an invalid handle
    u32 imageCount = 0;
};

// ---- Rendering -------------------------------------------------------------------------------------

enum class LoadOp : u8 { Load, Clear, DontCare };
enum class StoreOp : u8 { Store, DontCare };
enum class IndexType : u8 { Uint16, Uint32 };

struct ColorAttachment {
    TextureHandle texture;
    LoadOp loadOp = LoadOp::Clear;
    StoreOp storeOp = StoreOp::Store;
    f32 clearValue[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    u32 mipLevel = 0;    // render to one mip level...
    u32 arrayLayer = 0;  // ...and one array layer (cube face)
};

struct DepthAttachment {
    TextureHandle texture;  // an invalid handle means "no depth attachment"
    LoadOp loadOp = LoadOp::Clear;
    StoreOp storeOp = StoreOp::Store;
    f32 clearDepth = 0.0f;  // reverse-Z: the far plane is 0
    u32 mipLevel = 0;       // render to one mip level...
    u32 arrayLayer = 0;     // ...and one array layer (shadow cascade)
};

struct RenderPassDesc {
    ColorAttachment colorAttachments[kMaxColorAttachments];
    u32 colorAttachmentCount = 0;
    DepthAttachment depthAttachment;
};

}  // namespace spes::rhi
