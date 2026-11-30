#pragma once

#include <cmath>
#include <cstring>

namespace retro {

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;

    Vec3 operator+(const Vec3& o) const { return {x + o.x, y + o.y, z + o.z}; }
    Vec3 operator-(const Vec3& o) const { return {x - o.x, y - o.y, z - o.z}; }
    Vec3 operator*(float s) const { return {x * s, y * s, z * s}; }
};

inline float dot(const Vec3& a, const Vec3& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

inline Vec3 cross(const Vec3& a, const Vec3& b) {
    return {
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x,
    };
}

inline Vec3 normalize(const Vec3& v) {
    float len = std::sqrt(dot(v, v));
    if (len < 1e-6f) return {0.0f, 0.0f, 0.0f};
    return v * (1.0f / len);
}

struct Quat {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 1.0f;
};

inline Vec3 rotateVec(const Quat& q, const Vec3& v) {
    Vec3 u{q.x, q.y, q.z};
    float s = q.w;
    return u * (2.0f * dot(u, v))
         + v * (s * s - dot(u, u))
         + cross(u, v) * (2.0f * s);
}

// Column-major 4x4 matrix matching OpenGL / GVR conventions.
struct Mat4 {
    float m[16] = {
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1
    };

    static Mat4 identity() { return Mat4{}; }

    static Mat4 translation(float x, float y, float z) {
        Mat4 r;
        r.m[12] = x;
        r.m[13] = y;
        r.m[14] = z;
        return r;
    }

    static Mat4 scale(float x, float y, float z) {
        Mat4 r;
        r.m[0] = x;
        r.m[5] = y;
        r.m[10] = z;
        return r;
    }

    static Mat4 fromQuat(const Quat& q) {
        Mat4 r;
        float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
        float xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
        float wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;

        r.m[0] = 1.0f - 2.0f * (yy + zz);
        r.m[1] = 2.0f * (xy + wz);
        r.m[2] = 2.0f * (xz - wy);

        r.m[4] = 2.0f * (xy - wz);
        r.m[5] = 1.0f - 2.0f * (xx + zz);
        r.m[6] = 2.0f * (yz + wx);

        r.m[8] = 2.0f * (xz + wy);
        r.m[9] = 2.0f * (yz - wx);
        r.m[10] = 1.0f - 2.0f * (xx + yy);
        return r;
    }
};

inline Mat4 multiply(const Mat4& a, const Mat4& b) {
    Mat4 r;
    std::memset(r.m, 0, sizeof(r.m));
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k) {
                sum += a.m[k * 4 + row] * b.m[col * 4 + k];
            }
            r.m[col * 4 + row] = sum;
        }
    }
    return r;
}

struct Ray {
    Vec3 origin;
    Vec3 dir;
};

// Intersects a ray with an axis-aligned vertical quad facing +Z, centered at `center`.
// Returns true if hit in front of ray origin, writing world `hitPoint` and normalized
// `(u, v)` in [0, 1] (top-left = (0, 0), bottom-right = (1, 1) for libretro/lightgun).
inline bool intersectRayQuadZ(const Ray& ray,
                              const Vec3& center,
                              float width,
                              float height,
                              Vec3& hitPoint,
                              float& outU,
                              float& outV) {
    if (std::fabs(ray.dir.z) < 1e-5f) return false;
    float t = (center.z - ray.origin.z) / ray.dir.z;
    if (t <= 0.01f) return false;

    Vec3 p = ray.origin + ray.dir * t;
    float halfW = width * 0.5f;
    float halfH = height * 0.5f;
    float dx = p.x - center.x;
    float dy = p.y - center.y;

    if (dx < -halfW || dx > halfW || dy < -halfH || dy > halfH) {
        return false;
    }

    hitPoint = p;
    outU = (dx + halfW) / width;
    outV = 1.0f - (dy + halfH) / height;
    return true;
}

}  // namespace retro
