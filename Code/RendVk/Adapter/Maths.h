// rend-rewrite M6.18: the D3DX maths the retail layer still calls (the matrix product, the rotation
// about z, the left-handed look-at and orthographic projection, a point set's bounding box and
// sphere), as maths of our own: the Vulkan build links no D3DX. Each computes as the D3DX
// implementation the build linked until M6.18 (Platform/Gfx/Metal/D3DXMath.cpp), so the results are
// unchanged.
//
// Matrices are 16 floats, row-major, for row vectors (D3DX's layout); vectors are 3 floats. Outputs
// may alias inputs. No D3D or engine header is needed.
#ifndef RENDVK_ADAPTER_MATHS_H
#define RENDVK_ADAPTER_MATHS_H

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>

namespace rendvk {
namespace maths {

// out = a * b.
inline void matrixMultiply(float* out, const float* a, const float* b)
{
    float t[16];
    for (unsigned i = 0; i < 4; ++i)
        for (unsigned j = 0; j < 4; ++j)
            t[i * 4 + j] = a[i * 4 + 0] * b[0 * 4 + j] + a[i * 4 + 1] * b[1 * 4 + j] +
                           a[i * 4 + 2] * b[2 * 4 + j] + a[i * 4 + 3] * b[3 * 4 + j];
    for (unsigned i = 0; i < 16; ++i)
        out[i] = t[i];
}

// A rotation by `angle` radians about z.
inline void matrixRotationZ(float* out, float angle)
{
    for (unsigned i = 0; i < 16; ++i)
        out[i] = 0.0f;
    const float c = std::cos(angle), s = std::sin(angle);
    out[0] = out[5] = c;
    out[1] = s;
    out[4] = -s;
    out[10] = out[15] = 1.0f;
}

// The left-handed orthographic projection of a `w` by `h` view from depth `zn` to `zf` (depth 0..1).
inline void matrixOrthoLH(float* out, float w, float h, float zn, float zf)
{
    for (unsigned i = 0; i < 16; ++i)
        out[i] = 0.0f;
    out[0] = 2 / w;
    out[5] = 2 / h;
    out[10] = 1 / (zf - zn);
    out[14] = zn / (zn - zf);
    out[15] = 1.0f;
}

// The left-handed view from `eye` towards `at`, with `up` as the up direction.
inline void matrixLookAtLH(float* out, const float* eye, const float* at, const float* up)
{
    struct V { float x, y, z; };
    const auto norm = [](V v) {
        const float n = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
        return n ? V{v.x / n, v.y / n, v.z / n} : V{0.0f, 0.0f, 0.0f};
    };
    const auto cross = [](V a, V b) {
        return V{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
    };
    const V e{eye[0], eye[1], eye[2]};
    const V z = norm(V{at[0] - e.x, at[1] - e.y, at[2] - e.z});
    const V x = norm(cross(V{up[0], up[1], up[2]}, z));
    const V y = cross(z, x);
    for (unsigned i = 0; i < 16; ++i)
        out[i] = 0.0f;
    const V axes[] = {x, y, z};
    for (unsigned j = 0; j < 3; ++j)
    {
        const V v = axes[j];
        out[0 * 4 + j] = v.x;
        out[1 * 4 + j] = v.y;
        out[2 * 4 + j] = v.z;
        out[3 * 4 + j] = -(v.x * e.x + v.y * e.y + v.z * e.z);
    }
    out[15] = 1.0f;
}

// The bounding box of `n` points, the first at `first`, `stride` bytes apart. Nothing is written for
// no points or a stride under 12 bytes.
inline void boundingBox(const float* first, unsigned n, unsigned stride, float* lo, float* hi)
{
    if (!first || !n || stride < 12)
        return;
    float a[3], b[3], p[3];
    std::memcpy(a, first, 12);
    std::memcpy(b, first, 12);
    for (unsigned i = 1; i < n; ++i)
    {
        std::memcpy(p, reinterpret_cast<const unsigned char*>(first) + std::size_t(i) * stride, 12);
        for (unsigned c = 0; c < 3; ++c)
        {
            a[c] = std::min(a[c], p[c]);
            b[c] = std::max(b[c], p[c]);
        }
    }
    std::memcpy(lo, a, 12);
    std::memcpy(hi, b, 12);
}

// The bounding sphere of the same points: their mean as the centre and the farthest point's distance
// as the radius.
inline void boundingSphere(const float* first, unsigned n, unsigned stride, float* centre, float* radius)
{
    if (!first || !n || stride < 12)
        return;
    float c[3] = {0.0f, 0.0f, 0.0f}, p[3];
    for (unsigned i = 0; i < n; ++i)
    {
        std::memcpy(p, reinterpret_cast<const unsigned char*>(first) + std::size_t(i) * stride, 12);
        c[0] += p[0];
        c[1] += p[1];
        c[2] += p[2];
    }
    c[0] /= n;
    c[1] /= n;
    c[2] /= n;
    float r2 = 0.0f;
    for (unsigned i = 0; i < n; ++i)
    {
        std::memcpy(p, reinterpret_cast<const unsigned char*>(first) + std::size_t(i) * stride, 12);
        const float x = p[0] - c[0], y = p[1] - c[1], z = p[2] - c[2];
        r2 = std::max(r2, x * x + y * y + z * z);
    }
    std::memcpy(centre, c, 12);
    *radius = std::sqrt(r2);
}

} // namespace maths
} // namespace rendvk

#endif // RENDVK_ADAPTER_MATHS_H
