#include <doctest.h>

#include <cstring>
#include <memory_resource>
#include <string>
#include <vector>

#include "spes/assets/asset_database.h"
#include "spes/platform/filesystem.h"
#include "spes/platform/timing.h"

using namespace spes;
using namespace spes::assets;

namespace {

struct TempDir {
    TempDir() {
        for (int i = 0; i < 1000; ++i) {
            path = std::string("build/tmp_assets_") + std::to_string(nowMonotonicNanoseconds()) + "_" +
                   std::to_string(i);
            if (!pathExists(path)) {
                (void)createDirectories(path);
                return;
            }
        }
        path = "build/tmp_assets_fallback";
        (void)createDirectories(path);
    }
    ~TempDir() {
        // best-effort cleanup of known files/dirs
        // (leftover dirs are harmless in build/)
    }
    std::string file(const char* name) const { return path + "/" + name; }
    std::string path;
};

}  // namespace

TEST_CASE("asset formats round trip and reject bad data") {
    std::pmr::unsynchronized_pool_resource pool;

    MeshAsset mesh(&pool);
    mesh.vertices.push_back({Vec3(0, 0, 0), Vec3(0, 1, 0), Vec2(0, 0), Vec4(1, 0, 0, 1)});
    mesh.vertices.push_back({Vec3(1, 0, 0), Vec3(0, 1, 0), Vec2(1, 0), Vec4(1, 0, 0, 1)});
    mesh.vertices.push_back({Vec3(0, 0, 1), Vec3(0, 1, 0), Vec2(0, 1), Vec4(1, 0, 0, 1)});
    mesh.indices = {0, 1, 2};
    REQUIRE(generateTangents(mesh.vertices, mesh.indices));
    mesh.bounds.min = Vec3(0, 0, 0);
    mesh.bounds.max = Vec3(1, 0, 1);
    auto meshBytes = encodeMesh(mesh);
    REQUIRE(meshBytes);
    auto meshBytes2 = encodeMesh(mesh);
    REQUIRE(meshBytes2);
    CHECK(meshBytes.value().bytes == meshBytes2.value().bytes);  // deterministic
    auto meshDecoded =
        decodeMesh(std::span<const u8>(meshBytes.value().bytes.data(), meshBytes.value().bytes.size()), pool);
    REQUIRE(meshDecoded);
    CHECK(meshDecoded.value().vertices.size() == 3);
    CHECK(meshDecoded.value().indices.size() == 3);
    CHECK(meshDecoded.value().indices[2] == 2);

    // corrupt/truncated
    std::vector<u8> bad(meshBytes.value().bytes.begin(), meshBytes.value().bytes.begin() + 10);
    CHECK_FALSE(decodeMesh(std::span<const u8>(bad.data(), bad.size()), pool));
    auto wrongMagic = meshBytes.value().bytes;
    wrongMagic[0] = static_cast<u8>(wrongMagic[0] ^ 0xffu);
    CHECK_FALSE(decodeMesh(std::span<const u8>(wrongMagic.data(), wrongMagic.size()), pool));

    TextureAsset tex(&pool);
    TextureMip mip(&pool);
    mip.width = 2;
    mip.height = 2;
    mip.pixels =
        std::pmr::vector<u8>({255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255}, &pool);
    tex.mips.push_back(mip);
    TextureMip mip1(&pool);
    mip1.width = 1;
    mip1.height = 1;
    mip1.pixels = std::pmr::vector<u8>({127, 127, 127, 255}, &pool);
    tex.mips.push_back(mip1);
    tex.format = TexturePixelFormat::RGBA8Srgb;
    auto texBytes = encodeTexture(tex);
    REQUIRE(texBytes);
    auto texDecoded = decodeTexture(
        std::span<const u8>(texBytes.value().bytes.data(), texBytes.value().bytes.size()), pool);
    REQUIRE(texDecoded);
    CHECK(texDecoded.value().mips.size() == 2);
    CHECK(texDecoded.value().mips[0].width == 2);
    CHECK(texDecoded.value().mips[1].pixels[0] == 127);

    MaterialAsset mat;
    mat.baseColorFactor = Vec4(1, 0.5f, 0.25f, 1);
    mat.baseColorTexture = 42;
    mat.occlusionTexture = 77;
    mat.occlusionStrength = 0.75f;
    mat.normalScale = 0.8f;
    auto matBytes = encodeMaterial(mat);
    REQUIRE(matBytes);
    auto matDecoded =
        decodeMaterial(std::span<const u8>(matBytes.value().bytes.data(), matBytes.value().bytes.size()));
    REQUIRE(matDecoded);
    CHECK(matDecoded.value().baseColorTexture == 42);
    CHECK(matDecoded.value().baseColorFactor.y == doctest::Approx(0.5f));
    CHECK(matDecoded.value().occlusionTexture == 77);
    CHECK(matDecoded.value().occlusionStrength == doctest::Approx(0.75f));
    CHECK(matDecoded.value().normalScale == doctest::Approx(0.8f));
    std::pmr::vector<u8> corrupted = matBytes.value().bytes;
    corrupted[4] ^= 0xffu;  // corrupt the format version field
    CHECK_FALSE(decodeMaterial(std::span<const u8>(corrupted.data(), corrupted.size())));

    ModelAsset model(&pool);
    ModelInstance inst{};
    inst.mesh = 1;
    inst.material = 2;
    inst.world[12] = 3.0f;
    model.instances.push_back(inst);
    model.bounds.max = Vec3(1, 1, 1);
    auto modelBytes = encodeModel(model);
    REQUIRE(modelBytes);
    auto modelDecoded = decodeModel(
        std::span<const u8>(modelBytes.value().bytes.data(), modelBytes.value().bytes.size()), pool);
    REQUIRE(modelDecoded);
    CHECK(modelDecoded.value().instances.size() == 1);
    CHECK(modelDecoded.value().instances[0].world[12] == doctest::Approx(3.0f));
}

TEST_CASE("generateTangents derives tangent direction and handedness from UVs") {
    std::pmr::unsynchronized_pool_resource pool;
    MeshAsset quad(&pool);
    // XZ quad, +Y normal, U along +X, V along -Z (mirrored handedness).
    quad.vertices.push_back({Vec3(0, 0, 1), Vec3(0, 1, 0), Vec2(0, 1), Vec4(0, 0, 0, 1)});
    quad.vertices.push_back({Vec3(1, 0, 1), Vec3(0, 1, 0), Vec2(1, 1), Vec4(0, 0, 0, 1)});
    quad.vertices.push_back({Vec3(1, 0, 0), Vec3(0, 1, 0), Vec2(1, 0), Vec4(0, 0, 0, 1)});
    quad.vertices.push_back({Vec3(0, 0, 0), Vec3(0, 1, 0), Vec2(0, 0), Vec4(0, 0, 0, 1)});
    quad.indices = {0, 1, 2, 0, 2, 3};
    REQUIRE(generateTangents(quad.vertices, quad.indices));
    for (const MeshVertex& v : quad.vertices) {
        CHECK(v.tangent.x == doctest::Approx(1.0f));
        CHECK(v.tangent.y == doctest::Approx(0.0f));
        CHECK(v.tangent.z == doctest::Approx(0.0f));
        CHECK(v.tangent.w == -1.0f);
    }
    // Mesh without UVs still gets a unit tangent perpendicular to the normal.
    MeshAsset noUv(&pool);
    noUv.vertices.push_back({Vec3(0, 0, 0), Vec3(0, 1, 0), Vec2(0, 0), Vec4(0, 0, 0, 1)});
    noUv.vertices.push_back({Vec3(1, 0, 0), Vec3(0, 1, 0), Vec2(0, 0), Vec4(0, 0, 0, 1)});
    noUv.vertices.push_back({Vec3(0, 0, 1), Vec3(0, 1, 0), Vec2(0, 0), Vec4(0, 0, 0, 1)});
    noUv.indices = {0, 1, 2};
    REQUIRE(generateTangents(noUv.vertices, noUv.indices));
    CHECK(
        std::abs(dot(Vec3(noUv.vertices[0].tangent.x, noUv.vertices[0].tangent.y, noUv.vertices[0].tangent.z),
                     Vec3(0, 1, 0))) < 1e-5f);
    CHECK(noUv.vertices[0].tangent.w == 1.0f);
}

TEST_CASE("asset database stores objects and manifest") {
    TempDir temp;
    std::pmr::unsynchronized_pool_resource pool;
    AssetDatabase db(temp.path, &pool);
    REQUIRE(db.loadManifest());

    const std::vector<u8> payload = {1, 2, 3, 4, 5};
    auto id = db.putObject(std::span<const u8>(payload.data(), payload.size()));
    REQUIRE(id);
    auto id2 = db.putObject(std::span<const u8>(payload.data(), payload.size()));
    REQUIRE(id2);
    CHECK(id.value() == id2.value());

    auto readBack = db.readObject(id.value());
    REQUIRE(readBack);
    CHECK(readBack.value().size() == payload.size());
    CHECK(readBack.value()[0] == 1);

    // corruption detection
    // (overwrite object file)
    const std::string objPath =
        temp.path + "/objects/" + toHex(id.value()).substr(0, 2) + "/" + toHex(id.value()).substr(2);
    REQUIRE(writeFileBytes(objPath, std::span<const u8>(reinterpret_cast<const u8*>("xxxxx"), 5)));
    CHECK_FALSE(db.readObject(id.value()));
}

TEST_CASE("manifest round trip and dependency graph") {
    TempDir temp;
    std::pmr::unsynchronized_pool_resource pool;
    {
        AssetDatabase db(temp.path, &pool);
        REQUIRE(db.loadManifest());
        AssetRecord a(&pool);
        a.id = 10;
        a.type = AssetType::Texture;
        a.name = "a.tex";
        a.content = computeSha256(std::span<const u8>());
        AssetRecord b(&pool);
        b.id = 20;
        b.type = AssetType::Material;
        b.name = "b.mat";
        b.content = a.content;
        b.dependencies.push_back(10);
        AssetRecord c(&pool);
        c.id = 30;
        c.type = AssetType::Model;
        c.name = "c.model";
        c.content = a.content;
        c.dependencies.push_back(20);
        REQUIRE(db.upsertRecord(c));
        REQUIRE(db.upsertRecord(a));
        REQUIRE(db.upsertRecord(b));
        REQUIRE(db.saveManifest());
    }
    {
        AssetDatabase db(temp.path, &pool);
        REQUIRE(db.loadManifest());
        REQUIRE(db.records().size() == 3);
        CHECK(db.records()[0].name == "a.tex");  // sorted
        auto deps = db.dependenciesOf(30);
        REQUIRE(deps);
        CHECK(deps.value().size() == 1);
        CHECK(deps.value()[0] == 20);
        auto dependents = db.dependentsOf(10);
        REQUIRE(dependents);
        CHECK(dependents.value().size() == 1);
        auto order = db.topologicalOrder(30);
        REQUIRE(order);
        REQUIRE(order.value().size() == 3);
        CHECK(order.value()[0] == 10);
        CHECK(order.value()[1] == 20);
        CHECK(order.value()[2] == 30);
    }
    // cycle detection
    {
        AssetDatabase db(temp.path, &pool);
        REQUIRE(db.loadManifest());
        AssetRecord a = *db.find(10);
        a.dependencies.push_back(30);  // creates cycle 10->30->20->10
        REQUIRE(db.upsertRecord(a));
        auto order = db.topologicalOrder(30);
        CHECK_FALSE(order);
    }
}
