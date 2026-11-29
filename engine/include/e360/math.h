// Engine360 math: small vectors and 4x4 matrices for games.
// Convention (same as D3DX): row vectors, v' = v * M, matrices stored row-major. Upload with
// e360::setVertexConstants(reg, m.m, 4). In HLSL declare `row_major float4x4 M : register(cN);` and write
// `mul(float4(p,1), M)`. In GLSL declare `layout(location=N) uniform mat4 M;` and write `vec4(p,1) * M`.
// Projections are left-handed with depth 0..1 (D3D). The engine's backends map that for Xenos and WebGL.
#pragma once
#include <math.h>

namespace e360 {

struct Vec2 { float x = 0, y = 0; };
struct Vec3 {
    float x = 0, y = 0, z = 0;
    Vec3() {}
    Vec3(float x_, float y_, float z_) : x(x_), y(y_), z(z_) {}
    Vec3 operator+(Vec3 o) const { return {x + o.x, y + o.y, z + o.z}; }
    Vec3 operator-(Vec3 o) const { return {x - o.x, y - o.y, z - o.z}; }
    Vec3 operator*(float s) const { return {x * s, y * s, z * s}; }
    Vec3 operator-() const { return {-x, -y, -z}; }
    Vec3& operator+=(Vec3 o) { x += o.x, y += o.y, z += o.z; return *this; }
};
struct Vec4 { float x = 0, y = 0, z = 0, w = 0; };

inline float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float length(Vec3 a) { return sqrtf(dot(a, a)); }
inline Vec3 normalize(Vec3 a) { float l = length(a); return l > 1e-8f ? a * (1.0f / l) : Vec3(0, 0, 0); }
inline float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }
constexpr float kPi = 3.14159265358979f;

struct Mat4 {
    float m[16];  // row-major: m[row*4+col]
    static Mat4 identity() { Mat4 r{}; r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1; return r; }
    float& at(int row, int col) { return m[row * 4 + col]; }
    float at(int row, int col) const { return m[row * 4 + col]; }
};
inline Mat4 operator*(const Mat4& a, const Mat4& b) {
    Mat4 r{};
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) {
            float s = 0;
            for (int k = 0; k < 4; k++) s += a.at(i, k) * b.at(k, j);
            r.at(i, j) = s;
        }
    return r;
}
inline Vec3 transformPoint(Vec3 p, const Mat4& m) {
    return {p.x * m.m[0] + p.y * m.m[4] + p.z * m.m[8] + m.m[12], p.x * m.m[1] + p.y * m.m[5] + p.z * m.m[9] + m.m[13],
            p.x * m.m[2] + p.y * m.m[6] + p.z * m.m[10] + m.m[14]};
}
inline Mat4 translation(Vec3 t) { Mat4 r = Mat4::identity(); r.m[12] = t.x, r.m[13] = t.y, r.m[14] = t.z; return r; }
inline Mat4 scaling(Vec3 s) { Mat4 r = Mat4::identity(); r.m[0] = s.x, r.m[5] = s.y, r.m[10] = s.z; return r; }
inline Mat4 rotationX(float a) { Mat4 r = Mat4::identity(); float c = cosf(a), s = sinf(a); r.m[5] = c, r.m[6] = s, r.m[9] = -s, r.m[10] = c; return r; }
inline Mat4 rotationY(float a) { Mat4 r = Mat4::identity(); float c = cosf(a), s = sinf(a); r.m[0] = c, r.m[2] = -s, r.m[8] = s, r.m[10] = c; return r; }
inline Mat4 rotationZ(float a) { Mat4 r = Mat4::identity(); float c = cosf(a), s = sinf(a); r.m[0] = c, r.m[1] = s, r.m[4] = -s, r.m[5] = c; return r; }
// Left-handed view matrix (D3DXMatrixLookAtLH).
inline Mat4 lookAtLH(Vec3 eye, Vec3 target, Vec3 up) {
    Vec3 z = normalize(target - eye), x = normalize(cross(up, z)), y = cross(z, x);
    Mat4 r = Mat4::identity();
    r.m[0] = x.x, r.m[1] = y.x, r.m[2] = z.x;
    r.m[4] = x.y, r.m[5] = y.y, r.m[6] = z.y;
    r.m[8] = x.z, r.m[9] = y.z, r.m[10] = z.z;
    r.m[12] = -dot(x, eye), r.m[13] = -dot(y, eye), r.m[14] = -dot(z, eye);
    return r;
}
// Left-handed perspective, vertical field of view in radians, depth 0..1 (D3DXMatrixPerspectiveFovLH).
inline Mat4 perspectiveLH(float fovY, float aspect, float zn, float zf) {
    float ys = 1.0f / tanf(fovY * 0.5f), xs = ys / aspect;
    Mat4 r{};
    r.m[0] = xs, r.m[5] = ys, r.m[10] = zf / (zf - zn), r.m[11] = 1, r.m[14] = -zn * zf / (zf - zn);
    return r;
}
// Pixel-space orthographic projection: (0,0) top-left, (w,h) bottom-right, depth 0..1.
inline Mat4 orthoPixels(float w, float h) {
    Mat4 r = Mat4::identity();
    r.m[0] = 2.0f / w, r.m[5] = -2.0f / h, r.m[12] = -1, r.m[13] = 1;
    return r;
}

}  // namespace e360
