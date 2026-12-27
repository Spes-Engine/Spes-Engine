// Minimal C++ gameplay module demonstrating hot reload.
//
// Exports only spes_gameplay_api(). All state lives in host-owned components (Spinner) and in the
// host's Transform component; nothing in this module's own static/heap memory survives a reload.
// To see hot reload in action: change kDefaultSpinSpeed, rebuild spes_gameplay, and watch the
// editor's log panel report a reload within ~0.5 s.

#include "spes/runtime/gameplay_api.h"

#include <math.h>

namespace {

constexpr float kBaseSpinSpeed = 0.75f;  // radians per second, stored in the host-owned Spinner component
constexpr float kSpinMultiplier = 1.0f;  // edit and rebuild to hot reload without losing Spinner state

struct Spinner {
    float speed;
};

const SpesFieldDesc kSpinnerFields[] = {{"speed", SPES_FIELD_FLOAT, 0u}};
const SpesComponentDesc kSpinnerDesc = {"Spinner", 1u, sizeof(Spinner), 1u, kSpinnerFields};

float speedFrom(const SpesHostApi* host, void* world, uint32_t entityIndex) {
    Spinner spinner = {kBaseSpinSpeed};
    host->getComponent(world, "Spinner", entityIndex, &spinner, sizeof(spinner));
    return spinner.speed * kSpinMultiplier;
}

int registerComponents(const SpesHostApi* host, void* world) {
    return host->registerComponent(world, &kSpinnerDesc);
}

int onLoad(const SpesHostApi* host, void* world) {
    const uint32_t count = host->entityCount(world);
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t entityIndex = host->entityIndex(world, i);
        Spinner spinner = {0.0f};
        if (!host->getComponent(world, "Spinner", entityIndex, &spinner, sizeof(spinner))) {
            Spinner initial = {kBaseSpinSpeed};
            if (!host->addComponent(world, "Spinner", entityIndex, &initial, sizeof(initial))) {
                return 0;
            }
        }
    }
    return 1;
}

void onUpdate(const SpesHostApi* host, void* world, float dt) {
    const uint32_t count = host->entityCount(world);
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t entityIndex = host->entityIndex(world, i);
        SpesTransform transform;
        if (!host->getTransform(world, entityIndex, &transform)) {
            continue;  // light entities have no Transform
        }
        const float angle = speedFrom(host, world, entityIndex) * dt;
        const float half = angle * 0.5f;
        const SpesQuat spin = {0.0f, sinf(half), 0.0f, cosf(half)};
        const SpesQuat r = transform.rotation;
        // Hamilton product: spin * r (rotate around world +Y after the existing rotation).
        SpesQuat result;
        result.w = spin.w * r.w - spin.x * r.x - spin.y * r.y - spin.z * r.z;
        result.x = spin.w * r.x + spin.x * r.w + spin.y * r.z - spin.z * r.y;
        result.y = spin.w * r.y - spin.x * r.z + spin.y * r.w + spin.z * r.x;
        result.z = spin.w * r.z + spin.x * r.y - spin.y * r.x + spin.z * r.w;
        transform.rotation = result;
        host->setTransform(world, entityIndex, &transform);
    }
}

void onUnload(const SpesHostApi* host, void* world) {
    (void)host;
    (void)world;
}

const SpesGameplayApi kApi = {SPES_GAMEPLAY_ABI_VERSION, &registerComponents, &onLoad, &onUpdate, &onUnload};

}  // namespace

const SpesGameplayApi* spes_gameplay_api(void) {
    return &kApi;
}
