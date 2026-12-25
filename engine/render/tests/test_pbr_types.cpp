#include <doctest.h>

#include "spes/render/pbr_types.h"

using namespace spes;
using namespace spes::render;

TEST_CASE("tonemap CPU reference matches known values and is monotonic") {
    CHECK(nearlyEqual(tonemapReference(Vec3(0.0f, 0.0f, 0.0f), 0.0f, TonemapOperator::ACES),
                      Vec3(0.0f, 0.0f, 0.0f)));
    CHECK(nearlyEqual(tonemapReference(Vec3(0.0f, 0.0f, 0.0f), 2.5f, TonemapOperator::Reinhard),
                      Vec3(0.0f, 0.0f, 0.0f)));
    CHECK(nearlyEqual(tonemapReference(Vec3(1.0f, 1.0f, 1.0f), 0.0f, TonemapOperator::Reinhard),
                      Vec3(0.5f, 0.5f, 0.5f)));
    // Narkowicz ACES at x = 1: (2.54/3.16) ~= 0.8037975, clamped to [0, 1].
    CHECK(nearlyEqual(tonemapReference(Vec3(1.0f, 0.5f, 0.0f), 0.0f, TonemapOperator::ACES),
                      Vec3(2.54f / 3.16f, (0.5f * 1.285f) / (0.5f * 1.805f + 0.14f), 0.0f), 1e-4f));
    // Exposure in EV doubles the linear input per stop.
    CHECK(nearlyEqual(tonemapReference(Vec3(0.5f, 0.25f, 0.0f), 1.0f, TonemapOperator::Reinhard),
                      tonemapReference(Vec3(1.0f, 0.5f, 0.0f), 0.0f, TonemapOperator::Reinhard)));

    for (TonemapOperator op : {TonemapOperator::ACES, TonemapOperator::Reinhard}) {
        f32 previous = -1.0f;
        for (f32 x : {0.0f, 0.1f, 0.5f, 1.0f, 2.0f, 10.0f, 100.0f}) {
            const Vec3 result = tonemapReference(Vec3(x, x, x), 0.0f, op);
            CHECK(result.x >= previous);
            CHECK(result.x >= 0.0f);
            CHECK(result.x <= 1.0f);
            previous = result.x;
        }
    }
}
