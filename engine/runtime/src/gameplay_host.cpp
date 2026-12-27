#include "spes/runtime/gameplay_host.h"

#include "spes/scene/entity.h"

namespace spes::runtime {

namespace {

GameplayHost* asHost(void* context) {
    return static_cast<GameplayHost*>(context);
}

scene::Entity findEntity(scene::World& world, u32 entityIndex) {
    return world.entities().fromIndex(entityIndex);
}

}  // namespace

GameplayHost::GameplayHost(scene::World& world) : m_world(world) {
    m_api = SpesHostApi{.registerComponent = &GameplayHost::registerComponent,
                        .entityCount = &GameplayHost::entityCount,
                        .entityIndex = &GameplayHost::entityIndex,
                        .getTransform = &GameplayHost::getTransform,
                        .setTransform = &GameplayHost::setTransform,
                        .addComponent = &GameplayHost::addComponent,
                        .getComponent = &GameplayHost::getComponent,
                        .setComponent = &GameplayHost::setComponent};
}

int GameplayHost::registerComponent(void* context, const SpesComponentDesc* desc) {
    if (desc == nullptr || desc->name == nullptr || desc->fields == nullptr) {
        return 0;
    }
    scene::World& world = asHost(context)->m_world;
    std::vector<scene::ComponentField> fields;
    fields.reserve(desc->fieldCount);
    for (u32 i = 0; i < desc->fieldCount; ++i) {
        const SpesFieldDesc& field = desc->fields[i];
        if (field.name == nullptr || (field.type != SPES_FIELD_FLOAT && field.type != SPES_FIELD_UINT32)) {
            return 0;
        }
        fields.push_back(scene::ComponentField{
            .name = field.name,
            .type = field.type == SPES_FIELD_FLOAT ? scene::FieldType::Float : scene::FieldType::UInt32,
            .offset = field.offset});
    }
    const scene::DynamicComponentDesc sceneDesc{
        .name = desc->name, .version = desc->version, .sizeBytes = desc->sizeBytes, .fields = fields};
    return world.registerDynamicComponent(sceneDesc) != scene::kInvalidComponentId ? 1 : 0;
}

u32 GameplayHost::entityCount(void* context) {
    return asHost(context)->m_world.entities().aliveCount();
}

u32 GameplayHost::entityIndex(void* context, u32 index) {
    const auto entities = asHost(context)->m_world.entities().aliveEntities();
    return index < entities.size() ? entities[index].index : 0u;
}

int GameplayHost::getTransform(void* context, u32 entityIndex, SpesTransform* out) {
    if (out == nullptr) {
        return 0;
    }
    const scene::Entity entity = findEntity(asHost(context)->m_world, entityIndex);
    const scene::Transform* transform = asHost(context)->m_world.get<scene::Transform>(entity);
    if (transform == nullptr) {
        return 0;
    }
    *out = SpesTransform{
        {transform->position.x, transform->position.y, transform->position.z},
        {transform->rotation.x, transform->rotation.y, transform->rotation.z, transform->rotation.w},
        {transform->scale.x, transform->scale.y, transform->scale.z}};
    return 1;
}

int GameplayHost::setTransform(void* context, u32 entityIndex, const SpesTransform* value) {
    if (value == nullptr) {
        return 0;
    }
    const scene::Entity entity = findEntity(asHost(context)->m_world, entityIndex);
    scene::Transform* transform = asHost(context)->m_world.get<scene::Transform>(entity);
    if (transform == nullptr) {
        return 0;
    }
    transform->position = Vec3(value->position.x, value->position.y, value->position.z);
    transform->rotation = Quat(value->rotation.x, value->rotation.y, value->rotation.z, value->rotation.w);
    transform->scale = Vec3(value->scale.x, value->scale.y, value->scale.z);
    return 1;
}

int GameplayHost::addComponent(void* context, const char* name, u32 entityIndex, const void* value,
                               u32 sizeBytes) {
    scene::World& world = asHost(context)->m_world;
    const scene::ComponentId id = world.findComponent(name);
    const scene::ComponentStorageBase* storage = world.storage(id);
    if (storage == nullptr || !storage->hasFieldLayout() || storage->stride() != sizeBytes) {
        return 0;
    }
    const scene::Entity entity = findEntity(world, entityIndex);
    return world.addDynamic(name, entity, value) ? 1 : 0;
}

int GameplayHost::getComponent(void* context, const char* name, u32 entityIndex, void* out, u32 sizeBytes) {
    const scene::Entity entity = findEntity(asHost(context)->m_world, entityIndex);
    return asHost(context)->m_world.getDynamic(name, entity, out, sizeBytes) ? 1 : 0;
}

int GameplayHost::setComponent(void* context, const char* name, u32 entityIndex, const void* value,
                               u32 sizeBytes) {
    const scene::Entity entity = findEntity(asHost(context)->m_world, entityIndex);
    return asHost(context)->m_world.setDynamic(name, entity, value, sizeBytes) ? 1 : 0;
}

}  // namespace spes::runtime
