#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

namespace odyssey {

// BioWare Aurora / Odyssey resource type IDs (matches reone & KotOR chitin.key)
enum class ResType : uint16_t {
    Res   = 0,
    Bmp   = 1,
    Tga   = 3,
    Wav   = 4,
    Ini   = 7,
    Txt   = 10,
    Mdl   = 2002,
    Nss   = 2009,
    Ncs   = 2010,
    Are   = 2012,
    Ifo   = 2014,
    Wok   = 2016,
    TwoDA = 2017,
    Tlk   = 2018,
    Txi   = 2022,
    Git   = 2023,
    Uti   = 2025,
    Utc   = 2027,
    Dlg   = 2029,
    Utt   = 2032,
    Dds   = 2033,
    Uts   = 2035,
    Gff   = 2037,
    Ute   = 2040,
    Utd   = 2042,
    Utp   = 2044,
    Gui   = 2047,
    Utm   = 2051,
    Dwk   = 2052,
    Pwk   = 2053,
    Jrl   = 2056,
    Mod   = 2057,
    Utw   = 2058,
    Ssf   = 2060,
    Lyt   = 3000,
    Vis   = 3001,
    Pth   = 3003,
    Lip   = 3004,
    Tpc   = 3007,
    Mdx   = 3008,
    Invalid = 0xFFFF
};

const char* resTypeToExt(ResType type);
ResType extToResType(const std::string& ext);

struct ResourceId {
    std::string resRef; // lowercase, max 16 chars
    ResType type {ResType::Invalid};

    bool operator==(const ResourceId& o) const {
        return type == o.type && resRef == o.resRef;
    }
};

struct ResourceIdHash {
    size_t operator()(const ResourceId& id) const noexcept {
        size_t h1 = std::hash<std::string>{}(id.resRef);
        size_t h2 = static_cast<size_t>(id.type);
        return h1 ^ (h2 + 0x9e3779b9 + (h1 << 6) + (h1 >> 2));
    }
};

// Matches libctru GPU_TEXCOLOR hardware enum values directly
enum class PicaTexFormat : uint8_t {
    RGBA8    = 0x0,
    RGB8     = 0x1,
    RGBA5551 = 0x2,
    RGB565   = 0x3,
    RGBA4    = 0x4,
    ETC1     = 0xC,
    ETC1A4   = 0xD
};

// Binary MDL constants (KotOR 1 & KotOR 2 / TSL, PC & Xbox)
constexpr uint32_t kMdlDataOffset = 12;
constexpr uint32_t kMdlModelFuncPtr1KotorPC   = 4273776;
constexpr uint32_t kMdlModelFuncPtr2KotorPC   = 4216096;
constexpr uint32_t kMdlModelFuncPtr1KotorXbox = 4254992;
constexpr uint32_t kMdlModelFuncPtr2KotorXbox = 4255008;
constexpr uint32_t kMdlModelFuncPtr1TslPC     = 4285200;
constexpr uint32_t kMdlModelFuncPtr1TslXbox   = 4285872;

struct MdlNodeFlags {
    static constexpr uint16_t Header    = 0x0001;
    static constexpr uint16_t Light     = 0x0002;
    static constexpr uint16_t Emitter   = 0x0004;
    static constexpr uint16_t Camera    = 0x0008;
    static constexpr uint16_t Reference = 0x0010;
    static constexpr uint16_t Mesh      = 0x0020;
    static constexpr uint16_t Skin      = 0x0040;
    static constexpr uint16_t Anim      = 0x0080;
    static constexpr uint16_t Dangly    = 0x0100;
    static constexpr uint16_t AABB      = 0x0200;
    static constexpr uint16_t Saber     = 0x0800;
};

struct Vec2 {
    float x {0.0f}, y {0.0f};
};

struct Vec3 {
    float x {0.0f}, y {0.0f}, z {0.0f};

    Vec3 operator+(const Vec3& o) const { return {x + o.x, y + o.y, z + o.z}; }
    Vec3 operator-(const Vec3& o) const { return {x - o.x, y - o.y, z - o.z}; }
    Vec3 operator*(float s) const { return {x * s, y * s, z * s}; }
};

struct Quat {
    // KotOR binary MDL stores orientation as (w, x, y, z)
    float w {1.0f}, x {0.0f}, y {0.0f}, z {0.0f};
};

struct Mat4 {
    // Column-major 4x4 matrix
    float m[16];

    static Mat4 identity() {
        Mat4 r{};
        r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1.0f;
        return r;
    }

    static Mat4 fromTRS(const Vec3& t, const Quat& q) {
        Mat4 r = identity();
        const float xx = q.x * q.x;
        const float yy = q.y * q.y;
        const float zz = q.z * q.z;
        const float xy = q.x * q.y;
        const float xz = q.x * q.z;
        const float yz = q.y * q.z;
        const float wx = q.w * q.x;
        const float wy = q.w * q.y;
        const float wz = q.w * q.z;

        r.m[0]  = 1.0f - 2.0f * (yy + zz);
        r.m[1]  = 2.0f * (xy + wz);
        r.m[2]  = 2.0f * (xz - wy);

        r.m[4]  = 2.0f * (xy - wz);
        r.m[5]  = 1.0f - 2.0f * (xx + zz);
        r.m[6]  = 2.0f * (yz + wx);

        r.m[8]  = 2.0f * (xz + wy);
        r.m[9]  = 2.0f * (yz - wx);
        r.m[10] = 1.0f - 2.0f * (xx + yy);

        r.m[12] = t.x;
        r.m[13] = t.y;
        r.m[14] = t.z;
        return r;
    }

    Mat4 operator*(const Mat4& b) const {
        Mat4 r{};
        for (int col = 0; col < 4; ++col) {
            for (int row = 0; row < 4; ++row) {
                r.m[col * 4 + row] =
                    m[0 * 4 + row] * b.m[col * 4 + 0] +
                    m[1 * 4 + row] * b.m[col * 4 + 1] +
                    m[2 * 4 + row] * b.m[col * 4 + 2] +
                    m[3 * 4 + row] * b.m[col * 4 + 3];
            }
        }
        return r;
    }

    Vec3 transformPoint(const Vec3& v) const {
        return {
            m[0] * v.x + m[4] * v.y + m[8]  * v.z + m[12],
            m[1] * v.x + m[5] * v.y + m[9]  * v.z + m[13],
            m[2] * v.x + m[6] * v.y + m[10] * v.z + m[14]
        };
    }

    Vec3 transformNormal(const Vec3& n) const {
        Vec3 out {
            m[0] * n.x + m[4] * n.y + m[8]  * n.z,
            m[1] * n.x + m[5] * n.y + m[9]  * n.z,
            m[2] * n.x + m[6] * n.y + m[10] * n.z
        };
        float len = std::sqrt(out.x * out.x + out.y * out.y + out.z * out.z);
        if (len > 1e-6f) {
            out.x /= len;
            out.y /= len;
            out.z /= len;
        }
        return out;
    }

    // Exact inverse of a rigid (rotation + translation) 4x4 column-major matrix
    Mat4 inverseRigid() const {
        Mat4 inv = identity();
        // Transpose upper-left 3x3 rotation
        inv.m[0]  = m[0]; inv.m[1]  = m[4]; inv.m[2]  = m[8];
        inv.m[4]  = m[1]; inv.m[5]  = m[5]; inv.m[6]  = m[9];
        inv.m[8]  = m[2]; inv.m[9]  = m[6]; inv.m[10] = m[10];
        // Translation = -R^T * t
        const float tx = m[12], ty = m[13], tz = m[14];
        inv.m[12] = -(inv.m[0] * tx + inv.m[4] * ty + inv.m[8]  * tz);
        inv.m[13] = -(inv.m[1] * tx + inv.m[5] * ty + inv.m[9]  * tz);
        inv.m[14] = -(inv.m[2] * tx + inv.m[6] * ty + inv.m[10] * tz);
        return inv;
    }
};

std::string toLowerAscii(std::string s);

} // namespace odyssey
