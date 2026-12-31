#ifndef SPES_GAMEPLAY_API_H
#define SPES_GAMEPLAY_API_H

// C-compatible ABI between the host (editor/runtime) and the gameplay shared library.
// No C++ types, name mangling, exceptions or RTTI cross this boundary: only plain C structs,
// function pointers and opaque `void*` world handles. Everything is versioned by
// SPES_GAMEPLAY_ABI_VERSION; the host refuses a module with a different version.
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SPES_GAMEPLAY_ABI_VERSION 1u

// This ABI header must remain valid C, so these cannot be converted to C++ `using` aliases.
typedef struct SpesVec3 {  // NOLINT(modernize-use-using)
    float x, y, z;
} SpesVec3;

typedef struct SpesQuat {  // NOLINT(modernize-use-using)
    float x, y, z, w;
} SpesQuat;

typedef struct SpesTransform {  // NOLINT(modernize-use-using)
    SpesVec3 position;
    SpesQuat rotation;
    SpesVec3 scale;
} SpesTransform;

#define SPES_FIELD_FLOAT 0u
#define SPES_FIELD_UINT32 1u

typedef struct SpesFieldDesc {  // NOLINT(modernize-use-using)
    const char* name;
    uint32_t type;  // SPES_FIELD_FLOAT or SPES_FIELD_UINT32
    uint16_t offset;
} SpesFieldDesc;

typedef struct SpesComponentDesc {  // NOLINT(modernize-use-using)
    const char* name;
    uint32_t version;
    uint32_t sizeBytes;
    uint32_t fieldCount;
    const SpesFieldDesc* fields;
} SpesComponentDesc;

// Host services passed to every gameplay callback. `world` is an opaque context supplied by
// GameplayModule::load (a GameplayHost* in this engine); gameplay passes it back unchanged to every
// call in this table. All functions return 1 on success, 0 on failure (unknown component, invalid
// entity, size mismatch). Component storage is owned by the host, so gameplay must never keep
// pointers to it across callbacks or reloads.
typedef struct SpesHostApi {  // NOLINT(modernize-use-using)
    int (*registerComponent)(void* world, const SpesComponentDesc* desc);
    uint32_t (*entityCount)(void* world);
    uint32_t (*entityIndex)(void* world, uint32_t i);  // i-th live entity's index
    int (*getTransform)(void* world, uint32_t entityIndex, SpesTransform* out);
    int (*setTransform)(void* world, uint32_t entityIndex, const SpesTransform* value);
    int (*addComponent)(void* world, const char* name, uint32_t entityIndex, const void* value,
                        uint32_t sizeBytes);
    int (*getComponent)(void* world, const char* name, uint32_t entityIndex, void* out, uint32_t sizeBytes);
    int (*setComponent)(void* world, const char* name, uint32_t entityIndex, const void* value,
                        uint32_t sizeBytes);
} SpesHostApi;

typedef struct SpesGameplayApi {  // NOLINT(modernize-use-using)
    uint32_t abiVersion;
    int (*registerComponents)(const SpesHostApi* host, void* world);
    int (*onLoad)(const SpesHostApi* host, void* world);
    void (*onUpdate)(const SpesHostApi* host, void* world, float dt);
    void (*onUnload)(const SpesHostApi* host, void* world);
} SpesGameplayApi;

typedef const SpesGameplayApi* (*SpesGameplayApiFn)(void);  // NOLINT(modernize-use-using)

// The only symbol exported by a gameplay module.
#if defined(_WIN32)
#define SPES_GAMEPLAY_EXPORT __declspec(dllexport)
#else
#define SPES_GAMEPLAY_EXPORT __attribute__((visibility("default")))
#endif
SPES_GAMEPLAY_EXPORT const SpesGameplayApi* spes_gameplay_api(void);

#ifdef __cplusplus
}
#endif

#endif  // SPES_GAMEPLAY_API_H
