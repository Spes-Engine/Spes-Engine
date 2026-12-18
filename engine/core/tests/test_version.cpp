#include <doctest.h>

#include <cstdio>
#include <cstring>

#include "spes/core/version.h"

TEST_CASE("version string matches the numeric components") {
    char expected[32];
    std::snprintf(expected, sizeof(expected), "%u.%u.%u", spes::kVersionMajor, spes::kVersionMinor,
                  spes::kVersionPatch);
    CHECK(std::strcmp(spes::kVersionString, expected) == 0);
}
