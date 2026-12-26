#include "odyssey/walkmesh.h"
#include "odyssey/binary_reader.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <sstream>

namespace odyssey {

namespace {

void pushU16LE(std::vector<uint8_t>& b, uint16_t v) {
    b.push_back(static_cast<uint8_t>(v & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
}

void pushU32LE(std::vector<uint8_t>& b, uint32_t v) {
    b.push_back(static_cast<uint8_t>(v & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}

void pushF32LE(std::vector<uint8_t>& b, float f) {
    uint32_t bits = 0;
    std::memcpy(&bits, &f, 4);
    pushU32LE(b, bits);
}

} // namespace

// KotOR 1 surfacemat.2da walkable flags:
// 1:Dirt, 3:Grass, 4:Stone, 5:Wood, 6:Water, 9:Carpet, 10:Metal,
// 11:Puddles, 12:Swamp, 13:Mud, 14:Leaves, 18:Door
bool WalkmeshIO::isWalkableSurfaceMaterial(uint32_t matId) {
    switch (matId) {
    case 1:
    case 3:
    case 4:
    case 5:
    case 6:
    case 9:
    case 10:
    case 11:
    case 12:
    case 13:
    case 14:
    case 18:
        return true;
    default:
        return false;
    }
}

bool WalkmeshIO::appendBwmWok(const std::vector<uint8_t>& wokBytes,
                              uint16_t roomIndex,
                              CookedWalkmesh& outWalk,
                              std::string* err) {
    if (wokBytes.size() < 136) {
        if (err) *err = "BWM buffer too small (< 136 bytes)";
        return false;
    }
    BinaryReader r(wokBytes);
    bool ok = false;
    std::string sig = r.readFixedString(8, &ok);
    if (!ok || sig != "BWM V1.0") {
        if (err) *err = "Invalid BWM signature: " + sig;
        return false;
    }

    /*uint32_t walkmeshType =*/ r.readUint32LE(&ok);
    r.skip(48); // hook vectors
    r.skip(12); // position

    uint32_t numVerts = r.readUint32LE(&ok);
    uint32_t offVerts = r.readUint32LE(&ok);
    uint32_t numFaces = r.readUint32LE(&ok);
    uint32_t offIdx   = r.readUint32LE(&ok);
    uint32_t offMats  = r.readUint32LE(&ok);
    if (!ok || numVerts == 0 || numFaces == 0) {
        return true;
    }

    std::vector<float> vcoords = r.readFloatArrayAt(offVerts, static_cast<size_t>(numVerts) * 3, &ok);
    if (!ok) return false;
    std::vector<uint32_t> indices = r.readUint32ArrayAt(offIdx, static_cast<size_t>(numFaces) * 3, &ok);
    if (!ok) return false;
    std::vector<uint32_t> mats = r.readUint32ArrayAt(offMats, numFaces, &ok);
    if (!ok) return false;

    for (uint32_t f = 0; f < numFaces; ++f) {
        uint32_t mat = mats[f];
        if (!isWalkableSurfaceMaterial(mat)) {
            continue;
        }
        uint32_t i0 = indices[3 * f + 0];
        uint32_t i1 = indices[3 * f + 1];
        uint32_t i2 = indices[3 * f + 2];
        if (i0 >= numVerts || i1 >= numVerts || i2 >= numVerts) {
            continue;
        }
        WalkTriangle tri;
        tri.v0 = {vcoords[3 * i0], vcoords[3 * i0 + 1], vcoords[3 * i0 + 2]};
        tri.v1 = {vcoords[3 * i1], vcoords[3 * i1 + 1], vcoords[3 * i1 + 2]};
        tri.v2 = {vcoords[3 * i2], vcoords[3 * i2 + 1], vcoords[3 * i2 + 2]};
        tri.roomIndex = roomIndex;
        tri.material = static_cast<uint16_t>(mat);
        outWalk.walkableTris.push_back(tri);
    }
    return true;
}

bool CookedWalkmesh::sampleFloor(float x, float y, float currentFootZ, float& outFloorZ, uint16_t& outRoomIdx) const {
    bool found = false;
    float bestDiff = 1e9f;
    constexpr float kEps = -1e-3f;
    constexpr float kMaxStepUp = 0.85f;
    constexpr float kMaxStepDown = 2.50f;

    for (const auto& t : walkableTris) {
        // Quick 2D AABB reject
        float minX = t.v0.x < t.v1.x ? (t.v0.x < t.v2.x ? t.v0.x : t.v2.x) : (t.v1.x < t.v2.x ? t.v1.x : t.v2.x);
        float maxX = t.v0.x > t.v1.x ? (t.v0.x > t.v2.x ? t.v0.x : t.v2.x) : (t.v1.x > t.v2.x ? t.v1.x : t.v2.x);
        if (x < minX - 0.02f || x > maxX + 0.02f) continue;

        float minY = t.v0.y < t.v1.y ? (t.v0.y < t.v2.y ? t.v0.y : t.v2.y) : (t.v1.y < t.v2.y ? t.v1.y : t.v2.y);
        float maxY = t.v0.y > t.v1.y ? (t.v0.y > t.v2.y ? t.v0.y : t.v2.y) : (t.v1.y > t.v2.y ? t.v1.y : t.v2.y);
        if (y < minY - 0.02f || y > maxY + 0.02f) continue;

        // 2D Barycentric test in XY plane
        float denom = (t.v1.y - t.v2.y) * (t.v0.x - t.v2.x) + (t.v2.x - t.v1.x) * (t.v0.y - t.v2.y);
        if (std::fabs(denom) < 1e-6f) continue;

        float w0 = ((t.v1.y - t.v2.y) * (x - t.v2.x) + (t.v2.x - t.v1.x) * (y - t.v2.y)) / denom;
        float w1 = ((t.v2.y - t.v0.y) * (x - t.v2.x) + (t.v0.x - t.v2.x) * (y - t.v2.y)) / denom;
        float w2 = 1.0f - w0 - w1;

        if (w0 >= kEps && w1 >= kEps && w2 >= kEps) {
            float z = w0 * t.v0.z + w1 * t.v1.z + w2 * t.v2.z;
            float dz = z - currentFootZ;
            if (dz <= kMaxStepUp && dz >= -kMaxStepDown) {
                float adz = std::fabs(dz);
                if (adz < bestDiff) {
                    bestDiff = adz;
                    outFloorZ = z;
                    outRoomIdx = t.roomIndex;
                    found = true;
                }
            }
        }
    }
    return found;
}

bool WalkmeshIO::saveK3DW(const std::string& path, const CookedWalkmesh& wm, std::string* err) {
    std::vector<uint8_t> out;
    out.reserve(28 + wm.walkableTris.size() * 40);
    out.push_back('K'); out.push_back('3'); out.push_back('D'); out.push_back('W');
    pushU32LE(out, 1); // version 1
    pushF32LE(out, wm.spawnPos.x);
    pushF32LE(out, wm.spawnPos.y);
    pushF32LE(out, wm.spawnPos.z);
    pushF32LE(out, wm.spawnYawRad);
    pushU32LE(out, static_cast<uint32_t>(wm.walkableTris.size()));

    for (const auto& t : wm.walkableTris) {
        pushF32LE(out, t.v0.x); pushF32LE(out, t.v0.y); pushF32LE(out, t.v0.z);
        pushF32LE(out, t.v1.x); pushF32LE(out, t.v1.y); pushF32LE(out, t.v1.z);
        pushF32LE(out, t.v2.x); pushF32LE(out, t.v2.y); pushF32LE(out, t.v2.z);
        pushU16LE(out, t.roomIndex);
        pushU16LE(out, t.material);
    }

    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) {
        if (err) *err = "Failed opening K3DW output: " + path;
        return false;
    }
    bool ok = (std::fwrite(out.data(), 1, out.size(), f) == out.size());
    std::fclose(f);
    return ok;
}

bool WalkmeshIO::loadK3DW(const std::string& path, CookedWalkmesh& outWm, std::string* err) {
    std::vector<uint8_t> buf;
    if (!BinaryReader::readFileBytes(path, buf) || buf.size() < 28) {
        if (err) *err = "Failed reading K3DW: " + path;
        return false;
    }
    BinaryReader r(buf);
    bool ok = false;
    std::string magic = r.readFixedString(4, &ok);
    uint32_t ver = r.readUint32LE(&ok);
    if (!ok || magic != "K3DW" || ver != 1) {
        if (err) *err = "Invalid K3DW header";
        return false;
    }
    outWm.spawnPos.x = r.readFloatLE(&ok);
    outWm.spawnPos.y = r.readFloatLE(&ok);
    outWm.spawnPos.z = r.readFloatLE(&ok);
    outWm.spawnYawRad = r.readFloatLE(&ok);
    uint32_t count = r.readUint32LE(&ok);
    if (!ok || !r.canRead(static_cast<size_t>(count) * 40)) {
        if (err) *err = "Truncated K3DW triangles";
        return false;
    }
    outWm.walkableTris.resize(count);
    for (uint32_t i = 0; i < count; ++i) {
        WalkTriangle& t = outWm.walkableTris[i];
        t.v0.x = r.readFloatLE(&ok); t.v0.y = r.readFloatLE(&ok); t.v0.z = r.readFloatLE(&ok);
        t.v1.x = r.readFloatLE(&ok); t.v1.y = r.readFloatLE(&ok); t.v1.z = r.readFloatLE(&ok);
        t.v2.x = r.readFloatLE(&ok); t.v2.y = r.readFloatLE(&ok); t.v2.z = r.readFloatLE(&ok);
        t.roomIndex = r.readUint16LE(&ok);
        t.material  = r.readUint16LE(&ok);
    }
    return ok;
}

bool WalkmeshIO::parseVisBytes(const std::vector<uint8_t>& visBytes, VisibilityGraph& outVis) {
    std::string txt(reinterpret_cast<const char*>(visBytes.data()), visBytes.size());
    return parseVisText(txt, outVis);
}

bool WalkmeshIO::parseVisText(const std::string& visText, VisibilityGraph& outVis) {
    outVis.clear();
    std::istringstream iss(visText);
    std::string line;
    std::string currentParent;
    int remaining = 0;

    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::istringstream ls(line);
        std::string first;
        if (!(ls >> first) || first[0] == '#') continue;

        if (remaining > 0) {
            outVis[currentParent].insert(toLowerAscii(first));
            --remaining;
        } else {
            int count = 0;
            if (ls >> count) {
                currentParent = toLowerAscii(first);
                outVis[currentParent].insert(currentParent); // Always visible from self
                remaining = count;
            }
        }
    }
    return !outVis.empty();
}

} // namespace odyssey
