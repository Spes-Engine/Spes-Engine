#include "spes/runtime/gameplay_api.h"

#ifndef SPES_TEST_GAMEPLAY_DELTA
#define SPES_TEST_GAMEPLAY_DELTA 1.0f
#endif
#ifndef SPES_TEST_GAMEPLAY_ABI
#define SPES_TEST_GAMEPLAY_ABI SPES_GAMEPLAY_ABI_VERSION
#endif

// Plain C struct registered as a dynamic host-owned component. No pointers cross the ABI.
struct TestCounter {
    float value;
};

static const SpesFieldDesc kCounterFields[] = {{"value", SPES_FIELD_FLOAT, 0u}};
static const SpesComponentDesc kCounterDesc = {"TestCounter", 1u, sizeof(TestCounter), 1u, kCounterFields};

static int registerComponents(const SpesHostApi* host, void* world) {
    return host->registerComponent(world, &kCounterDesc);
}

static int onLoad(const SpesHostApi* host, void* world) {
    const uint32_t count = host->entityCount(world);
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t entityIndex = host->entityIndex(world, i);
        TestCounter counter = {0.0f};
        if (!host->getComponent(world, "TestCounter", entityIndex, &counter, sizeof(counter))) {
            host->addComponent(world, "TestCounter", entityIndex, &counter, sizeof(counter));
        }
    }
    return 1;
}

static void onUpdate(const SpesHostApi* host, void* world, float dt) {
    const uint32_t count = host->entityCount(world);
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t entityIndex = host->entityIndex(world, i);
        TestCounter counter = {0.0f};
        if (host->getComponent(world, "TestCounter", entityIndex, &counter, sizeof(counter))) {
            counter.value += SPES_TEST_GAMEPLAY_DELTA * dt;
            host->setComponent(world, "TestCounter", entityIndex, &counter, sizeof(counter));
        }
    }
}

static void onUnload(const SpesHostApi* host, void* world) {
    (void)host;
    (void)world;
}

static const SpesGameplayApi kApi = {SPES_TEST_GAMEPLAY_ABI, &registerComponents, &onLoad, &onUpdate,
                                     &onUnload};

const SpesGameplayApi* spes_gameplay_api(void) {
    return &kApi;
}
