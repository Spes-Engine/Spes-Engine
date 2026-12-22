#pragma once

#include <memory_resource>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "spes/core/memory.h"
#include "spes/core/memory_resource.h"
#include "spes/core/result.h"
#include "spes/core/types.h"
#include "spes/render/arena_function.h"
#include "spes/rhi/device.h"
#include "spes/rhi/types.h"

namespace spes::render {

class PassBuilder;
class PassContext;
class RenderGraph;

// Typed, generational ids for resources declared in a RenderGraph. Ids carry the graph that owns
// them, so an id from another graph (or from a previous frame) is rejected rather than silently
// indexing the wrong slot.
struct GraphTexture {
    u32 owner = 0;
    u32 index = 0;
    u32 generation = 0;

    constexpr bool valid() const { return owner != 0 && generation != 0; }
    constexpr bool operator==(const GraphTexture&) const = default;
};

struct GraphBuffer {
    u32 owner = 0;
    u32 index = 0;
    u32 generation = 0;

    constexpr bool valid() const { return owner != 0 && generation != 0; }
    constexpr bool operator==(const GraphBuffer&) const = default;
};

namespace detail {

inline constexpr u32 kNoPass = 0xFFFFFFFFu;

enum class ResourceKind : u8 { Texture, Buffer };
enum class ResourceOrigin : u8 { Imported, Transient };
enum class AccessKind : u8 { Read, Write, ReadWrite };
enum class CullReason : u8 { None, UnusedOutput, NotNeeded };

struct Access {
    ResourceKind resourceKind = ResourceKind::Texture;
    u32 resourceIndex = 0;
    AccessKind kind = AccessKind::Read;
    rhi::ResourceState state = rhi::ResourceState::ShaderRead;
    GraphTexture texture;
    GraphBuffer buffer;
};

struct PassRecord {
    explicit PassRecord(std::pmr::memory_resource* resource) : name(resource), accesses(resource) {}

    std::pmr::string name;
    ArenaFunction<void(PassBuilder&)> setup;
    ArenaFunction<void(PassContext&)> execute;
    std::pmr::vector<Access> accesses;
    bool sideEffect = false;
    bool setupInvoked = false;
    bool culled = false;
    CullReason cullReason = CullReason::None;
    Error error{};
};

struct TextureSlot {
    explicit TextureSlot(std::pmr::memory_resource* resource) : name(resource) {}

    std::pmr::string name;
    ResourceOrigin origin = ResourceOrigin::Transient;
    rhi::TextureHandle handle;
    rhi::TextureDesc desc;
    rhi::ResourceState finalState = rhi::ResourceState::Undefined;
    u32 firstPass = kNoPass;
    u32 lastPass = 0;
    bool usedBySurvivingPass = false;
    u32 generation = 0;
};

struct BufferSlot {
    explicit BufferSlot(std::pmr::memory_resource* resource) : name(resource) {}

    std::pmr::string name;
    rhi::BufferHandle handle;
    rhi::ResourceState finalState = rhi::ResourceState::Undefined;
    u32 firstPass = kNoPass;
    u32 lastPass = 0;
    u32 generation = 0;
};

struct PoolEntry {
    rhi::TextureHandle handle;
    rhi::TextureDesc desc;
    u32 lastUsedFrame = 0;
    bool assignedThisFrame = false;
    u32 assignedLastPass = 0;
};

struct TransientAssignment {
    rhi::TextureHandle handle;
};

}  // namespace detail

// Setup callback interface. Accesses are recorded while compile() runs the setup callback; the
// graph validates them and emits the resulting transitions during execute().
class PassBuilder {
public:
    // Defaults: reads use ShaderRead, texture writes use RenderTarget. Depth passes must pass
    // DepthWrite or DepthRead explicitly.
    void read(GraphTexture resource, rhi::ResourceState state = rhi::ResourceState::ShaderRead);
    void write(GraphTexture resource, rhi::ResourceState state = rhi::ResourceState::RenderTarget);
    void readWrite(GraphTexture resource, rhi::ResourceState state = rhi::ResourceState::ShaderRead);

    // Buffers have no RenderTarget state; pass CopyDest/ShaderWrite explicitly where needed.
    void read(GraphBuffer resource, rhi::ResourceState state = rhi::ResourceState::ShaderRead);
    void write(GraphBuffer resource, rhi::ResourceState state = rhi::ResourceState::ShaderWrite);
    void readWrite(GraphBuffer resource, rhi::ResourceState state = rhi::ResourceState::ShaderWrite);

    // Marks a pass that must never be culled, even when none of its outputs are read.
    void markSideEffect();

private:
    friend class RenderGraph;

    PassBuilder(RenderGraph& graph, detail::PassRecord& pass) : m_graph(&graph), m_pass(&pass) {}

    void recordTexture(GraphTexture resource, detail::AccessKind kind, rhi::ResourceState state);
    void recordBuffer(GraphBuffer resource, detail::AccessKind kind, rhi::ResourceState state);

    RenderGraph* m_graph = nullptr;
    detail::PassRecord* m_pass = nullptr;
};

// Pass execution interface. The graph has already emitted the transitions for the declared
// accesses; execute callbacks issue their own rendering/copy commands.
class PassContext {
public:
    rhi::CommandList& commands;

    rhi::TextureHandle texture(GraphTexture resource) const;
    rhi::BufferHandle buffer(GraphBuffer resource) const;

private:
    friend class RenderGraph;

    PassContext(RenderGraph& graph, rhi::CommandList& commandList) : commands(commandList), m_graph(&graph) {}

    RenderGraph* m_graph = nullptr;
};

// A small, single-threaded render graph. Typical frame:
//
//     graph.beginFrame();
//     GraphTexture backbuffer = graph.importTexture("backbuffer", bb, ResourceState::RenderTarget);
//     graph.addPass("triangle",
//         [&](PassBuilder& pass) { pass.write(backbuffer); },
//         [&](PassContext& context) { /* render into context.texture(backbuffer) */ });
//     Result<void> compiled = graph.compile();
//     graph.execute(commands);
//
// Pass records and closures live in a per-frame arena reset by beginFrame(). The transient texture
// pool outlives frames and trims entries after kPoolRetentionFrames unused frames. Allocators are
// borrowed: the allocator and (when present) the device must outlive the graph.
class RenderGraph {
public:
    static constexpr u32 kPoolRetentionFrames = 3;
    static constexpr usize kDefaultFrameArenaBytes = 1u << 20;

    // Normal construction. The device creates/destroys pooled transient textures.
    explicit RenderGraph(rhi::Device& device, Allocator& allocator = defaultAllocator(),
                         usize frameArenaCapacity = kDefaultFrameArenaBytes);

    // Headless construction for compile/transition tests and tools. Transient textures receive
    // synthetic handles and are pooled/tracked, but no GPU textures are created.
    explicit RenderGraph(Allocator& allocator = defaultAllocator(),
                         usize frameArenaCapacity = kDefaultFrameArenaBytes);

    ~RenderGraph();

    RenderGraph(const RenderGraph&) = delete;
    RenderGraph& operator=(const RenderGraph&) = delete;

    void beginFrame();

    GraphTexture importTexture(std::string_view name, rhi::TextureHandle handle,
                               rhi::ResourceState finalState);
    GraphBuffer importBuffer(std::string_view name, rhi::BufferHandle handle, rhi::ResourceState finalState);
    GraphTexture createTexture(std::string_view name, const rhi::TextureDesc& desc);

    template <typename Setup, typename Execute>
    void addPass(std::string_view name, Setup&& setup, Execute&& execute) {
        m_compiled = false;
        m_passes.emplace_back(&m_frameResource);
        detail::PassRecord& pass = m_passes.back();
        pass.name.assign(name.data(), name.size());
        pass.setup = ArenaFunction<void(PassBuilder&)>(m_frameArena, std::forward<Setup>(setup));
        pass.execute = ArenaFunction<void(PassContext&)>(m_frameArena, std::forward<Execute>(execute));
    }

    Result<void> compile();
    Result<void> execute(rhi::CommandList& commands);

    // Readable debug description of resources, pass order, cull reasons, lifetimes and transitions.
    std::pmr::string dump() const;

    usize poolEntryCount() const { return m_pool.size(); }
    u32 frameIndex() const { return m_frameIndex; }
    bool headless() const { return m_device == nullptr; }

private:
    friend class PassBuilder;
    friend class PassContext;

    static Error validationError(const char* message);

    bool resolveTexture(GraphTexture id, u32& index) const;
    bool resolveBuffer(GraphBuffer id, u32& index) const;
    void addAccess(detail::PassRecord& pass, detail::ResourceKind kind, u32 index, detail::AccessKind access,
                   rhi::ResourceState state);

    rhi::TextureHandle textureHandle(GraphTexture id) const;
    rhi::BufferHandle bufferHandle(GraphBuffer id) const;

    Result<void> acquireTransients();
    void trimPool();
    void markReadsNeeded(const detail::PassRecord& pass, std::pmr::vector<u8>& textures,
                         std::pmr::vector<u8>& buffers) const;

    Allocator& m_allocator;
    rhi::Device* m_device = nullptr;
    u32 m_ownerId = 0;
    u32 m_frameIndex = 0;
    u32 m_nextTextureGeneration = 1;
    u32 m_nextBufferGeneration = 1;
    u32 m_syntheticTextureIndex = 0;
    bool m_compiled = false;

    mutable AllocatorResource m_persistentResource;
    LinearAllocator m_frameArena;
    AllocatorResource m_frameResource;

    // These containers outlive a frame arena reset, so they use ordinary storage. Arena-backed
    // allocations (slot names, pass records, closures) are recreated from scratch every frame.
    std::vector<detail::PoolEntry> m_pool;
    std::vector<detail::TextureSlot> m_textureSlots;
    std::vector<detail::BufferSlot> m_bufferSlots;
    std::vector<detail::PassRecord> m_passes;
    std::vector<detail::TransientAssignment> m_assignments;
};

}  // namespace spes::render
