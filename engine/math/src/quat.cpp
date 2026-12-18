#include "spes/math/quat.h"

namespace spes {

Quat slerp(Quat a, Quat b, f32 t) {
    f32 cosine = dot(a, b);
    if (cosine < 0.0f) {
        // q and -q are the same rotation; take the shorter arc.
        b = -b;
        cosine = -cosine;
    }

    // Nearly parallel: fall back to normalized linear interpolation to avoid dividing by ~0.
    if (cosine > 0.9995f) {
        return normalize(a + (b + -a) * t);
    }

    const f32 theta = std::acos(cosine);
    const f32 sinTheta = std::sin(theta);
    const f32 weightA = std::sin((1.0f - t) * theta) / sinTheta;
    const f32 weightB = std::sin(t * theta) / sinTheta;
    return a * weightA + b * weightB;
}

Mat3 toMat3(Quat q) {
    const f32 xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
    const f32 xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
    const f32 wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;

    return Mat3(Vec3(1.0f - 2.0f * (yy + zz), 2.0f * (xy + wz), 2.0f * (xz - wy)),
                Vec3(2.0f * (xy - wz), 1.0f - 2.0f * (xx + zz), 2.0f * (yz + wx)),
                Vec3(2.0f * (xz + wy), 2.0f * (yz - wx), 1.0f - 2.0f * (xx + yy)));
}

Mat4 toMat4(Quat q) {
    const Mat3 r = toMat3(q);
    return Mat4(Vec4(r.cols[0], 0.0f), Vec4(r.cols[1], 0.0f), Vec4(r.cols[2], 0.0f),
                Vec4(0.0f, 0.0f, 0.0f, 1.0f));
}

Mat4 composeTRS(Vec3 translationValue, Quat rotation, Vec3 scale) {
    const Mat3 r = toMat3(rotation);
    return Mat4(Vec4(r.cols[0] * scale.x, 0.0f), Vec4(r.cols[1] * scale.y, 0.0f),
                Vec4(r.cols[2] * scale.z, 0.0f), Vec4(translationValue, 1.0f));
}

}  // namespace spes
