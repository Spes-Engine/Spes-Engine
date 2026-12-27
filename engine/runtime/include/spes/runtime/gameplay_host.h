#pragma once

#include "spes/core/types.h"
#include "spes/runtime/gameplay_api.h"
#include "spes/scene/world.h"

namespace spes::runtime {

// Adapts a host-owned scene::World to the C SpesHostApi passed to gameplay modules.
class GameplayHost {
public:
    explicit GameplayHost(scene::World& world);

    const SpesHostApi& api() const { return m_api; }
    scene::World& world() { return m_world; }

private:
    static int registerComponent(void* context, const SpesComponentDesc* desc);
    static u32 entityCount(void* context);
    static u32 entityIndex(void* context, u32 index);
    static int getTransform(void* context, u32 entityIndex, SpesTransform* out);
    static int setTransform(void* context, u32 entityIndex, const SpesTransform* value);
    static int addComponent(void* context, const char* name, u32 entityIndex, const void* value,
                            u32 sizeBytes);
    static int getComponent(void* context, const char* name, u32 entityIndex, void* out, u32 sizeBytes);
    static int setComponent(void* context, const char* name, u32 entityIndex, const void* value,
                            u32 sizeBytes);

    scene::World& m_world;
    SpesHostApi m_api{};
};

}  // namespace spes::runtime
