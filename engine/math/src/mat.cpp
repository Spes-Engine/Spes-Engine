#include "spes/math/mat.h"

namespace spes {

Mat3 inverse(const Mat3& m, bool* ok) {
    const f32 a = m(0, 0), b = m(0, 1), c = m(0, 2);
    const f32 d = m(1, 0), e = m(1, 1), f = m(1, 2);
    const f32 g = m(2, 0), h = m(2, 1), i = m(2, 2);

    const f32 det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    if (absolute(det) <= kEpsilon * kEpsilon) {
        if (ok != nullptr) {
            *ok = false;
        }
        return Mat3();
    }

    const f32 invDet = 1.0f / det;
    Mat3 result;
    result(0, 0) = (e * i - f * h) * invDet;
    result(0, 1) = (c * h - b * i) * invDet;
    result(0, 2) = (b * f - c * e) * invDet;
    result(1, 0) = (f * g - d * i) * invDet;
    result(1, 1) = (a * i - c * g) * invDet;
    result(1, 2) = (c * d - a * f) * invDet;
    result(2, 0) = (d * h - e * g) * invDet;
    result(2, 1) = (b * g - a * h) * invDet;
    result(2, 2) = (a * e - b * d) * invDet;
    if (ok != nullptr) {
        *ok = true;
    }
    return result;
}

// Gauss-Jordan elimination with partial pivoting. Not intended for hot paths.
Mat4 inverse(const Mat4& m, bool* ok) {
    f32 work[4][8];
    for (usize row = 0; row < 4; ++row) {
        for (usize col = 0; col < 4; ++col) {
            work[row][col] = m(row, col);
            work[row][col + 4] = row == col ? 1.0f : 0.0f;
        }
    }

    for (usize column = 0; column < 4; ++column) {
        usize pivot = column;
        for (usize row = column + 1; row < 4; ++row) {
            if (absolute(work[row][column]) > absolute(work[pivot][column])) {
                pivot = row;
            }
        }
        if (absolute(work[pivot][column]) <= kEpsilon * kEpsilon) {
            if (ok != nullptr) {
                *ok = false;
            }
            return Mat4();
        }
        if (pivot != column) {
            for (usize k = 0; k < 8; ++k) {
                const f32 tmp = work[column][k];
                work[column][k] = work[pivot][k];
                work[pivot][k] = tmp;
            }
        }

        const f32 invPivot = 1.0f / work[column][column];
        for (usize k = 0; k < 8; ++k) {
            work[column][k] *= invPivot;
        }
        for (usize row = 0; row < 4; ++row) {
            if (row == column) {
                continue;
            }
            const f32 factor = work[row][column];
            for (usize k = 0; k < 8; ++k) {
                work[row][k] -= factor * work[column][k];
            }
        }
    }

    Mat4 result;
    for (usize row = 0; row < 4; ++row) {
        for (usize col = 0; col < 4; ++col) {
            result(row, col) = work[row][col + 4];
        }
    }
    if (ok != nullptr) {
        *ok = true;
    }
    return result;
}

Mat4 lookAt(Vec3 eye, Vec3 target, Vec3 up) {
    const Vec3 forward = normalize(target - eye);
    const Vec3 side = normalize(cross(forward, up));
    const Vec3 upward = cross(side, forward);

    return Mat4(Vec4(side.x, upward.x, -forward.x, 0.0f), Vec4(side.y, upward.y, -forward.y, 0.0f),
                Vec4(side.z, upward.z, -forward.z, 0.0f),
                Vec4(-dot(side, eye), -dot(upward, eye), dot(forward, eye), 1.0f));
}

Mat4 perspectiveReverseZ(f32 verticalFov, f32 aspectRatio, f32 nearPlane) {
    SPES_ASSERT(verticalFov > 0.0f && aspectRatio > 0.0f && nearPlane > 0.0f,
                "invalid projection parameters");
    const f32 focal = 1.0f / std::tan(verticalFov * 0.5f);
    return Mat4(Vec4(focal / aspectRatio, 0.0f, 0.0f, 0.0f), Vec4(0.0f, -focal, 0.0f, 0.0f),
                Vec4(0.0f, 0.0f, 0.0f, -1.0f), Vec4(0.0f, 0.0f, nearPlane, 0.0f));
}

}  // namespace spes
