#include "metal_internal.h"

#import <AppKit/AppKit.h>
#import <CoreFoundation/CoreFoundation.h>
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#import <dispatch/dispatch.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <unordered_set>

#include "spes/core/log.h"
#include "spes/rhi_metal/metal_device.h"

namespace spes::rhi_metal {

namespace {

constexpr const char* kLogCategory = "rhi_metal";

void* retainObjC(id object) {
    return object != nil ? (__bridge_retained void*)object : nullptr;
}

void releaseObjC(void* handle) {
    if (handle != nullptr) {
        (void)CFBridgingRelease(handle);
    }
}

// Non-owning pointer, used only to deduplicate resources in the residency list.
void* recordObject(id object) {
    return object != nil ? (__bridge void*)object : nullptr;
}

template <typename T> T objc(void* handle) {
    return (__bridge T)handle;
}

MTLPixelFormat toMetalFormat(rhi::Format format) {
    switch (format) {
    case rhi::Format::R8Unorm:
        return MTLPixelFormatR8Unorm;
    case rhi::Format::RG8Unorm:
        return MTLPixelFormatRG8Unorm;
    case rhi::Format::RGBA8Unorm:
        return MTLPixelFormatRGBA8Unorm;
    case rhi::Format::RGBA8Srgb:
        return MTLPixelFormatRGBA8Unorm_sRGB;
    case rhi::Format::BGRA8Unorm:
        return MTLPixelFormatBGRA8Unorm;
    case rhi::Format::BGRA8Srgb:
        return MTLPixelFormatBGRA8Unorm_sRGB;
    case rhi::Format::R16Float:
        return MTLPixelFormatR16Float;
    case rhi::Format::RG16Float:
        return MTLPixelFormatRG16Float;
    case rhi::Format::RGBA16Float:
        return MTLPixelFormatRGBA16Float;
    case rhi::Format::R32Float:
        return MTLPixelFormatR32Float;
    case rhi::Format::RG32Float:
        return MTLPixelFormatRG32Float;
    case rhi::Format::RGBA32Float:
        return MTLPixelFormatRGBA32Float;
    case rhi::Format::R32Uint:
        return MTLPixelFormatR32Uint;
    case rhi::Format::D32Float:
        return MTLPixelFormatDepth32Float;
    default:
        return MTLPixelFormatInvalid;
    }
}

MTLVertexFormat toMetalVertexFormat(rhi::Format format) {
    switch (format) {
    case rhi::Format::R8Unorm:
        return MTLVertexFormatUCharNormalized;
    case rhi::Format::RG8Unorm:
        return MTLVertexFormatUChar2Normalized;
    case rhi::Format::RGBA8Unorm:
        return MTLVertexFormatUChar4Normalized;
    case rhi::Format::R16Float:
        return MTLVertexFormatHalf;
    case rhi::Format::RG16Float:
        return MTLVertexFormatHalf2;
    case rhi::Format::RGBA16Float:
        return MTLVertexFormatHalf4;
    case rhi::Format::R32Float:
        return MTLVertexFormatFloat;
    case rhi::Format::RG32Float:
        return MTLVertexFormatFloat2;
    case rhi::Format::RGB32Float:
        return MTLVertexFormatFloat3;
    case rhi::Format::RGBA32Float:
        return MTLVertexFormatFloat4;
    case rhi::Format::R32Uint:
        return MTLVertexFormatUInt;
    default:
        return MTLVertexFormatInvalid;
    }
}

MTLPrimitiveType toMetalTopology(rhi::PrimitiveTopology topology) {
    switch (topology) {
    case rhi::PrimitiveTopology::TriangleList:
        return MTLPrimitiveTypeTriangle;
    case rhi::PrimitiveTopology::TriangleStrip:
        return MTLPrimitiveTypeTriangleStrip;
    case rhi::PrimitiveTopology::LineList:
        return MTLPrimitiveTypeLine;
    case rhi::PrimitiveTopology::PointList:
        return MTLPrimitiveTypePoint;
    }
    return MTLPrimitiveTypeTriangle;
}

MTLCompareFunction toMetalCompare(rhi::CompareOp op) {
    switch (op) {
    case rhi::CompareOp::Never:
        return MTLCompareFunctionNever;
    case rhi::CompareOp::Less:
        return MTLCompareFunctionLess;
    case rhi::CompareOp::Equal:
        return MTLCompareFunctionEqual;
    case rhi::CompareOp::LessEqual:
        return MTLCompareFunctionLessEqual;
    case rhi::CompareOp::Greater:
        return MTLCompareFunctionGreater;
    case rhi::CompareOp::NotEqual:
        return MTLCompareFunctionNotEqual;
    case rhi::CompareOp::GreaterEqual:
        return MTLCompareFunctionGreaterEqual;
    case rhi::CompareOp::Always:
        return MTLCompareFunctionAlways;
    }
    return MTLCompareFunctionAlways;
}

// Metal entry-point names follow the Slang source; Vulkan SPIR-V names lone compute/mesh entries
// "main". Resolve by the requested name first, then by the conventional suffix, then by the only
// function in the library.
id<MTLFunction> resolveFunction(id<MTLLibrary> library, const char* entry, const char* fallback) {
    if (entry == nullptr || library == nil) {
        return nil;
    }
    id<MTLFunction> function = [library newFunctionWithName:@(entry)];
    if (function != nil) {
        return function;
    }
    if (fallback != nullptr) {
        function = [library newFunctionWithName:@(fallback)];
        if (function != nil) {
            SPES_LOG_WARN(kLogCategory, "entry '%s' not found, using '%s'", entry, fallback);
            return function;
        }
    }
    NSArray<NSString*>* names = library.functionNames;
    if (names.count == 1) {
        SPES_LOG_WARN(kLogCategory, "entry '%s' not found, using the sole function '%s'", entry,
                      [names[0] UTF8String]);
        return [library newFunctionWithName:names[0]];
    }
    return nil;
}

bool validateRenderTargets(const rhi::Format* colorFormats, u32 colorFormatCount, rhi::Format depthFormat) {
    if (colorFormatCount > rhi::kMaxColorAttachments) {
        return false;
    }
    for (u32 i = 0; i < colorFormatCount; ++i) {
        if (colorFormats[i] == rhi::Format::Undefined || rhi::isDepthFormat(colorFormats[i]) ||
            toMetalFormat(colorFormats[i]) == MTLPixelFormatInvalid) {
            return false;
        }
    }
    if (depthFormat != rhi::Format::Undefined &&
        (!rhi::isDepthFormat(depthFormat) || toMetalFormat(depthFormat) == MTLPixelFormatInvalid)) {
        return false;
    }
    return true;
}

void configureRenderPipeline(id<MTLRenderPipelineDescriptor> desc, const rhi::Format* colorFormats,
                             u32 colorFormatCount, rhi::Format depthFormat, bool depthTest, bool depthWrite,
                             rhi::CompareOp depthCompare, bool blendEnable, rhi::CullMode cullMode,
                             rhi::FrontFace frontFace) {
    for (u32 i = 0; i < colorFormatCount; ++i) {
        MTLRenderPipelineColorAttachmentDescriptor* attachment = desc.colorAttachments[i];
        attachment.pixelFormat = toMetalFormat(colorFormats[i]);
        attachment.blendingEnabled = blendEnable ? YES : NO;
        attachment.sourceAlphaBlendFactor = MTLBlendFactorSourceAlpha;
        attachment.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
        attachment.sourceRGBBlendFactor = MTLBlendFactorSourceAlpha;
        attachment.destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
    }
    desc.depthAttachmentPixelFormat = depthTest || depthWrite || depthFormat != rhi::Format::Undefined
                                          ? toMetalFormat(depthFormat)
                                          : MTLPixelFormatInvalid;
    switch (cullMode) {
    case rhi::CullMode::None:
        desc.cullMode = MTLCullModeNone;
        break;
    case rhi::CullMode::Front:
        desc.cullMode = MTLCullModeFront;
        break;
    case rhi::CullMode::Back:
        desc.cullMode = MTLCullModeBack;
        break;
    }
    desc.frontFaceWinding =
        frontFace == rhi::FrontFace::Clockwise ? MTLWindingClockwise : MTLWindingCounterClockwise;
}

id<MTLDepthStencilState> makeDepthState(id<MTLDevice> device, bool depthTest, bool depthWrite,
                                        rhi::CompareOp compare) {
    MTLDepthStencilDescriptor* descriptor = [[MTLDepthStencilDescriptor alloc] init];
    descriptor.depthWriteEnabled = depthWrite ? YES : NO;
    descriptor.depthCompareFunction = depthTest ? toMetalCompare(compare) : MTLCompareFunctionAlways;
    return [device newDepthStencilStateWithDescriptor:descriptor];
}

// Generates compute kernels that copy mip 0 of a texture into a tightly packed readback buffer.
// Metal has no blit command for texture -> buffer copies. One thread per texel handles every
// supported texture format; the destination is an MTLStorageModeShared buffer.
std::string makeReadbackMsl() {
    std::string msl = R"MSL(
#include <metal_stdlib>
using namespace metal;

static inline float spesLinearToSrgb(float c) {
    c = clamp(c, 0.0f, 1.0f);
    return c <= 0.0031308f ? c * 12.92f : 1.055f * pow(c, 1.0f / 2.4f) - 0.055f;
}

static inline uchar spesByte(float c) {
    return static_cast<uchar>(clamp(c, 0.0f, 1.0f) * 255.0f + 0.5f);
}
)MSL";

    auto addFloatKernel = [&](const char* name, const char* textureType, u32 components, bool srgb,
                              bool bgra = false) {
        const char* swizzle[] = {"c.r", "c.g", "c.b", "c.a"};
        std::string channels;
        for (u32 i = 0; i < components; ++i) {
            const char* component = swizzle[bgra ? (2 - i) : i];
            if (i > 0) {
                channels += ", ";
            }
            channels += srgb ? std::string("spesLinearToSrgb(") + component + ")" : component;
        }
        msl += "\nkernel void " + std::string(name) + "(" + textureType +
               " src [[texture(0)]], device uchar* dst [[buffer(0)]], constant uint2& size [[buffer(1)]], "
               "uint2 gid [[thread_position_in_grid]]) {\n"
               "    if (gid.x >= size.x || gid.y >= size.y) return;\n"
               "    float4 c = src.read(gid);\n"
               "    device uchar* p = dst + (gid.y * size.x + gid.x) * " +
               std::to_string(components) + ";\n";
        msl += "    const float values[" + std::to_string(components) + "] = {" + channels + "};\n";
        for (u32 i = 0; i < components; ++i) {
            msl += "    p[" + std::to_string(i) + "] = spesByte(values[" + std::to_string(i) + "]);\n";
        }
        msl += "}\n";
    };

    auto addFloat16Kernel = [&](const char* name, u32 components) {
        msl += "\nkernel void " + std::string(name) +
               "(texture2d<float, access::read> src [[texture(0)]], device uchar* dst [[buffer(0)]], "
               "constant uint2& size [[buffer(1)]], uint2 gid [[thread_position_in_grid]]) {\n"
               "    if (gid.x >= size.x || gid.y >= size.y) return;\n"
               "    float4 c = src.read(gid);\n"
               "    device half* p = reinterpret_cast<device half*>(dst + (gid.y * size.x + gid.x) * " +
               std::to_string(components * 2) + ");\n";
        const char* names[] = {"c.r", "c.g", "c.b", "c.a"};
        for (u32 i = 0; i < components; ++i) {
            msl += "    p[" + std::to_string(i) + "] = half(" + names[i] + ");\n";
        }
        msl += "}\n";
    };

    auto addFloat32Kernel = [&](const char* name, u32 components) {
        msl += "\nkernel void " + std::string(name) +
               "(texture2d<float, access::read> src [[texture(0)]], device uchar* dst [[buffer(0)]], "
               "constant uint2& size [[buffer(1)]], uint2 gid [[thread_position_in_grid]]) {\n"
               "    if (gid.x >= size.x || gid.y >= size.y) return;\n"
               "    float4 c = src.read(gid);\n"
               "    device float* p = reinterpret_cast<device float*>(dst + (gid.y * size.x + gid.x) * " +
               std::to_string(components * 4) + ");\n";
        const char* names[] = {"c.r", "c.g", "c.b", "c.a"};
        for (u32 i = 0; i < components; ++i) {
            msl += "    p[" + std::to_string(i) + "] = " + names[i] + ";\n";
        }
        msl += "}\n";
    };

    addFloatKernel("spesReadR8", "texture2d<float, access::read>", 1, false);
    addFloatKernel("spesReadRG8", "texture2d<float, access::read>", 2, false);
    addFloatKernel("spesReadRGBA8", "texture2d<float, access::read>", 4, false);
    addFloatKernel("spesReadRGBA8Srgb", "texture2d<float, access::read>", 4, true);
    addFloatKernel("spesReadBGRA8", "texture2d<float, access::read>", 4, false, true);
    addFloatKernel("spesReadBGRA8Srgb", "texture2d<float, access::read>", 4, true, true);
    addFloat16Kernel("spesReadR16", 1);
    addFloat16Kernel("spesReadRG16", 2);
    addFloat16Kernel("spesReadRGBA16", 4);
    addFloat32Kernel("spesReadR32", 1);
    addFloat32Kernel("spesReadRG32", 2);
    addFloat32Kernel("spesReadRGBA32", 4);
    msl += R"MSL(
kernel void spesReadR32Uint(texture2d<uint, access::read> src [[texture(0)]],
                            device uchar* dst [[buffer(0)]], constant uint2& size [[buffer(1)]],
                            uint2 gid [[thread_position_in_grid]]) {
    if (gid.x >= size.x || gid.y >= size.y) return;
    device uint* p = reinterpret_cast<device uint*>(dst + (gid.y * size.x + gid.x) * 4);
    *p = src.read(gid).r;
}

kernel void spesReadD32(depth2d<float, access::read> src [[texture(0)]],
                        device uchar* dst [[buffer(0)]], constant uint2& size [[buffer(1)]],
                        uint2 gid [[thread_position_in_grid]]) {
    if (gid.x >= size.x || gid.y >= size.y) return;
    device float* p = reinterpret_cast<device float*>(dst + (gid.y * size.x + gid.x) * 4);
    *p = src.read(gid);
}
)MSL";
    return msl;
}

const char* readbackKernelName(rhi::Format format) {
    switch (format) {
    case rhi::Format::R8Unorm:
        return "spesReadR8";
    case rhi::Format::RG8Unorm:
        return "spesReadRG8";
    case rhi::Format::RGBA8Unorm:
        return "spesReadRGBA8";
    case rhi::Format::RGBA8Srgb:
        return "spesReadRGBA8Srgb";
    case rhi::Format::BGRA8Unorm:
        return "spesReadBGRA8";
    case rhi::Format::BGRA8Srgb:
        return "spesReadBGRA8Srgb";
    case rhi::Format::R16Float:
        return "spesReadR16";
    case rhi::Format::RG16Float:
        return "spesReadRG16";
    case rhi::Format::RGBA16Float:
        return "spesReadRGBA16";
    case rhi::Format::R32Float:
        return "spesReadR32";
    case rhi::Format::RG32Float:
        return "spesReadRG32";
    case rhi::Format::RGBA32Float:
        return "spesReadRGBA32";
    case rhi::Format::R32Uint:
        return "spesReadR32Uint";
    case rhi::Format::D32Float:
        return "spesReadD32";
    default:
        return nullptr;
    }
}

}  // namespace

MetalDevice::MetalDevice(const MetalDeviceDesc& desc) : m_desc(desc) {}

MetalDevice::~MetalDevice() {
    shutdown();
}

bool MetalDevice::initialize() {
    if (m_desc.enableValidation) {
        // Metal's debug layer must be enabled before the MTLDevice is created.
        setenv("MTL_DEBUG_LAYER", "1", 1);
    }

    @autoreleasepool {
        id<MTLDevice> device = MTLCreateSystemDefaultDevice();
        if (device == nil) {
            SPES_LOG_WARN(kLogCategory, "no Metal device available");
            return false;
        }
        if (![device supportsFamily:MTLGPUFamilyMetal3]) {
            SPES_LOG_WARN(kLogCategory, "Metal 3 is required (device: %s)", [[device name] UTF8String]);
            return false;
        }

        m_device = retainObjC(device);
        m_queue = retainObjC([device newCommandQueue]);
        m_frameCondition = retainObjC([[NSCondition alloc] init]);

        strncpy(m_info.name, [[device name] UTF8String], sizeof(m_info.name) - 1);
        m_info.type = [device isLowPower] ? rhi::DeviceType::IntegratedGpu : rhi::DeviceType::DiscreteGpu;
        m_info.vendorId = 0;  // Apple does not expose a PCI vendor ID for Metal devices.
        m_info.apiMajor = 3;
        m_info.apiMinor = 0;
        m_info.apiPatch = 0;
        m_info.drawIndirectCount = true;  // Emulated by a compute compaction pass.
        if (@available(macOS 13.0, *)) {
            m_info.meshShadersSupported = YES;
        }

        // One argument buffer holding all bindless resources, in the exact field order of
        // engine/render/shaders/spes_bindless.slang. Slang assigns the push constants to [[buffer(0)]]
        // and this ParameterBlock to [[buffer(1)]].
        NSMutableArray<MTLArgumentDescriptor*>* descriptors = [NSMutableArray array];
        NSUInteger index = 0;
        auto add = [&](MTLDataType dataType, MTLTextureType textureType, MTLBindingAccess access,
                       NSUInteger count) {
            MTLArgumentDescriptor* descriptor = [MTLArgumentDescriptor argumentDescriptor];
            descriptor.dataType = dataType;
            descriptor.arrayLength = count;
            descriptor.index = index;
            descriptor.access = access;
            if (dataType == MTLDataTypeTexture) {
                descriptor.textureType = textureType;
            }
            [descriptors addObject:descriptor];
            index += count;
        };

        add(MTLDataTypeTexture, MTLTextureType2D, MTLBindingAccessReadOnly, kMetalTextures);
        add(MTLDataTypeSampler, MTLTextureType2D, MTLBindingAccessReadOnly, kMetalSamplers);
        add(MTLDataTypeTexture, MTLTextureTypeCube, MTLBindingAccessReadOnly, kMetalCubes);
        add(MTLDataTypeTexture, MTLTextureType2DArray, MTLBindingAccessReadOnly, kMetalArrayTextures);
        // All 19 buffer arrays share the same storage-buffer slot pool (Vulkan bindings 3, 4, 6..9).
        for (u32 field = 0; field < 19; ++field) {
            const bool writable = (field == 11 || field == 13 || field == 17 || field == 18);
            add(MTLDataTypePointer, MTLTextureType2D,
                writable ? MTLBindingAccessReadWrite : MTLBindingAccessReadOnly, kMetalBuffers);
        }

        id<MTLArgumentEncoder> encoder = [device newArgumentEncoderWithArguments:descriptors];
        if (encoder == nil || encoder.length > 64 * 1024) {
            SPES_LOG_ERROR(kLogCategory, "failed to create the bindless argument encoder");
            return false;
        }
        m_argEncoder = retainObjC(encoder);
        for (u32 i = 0; i < 3; ++i) {
            id<MTLBuffer> buffer = [device newBufferWithLength:encoder.length
                                                       options:MTLResourceStorageModeShared];
            if (buffer == nil) {
                SPES_LOG_ERROR(kLogCategory, "failed to allocate the bindless argument buffer");
                return false;
            }
            m_argBuffers[i] = retainObjC(buffer);
        }

        // Compute kernel used to emulate drawIndexedIndirectCount (Metal's indirect draw has no
        // separate count buffer): zero out draw commands past the GPU-written visible count.
        const char* prepMsl = R"MSL(
#include <metal_stdlib>
using namespace metal;
struct SpesIndirectArgs {
    uint indexCount;
    uint instanceCount;
    uint firstIndex;
    int baseVertex;
    uint baseInstance;
};
kernel void spesCompactIndirect(const device SpesIndirectArgs* args [[buffer(0)]],
                                const device uint* count [[buffer(1)]],
                                device SpesIndirectArgs* out [[buffer(2)]],
                                constant uint& maxDraws [[buffer(3)]],
                                uint tid [[thread_position_in_grid]]) {
    uint visible = min(count[0], maxDraws);
    SpesIndirectArgs command = {};
    if (tid < visible) {
        command = args[tid];
    }
    out[tid] = command;
}
)MSL";
        NSError* error = nil;
        id<MTLLibrary> prepLibrary = [device newLibraryWithSource:@(prepMsl) options:nil error:&error];
        if (prepLibrary == nil) {
            SPES_LOG_ERROR(kLogCategory, "failed to compile the indirect compaction kernel: %s",
                           [[error localizedDescription] UTF8String]);
            return false;
        }
        id<MTLFunction> prepFunction = [prepLibrary newFunctionWithName:@"spesCompactIndirect"];
        id<MTLComputePipelineState> prepPipeline = [device newComputePipelineStateWithFunction:prepFunction
                                                                                         error:&error];
        if (prepPipeline == nil) {
            SPES_LOG_ERROR(kLogCategory, "failed to create the indirect compaction pipeline: %s",
                           [[error localizedDescription] UTF8String]);
            return false;
        }
        m_indirectPrepPipeline = retainObjC(prepPipeline);
        buildReadbackPipelines();
    }
    return true;
}

void MetalDevice::buildReadbackPipelines() {
    @autoreleasepool {
        id<MTLDevice> device = objc<id<MTLDevice>>(m_device);
        const std::string msl = makeReadbackMsl();
        NSError* error = nil;
        id<MTLLibrary> library = [device newLibraryWithSource:@(msl.c_str()) options:nil error:&error];
        if (library == nil) {
            SPES_LOG_ERROR(kLogCategory, "failed to compile the readback kernels: %s",
                           [[error localizedDescription] UTF8String]);
            return;
        }
        for (u32 i = 1; i < 16; ++i) {
            const char* name = readbackKernelName(static_cast<rhi::Format>(i));
            if (name == nullptr) {
                continue;
            }
            id<MTLFunction> function = [library newFunctionWithName:@(name)];
            if (function == nil) {
                SPES_LOG_ERROR(kLogCategory, "readback kernel '%s' is missing", name);
                continue;
            }
            id<MTLComputePipelineState> pipeline = [device newComputePipelineStateWithFunction:function
                                                                                         error:&error];
            if (pipeline != nil) {
                m_readbackPipelines[i] = retainObjC(pipeline);
            } else {
                SPES_LOG_ERROR(kLogCategory, "failed to create readback pipeline '%s': %s", name,
                               [[error localizedDescription] UTF8String]);
            }
        }
    }
}

void* MetalDevice::readbackPipeline(rhi::Format format) const {
    const u32 index = static_cast<u32>(format);
    return index < 16 ? m_readbackPipelines[index] : nullptr;
}

void MetalDevice::shutdown() {
    waitIdle();
    releaseObjC(m_scratchBuffer);
    m_scratchBuffer = nullptr;
    for (u32 i = 0; i < 3; ++i) {
        releaseObjC(m_argBuffers[i]);
        m_argBuffers[i] = nullptr;
    }
    for (void*& pipeline : m_readbackPipelines) {
        releaseObjC(pipeline);
        pipeline = nullptr;
    }
    releaseObjC(m_indirectPrepPipeline);
    m_indirectPrepPipeline = nullptr;
    releaseObjC(m_argEncoder);
    m_argEncoder = nullptr;
    releaseObjC(m_frameCondition);
    m_frameCondition = nullptr;
    releaseObjC(m_queue);
    m_queue = nullptr;
    releaseObjC(m_device);
    m_device = nullptr;
}

void MetalDevice::flushDeletions() {
    const u64 completed = m_completedSerial.load(std::memory_order_acquire);
    m_pendingDeletions.erase(std::remove_if(m_pendingDeletions.begin(), m_pendingDeletions.end(),
                                            [&](const PendingDeletion& item) {
                                                if (item.serial > completed) {
                                                    return false;
                                                }
                                                releaseObjC(item.object);
                                                return true;
                                            }),
                             m_pendingDeletions.end());

    auto flushSlots = [&](SlotPool& pool, std::vector<PendingSlot>& pending) {
        pending.erase(std::remove_if(pending.begin(), pending.end(),
                                     [&](const PendingSlot& item) {
                                         if (item.serial > completed) {
                                             return false;
                                         }
                                         pool.release(item.slot);
                                         return true;
                                     }),
                      pending.end());
    };
    flushSlots(m_textureSlots, m_pendingTextureSlots);
    flushSlots(m_samplerSlots, m_pendingSamplerSlots);
    flushSlots(m_cubeSlots, m_pendingCubeSlots);
    flushSlots(m_arraySlots, m_pendingArraySlots);
    flushSlots(m_bufferSlots, m_pendingBufferSlots);
}

void MetalDevice::retire(void* object, u64 serial) {
    if (object == nullptr) {
        return;
    }
    if (serial <= m_completedSerial.load(std::memory_order_acquire)) {
        releaseObjC(object);
    } else {
        m_pendingDeletions.push_back({serial, object});
    }
}

void MetalDevice::retireSlot(SlotPool& pool, std::vector<PendingSlot>& pending, u32 slot) {
    if (slot == rhi::kInvalidBindlessIndex) {
        return;
    }
    const u64 serial = std::max<u64>(1, m_serial);
    if (serial <= m_completedSerial.load(std::memory_order_acquire)) {
        pool.release(slot);
    } else {
        pending.push_back({serial, slot});
    }
}

void MetalDevice::releaseSlot(SlotPool& pool, std::vector<PendingSlot>& pending, u32 slot) {
    retireSlot(pool, pending, slot);
    markBindlessDirty();
}

void MetalDevice::markBindlessDirty() {
    for (bool& dirty : m_argDirty) {
        dirty = true;
    }
}

void MetalDevice::waitForFrameSlot(u32 slot) {
    NSCondition* condition = objc<NSCondition*>(m_frameCondition);
    [condition lock];
    while (m_frameBusy[slot]) {
        [condition wait];
    }
    m_frameBusy[slot] = true;
    [condition unlock];
}

void MetalDevice::signalFrameSlot(u32 slot, u64 serial) {
    NSCondition* condition = objc<NSCondition*>(m_frameCondition);
    [condition lock];
    m_frameBusy[slot] = false;
    m_frameCompletionSerial[slot] = std::max(m_frameCompletionSerial[slot], serial);
    m_completedSerial.store(
        std::min({m_frameCompletionSerial[0], m_frameCompletionSerial[1], m_offscreenCompletedSerial}),
        std::memory_order_release);
    [condition broadcast];
    [condition unlock];
}

void* MetalDevice::scratchIndirectBuffer(u32 bytes) {
    if (m_scratchBuffer != nullptr && m_scratchCapacity >= bytes) {
        return m_scratchBuffer;
    }
    retire(m_scratchBuffer, std::max<u64>(1, m_serial));
    m_scratchBuffer = nullptr;
    m_scratchCapacity = 0;
    id<MTLBuffer> buffer = [objc<id<MTLDevice>>(m_device) newBufferWithLength:bytes
                                                                      options:MTLResourceStorageModePrivate];
    if (buffer == nil) {
        return nullptr;
    }
    m_scratchBuffer = retainObjC(buffer);
    m_scratchCapacity = bytes;
    return m_scratchBuffer;
}

void* MetalDevice::argumentBuffer(u32 slot) {
    if (m_argDirty[slot]) {
        encodeArgumentBuffer(slot);
    }
    return m_argBuffers[slot];
}

void MetalDevice::encodeArgumentBuffer(u32 slot) {
    @autoreleasepool {
        id<MTLArgumentEncoder> encoder = objc<id<MTLArgumentEncoder>>(m_argEncoder);
        [encoder setArgumentBuffer:objc<id<MTLBuffer>>(m_argBuffers[slot]) offset:0];

        id<MTLTexture> textures[kMetalTextures] = {};
        id<MTLSamplerState> samplers[kMetalSamplers] = {};
        id<MTLTexture> cubes[kMetalCubes] = {};
        id<MTLTexture> arrays[kMetalArrayTextures] = {};
        id<MTLBuffer> buffers[kMetalBuffers] = {};

        m_textures.forEach([&](rhi::TextureHandle, MetalTexture& record) {
            if (record.object == nullptr || record.bindlessSlot == rhi::kInvalidBindlessIndex) {
                return;
            }
            id<MTLTexture> texture = objc<id<MTLTexture>>(record.object);
            if (record.desc.cube) {
                if (record.bindlessSlot < kMetalCubes) {
                    cubes[record.bindlessSlot] = texture;
                }
            } else if (record.desc.arrayLayers > 1) {
                if (record.bindlessSlot < kMetalArrayTextures) {
                    arrays[record.bindlessSlot] = texture;
                }
            } else if (record.bindlessSlot < kMetalTextures) {
                textures[record.bindlessSlot] = texture;
            }
        });
        m_samplers.forEach([&](rhi::SamplerHandle, MetalSampler& record) {
            if (record.object != nullptr && record.bindlessSlot < kMetalSamplers) {
                samplers[record.bindlessSlot] = objc<id<MTLSamplerState>>(record.object);
            }
        });
        m_buffers.forEach([&](rhi::BufferHandle, MetalBuffer& record) {
            if (record.object != nullptr && record.bindlessSlot < kMetalBuffers &&
                rhi::hasFlag(record.desc.usage, rhi::BufferUsage::Storage)) {
                buffers[record.bindlessSlot] = objc<id<MTLBuffer>>(record.object);
            }
        });

        std::unordered_set<void*> resources;
        m_boundResources.clear();
        auto track = [&](id object) {
            void* pointer = recordObject(object);
            if (pointer != nullptr && resources.insert(pointer).second) {
                m_boundResources.push_back(pointer);
            }
        };

        for (u32 i = 0; i < kMetalTextures; ++i) {
            [encoder setTexture:textures[i] index:i];
            track(textures[i]);
        }
        for (u32 i = 0; i < kMetalSamplers; ++i) {
            [encoder setSamplerState:samplers[i] index:kMetalTextures + i];
        }
        for (u32 i = 0; i < kMetalCubes; ++i) {
            [encoder setTexture:cubes[i] index:kMetalTextures + kMetalSamplers + i];
            track(cubes[i]);
        }
        const NSUInteger arrayBase = kMetalTextures + kMetalSamplers + kMetalCubes;
        for (u32 i = 0; i < kMetalArrayTextures; ++i) {
            [encoder setTexture:arrays[i] index:arrayBase + i];
            track(arrays[i]);
        }
        const NSUInteger bufferBase = arrayBase + kMetalArrayTextures;
        for (u32 field = 0; field < 19; ++field) {
            for (u32 i = 0; i < kMetalBuffers; ++i) {
                [encoder setBuffer:buffers[i] offset:0 atIndex:bufferBase + field * kMetalBuffers + i];
                track(buffers[i]);
            }
        }
        m_argDirty[slot] = false;
    }
}

rhi::Result<rhi::BufferHandle> MetalDevice::createBuffer(const rhi::BufferDesc& desc) {
    if (desc.size == 0 || desc.usage == rhi::BufferUsage::None) {
        return makeError(rhi::ErrorCode::InvalidArgument, "buffer size must be positive and usage non-empty");
    }
    @autoreleasepool {
        MTLResourceOptions options = desc.memory == rhi::MemoryType::GpuOnly ? MTLResourceStorageModePrivate
                                                                             : MTLResourceStorageModeShared;
        id<MTLBuffer> buffer = [objc<id<MTLDevice>>(m_device) newBufferWithLength:desc.size options:options];
        if (buffer == nil || buffer.length < desc.size) {
            return makeError(rhi::ErrorCode::OutOfMemory, "MTLBuffer allocation failed");
        }
        if (desc.debugName != nullptr) {
            buffer.label = @(desc.debugName);
        }
        MetalBuffer record;
        record.object = retainObjC(buffer);
        record.desc = desc;
        record.serial = m_serial;
        if (rhi::hasFlag(desc.usage, rhi::BufferUsage::Storage)) {
            record.bindlessSlot = m_bufferSlots.allocate();
            if (record.bindlessSlot == rhi::kInvalidBindlessIndex) {
                releaseObjC(record.object);
                return makeError(rhi::ErrorCode::OutOfRange, "Metal storage buffer bindless slots are full");
            }
            markBindlessDirty();
        }
        return m_buffers.add(std::move(record));
    }
}

void MetalDevice::destroyBuffer(rhi::BufferHandle handle) {
    MetalBuffer* record = m_buffers.get(handle);
    if (record == nullptr) {
        return;
    }
    releaseSlot(m_bufferSlots, m_pendingBufferSlots, record->bindlessSlot);
    retire(record->object, record->serial);
    m_buffers.remove(handle);
}

void* MetalDevice::mapBuffer(rhi::BufferHandle handle) {
    const MetalBuffer* record = m_buffers.get(handle);
    if (record == nullptr || record->desc.memory == rhi::MemoryType::GpuOnly) {
        return nullptr;
    }
    return [objc<id<MTLBuffer>>(record->object) contents];
}

void MetalDevice::flushBuffer(rhi::BufferHandle handle) {
    const MetalBuffer* record = m_buffers.get(handle);
    if (record == nullptr || record->desc.memory == rhi::MemoryType::GpuOnly) {
        return;
    }
    id<MTLBuffer> buffer = objc<id<MTLBuffer>>(record->object);
    if ([buffer respondsToSelector:@selector(didModifyRange:)]) {
        [buffer didModifyRange:NSMakeRange(0, buffer.length)];
    }
}

void MetalDevice::invalidateBuffer(rhi::BufferHandle) {
    // Shared memory is coherent on macOS.
}

rhi::Result<rhi::TextureHandle> MetalDevice::createTexture(const rhi::TextureDesc& desc) {
    if (desc.width == 0 || desc.height == 0 || desc.format == rhi::Format::Undefined ||
        desc.format == rhi::Format::RGB32Float || desc.usage == rhi::TextureUsage::None) {
        return makeError(rhi::ErrorCode::InvalidArgument, "invalid texture description");
    }
    const bool depth = rhi::isDepthFormat(desc.format);
    const u32 maxMips = rhi::fullMipLevels(desc.width, desc.height);
    if (desc.mipLevels == 0 || desc.mipLevels > maxMips) {
        return makeError(rhi::ErrorCode::InvalidArgument, "invalid texture mip level count");
    }
    if (desc.arrayLayers == 0 || desc.arrayLayers > 2048 || (desc.cube && desc.width != desc.height)) {
        return makeError(rhi::ErrorCode::InvalidArgument, "invalid texture array or cube dimensions");
    }
    if (desc.cube && desc.arrayLayers != 1 && desc.arrayLayers != 6) {
        return makeError(rhi::ErrorCode::InvalidArgument, "cube textures must have 1 or 6 layers");
    }
    if (depth && rhi::hasFlag(desc.usage, rhi::TextureUsage::RenderTarget)) {
        return makeError(rhi::ErrorCode::InvalidArgument, "depth textures cannot be color render targets");
    }
    if (!depth && rhi::hasFlag(desc.usage, rhi::TextureUsage::DepthStencil)) {
        return makeError(rhi::ErrorCode::InvalidArgument, "color textures cannot be depth attachments");
    }
    const MTLPixelFormat format = toMetalFormat(desc.format);
    if (format == MTLPixelFormatInvalid) {
        return makeError(rhi::ErrorCode::Unsupported, "unsupported Metal texture format");
    }

    @autoreleasepool {
        MTLTextureDescriptor* td = [[MTLTextureDescriptor alloc] init];
        td.pixelFormat = format;
        td.width = desc.width;
        td.height = desc.height;
        td.depth = 1;
        td.mipmapLevelCount = desc.mipLevels;
        td.arrayLength =
            desc.cube && desc.arrayLayers > 1 ? desc.arrayLayers / 6 : (desc.cube ? 6 : desc.arrayLayers);
        if (desc.cube) {
            td.textureType = desc.arrayLayers > 6 ? MTLTextureTypeCubeArray : MTLTextureTypeCube;
        } else if (desc.arrayLayers > 1) {
            td.textureType = MTLTextureType2DArray;
        } else {
            td.textureType = MTLTextureType2D;
        }
        MTLTextureUsage usage = MTLTextureUsageShaderRead;
        if (rhi::hasFlag(desc.usage, rhi::TextureUsage::RenderTarget | rhi::TextureUsage::DepthStencil)) {
            usage |= MTLTextureUsageRenderTarget;
        }
        if (rhi::hasFlag(desc.usage, rhi::TextureUsage::Storage) ||
            rhi::hasFlag(desc.usage, rhi::TextureUsage::CopyDest)) {
            usage |= MTLTextureUsageShaderWrite;
        }
        if (rhi::hasFlag(desc.usage, rhi::TextureUsage::CopySource) &&
            rhi::hasFlag(desc.usage, rhi::TextureUsage::CopyDest)) {
            usage |= MTLTextureUsageGenerateMipmaps;
        }
        td.usage = usage;
        td.storageMode = MTLStorageModePrivate;
        td.resourceOptions = MTLResourceStorageModePrivate;

        id<MTLTexture> texture = [objc<id<MTLDevice>>(m_device) newTextureWithDescriptor:td];
        if (texture == nil) {
            return makeError(rhi::ErrorCode::OutOfMemory, "MTLTexture allocation failed");
        }
        if (desc.debugName != nullptr) {
            texture.label = @(desc.debugName);
        }
        MetalTexture record;
        record.object = retainObjC(texture);
        record.desc = desc;
        record.serial = m_serial;
        if (rhi::hasFlag(desc.usage, rhi::TextureUsage::Sampled)) {
            SlotPool& pool = desc.cube ? m_cubeSlots : (desc.arrayLayers > 1 ? m_arraySlots : m_textureSlots);
            std::vector<PendingSlot>& pending =
                desc.cube ? m_pendingCubeSlots
                          : (desc.arrayLayers > 1 ? m_pendingArraySlots : m_pendingTextureSlots);
            record.bindlessSlot = pool.allocate();
            if (record.bindlessSlot == rhi::kInvalidBindlessIndex) {
                releaseObjC(record.object);
                return makeError(rhi::ErrorCode::OutOfRange, "Metal sampled texture bindless slots are full");
            }
            markBindlessDirty();
        }
        return m_textures.add(std::move(record));
    }
}

void MetalDevice::destroyTexture(rhi::TextureHandle handle) {
    MetalTexture* record = m_textures.get(handle);
    if (record == nullptr) {
        return;
    }
    if (!record->owned) {
        SPES_LOG_WARN(kLogCategory, "destroyTexture ignored for a swapchain backbuffer");
        return;
    }
    if (record->desc.cube) {
        releaseSlot(m_cubeSlots, m_pendingCubeSlots, record->bindlessSlot);
    } else if (record->desc.arrayLayers > 1) {
        releaseSlot(m_arraySlots, m_pendingArraySlots, record->bindlessSlot);
    } else {
        releaseSlot(m_textureSlots, m_pendingTextureSlots, record->bindlessSlot);
    }
    retire(record->object, record->serial);
    m_textures.remove(handle);
}

rhi::Result<rhi::SamplerHandle> MetalDevice::createSampler(const rhi::SamplerDesc& desc) {
    @autoreleasepool {
        MTLSamplerDescriptor* sd = [[MTLSamplerDescriptor alloc] init];
        sd.minFilter = desc.minFilter == rhi::Filter::Nearest ? MTLSamplerMinMagFilterNearest
                                                              : MTLSamplerMinMagFilterLinear;
        sd.magFilter = desc.magFilter == rhi::Filter::Nearest ? MTLSamplerMinMagFilterNearest
                                                              : MTLSamplerMinMagFilterLinear;
        sd.mipFilter =
            desc.minFilter == rhi::Filter::Nearest ? MTLSamplerMipFilterNearest : MTLSamplerMipFilterLinear;
        auto address = [](rhi::AddressMode mode) {
            switch (mode) {
            case rhi::AddressMode::Repeat:
                return MTLSamplerAddressModeRepeat;
            case rhi::AddressMode::MirroredRepeat:
                return MTLSamplerAddressModeMirrorRepeat;
            case rhi::AddressMode::ClampToEdge:
                return MTLSamplerAddressModeClampToEdge;
            }
            return MTLSamplerAddressModeClampToEdge;
        };
        sd.sAddressMode = address(desc.addressU);
        sd.tAddressMode = address(desc.addressV);
        sd.maxAnisotropy = static_cast<NSUInteger>(std::max(1.0f, desc.maxAnisotropy));
        if (desc.debugName != nullptr) {
            sd.label = @(desc.debugName);
        }
        id<MTLSamplerState> sampler = [objc<id<MTLDevice>>(m_device) newSamplerStateWithDescriptor:sd];
        if (sampler == nil) {
            return makeError(rhi::ErrorCode::Unknown, "failed to create MTLSamplerState");
        }
        MetalSampler record;
        record.object = retainObjC(sampler);
        record.serial = m_serial;
        record.bindlessSlot = m_samplerSlots.allocate();
        if (record.bindlessSlot == rhi::kInvalidBindlessIndex) {
            releaseObjC(record.object);
            return makeError(rhi::ErrorCode::OutOfRange, "Metal sampler bindless slots are full");
        }
        markBindlessDirty();
        return m_samplers.add(std::move(record));
    }
}

void MetalDevice::destroySampler(rhi::SamplerHandle handle) {
    MetalSampler* record = m_samplers.get(handle);
    if (record == nullptr) {
        return;
    }
    releaseSlot(m_samplerSlots, m_pendingSamplerSlots, record->bindlessSlot);
    retire(record->object, record->serial);
    m_samplers.remove(handle);
}

u32 MetalDevice::bindlessIndex(rhi::TextureHandle handle) const {
    const MetalTexture* record = m_textures.get(handle);
    return record != nullptr ? record->bindlessSlot : rhi::kInvalidBindlessIndex;
}

u32 MetalDevice::bindlessIndex(rhi::SamplerHandle handle) const {
    const MetalSampler* record = m_samplers.get(handle);
    return record != nullptr ? record->bindlessSlot : rhi::kInvalidBindlessIndex;
}

u32 MetalDevice::bindlessIndex(rhi::BufferHandle handle) const {
    const MetalBuffer* record = m_buffers.get(handle);
    return record != nullptr ? record->bindlessSlot : rhi::kInvalidBindlessIndex;
}

rhi::Result<rhi::ShaderHandle> MetalDevice::createShader(const rhi::ShaderDesc& desc) {
    if (desc.code == nullptr || desc.codeSizeBytes == 0) {
        return makeError(rhi::ErrorCode::InvalidArgument, "shader module must be non-empty");
    }
    @autoreleasepool {
        NSError* error = nil;
        dispatch_data_t data = dispatch_data_create(desc.code, desc.codeSizeBytes, dispatch_get_main_queue(),
                                                    DISPATCH_DATA_DESTRUCTOR_DEFAULT);
        id<MTLLibrary> library = [objc<id<MTLDevice>>(m_device) newLibraryWithData:data error:&error];
        if (library == nil) {
            SPES_LOG_ERROR(kLogCategory, "MTLLibrary creation failed for %s: %s",
                           desc.debugName != nullptr ? desc.debugName : "(unnamed)",
                           [[error localizedDescription] UTF8String]);
            return makeError(rhi::ErrorCode::InvalidArgument, "failed to load .metallib");
        }
        MetalShader record;
        record.object = retainObjC(library);
        record.computeThreadGroupSize = desc.computeThreadGroupSize;
        record.serial = m_serial;
        return m_shaders.add(std::move(record));
    }
}

void MetalDevice::destroyShader(rhi::ShaderHandle handle) {
    MetalShader* record = m_shaders.get(handle);
    if (record == nullptr) {
        return;
    }
    retire(record->object, record->serial);
    m_shaders.remove(handle);
}

rhi::Result<rhi::PipelineHandle> MetalDevice::createGraphicsPipeline(const rhi::GraphicsPipelineDesc& desc) {
    if (!desc.vertexShader.isValid() || desc.vertexEntry == nullptr ||
        (desc.colorFormatCount > 0 && !desc.fragmentShader.isValid()) ||
        desc.vertexBindingCount > rhi::kMaxVertexBindings ||
        desc.vertexAttributeCount > rhi::kMaxVertexAttributes ||
        desc.pushConstantBytes > rhi::kMaxPushConstantBytes || desc.pushConstantBytes % 4 != 0 ||
        !validateRenderTargets(desc.colorFormats, desc.colorFormatCount, desc.depthFormat)) {
        return makeError(rhi::ErrorCode::InvalidArgument, "invalid graphics pipeline description");
    }
    for (u32 i = 0; i < desc.vertexAttributeCount; ++i) {
        const rhi::VertexAttribute& attribute = desc.vertexAttributes[i];
        if (attribute.binding >= desc.vertexBindingCount ||
            toMetalVertexFormat(attribute.format) == MTLVertexFormatInvalid) {
            return makeError(rhi::ErrorCode::InvalidArgument, "invalid vertex attribute");
        }
    }

    @autoreleasepool {
        MetalShader* vsRecord = m_shaders.get(desc.vertexShader);
        if (vsRecord == nullptr) {
            return makeError(rhi::ErrorCode::InvalidArgument, "invalid vertex shader handle");
        }
        id<MTLFunction> vs =
            resolveFunction(objc<id<MTLLibrary>>(vsRecord->object), desc.vertexEntry, "vsMain");
        id<MTLFunction> fs = nil;
        if (desc.fragmentShader.isValid()) {
            MetalShader* fsRecord = m_shaders.get(desc.fragmentShader);
            if (fsRecord == nullptr) {
                return makeError(rhi::ErrorCode::InvalidArgument, "invalid fragment shader handle");
            }
            fs = resolveFunction(objc<id<MTLLibrary>>(fsRecord->object), desc.fragmentEntry, "fsMain");
        }
        if (vs == nil || (desc.colorFormatCount > 0 && fs == nil)) {
            return makeError(rhi::ErrorCode::InvalidArgument, "graphics shader entry point not found");
        }

        MTLRenderPipelineDescriptor* pd = [[MTLRenderPipelineDescriptor alloc] init];
        pd.vertexFunction = vs;
        pd.fragmentFunction = fs;
        configureRenderPipeline(pd, desc.colorFormats, desc.colorFormatCount, desc.depthFormat,
                                desc.depthTest, desc.depthWrite, desc.depthCompare, desc.blendEnable,
                                desc.cullMode, desc.frontFace);

        MTLVertexDescriptor* vd = [[MTLVertexDescriptor alloc] init];
        for (u32 i = 0; i < desc.vertexBindingCount; ++i) {
            const rhi::VertexBinding& binding = desc.vertexBindings[i];
            MTLVertexBufferLayoutDescriptor* layout = vd.layouts[i];
            layout.stride = binding.stride;
            layout.stepFunction =
                binding.perInstance ? MTLVertexStepFunctionPerInstance : MTLVertexStepFunctionPerVertex;
            layout.stepRate = 1;
        }
        for (u32 i = 0; i < desc.vertexAttributeCount; ++i) {
            const rhi::VertexAttribute& attribute = desc.vertexAttributes[i];
            MTLVertexAttributeDescriptor* attributeDesc = vd.attributes[attribute.location];
            attributeDesc.format = toMetalVertexFormat(attribute.format);
            attributeDesc.offset = attribute.offset;
            attributeDesc.bufferIndex = attribute.binding;
        }
        pd.vertexDescriptor = vd;
        if (desc.debugName != nullptr) {
            pd.label = @(desc.debugName);
        }

        NSError* error = nil;
        id<MTLRenderPipelineState> pipeline =
            [objc<id<MTLDevice>>(m_device) newRenderPipelineStateWithDescriptor:pd error:&error];
        if (pipeline == nil) {
            SPES_LOG_ERROR(kLogCategory, "MTLRenderPipelineState creation failed: %s",
                           [[error localizedDescription] UTF8String]);
            return makeError(rhi::ErrorCode::InvalidArgument, "failed to create Metal graphics pipeline");
        }
        MetalPipeline record;
        record.object = retainObjC(pipeline);
        record.depthState = retainObjC(makeDepthState(objc<id<MTLDevice>>(m_device), desc.depthTest,
                                                      desc.depthWrite, desc.depthCompare));
        record.kind = PipelineKind::Graphics;
        record.pushConstantBytes = desc.pushConstantBytes;
        record.topology = static_cast<u32>(toMetalTopology(desc.topology));
        record.serial = m_serial;
        return m_pipelines.add(std::move(record));
    }
}

rhi::Result<rhi::PipelineHandle> MetalDevice::createComputePipeline(const rhi::ComputePipelineDesc& desc) {
    if (!desc.computeShader.isValid() || desc.entry == nullptr ||
        desc.pushConstantBytes > rhi::kMaxPushConstantBytes || desc.pushConstantBytes % 4 != 0) {
        return makeError(rhi::ErrorCode::InvalidArgument, "invalid compute pipeline description");
    }
    @autoreleasepool {
        MetalShader* record = m_shaders.get(desc.computeShader);
        if (record == nullptr) {
            return makeError(rhi::ErrorCode::InvalidArgument, "invalid compute shader handle");
        }
        id<MTLFunction> cs = resolveFunction(objc<id<MTLLibrary>>(record->object), desc.entry, "csMain");
        if (cs == nil) {
            return makeError(rhi::ErrorCode::InvalidArgument, "compute shader entry point not found");
        }
        MTLComputePipelineDescriptor* pd = [[MTLComputePipelineDescriptor alloc] init];
        pd.computeFunction = cs;
        if (desc.debugName != nullptr) {
            pd.label = @(desc.debugName);
        }
        NSError* error = nil;
        id<MTLComputePipelineState> pipeline =
            [objc<id<MTLDevice>>(m_device) newComputePipelineStateWithDescriptor:pd
                                                                         options:MTLPipelineOptionNone
                                                                      reflection:nil
                                                                           error:&error];
        if (pipeline == nil) {
            SPES_LOG_ERROR(kLogCategory, "MTLComputePipelineState creation failed: %s",
                           [[error localizedDescription] UTF8String]);
            return makeError(rhi::ErrorCode::InvalidArgument, "failed to create Metal compute pipeline");
        }
        MetalPipeline pipelineRecord;
        pipelineRecord.object = retainObjC(pipeline);
        pipelineRecord.kind = PipelineKind::Compute;
        pipelineRecord.pushConstantBytes = desc.pushConstantBytes;
        pipelineRecord.threadGroupSize =
            record->computeThreadGroupSize != 0
                ? record->computeThreadGroupSize
                : static_cast<u32>(std::min<NSUInteger>(64, pipeline.maxTotalThreadsPerThreadgroup));
        pipelineRecord.serial = m_serial;
        return m_pipelines.add(std::move(pipelineRecord));
    }
}

rhi::Result<rhi::PipelineHandle> MetalDevice::createMeshPipeline(const rhi::MeshPipelineDesc& desc) {
    if (!m_info.meshShadersSupported) {
        return makeError(rhi::ErrorCode::Unsupported, "Metal mesh shaders are not supported");
    }
    if (!desc.meshShader.isValid() || desc.meshEntry == nullptr ||
        (desc.colorFormatCount > 0 && !desc.fragmentShader.isValid()) ||
        desc.pushConstantBytes > rhi::kMaxPushConstantBytes || desc.pushConstantBytes % 4 != 0 ||
        !validateRenderTargets(desc.colorFormats, desc.colorFormatCount, desc.depthFormat)) {
        return makeError(rhi::ErrorCode::InvalidArgument, "invalid mesh pipeline description");
    }
    @autoreleasepool {
        MetalShader* msRecord = m_shaders.get(desc.meshShader);
        if (msRecord == nullptr) {
            return makeError(rhi::ErrorCode::InvalidArgument, "invalid mesh shader handle");
        }
        id<MTLFunction> ms =
            resolveFunction(objc<id<MTLLibrary>>(msRecord->object), desc.meshEntry, "msMain");
        id<MTLFunction> ts = nil;
        if (desc.taskShader.isValid()) {
            MetalShader* tsRecord = m_shaders.get(desc.taskShader);
            if (tsRecord == nullptr) {
                return makeError(rhi::ErrorCode::InvalidArgument, "invalid task shader handle");
            }
            ts = resolveFunction(objc<id<MTLLibrary>>(tsRecord->object), desc.taskEntry, "tsMain");
        }
        id<MTLFunction> fs = nil;
        if (desc.fragmentShader.isValid()) {
            MetalShader* fsRecord = m_shaders.get(desc.fragmentShader);
            if (fsRecord == nullptr) {
                return makeError(rhi::ErrorCode::InvalidArgument, "invalid fragment shader handle");
            }
            fs = resolveFunction(objc<id<MTLLibrary>>(fsRecord->object), desc.fragmentEntry, "fsMain");
        }
        if (ms == nil || (desc.taskShader.isValid() && ts == nil) ||
            (desc.colorFormatCount > 0 && fs == nil)) {
            return makeError(rhi::ErrorCode::InvalidArgument, "mesh shader entry point not found");
        }
        if (@available(macOS 13.0, *)) {
            MTLMeshRenderPipelineDescriptor* pd = [[MTLMeshRenderPipelineDescriptor alloc] init];
            pd.objectFunction = ts;
            pd.meshFunction = ms;
            pd.fragmentFunction = fs;
            pd.requiredThreadsPerObjectThreadgroup = MTLSizeMake(32, 1, 1);
            pd.requiredThreadsPerMeshThreadgroup = MTLSizeMake(32, 1, 1);
            configureRenderPipeline(pd, desc.colorFormats, desc.colorFormatCount, desc.depthFormat,
                                    desc.depthTest, desc.depthWrite, desc.depthCompare, desc.blendEnable,
                                    desc.cullMode, desc.frontFace);
            if (desc.debugName != nullptr) {
                pd.label = @(desc.debugName);
            }
            NSError* error = nil;
            id<MTLRenderPipelineState> pipeline =
                [objc<id<MTLDevice>>(m_device) newMeshRenderPipelineWithDescriptor:pd error:&error];
            if (pipeline == nil) {
                SPES_LOG_ERROR(kLogCategory, "MTLMeshRenderPipelineState creation failed: %s",
                               [[error localizedDescription] UTF8String]);
                return makeError(rhi::ErrorCode::InvalidArgument, "failed to create Metal mesh pipeline");
            }
            MetalPipeline record;
            record.object = retainObjC(pipeline);
            record.depthState = retainObjC(makeDepthState(objc<id<MTLDevice>>(m_device), desc.depthTest,
                                                          desc.depthWrite, desc.depthCompare));
            record.kind = PipelineKind::Mesh;
            record.pushConstantBytes = desc.pushConstantBytes;
            record.hasTaskStage = desc.taskShader.isValid();
            record.serial = m_serial;
            return m_pipelines.add(std::move(record));
        }
    }
    return makeError(rhi::ErrorCode::Unsupported, "Metal mesh shaders need macOS 13 or newer");
}

void MetalDevice::destroyPipeline(rhi::PipelineHandle handle) {
    MetalPipeline* record = m_pipelines.get(handle);
    if (record == nullptr) {
        return;
    }
    retire(record->depthState, record->serial);
    retire(record->object, record->serial);
    m_pipelines.remove(handle);
}

std::unique_ptr<rhi::CommandList> MetalDevice::createCommandList() {
    return std::make_unique<MetalCommandList>(*this);
}

rhi::Result<void> MetalDevice::commitCommands(MetalCommandList& list, void* drawable) {
    id<MTLCommandBuffer> cb = objc<id<MTLCommandBuffer>>(list.nativeCommandBuffer());
    if (cb == nil) {
        return makeError(rhi::ErrorCode::InvalidState, "command list was not begun");
    }
    list.finishRecording();
    const u32 slot = m_openFrameIndex;
    const u64 serial = drawable != nullptr ? m_serial : ++m_serial;
    [cb addCompletedHandler:^(id<MTLCommandBuffer> completed) {
      if (completed.error != nil) {
          SPES_LOG_ERROR(kLogCategory, "Metal command buffer error: %s",
                         [[completed.error localizedDescription] UTF8String]);
          recordDiagnosticError();
      }
      if (drawable != nil) {
          signalFrameSlot(slot, serial);
      }
    }];
    if (drawable != nullptr) {
        [cb presentDrawable:objc<id<CAMetalDrawable>>(drawable)];
        [cb commit];
        return {};
    }
    // Offscreen submit waits for completion, matching VulkanDevice::submit().
    [cb commit];
    [cb waitUntilCompleted];
    if (cb.error != nil) {
        SPES_LOG_ERROR(kLogCategory, "Metal command buffer error: %s",
                       [[cb.error localizedDescription] UTF8String]);
        recordDiagnosticError();
    }
    m_offscreenCompletedSerial = std::max(m_offscreenCompletedSerial, serial);
    m_completedSerial.store(
        std::min({m_frameCompletionSerial[0], m_frameCompletionSerial[1], m_offscreenCompletedSerial}),
        std::memory_order_release);
    flushDeletions();
    if (list.hasRecordingErrors()) {
        return makeError(rhi::ErrorCode::InvalidArgument,
                         "the command list had recording errors (see the log)");
    }
    if (cb.status != MTLCommandBufferStatusCompleted) {
        return makeError(rhi::ErrorCode::Unknown, "Metal command buffer did not complete");
    }
    return {};
}

void MetalDevice::retireBackbuffer(rhi::TextureHandle handle, void* texture) {
    m_textures.remove(handle);
    retire(texture, std::max<u64>(1, m_serial));
}

rhi::Result<void> MetalDevice::submit(rhi::CommandList& commands) {
    return commitCommands(static_cast<MetalCommandList&>(commands), nullptr);
}

void MetalDevice::waitIdle() {
    NSCondition* condition = objc<NSCondition*>(m_frameCondition);
    if (condition == nil) {
        return;
    }
    [condition lock];
    while (m_frameBusy[0] || m_frameBusy[1]) {
        [condition wait];
    }
    [condition unlock];
    flushDeletions();
}

void MetalDevice::configureSwapchainLayer(MetalSwapchain& swapchain) {
    @autoreleasepool {
        CAMetalLayer* layer = objc<CAMetalLayer*>(swapchain.layer);
        layer.device = objc<id<MTLDevice>>(m_device);
        layer.pixelFormat = MTLPixelFormatBGRA8Unorm_sRGB;
        layer.contentsScale = 1.0;
        layer.displaySyncEnabled = swapchain.vsync ? YES : NO;
        layer.frame = CGRectMake(0.0, 0.0, static_cast<CGFloat>(swapchain.width),
                                 static_cast<CGFloat>(swapchain.height));
        layer.drawableSize =
            CGSizeMake(static_cast<CGFloat>(swapchain.width), static_cast<CGFloat>(swapchain.height));
    }
}

rhi::Result<rhi::SwapchainHandle> MetalDevice::createSwapchain(const rhi::SwapchainDesc& desc) {
    if (desc.window.kind != rhi::NativeWindowKind::Cocoa || desc.window.window == nullptr ||
        desc.width == 0 || desc.height == 0) {
        return makeError(rhi::ErrorCode::InvalidArgument, "Metal needs a Cocoa NSWindow and a non-zero size");
    }
    @autoreleasepool {
        NSWindow* window = (__bridge NSWindow*)desc.window.window;
        NSView* contentView = window.contentView;
        if (contentView == nil) {
            return makeError(rhi::ErrorCode::InvalidArgument, "NSWindow has no contentView");
        }
        CAMetalLayer* layer = [CAMetalLayer layer];
        if (layer == nil) {
            return makeError(rhi::ErrorCode::Unknown, "failed to create CAMetalLayer");
        }
        if (desc.debugName != nullptr) {
            layer.name = @(desc.debugName);
        }
        MetalSwapchain record;
        record.layer = retainObjC(layer);
        record.width = desc.width;
        record.height = desc.height;
        record.format = rhi::Format::BGRA8Srgb;
        record.imageCount = 3;
        record.vsync = desc.vsync;
        configureSwapchainLayer(record);
        contentView.wantsLayer = YES;
        contentView.layer = layer;
        return m_swapchains.add(std::move(record));
    }
}

void MetalDevice::destroySwapchain(rhi::SwapchainHandle handle) {
    MetalSwapchain* record = m_swapchains.get(handle);
    if (record == nullptr || m_frameOpen) {
        return;
    }
    waitIdle();
    CAMetalLayer* layer = objc<CAMetalLayer*>(record->layer);
    if (layer.superlayer == nil && [layer.delegate isKindOfClass:[NSView class]]) {
        ((NSView*)layer.delegate).layer = nil;
    }
    releaseObjC(record->layer);
    m_swapchains.remove(handle);
}

rhi::Result<void> MetalDevice::resizeSwapchain(rhi::SwapchainHandle handle, u32 width, u32 height) {
    MetalSwapchain* record = m_swapchains.get(handle);
    if (record == nullptr) {
        return makeError(rhi::ErrorCode::InvalidArgument, "invalid swapchain handle");
    }
    if (m_frameOpen) {
        return makeError(rhi::ErrorCode::InvalidState, "cannot resize while a frame is open");
    }
    if (width == 0 || height == 0) {
        return makeError(rhi::ErrorCode::OutOfRange, "swapchain size must be non-zero");
    }
    record->width = width;
    record->height = height;
    configureSwapchainLayer(*record);
    return {};
}

rhi::SwapchainInfo MetalDevice::swapchainInfo(rhi::SwapchainHandle handle) const {
    const MetalSwapchain* record = m_swapchains.get(handle);
    if (record == nullptr) {
        return {};
    }
    return {record->width, record->height, record->format, record->imageCount};
}

u32 MetalDevice::frameSlot() const {
    return m_openFrameIndex;
}

rhi::Result<rhi::TextureHandle> MetalDevice::beginFrame(rhi::SwapchainHandle handle) {
    MetalSwapchain* record = m_swapchains.get(handle);
    if (record == nullptr) {
        return makeError(rhi::ErrorCode::InvalidArgument, "invalid swapchain handle");
    }
    if (m_frameOpen) {
        return makeError(rhi::ErrorCode::InvalidState, "a frame is already open");
    }
    @autoreleasepool {
        CAMetalLayer* layer = objc<CAMetalLayer*>(record->layer);
        CGSize size = layer.drawableSize;
        if (size.width < 1.0 || size.height < 1.0 || static_cast<u32>(size.width) != record->width ||
            static_cast<u32>(size.height) != record->height) {
            return makeError(rhi::ErrorCode::OutOfDate, "swapchain drawable size does not match");
        }
        waitForFrameSlot(m_frameIndex);
        flushDeletions();
        id<CAMetalDrawable> drawable = [layer nextDrawable];
        if (drawable == nil) {
            signalFrameSlot(m_frameIndex, m_serial);
            return makeError(rhi::ErrorCode::OutOfDate, "CAMetalLayer returned no drawable");
        }
        ++m_serial;
        MetalTexture backbuffer;
        backbuffer.object = retainObjC(drawable.texture);
        backbuffer.desc.width = record->width;
        backbuffer.desc.height = record->height;
        backbuffer.desc.format = record->format;
        backbuffer.desc.usage = rhi::TextureUsage::RenderTarget | rhi::TextureUsage::CopySource;
        backbuffer.serial = m_serial;
        backbuffer.owned = false;
        m_openDrawable = retainObjC(drawable);
        m_openBackbuffer = m_textures.add(std::move(backbuffer));
        m_openFrameIndex = m_frameIndex;
        m_openSwapchain = handle;
        m_frameOpen = true;
        return m_openBackbuffer;
    }
}

rhi::Result<void> MetalDevice::endFrame(rhi::SwapchainHandle handle, rhi::CommandList& commands) {
    if (!m_frameOpen || m_openSwapchain != handle) {
        return makeError(rhi::ErrorCode::InvalidState, "no matching frame is open");
    }
    void* drawable = m_openDrawable;
    void* backbufferTexture = m_textures.get(m_openBackbuffer)->object;
    const rhi::TextureHandle backbufferHandle = m_openBackbuffer;
    m_openDrawable = nullptr;
    m_openBackbuffer = {};
    m_frameOpen = false;
    const rhi::Result<void> result = commitCommands(static_cast<MetalCommandList&>(commands), drawable);
    retire(drawable, std::max<u64>(1, m_serial));
    retireBackbuffer(backbufferHandle, backbufferTexture);
    m_frameIndex = (m_frameIndex + 1) % 2;
    return result;
}

Result<std::unique_ptr<rhi::Device>> createMetalDevice(const MetalDeviceDesc& desc) {
    if (@available(macOS 10.15, *)) {
        auto device = std::make_unique<MetalDevice>(desc);
        if (!device->initialize()) {
            return makeError(rhi::ErrorCode::Unsupported, "Metal 3 device is not available");
        }
        return std::unique_ptr<rhi::Device>(std::move(device));
    }
    return makeError(rhi::ErrorCode::Unsupported, "Metal requires macOS 10.15 or newer");
}

}  // namespace spes::rhi_metal
