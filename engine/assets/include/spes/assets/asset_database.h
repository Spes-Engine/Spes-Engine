#pragma once

#include <memory_resource>
#include <string>
#include <string_view>
#include <vector>

#include "spes/assets/asset_format.h"
#include "spes/core/content_id.h"
#include "spes/core/result.h"

namespace spes::assets {

struct AssetRecord {
    AssetId id = 0;
    AssetType type = AssetType::Unknown;
    std::string name;
    ContentId content;
    std::pmr::vector<AssetId> dependencies;
    std::string sourcePath;
    ContentId sourceContent;
    u32 importerVersion = 0;

    explicit AssetRecord(std::pmr::memory_resource* resource = std::pmr::get_default_resource())
        : dependencies(resource) {}
};

struct ImportResult {
    AssetId modelId = 0;
    u32 meshes = 0;
    u32 textures = 0;
    u32 materials = 0;
    u32 models = 0;
    bool cacheHit = false;
};

class AssetDatabase {
public:
    explicit AssetDatabase(std::string root,
                           std::pmr::memory_resource* resource = std::pmr::get_default_resource());

    const std::string& root() const { return m_root; }

    Result<void> loadManifest();
    Result<void> saveManifest() const;

    const std::pmr::vector<AssetRecord>& records() const { return m_records; }
    const AssetRecord* find(AssetId id) const;
    const AssetRecord* findByName(std::string_view name) const;

    Result<ContentId> putObject(std::span<const u8> bytes);
    Result<std::pmr::vector<u8>> readObject(const ContentId& id) const;
    Result<void> removeObject(const ContentId& id) const;

    Result<void> upsertRecord(const AssetRecord& record);
    // Removes records imported from `sourcePath` that were not produced by the latest import.
    Result<void> removeStaleRecordsForSource(std::string_view sourcePath, std::span<const AssetId> keepIds);

    Result<std::pmr::vector<AssetId>> dependenciesOf(AssetId id) const;
    Result<std::pmr::vector<AssetId>> dependentsOf(AssetId id) const;
    Result<std::pmr::vector<AssetId>> topologicalOrder(AssetId rootId) const;
    Result<std::pmr::vector<ContentId>> garbageCollect();

    Result<ImportResult> importGltf(std::string_view sourcePath);

    Result<MeshAsset> loadMesh(AssetId id) const;
    Result<TextureAsset> loadTexture(AssetId id) const;
    Result<MaterialAsset> loadMaterial(AssetId id) const;
    Result<ModelAsset> loadModel(AssetId id) const;

private:
    Result<std::pmr::vector<u8>> readVerifiedObject(const AssetRecord& record) const;
    std::string objectPath(const ContentId& id) const;
    std::string manifestPath() const;

    std::string m_root;
    std::pmr::memory_resource* m_resource = std::pmr::get_default_resource();
    std::pmr::vector<AssetRecord> m_records;
};

}  // namespace spes::assets
