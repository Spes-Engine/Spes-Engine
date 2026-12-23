#include <doctest.h>

#include "spes/core/memory_resource.h"
#include "spes/render/mesh.h"
#include "spes/render/vertex.h"

using namespace spes;
using namespace spes::render;

TEST_CASE("cube geometry has valid normals, UVs and outward winding") {
    AllocatorResource resource(defaultAllocator());
    const MeshData cube = createCubeMeshData(resource);

    CHECK(cube.vertices.size() == 24);
    CHECK(cube.indices.size() == 36);
    CHECK(cube.indices.size() % 3 == 0);

    for (const Vertex& vertex : cube.vertices) {
        CHECK(std::abs(length(vertex.normal) - 1.0f) < 1e-5f);
        CHECK(vertex.uv.x >= 0.0f);
        CHECK(vertex.uv.x <= 1.0f);
        CHECK(vertex.uv.y >= 0.0f);
        CHECK(vertex.uv.y <= 1.0f);
        CHECK(std::abs(length(vertex.position) - 0.8660254f) < 1e-4f);  // cube corner radius
    }

    for (usize i = 0; i < cube.indices.size(); i += 3) {
        const Vertex& a = cube.vertices[cube.indices[i]];
        const Vertex& b = cube.vertices[cube.indices[i + 1]];
        const Vertex& c = cube.vertices[cube.indices[i + 2]];
        const Vec3 geometric = normalize(cross(b.position - a.position, c.position - a.position));
        CHECK(dot(geometric, a.normal) > 0.99f);
        CHECK(dot(geometric, b.normal) > 0.99f);
        CHECK(dot(geometric, c.normal) > 0.99f);
    }

    const MeshData plane = createPlaneMeshData(2.0f, resource);
    CHECK(plane.vertices.size() == 4);
    CHECK(plane.indices.size() == 6);
    CHECK(plane.vertices[0].normal == Vec3(0.0f, 1.0f, 0.0f));
    CHECK(dot(normalize(cross(plane.vertices[1].position - plane.vertices[0].position,
                              plane.vertices[2].position - plane.vertices[0].position)),
              plane.vertices[0].normal) > 0.99f);
}
