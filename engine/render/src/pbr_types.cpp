#include "spes/render/pbr_types.h"

#include <cmath>
#include <cstring>

#include "spes/core/assert.h"

namespace spes::render {

Vec3 tonemapReference(Vec3 hdr, f32 exposureEV, TonemapOperator op) {
    const f32 scale = std::pow(2.0f, exposureEV);
    const Vec3 exposed = max(hdr * scale, Vec3(0.0f, 0.0f, 0.0f));
    if (op == TonemapOperator::Reinhard) {
        return Vec3(exposed.x / (1.0f + exposed.x), exposed.y / (1.0f + exposed.y),
                    exposed.z / (1.0f + exposed.z));
    }
    // Narkowicz ACES fit, clamped to [0, 1] per channel.
    const Vec3 a(exposed.x * (2.51f * exposed.x + 0.03f), exposed.y * (2.51f * exposed.y + 0.03f),
                 exposed.z * (2.51f * exposed.z + 0.03f));
    const Vec3 b(exposed.x * (2.43f * exposed.x + 0.59f) + 0.14f,
                 exposed.y * (2.43f * exposed.y + 0.59f) + 0.14f,
                 exposed.z * (2.43f * exposed.z + 0.59f) + 0.14f);
    return min(max(Vec3(a.x / b.x, a.y / b.y, a.z / b.z), Vec3(0.0f, 0.0f, 0.0f)), Vec3(1.0f, 1.0f, 1.0f));
}

FrameUploadRing::FrameUploadRing(rhi::Device& device, usize slotBytes)
    : m_resource(defaultAllocator()), m_device(device), m_slotBytes(alignUp(slotBytes, 16u)),
      m_slots(&m_resource) {
    SPES_ASSERT(m_slotBytes >= 256, "FrameUploadRing slots must be large enough for FrameConstants");
    m_slots.resize(m_device.framesInFlight());
}

FrameUploadRing::~FrameUploadRing() {
    reset();
}

void FrameUploadRing::beginFrame() {
    m_currentSlot = m_device.frameSlot() % static_cast<u32>(m_slots.size());
    m_slots[m_currentSlot].offset = 0;
}

Result<std::pair<u32, usize>> FrameUploadRing::write(const void* data, usize sizeBytes) {
    SPES_ASSERT(data != nullptr || sizeBytes == 0, "FrameUploadRing::write needs data");
    if (sizeBytes == 0 || sizeBytes > m_slotBytes) {
        return makeError(ErrorCode::InvalidArgument, "FrameUploadRing write exceeds the slot size");
    }
    Slot& slot = m_slots[m_currentSlot];
    const usize alignedSize = alignUp(sizeBytes, 16u);
    if (!ensureSlot(slot, alignedSize)) {
        return makeError(ErrorCode::OutOfMemory, "could not allocate a frame upload buffer");
    }
    SPES_ASSERT(slot.offset + alignedSize <= slot.capacity, "frame upload slot overflow");
    const usize offset = slot.offset;
    if (sizeBytes > 0) {
        std::memcpy(static_cast<u8*>(m_device.mapBuffer(slot.buffer)) + offset, data, sizeBytes);
        m_device.flushBuffer(slot.buffer);
    }
    slot.offset += alignedSize;
    return std::pair<u32, usize>{slot.bindlessIndex, offset};
}

bool FrameUploadRing::ensureSlot(Slot& slot, usize sizeBytes) {
    if (slot.buffer.isValid() && slot.offset + sizeBytes <= slot.capacity) {
        return true;
    }
    if (slot.buffer.isValid()) {
        m_device.destroyBuffer(slot.buffer);
        slot = Slot{};
    }
    const Result<rhi::BufferHandle> buffer = m_device.createBuffer({.size = m_slotBytes,
                                                                    .usage = rhi::BufferUsage::Storage,
                                                                    .memory = rhi::MemoryType::Upload,
                                                                    .debugName = "frame_upload_ring"});
    if (!buffer) {
        return false;
    }
    const u32 index = m_device.bindlessIndex(buffer.value());
    if (index == rhi::kInvalidBindlessIndex) {
        m_device.destroyBuffer(buffer.value());
        return false;
    }
    slot.buffer = buffer.value();
    slot.bindlessIndex = index;
    slot.capacity = m_slotBytes;
    slot.offset = 0;
    return true;
}

void FrameUploadRing::reset() {
    for (Slot& slot : m_slots) {
        if (slot.buffer.isValid()) {
            m_device.destroyBuffer(slot.buffer);
        }
        slot = Slot{};
    }
}

}  // namespace spes::render
