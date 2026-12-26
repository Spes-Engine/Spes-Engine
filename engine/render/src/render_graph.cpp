#include "spes/render/render_graph.h"

#include <atomic>
#include <cstddef>

#include "spes/core/string_util.h"

namespace spes::render {

namespace {

std::atomic<u32> s_nextGraphId{1};

constexpr const char* kInvalidTexture = "invalid or foreign graph texture id";
constexpr const char* kInvalidBuffer = "invalid or foreign graph buffer id";
constexpr const char* kIncompatible = "a pass uses a resource in two incompatible ways";
constexpr const char* kUnwritten = "a pass reads a transient that no earlier pass writes";
constexpr const char* kNotCompiled = "render graph must be compiled before execution";
constexpr const char* kTransientFailed = "failed to allocate a transient texture";

u32 nextGraphId() {
    const u32 id = s_nextGraphId.fetch_add(1);
    return id != 0 ? id : s_nextGraphId.fetch_add(1);
}

u32 nextGeneration(u32& counter) {
    const u32 value = counter++;
    if (counter == 0) {
        counter = 1;
    }
    return value;
}

const char* accessKindName(detail::AccessKind kind) {
    switch (kind) {
    case detail::AccessKind::Read:
        return "read";
    case detail::AccessKind::Write:
        return "write";
    case detail::AccessKind::ReadWrite:
        return "readWrite";
    }
    return "?";
}

const char* cullReasonName(detail::CullReason reason) {
    switch (reason) {
    case detail::CullReason::None:
        return "kept";
    case detail::CullReason::UnusedOutput:
        return "culled: no side effect and no imported output";
    case detail::CullReason::NotNeeded:
        return "culled: output unused by a surviving pass";
    }
    return "culled";
}

bool isRead(detail::AccessKind kind) {
    return kind == detail::AccessKind::Read || kind == detail::AccessKind::ReadWrite;
}

bool isWrite(detail::AccessKind kind) {
    return kind == detail::AccessKind::Write || kind == detail::AccessKind::ReadWrite;
}

bool sameDescription(const rhi::TextureDesc& a, const rhi::TextureDesc& b) {
    return a.width == b.width && a.height == b.height && a.mipLevels == b.mipLevels && a.format == b.format &&
           a.usage == b.usage;
}

template <typename... Args> void appendFormat(std::pmr::string& out, const char* format, Args... args) {
    char buffer[192];
    const usize written = formatInto(buffer, sizeof(buffer), format, args...);
    out.append(buffer, written);
}

}  // namespace

// ---- PassBuilder -------------------------------------------------------------------------------------

void PassBuilder::recordTexture(GraphTexture resource, detail::AccessKind kind, rhi::ResourceState state) {
    u32 index = 0;
    if (!m_graph->resolveTexture(resource, index)) {
        m_pass->error = RenderGraph::validationError(kInvalidTexture);
        return;
    }
    m_graph->addAccess(*m_pass, detail::ResourceKind::Texture, index, kind, state);
    m_pass->accesses.back().texture = resource;
}

void PassBuilder::recordBuffer(GraphBuffer resource, detail::AccessKind kind, rhi::ResourceState state) {
    u32 index = 0;
    if (!m_graph->resolveBuffer(resource, index)) {
        m_pass->error = RenderGraph::validationError(kInvalidBuffer);
        return;
    }
    m_graph->addAccess(*m_pass, detail::ResourceKind::Buffer, index, kind, state);
    m_pass->accesses.back().buffer = resource;
}

void PassBuilder::read(GraphTexture resource, rhi::ResourceState state) {
    recordTexture(resource, detail::AccessKind::Read, state);
}

void PassBuilder::write(GraphTexture resource, rhi::ResourceState state) {
    recordTexture(resource, detail::AccessKind::Write, state);
}

void PassBuilder::readWrite(GraphTexture resource, rhi::ResourceState state) {
    recordTexture(resource, detail::AccessKind::ReadWrite, state);
}

void PassBuilder::read(GraphBuffer resource, rhi::ResourceState state) {
    recordBuffer(resource, detail::AccessKind::Read, state);
}

void PassBuilder::write(GraphBuffer resource, rhi::ResourceState state) {
    recordBuffer(resource, detail::AccessKind::Write, state);
}

void PassBuilder::readWrite(GraphBuffer resource, rhi::ResourceState state) {
    recordBuffer(resource, detail::AccessKind::ReadWrite, state);
}

void PassBuilder::markSideEffect() {
    m_pass->sideEffect = true;
}

// ---- PassContext --------------------------------------------------------------------------------------

rhi::TextureHandle PassContext::texture(GraphTexture resource) const {
    return m_graph->textureHandle(resource);
}

rhi::BufferHandle PassContext::buffer(GraphBuffer resource) const {
    return m_graph->bufferHandle(resource);
}

// ---- RenderGraph --------------------------------------------------------------------------------------

RenderGraph::RenderGraph(rhi::Device& device, Allocator& allocator, usize frameArenaCapacity)
    : m_allocator(allocator), m_device(&device), m_ownerId(nextGraphId()), m_persistentResource(allocator),
      m_frameArena(allocator, frameArenaCapacity), m_frameResource(m_frameArena) {}

RenderGraph::RenderGraph(Allocator& allocator, usize frameArenaCapacity)
    : m_allocator(allocator), m_ownerId(nextGraphId()), m_persistentResource(allocator),
      m_frameArena(allocator, frameArenaCapacity), m_frameResource(m_frameArena) {}

RenderGraph::~RenderGraph() {
    m_passes.clear();
    if (m_device != nullptr) {
        for (detail::PoolEntry& entry : m_pool) {
            m_device->destroyTexture(entry.handle);
        }
    }
}

void RenderGraph::beginFrame() {
    // Clear pass records first: their arena-backed callbacks must run their destructors before the
    // arena's memory is reclaimed.
    m_passes.clear();
    m_textureSlots.clear();
    m_bufferSlots.clear();
    m_assignments.clear();
    m_frameArena.reset();
    m_compiled = false;

    ++m_frameIndex;
    trimPool();
}

GraphTexture RenderGraph::importTexture(std::string_view name, rhi::TextureHandle handle,
                                        rhi::ResourceState finalState) {
    m_compiled = false;
    const u32 index = static_cast<u32>(m_textureSlots.size());
    m_textureSlots.emplace_back(&m_frameResource);
    detail::TextureSlot& slot = m_textureSlots.back();
    slot.name.assign(name.data(), name.size());
    slot.origin = detail::ResourceOrigin::Imported;
    slot.handle = handle;
    slot.finalState = finalState;
    slot.generation = nextGeneration(m_nextTextureGeneration);
    return GraphTexture{m_ownerId, index, slot.generation};
}

GraphBuffer RenderGraph::importBuffer(std::string_view name, rhi::BufferHandle handle,
                                      rhi::ResourceState finalState) {
    m_compiled = false;
    const u32 index = static_cast<u32>(m_bufferSlots.size());
    m_bufferSlots.emplace_back(&m_frameResource);
    detail::BufferSlot& slot = m_bufferSlots.back();
    slot.name.assign(name.data(), name.size());
    slot.handle = handle;
    slot.finalState = finalState;
    slot.generation = nextGeneration(m_nextBufferGeneration);
    return GraphBuffer{m_ownerId, index, slot.generation};
}

GraphTexture RenderGraph::createTexture(std::string_view name, const rhi::TextureDesc& desc) {
    m_compiled = false;
    const u32 index = static_cast<u32>(m_textureSlots.size());
    m_textureSlots.emplace_back(&m_frameResource);
    detail::TextureSlot& slot = m_textureSlots.back();
    slot.name.assign(name.data(), name.size());
    slot.origin = detail::ResourceOrigin::Transient;
    slot.desc = desc;
    slot.desc.debugName = nullptr;  // the caller's name may not outlive this frame
    slot.generation = nextGeneration(m_nextTextureGeneration);
    return GraphTexture{m_ownerId, index, slot.generation};
}

Error RenderGraph::validationError(const char* message) {
    return makeError(ErrorCode::InvalidArgument, message);
}

bool RenderGraph::resolveTexture(GraphTexture id, u32& index) const {
    if (id.owner != m_ownerId || id.generation == 0 || id.index >= m_textureSlots.size()) {
        return false;
    }
    const detail::TextureSlot& slot = m_textureSlots[id.index];
    if (slot.generation != id.generation) {
        return false;
    }
    index = id.index;
    return true;
}

bool RenderGraph::resolveBuffer(GraphBuffer id, u32& index) const {
    if (id.owner != m_ownerId || id.generation == 0 || id.index >= m_bufferSlots.size()) {
        return false;
    }
    const detail::BufferSlot& slot = m_bufferSlots[id.index];
    if (slot.generation != id.generation) {
        return false;
    }
    index = id.index;
    return true;
}

void RenderGraph::addAccess(detail::PassRecord& pass, detail::ResourceKind kind, u32 index,
                            detail::AccessKind access, rhi::ResourceState state) {
    detail::Access record;
    record.resourceKind = kind;
    record.resourceIndex = index;
    record.kind = access;
    record.state = state;
    pass.accesses.push_back(record);
}

Result<void> RenderGraph::compile() {
    if (m_compiled) {
        return {};
    }

    for (detail::PassRecord& pass : m_passes) {
        pass.accesses.clear();
        pass.error = Error{};
        pass.sideEffect = false;
        pass.culled = false;
        pass.cullReason = detail::CullReason::None;
        pass.setupInvoked = false;
    }

    for (detail::PassRecord& pass : m_passes) {
        PassBuilder builder(*this, pass);
        pass.setup(builder);
        pass.setupInvoked = true;
        if (pass.error.message[0] != '\0') {
            return pass.error;
        }
    }

    // A resource cannot be both plain-read and written in the same pass at different states; use
    // readWrite() when a pass needs both.
    for (detail::PassRecord& pass : m_passes) {
        for (usize i = 0; i < pass.accesses.size(); ++i) {
            for (usize j = i + 1; j < pass.accesses.size(); ++j) {
                const detail::Access& a = pass.accesses[i];
                const detail::Access& b = pass.accesses[j];
                if (a.resourceKind != b.resourceKind || a.resourceIndex != b.resourceIndex) {
                    continue;
                }
                if (a.state != b.state ||
                    ((a.kind == detail::AccessKind::Read && b.kind == detail::AccessKind::Write) ||
                     (a.kind == detail::AccessKind::Write && b.kind == detail::AccessKind::Read))) {
                    return validationError(kIncompatible);
                }
            }
        }
    }

    // Declaration order is the execution order in v1: a transient must be written by an earlier
    // pass before any pass can read it.
    for (usize passIndex = 0; passIndex < m_passes.size(); ++passIndex) {
        const detail::PassRecord& pass = m_passes[passIndex];
        for (const detail::Access& access : pass.accesses) {
            if (access.resourceKind != detail::ResourceKind::Texture || !isRead(access.kind)) {
                continue;
            }
            if (access.kind == detail::AccessKind::ReadWrite) {
                // A readWrite access declares its own write within this pass (for example the
                // multi-step bloom chain), so it does not need an earlier producer pass.
                continue;
            }
            const detail::TextureSlot& slot = m_textureSlots[access.resourceIndex];
            if (slot.origin != detail::ResourceOrigin::Transient) {
                continue;
            }
            bool writtenEarlier = false;
            for (usize earlier = 0; earlier < passIndex && !writtenEarlier; ++earlier) {
                for (const detail::Access& producer : m_passes[earlier].accesses) {
                    if (producer.resourceKind == detail::ResourceKind::Texture &&
                        producer.resourceIndex == access.resourceIndex && isWrite(producer.kind)) {
                        writtenEarlier = true;
                        break;
                    }
                }
            }
            if (!writtenEarlier) {
                return validationError(kUnwritten);
            }
        }
    }

    // Initial survivors: side effects and writes to caller-owned resources. Then walk backwards;
    // a surviving reader makes earlier writers survive too.
    std::pmr::vector<u8> neededTextures(m_textureSlots.size(), 0, &m_frameResource);
    std::pmr::vector<u8> neededBuffers(m_bufferSlots.size(), 0, &m_frameResource);
    for (detail::PassRecord& pass : m_passes) {
        bool survives = pass.sideEffect;
        for (const detail::Access& access : pass.accesses) {
            if (!isWrite(access.kind)) {
                continue;
            }
            const bool imported =
                access.resourceKind == detail::ResourceKind::Buffer ||
                m_textureSlots[access.resourceIndex].origin == detail::ResourceOrigin::Imported;
            if (imported) {
                survives = true;
            }
        }
        if (!survives) {
            pass.culled = true;
            pass.cullReason = detail::CullReason::UnusedOutput;
        }
    }

    for (usize i = m_passes.size(); i-- > 0;) {
        if (!m_passes[i].culled) {
            markReadsNeeded(m_passes[i], neededTextures, neededBuffers);
        }
    }
    for (usize i = m_passes.size(); i-- > 0;) {
        detail::PassRecord& pass = m_passes[i];
        if (!pass.culled) {
            continue;
        }
        bool needed = false;
        for (const detail::Access& access : pass.accesses) {
            if (!isWrite(access.kind)) {
                continue;
            }
            const bool marked = access.resourceKind == detail::ResourceKind::Texture
                                    ? neededTextures[access.resourceIndex] != 0
                                    : neededBuffers[access.resourceIndex] != 0;
            if (marked) {
                needed = true;
                break;
            }
        }
        if (needed) {
            pass.culled = false;
            pass.cullReason = detail::CullReason::None;
            markReadsNeeded(pass, neededTextures, neededBuffers);
        } else {
            pass.cullReason = detail::CullReason::NotNeeded;
        }
    }

    for (detail::TextureSlot& slot : m_textureSlots) {
        slot.firstPass = detail::kNoPass;
        slot.lastPass = 0;
        slot.usedBySurvivingPass = false;
    }
    for (detail::BufferSlot& slot : m_bufferSlots) {
        slot.firstPass = detail::kNoPass;
        slot.lastPass = 0;
    }
    for (usize passIndex = 0; passIndex < m_passes.size(); ++passIndex) {
        const detail::PassRecord& pass = m_passes[passIndex];
        if (pass.culled) {
            continue;
        }
        for (const detail::Access& access : pass.accesses) {
            if (access.resourceKind == detail::ResourceKind::Texture) {
                detail::TextureSlot& slot = m_textureSlots[access.resourceIndex];
                slot.firstPass =
                    slot.firstPass == detail::kNoPass ? static_cast<u32>(passIndex) : slot.firstPass;
                slot.lastPass = static_cast<u32>(passIndex);
                slot.usedBySurvivingPass =
                    slot.usedBySurvivingPass || slot.origin == detail::ResourceOrigin::Transient;
            } else {
                detail::BufferSlot& slot = m_bufferSlots[access.resourceIndex];
                slot.firstPass =
                    slot.firstPass == detail::kNoPass ? static_cast<u32>(passIndex) : slot.firstPass;
                slot.lastPass = static_cast<u32>(passIndex);
            }
        }
    }

    m_compiled = true;
    return {};
}

void RenderGraph::markReadsNeeded(const detail::PassRecord& pass, std::pmr::vector<u8>& textures,
                                  std::pmr::vector<u8>& buffers) const {
    for (const detail::Access& access : pass.accesses) {
        if (!isRead(access.kind)) {
            continue;
        }
        if (access.resourceKind == detail::ResourceKind::Texture) {
            textures[access.resourceIndex] = 1;
        } else {
            buffers[access.resourceIndex] = 1;
        }
    }
}

void RenderGraph::trimPool() {
    for (detail::PoolEntry& entry : m_pool) {
        entry.assignedThisFrame = false;
    }
    for (usize i = 0; i < m_pool.size();) {
        detail::PoolEntry& entry = m_pool[i];
        const u32 unusedFrames = m_frameIndex - entry.lastUsedFrame;
        if (unusedFrames < kPoolRetentionFrames) {
            ++i;
            continue;
        }
        if (m_device != nullptr) {
            m_device->destroyTexture(entry.handle);
        }
        m_pool.erase(m_pool.begin() + static_cast<std::ptrdiff_t>(i));
    }
}

Result<void> RenderGraph::acquireTransients() {
    m_assignments.resize(m_textureSlots.size());
    for (detail::PoolEntry& entry : m_pool) {
        entry.assignedThisFrame = false;
    }

    for (usize slotIndex = 0; slotIndex < m_textureSlots.size(); ++slotIndex) {
        const detail::TextureSlot& slot = m_textureSlots[slotIndex];
        if (slot.origin != detail::ResourceOrigin::Transient || !slot.usedBySurvivingPass) {
            continue;
        }

        detail::PoolEntry* chosen = nullptr;
        // Two transients with the same description can share a texture when their lifetimes do
        // not overlap. An entry assigned to an earlier transient is reusable once its last pass
        // has finished.
        for (detail::PoolEntry& entry : m_pool) {
            if (entry.assignedThisFrame && sameDescription(entry.desc, slot.desc) &&
                entry.assignedLastPass < slot.firstPass) {
                chosen = &entry;
                break;
            }
        }
        if (chosen == nullptr) {
            for (detail::PoolEntry& entry : m_pool) {
                if (!entry.assignedThisFrame && sameDescription(entry.desc, slot.desc)) {
                    chosen = &entry;
                    break;
                }
            }
        }
        if (chosen == nullptr) {
            detail::PoolEntry entry;
            entry.desc = slot.desc;
            entry.desc.debugName = nullptr;
            entry.lastUsedFrame = m_frameIndex;
            if (m_device != nullptr) {
                Result<rhi::TextureHandle> created = m_device->createTexture(entry.desc);
                if (!created) {
                    return validationError(kTransientFailed);
                }
                entry.handle = created.value();
            } else {
                entry.handle = rhi::TextureHandle{++m_syntheticTextureIndex, 1};
            }
            m_pool.push_back(entry);
            chosen = &m_pool.back();
        }

        chosen->assignedThisFrame = true;
        chosen->assignedLastPass = slot.lastPass;
        chosen->lastUsedFrame = m_frameIndex;
        m_assignments[slotIndex].handle = chosen->handle;
    }
    return {};
}

Result<void> RenderGraph::execute(rhi::CommandList& commands) {
    if (!m_compiled) {
        return validationError(kNotCompiled);
    }
    Result<void> acquired = acquireTransients();
    if (!acquired) {
        return acquired.error();
    }

    for (detail::PassRecord& pass : m_passes) {
        if (pass.culled) {
            continue;
        }
        for (usize i = 0; i < pass.accesses.size(); ++i) {
            const detail::Access& access = pass.accesses[i];
            bool duplicate = false;
            for (usize j = 0; j < i && !duplicate; ++j) {
                const detail::Access& earlier = pass.accesses[j];
                duplicate = earlier.resourceKind == access.resourceKind &&
                            earlier.resourceIndex == access.resourceIndex && earlier.state == access.state;
            }
            if (duplicate) {
                continue;
            }
            if (access.resourceKind == detail::ResourceKind::Texture) {
                commands.transition(textureHandle(access.texture), access.state);
            } else {
                commands.transition(bufferHandle(access.buffer), access.state);
            }
        }

        PassContext context(*this, commands);
        pass.execute(context);
    }

    // Imported resources return to the state the caller asked for. endFrame() then moves a
    // backbuffer to Present itself.
    for (const detail::TextureSlot& slot : m_textureSlots) {
        if (slot.origin == detail::ResourceOrigin::Imported &&
            slot.finalState != rhi::ResourceState::Undefined) {
            commands.transition(slot.handle, slot.finalState);
        }
    }
    for (const detail::BufferSlot& slot : m_bufferSlots) {
        if (slot.finalState != rhi::ResourceState::Undefined) {
            commands.transition(slot.handle, slot.finalState);
        }
    }
    return {};
}

rhi::TextureHandle RenderGraph::textureHandle(GraphTexture id) const {
    u32 index = 0;
    if (!resolveTexture(id, index)) {
        return {};
    }
    const detail::TextureSlot& slot = m_textureSlots[index];
    if (slot.origin == detail::ResourceOrigin::Imported) {
        return slot.handle;
    }
    return m_assignments[index].handle;
}

rhi::BufferHandle RenderGraph::bufferHandle(GraphBuffer id) const {
    u32 index = 0;
    if (!resolveBuffer(id, index)) {
        return {};
    }
    return m_bufferSlots[index].handle;
}

std::pmr::string RenderGraph::dump() const {
    std::pmr::string out("", std::pmr::polymorphic_allocator<char>(&m_persistentResource));
    usize culled = 0;
    for (const detail::PassRecord& pass : m_passes) {
        if (pass.culled) {
            ++culled;
        }
    }
    appendFormat(out,
                 "RenderGraph frame %u: %zu passes (%zu culled), %zu textures, %zu buffers, "
                 "%zu pooled textures\n",
                 m_frameIndex, m_passes.size(), culled, m_textureSlots.size(), m_bufferSlots.size(),
                 m_pool.size());

    out += "Resources:\n";
    for (usize i = 0; i < m_textureSlots.size(); ++i) {
        const detail::TextureSlot& slot = m_textureSlots[i];
        if (slot.origin == detail::ResourceOrigin::Imported) {
            appendFormat(out, "  texture[%zu] \"%s\" imported final=%s\n", i, slot.name.c_str(),
                         rhi::resourceStateName(slot.finalState));
        } else if (slot.usedBySurvivingPass) {
            appendFormat(out, "  texture[%zu] \"%s\" transient %ux%u %s lifetime=passes[%u,%u]\n", i,
                         slot.name.c_str(), slot.desc.width, slot.desc.height,
                         rhi::formatName(slot.desc.format), slot.firstPass, slot.lastPass);
        } else {
            appendFormat(out, "  texture[%zu] \"%s\" transient unused\n", i, slot.name.c_str());
        }
    }
    for (usize i = 0; i < m_bufferSlots.size(); ++i) {
        const detail::BufferSlot& slot = m_bufferSlots[i];
        appendFormat(out, "  buffer[%zu] \"%s\" imported final=%s\n", i, slot.name.c_str(),
                     rhi::resourceStateName(slot.finalState));
    }

    out += "Passes:\n";
    for (usize i = 0; i < m_passes.size(); ++i) {
        const detail::PassRecord& pass = m_passes[i];
        appendFormat(out, "  pass[%zu] \"%s\" %s\n", i, pass.name.c_str(), cullReasonName(pass.cullReason));
        for (const detail::Access& access : pass.accesses) {
            const char* name = access.resourceKind == detail::ResourceKind::Texture
                                   ? m_textureSlots[access.resourceIndex].name.c_str()
                                   : m_bufferSlots[access.resourceIndex].name.c_str();
            appendFormat(out, "    %s %s %s\n", accessKindName(access.kind),
                         access.resourceKind == detail::ResourceKind::Texture ? "texture" : "buffer", name);
            appendFormat(out, "      transition -> %s\n", rhi::resourceStateName(access.state));
        }
    }

    out += "Final transitions:\n";
    for (const detail::TextureSlot& slot : m_textureSlots) {
        if (slot.origin == detail::ResourceOrigin::Imported) {
            appendFormat(out, "  %s -> %s\n", slot.name.c_str(), rhi::resourceStateName(slot.finalState));
        }
    }
    for (const detail::BufferSlot& slot : m_bufferSlots) {
        appendFormat(out, "  %s -> %s\n", slot.name.c_str(), rhi::resourceStateName(slot.finalState));
    }
    return out;
}

}  // namespace spes::render
