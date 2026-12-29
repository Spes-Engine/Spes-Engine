#include <doctest.h>

#include <algorithm>
#include <cstring>
#include <memory_resource>
#include <string>
#include <vector>

#include "spes/assets/asset_database.h"
#include "spes/platform/filesystem.h"
#include "spes/platform/timing.h"

#include "test_png.h"

#ifndef SPES_TEST_DATA_DIR
#define SPES_TEST_DATA_DIR "tests/data"
#endif

using namespace spes;
using namespace spes::assets;

namespace {

struct TempDir {
    TempDir() {
        for (int i = 0; i < 1000; ++i) {
            path = std::string("build/tmp_gltf_") + std::to_string(nowMonotonicNanoseconds()) + "_" +
                   std::to_string(i);
            if (!pathExists(path)) {
                (void)createDirectories(path);
                return;
            }
        }
        path = "build/tmp_gltf_fallback";
        (void)createDirectories(path);
    }
    std::string file(const char* name) const { return path + "/" + name; }
    std::string path;
};

const char* fixturePath() {
    return SPES_TEST_DATA_DIR "/test_quad.gltf";
}

std::string makeTranslatedQuadGltf() {
    auto textR = readFileText(fixturePath());
    REQUIRE(textR);
    std::string text = std::move(textR.value());
    const std::string needle = "\"name\":\"quad\",\"mesh\":0";
    const usize pos = text.find(needle);
    REQUIRE(pos != std::string::npos);
    text.insert(pos + needle.size(), ",\"translation\":[1,2,3]");
    return text;
}

}  // namespace

TEST_CASE("gltf fixture imports assets with dependencies and cache hits") {
    TempDir temp;
    std::pmr::unsynchronized_pool_resource pool;
    AssetDatabase db(temp.file("db"), &pool);
    auto imported = db.importGltf(fixturePath());
    REQUIRE(imported);
    CHECK_FALSE(imported.value().cacheHit);
    CHECK(imported.value().meshes == 1);
    CHECK(imported.value().textures == 1);
    CHECK(imported.value().materials == 1);
    CHECK(imported.value().models == 1);

    auto model = db.loadModel(imported.value().modelId);
    REQUIRE(model);
    REQUIRE(model.value().instances.size() == 1);
    CHECK(model.value().bounds.min.x == doctest::Approx(-1.0f));
    CHECK(model.value().bounds.max.x == doctest::Approx(1.0f));

    const AssetId meshId = model.value().instances[0].mesh;
    const AssetId materialId = model.value().instances[0].material;
    auto mesh = db.loadMesh(meshId);
    REQUIRE(mesh);
    // The fixture has no NORMAL attribute, so flat-normal generation duplicates the 6 triangle
    // corners instead of averaging across the 4 shared positions.
    CHECK(mesh.value().vertices.size() == 6);
    CHECK(mesh.value().indices.size() == 6);
    CHECK(mesh.value().bounds.min.y == doctest::Approx(-1.0f));
    CHECK(mesh.value().bounds.max.y == doctest::Approx(1.0f));
    CHECK_FALSE(mesh.value().meshlets.empty());
    CHECK(mesh.value().meshletTriangles.size() == mesh.value().indices.size());
    CHECK(mesh.value().meshletVertices.size() >= 3u);
    for (const auto& vtx : mesh.value().vertices) {
        CHECK(vtx.normal.z == doctest::Approx(1.0f));
    }

    auto mat = db.loadMaterial(materialId);
    REQUIRE(mat);
    CHECK(mat.value().metallicFactor == doctest::Approx(0.0f));
    CHECK(mat.value().roughnessFactor == doctest::Approx(1.0f));
    const AssetId textureId = mat.value().baseColorTexture;
    CHECK(textureId != 0);

    auto tex = db.loadTexture(textureId);
    REQUIRE(tex);
    CHECK(tex.value().format == TexturePixelFormat::RGBA8Srgb);
    REQUIRE(tex.value().mips.size() >= 2);
    CHECK(tex.value().mips[0].width == 4);
    CHECK(tex.value().mips[0].height == 4);
    CHECK(tex.value().mips[1].width == 2);
    CHECK(tex.value().mips[0].pixels[(1 * 4 + 1) * 4 + 1] == 255);  // central green texel

    auto modelDeps = db.dependenciesOf(imported.value().modelId);
    REQUIRE(modelDeps);
    CHECK(modelDeps.value().size() == 2);
    auto matDeps = db.dependenciesOf(materialId);
    REQUIRE(matDeps);
    REQUIRE(matDeps.value().size() == 1);
    CHECK(matDeps.value()[0] == textureId);
    auto dependents = db.dependentsOf(textureId);
    REQUIRE(dependents);
    REQUIRE(dependents.value().size() == 1);
    CHECK(dependents.value()[0] == materialId);
    auto order = db.topologicalOrder(imported.value().modelId);
    REQUIRE(order);
    REQUIRE(order.value().size() == 4);
    CHECK(order.value()[3] == imported.value().modelId);
    auto contains = [&](AssetId id) {
        return std::find(order.value().begin(), order.value().end(), id) != order.value().end();
    };
    CHECK(contains(textureId));
    CHECK(contains(materialId));
    CHECK(contains(meshId));

    // cache hit on a second import
    AssetDatabase db2(temp.file("db"), &pool);
    auto cached = db2.importGltf(fixturePath());
    REQUIRE(cached);
    CHECK(cached.value().cacheHit);
    CHECK(cached.value().modelId == imported.value().modelId);

    // corrupting an object is detected on load
    const std::string hex = toHex(db.find(textureId)->content);
    const std::string objPath = temp.file("db") + "/objects/" + hex.substr(0, 2) + "/" + hex.substr(2);
    REQUIRE(writeFileBytes(objPath, std::span<const u8>(reinterpret_cast<const u8*>("corrupt"), 7)));
    CHECK_FALSE(db2.loadTexture(textureId));

    // garbage collection removes unreferenced objects
    const std::vector<u8> extra = {9, 8, 7, 6};
    auto extraId = db2.putObject(extra);
    REQUIRE(extraId);
    auto removed = db2.garbageCollect();
    REQUIRE(removed);
    REQUIRE(removed.value().size() == 1);
    CHECK(removed.value()[0] == extraId.value());
}

TEST_CASE("node transform is flattened into the model and manifest is deterministic") {
    TempDir temp1;
    TempDir temp2;
    const std::string gltfPath = temp1.file("translated.gltf");
    REQUIRE(writeFileText(gltfPath, makeTranslatedQuadGltf()));
    std::pmr::unsynchronized_pool_resource pool;

    AssetDatabase db1(temp1.file("db"), &pool);
    auto imported = db1.importGltf(gltfPath);
    REQUIRE(imported);
    auto model = db1.loadModel(imported.value().modelId);
    REQUIRE(model);
    REQUIRE(model.value().instances.size() == 1);
    CHECK(model.value().instances[0].world[12] == doctest::Approx(1.0f));
    CHECK(model.value().instances[0].world[13] == doctest::Approx(2.0f));
    CHECK(model.value().instances[0].world[14] == doctest::Approx(3.0f));
    CHECK(model.value().bounds.min.x == doctest::Approx(0.0f));

    AssetDatabase db2(temp2.file("db"), &pool);
    REQUIRE(db2.importGltf(gltfPath));
    std::pmr::vector<u8> manifest1(&pool);
    std::pmr::vector<u8> manifest2(&pool);
    REQUIRE(readFileBytes(temp1.file("db/manifest.spm"), manifest1).hasValue());
    REQUIRE(readFileBytes(temp2.file("db/manifest.spm"), manifest2).hasValue());
    CHECK(manifest1 == manifest2);

    // a changed source invalidates the import cache
    REQUIRE(writeFileText(gltfPath, makeTranslatedQuadGltf() + " "));
    AssetDatabase db3(temp1.file("db"), &pool);
    auto changed = db3.importGltf(gltfPath);
    REQUIRE(changed);
    CHECK_FALSE(changed.value().cacheHit);
}

TEST_CASE("malformed gltf is rejected") {
    TempDir temp;
    std::pmr::unsynchronized_pool_resource pool;
    AssetDatabase db(temp.file("db"), &pool);

    REQUIRE(writeFileText(temp.file("bad_json.gltf"), "{ this is not json"));
    CHECK_FALSE(db.importGltf(temp.file("bad_json.gltf")));

    REQUIRE(writeFileText(temp.file("missing_buffer.gltf"), R"({
  "asset": {"version": "2.0"},
  "meshes": [{"primitives": [{"attributes": {"POSITION": 0}}]}],
  "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3"}],
  "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": 36}],
  "buffers": [{"byteLength": 36, "uri": "does_not_exist.bin"}]
})"));
    CHECK_FALSE(db.importGltf(temp.file("missing_buffer.gltf")));

    REQUIRE(writeFileText(temp.file("required_ext.gltf"), R"({
  "asset": {"version": "2.0"},
  "extensionsRequired": ["KHR_draco_mesh_compression"]
})"));
    CHECK_FALSE(db.importGltf(temp.file("required_ext.gltf")));

    REQUIRE(writeFileText(temp.file("sparse.gltf"), R"({
  "asset": {"version": "2.0"},
  "accessors": [{"componentType": 5126, "count": 3, "type": "VEC3", "sparse": {"count": 1, "indices": {}, "values": {}}}]
})"));
    CHECK_FALSE(db.importGltf(temp.file("sparse.gltf")));

    REQUIRE(writeFileText(temp.file("lines.gltf"), R"({
  "asset": {"version": "2.0"},
  "meshes": [{"primitives": [{"mode": 1, "attributes": {"POSITION": 0}}]}],
  "accessors": [{"componentType": 5126, "count": 2, "type": "VEC3"}]
})"));
    CHECK_FALSE(db.importGltf(temp.file("lines.gltf")));
}

TEST_CASE("out-of-range accessor and unsafe external URIs are rejected") {
    TempDir temp;
    std::pmr::unsynchronized_pool_resource pool;
    AssetDatabase db(temp.file("db"), &pool);

    const std::vector<u8> tiny(36, 0);
    REQUIRE(writeFileBytes(temp.file("tiny.bin"), tiny));
    REQUIRE(writeFileText(temp.file("out_of_range.gltf"), R"({
  "asset": {"version": "2.0"},
  "meshes": [{"primitives": [{"attributes": {"POSITION": 0}}]}],
  "accessors": [{"bufferView": 0, "componentType": 5126, "count": 90000, "type": "VEC3"}],
  "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": 36}],
  "buffers": [{"byteLength": 36, "uri": "tiny.bin"}]
})"));
    CHECK_FALSE(db.importGltf(temp.file("out_of_range.gltf")));

    REQUIRE(writeFileText(temp.file("sub/traversal.gltf"), R"({
  "asset": {"version": "2.0"},
  "buffers": [{"byteLength": 36, "uri": "../tiny.bin"}]
})"));
    CHECK_FALSE(db.importGltf(temp.file("sub/traversal.gltf")));

    REQUIRE(writeFileText(temp.file("absolute.gltf"), R"({
  "asset": {"version": "2.0"},
  "buffers": [{"byteLength": 36, "uri": "/etc/passwd"}]
})"));
    CHECK_FALSE(db.importGltf(temp.file("absolute.gltf")));
}

TEST_CASE("missing normals are flat per triangle even with shared positions") {
    TempDir temp;
    std::pmr::unsynchronized_pool_resource pool;
    AssetDatabase db(temp.file("db"), &pool);

    const f32 positions[12] = {0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1};
    const u16 indices[6] = {0, 1, 2, 1, 0, 3};
    std::vector<u8> bytes(60, 0);
    std::memcpy(bytes.data(), positions, sizeof(positions));
    std::memcpy(bytes.data() + 48, indices, sizeof(indices));
    REQUIRE(writeFileBytes(temp.file("flat.bin"), bytes));
    REQUIRE(writeFileText(temp.file("flat.gltf"), R"({
  "asset": {"version": "2.0"},
  "scenes": [{"nodes": [0]}],
  "nodes": [{"mesh": 0}],
  "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "indices": 1}]}],
  "accessors": [
    {"bufferView": 0, "componentType": 5126, "count": 4, "type": "VEC3"},
    {"bufferView": 1, "componentType": 5123, "count": 6, "type": "SCALAR"}
  ],
  "bufferViews": [
    {"buffer": 0, "byteOffset": 0, "byteLength": 48},
    {"buffer": 0, "byteOffset": 48, "byteLength": 12}
  ],
  "buffers": [{"byteLength": 60, "uri": "flat.bin"}]
})"));

    auto imported = db.importGltf(temp.file("flat.gltf"));
    REQUIRE(imported);
    auto model = db.loadModel(imported.value().modelId);
    REQUIRE(model);
    REQUIRE(model.value().instances.size() == 1);
    auto mesh = db.loadMesh(model.value().instances[0].mesh);
    REQUIRE(mesh);
    REQUIRE(mesh.value().vertices.size() == 6);
    for (u32 i = 0; i < 3; ++i) {
        CHECK(mesh.value().vertices[i].normal.z == doctest::Approx(1.0f));
        CHECK(mesh.value().vertices[i].normal.y == doctest::Approx(0.0f));
    }
    for (u32 i = 3; i < 6; ++i) {
        CHECK(mesh.value().vertices[i].normal.y == doctest::Approx(1.0f));
        CHECK(mesh.value().vertices[i].normal.z == doctest::Approx(0.0f));
    }
}

TEST_CASE("re-import prunes removed assets and shared color/data image stays linear") {
    TempDir temp;
    std::pmr::unsynchronized_pool_resource pool;
    AssetDatabase db(temp.file("db"), &pool);
    REQUIRE(writeFileBytes(temp.file("tex.png"), std::span<const u8>(kTestPng, kTestPngSize)));
    const char* gltf = R"({
  "asset": {"version": "2.0"},
  "scenes": [{"nodes": [0]}],
  "nodes": [{"mesh": 0}],
  "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "material": 0}]}],
  "materials": [{"pbrMetallicRoughness": {"baseColorTexture": {"index": 0}},
                 "normalTexture": {"index": 0}, "occlusionTexture": {"index": 0}}],
  "textures": [{"source": 0}],
  "images": [{"uri": "tex.png"}],
  "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3"}],
  "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": 36}],
  "buffers": [{"byteLength": 36, "uri": "flat.bin"}]
})";

    const f32 positions[9] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    REQUIRE(writeFileBytes(temp.file("flat.bin"),
                           std::span<const u8>(reinterpret_cast<const u8*>(positions), sizeof(positions))));
    const std::string source = temp.file("shared.gltf");
    REQUIRE(writeFileText(source, gltf));
    auto first = db.importGltf(source);
    REQUIRE(first);
    const auto* firstMat = db.findByName("shared/material_0.mat");
    REQUIRE(firstMat != nullptr);
    const AssetId firstMatId = firstMat->id;  // loadManifest() reallocates m_records
    REQUIRE(db.loadManifest());
    auto mat = db.loadMaterial(firstMatId);
    REQUIRE(mat);
    auto tex = db.loadTexture(mat.value().baseColorTexture);
    REQUIRE(tex);
    CHECK(tex.value().format == TexturePixelFormat::RGBA8Unorm);

    // Re-import without materials: stale material and texture records must disappear.
    REQUIRE(writeFileText(source, R"({
  "asset": {"version": "2.0"},
  "scenes": [{"nodes": [0]}],
  "nodes": [{"mesh": 0}],
  "meshes": [{"primitives": [{"attributes": {"POSITION": 0}}]}],
  "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3"}],
  "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": 36}],
  "buffers": [{"byteLength": 36, "uri": "flat.bin"}]
})"));
    auto second = db.importGltf(source);
    REQUIRE(second);
    CHECK_FALSE(second.value().cacheHit);
    CHECK(db.find(firstMatId) == nullptr);
    CHECK(db.findByName("shared/texture_0.tex") == nullptr);
    CHECK(db.findByName("shared/material_default.mat") != nullptr);
}
