#include "odyssey/cooked.h"
#include "odyssey/binary_reader.h"
#include "odyssey/entities.h"
#include "odyssey/walkmesh.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace odyssey {

namespace {

void writeU8(std::vector<uint8_t>& b, uint8_t v) {
    b.push_back(v);
}

void writeU16LE(std::vector<uint8_t>& b, uint16_t v) {
    b.push_back(static_cast<uint8_t>(v & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
}

void writeU32LE(std::vector<uint8_t>& b, uint32_t v) {
    b.push_back(static_cast<uint8_t>(v & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}

void writeFloatLE(std::vector<uint8_t>& b, float f) {
    uint32_t bits = 0;
    std::memcpy(&bits, &f, sizeof(float));
    writeU32LE(b, bits);
}

void writeFixedStr(std::vector<uint8_t>& b, const std::string& s, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        b.push_back(i < s.size() ? static_cast<uint8_t>(s[i]) : 0u);
    }
}

bool writeBytesToFile(const std::string& path, const std::vector<uint8_t>& bytes, std::string* err) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) {
        if (err) *err = "Failed to open output file: " + path;
        return false;
    }
    if (!bytes.empty()) {
        if (std::fwrite(bytes.data(), 1, bytes.size(), f) != bytes.size()) {
            std::fclose(f);
            if (err) *err = "Short write to: " + path;
            return false;
        }
    }
    std::fclose(f);
    return true;
}

void appendQuad(CookedModel& mdl,
                const Vec3& p0, const Vec3& p1, const Vec3& p2, const Vec3& p3,
                const Vec3& normal,
                float uScale, float vScale,
                float lmU0, float lmV0, float lmU1, float lmV1) {
    uint16_t base = static_cast<uint16_t>(mdl.vertices.size());
    mdl.vertices.push_back({p0.x, p0.y, p0.z, normal.x, normal.y, normal.z, 0.0f,   0.0f,   lmU0, lmV0});
    mdl.vertices.push_back({p1.x, p1.y, p1.z, normal.x, normal.y, normal.z, uScale, 0.0f,   lmU1, lmV0});
    mdl.vertices.push_back({p2.x, p2.y, p2.z, normal.x, normal.y, normal.z, uScale, vScale, lmU1, lmV1});
    mdl.vertices.push_back({p3.x, p3.y, p3.z, normal.x, normal.y, normal.z, 0.0f,   vScale, lmU0, lmV1});

    mdl.indices.push_back(base + 0);
    mdl.indices.push_back(base + 1);
    mdl.indices.push_back(base + 2);
    mdl.indices.push_back(base + 0);
    mdl.indices.push_back(base + 2);
    mdl.indices.push_back(base + 3);
}

} // namespace

CookedTexture CookedIO::cookImage(const DecodedImage& src, uint16_t maxDim, bool generateMipmaps) {
    DecodedImage pot = TpcReader::resizeForPica(src, maxDim);
    PicaTexFormat fmt = TpcReader::chooseBest16BitFormat(pot);

    CookedTexture out;
    out.width = pot.width;
    out.height = pot.height;
    out.format = fmt;
    out.hasAlpha = pot.hasAlpha;
    out.isAdditive = pot.isAdditive;
    out.mipLevels = 1;
    out.swizzledData = TpcReader::swizzlePica200(pot, fmt);

    if (generateMipmaps) {
        DecodedImage cur = pot;
        // PICA200 hardware mipmaps require every level to remain >= 8x8 (8x8 Morton tile size)
        while (cur.width >= 16 && cur.height >= 16 && out.mipLevels < 16) {
            cur = TpcReader::downsample2x(cur);
            std::vector<uint8_t> mipBytes = TpcReader::swizzlePica200(cur, fmt);
            out.swizzledData.insert(out.swizzledData.end(), mipBytes.begin(), mipBytes.end());
            ++out.mipLevels;
        }
    }
    return out;
}

bool CookedIO::serializeK3DT(const CookedTexture& tex, std::vector<uint8_t>& outBytes) {
    outBytes.clear();
    outBytes.reserve(16 + tex.swizzledData.size());
    writeFixedStr(outBytes, "K3DT", 4);
    writeU16LE(outBytes, 2); // version 2: packs alpha, additive, and mip count into flags
    writeU8(outBytes, static_cast<uint8_t>(tex.format));
    uint8_t extraMips = (tex.mipLevels > 1) ? static_cast<uint8_t>(tex.mipLevels - 1) : 0u;
    uint8_t flags = (tex.hasAlpha ? 0x01u : 0u) |
                    (tex.isAdditive ? 0x02u : 0u) |
                    static_cast<uint8_t>(extraMips << 2);
    writeU8(outBytes, flags);
    writeU16LE(outBytes, tex.width);
    writeU16LE(outBytes, tex.height);
    writeU32LE(outBytes, static_cast<uint32_t>(tex.swizzledData.size()));
    outBytes.insert(outBytes.end(), tex.swizzledData.begin(), tex.swizzledData.end());
    return true;
}

bool CookedIO::deserializeK3DT(const std::vector<uint8_t>& bytes, CookedTexture& outTex, std::string* err) {
    if (bytes.size() < 16) {
        if (err) *err = "K3DT buffer too small";
        return false;
    }
    BinaryReader r(bytes);
    bool ok = false;
    std::string magic = r.readFixedString(4, &ok);
    uint16_t ver      = r.readUint16LE(&ok);
    uint8_t fmt       = r.readUint8(&ok);
    uint8_t flags     = r.readUint8(&ok);
    uint16_t w        = r.readUint16LE(&ok);
    uint16_t h        = r.readUint16LE(&ok);
    uint32_t dataSize = r.readUint32LE(&ok);
    if (!ok || magic != "K3DT" || (ver != 1 && ver != 2) || !r.canRead(dataSize)) {
        if (err) *err = "Invalid or truncated K3DT header";
        return false;
    }

    outTex.width = w;
    outTex.height = h;
    outTex.format = static_cast<PicaTexFormat>(fmt);
    if (ver == 1) {
        outTex.hasAlpha = (flags != 0);
        outTex.isAdditive = false;
        outTex.mipLevels = 1;
    } else {
        outTex.hasAlpha = (flags & 0x01u) != 0;
        outTex.isAdditive = (flags & 0x02u) != 0;
        outTex.mipLevels = static_cast<uint8_t>(1u + (flags >> 2));
    }
    outTex.swizzledData = r.readBytes(dataSize, &ok);
    return ok;
}

bool CookedIO::saveK3DT(const std::string& path, const CookedTexture& tex, std::string* err) {
    std::vector<uint8_t> buf;
    serializeK3DT(tex, buf);
    return writeBytesToFile(path, buf, err);
}

bool CookedIO::loadK3DT(const std::string& path, CookedTexture& outTex, std::string* err) {
    std::vector<uint8_t> buf;
    if (!BinaryReader::readFileBytes(path, buf)) {
        if (err) *err = "Failed to open K3DT: " + path;
        return false;
    }
    return deserializeK3DT(buf, outTex, err);
}

bool CookedIO::serializeK3DM(const CookedModel& mdl, std::vector<uint8_t>& outBytes) {
    outBytes.clear();
    outBytes.reserve(128 + mdl.submeshes.size() * 116 +
                     mdl.vertices.size() * sizeof(OdysseyVertex) +
                     mdl.indices.size() * sizeof(uint16_t));

    writeFixedStr(outBytes, "K3DM", 4);
    writeU16LE(outBytes, 1); // version 1
    writeU8(outBytes, mdl.classification);
    uint8_t flags = (mdl.isTSL ? 1u : 0u) | (mdl.affectedByFog ? 2u : 0u);
    writeU8(outBytes, flags);
    writeFixedStr(outBytes, mdl.name, 32);
    writeFixedStr(outBytes, mdl.superModelName, 32);

    writeFloatLE(outBytes, mdl.bbMin.x);
    writeFloatLE(outBytes, mdl.bbMin.y);
    writeFloatLE(outBytes, mdl.bbMin.z);
    writeFloatLE(outBytes, mdl.bbMax.x);
    writeFloatLE(outBytes, mdl.bbMax.y);
    writeFloatLE(outBytes, mdl.bbMax.z);
    writeFloatLE(outBytes, mdl.radius);

    writeU32LE(outBytes, static_cast<uint32_t>(mdl.submeshes.size()));
    writeU32LE(outBytes, static_cast<uint32_t>(mdl.vertices.size()));
    writeU32LE(outBytes, static_cast<uint32_t>(mdl.indices.size()));

    for (const auto& s : mdl.submeshes) {
        writeFixedStr(outBytes, s.nodeName, 32);
        writeFixedStr(outBytes, s.diffuseTex, 32);
        writeFixedStr(outBytes, s.lightmapTex, 32);
        writeFloatLE(outBytes, s.diffuseColor.x);
        writeFloatLE(outBytes, s.diffuseColor.y);
        writeFloatLE(outBytes, s.diffuseColor.z);
        writeFloatLE(outBytes, s.ambientColor.x);
        writeFloatLE(outBytes, s.ambientColor.y);
        writeFloatLE(outBytes, s.ambientColor.z);
        uint32_t sflags = (s.lightmapped ? 1u : 0u) |
                          (s.render ? 2u : 0u) |
                          (s.hasTransparency ? 4u : 0u);
        writeU32LE(outBytes, sflags);
        writeU32LE(outBytes, s.indexOffset);
        writeU32LE(outBytes, s.indexCount);
    }

    for (const auto& v : mdl.vertices) {
        writeFloatLE(outBytes, v.px);
        writeFloatLE(outBytes, v.py);
        writeFloatLE(outBytes, v.pz);
        writeFloatLE(outBytes, v.nx);
        writeFloatLE(outBytes, v.ny);
        writeFloatLE(outBytes, v.nz);
        writeFloatLE(outBytes, v.u0);
        writeFloatLE(outBytes, v.v0);
        writeFloatLE(outBytes, v.u1);
        writeFloatLE(outBytes, v.v1);
    }

    for (uint16_t idx : mdl.indices) {
        writeU16LE(outBytes, idx);
    }
    return true;
}

bool CookedIO::deserializeK3DM(const std::vector<uint8_t>& bytes, CookedModel& outMdl, std::string* err) {
    if (bytes.size() < 112) {
        if (err) *err = "K3DM buffer too small";
        return false;
    }
    BinaryReader r(bytes);
    bool ok = false;
    std::string magic = r.readFixedString(4, &ok);
    uint16_t ver      = r.readUint16LE(&ok);
    outMdl.classification = r.readUint8(&ok);
    uint8_t flags     = r.readUint8(&ok);
    outMdl.isTSL = (flags & 1u) != 0;
    outMdl.affectedByFog = (flags & 2u) != 0;
    outMdl.name = r.readFixedString(32, &ok);
    outMdl.superModelName = r.readFixedString(32, &ok);

    outMdl.bbMin.x = r.readFloatLE(&ok);
    outMdl.bbMin.y = r.readFloatLE(&ok);
    outMdl.bbMin.z = r.readFloatLE(&ok);
    outMdl.bbMax.x = r.readFloatLE(&ok);
    outMdl.bbMax.y = r.readFloatLE(&ok);
    outMdl.bbMax.z = r.readFloatLE(&ok);
    outMdl.radius  = r.readFloatLE(&ok);

    uint32_t numSub   = r.readUint32LE(&ok);
    uint32_t numVerts = r.readUint32LE(&ok);
    uint32_t numIdx   = r.readUint32LE(&ok);

    if (!ok || magic != "K3DM" || ver != 1) {
        if (err) *err = "Invalid K3DM header";
        return false;
    }

    outMdl.submeshes.resize(numSub);
    for (uint32_t i = 0; i < numSub; ++i) {
        ParsedSubmesh& s = outMdl.submeshes[i];
        s.nodeName    = r.readFixedString(32, &ok);
        s.diffuseTex  = r.readFixedString(32, &ok);
        s.lightmapTex = r.readFixedString(32, &ok);
        s.diffuseColor.x = r.readFloatLE(&ok);
        s.diffuseColor.y = r.readFloatLE(&ok);
        s.diffuseColor.z = r.readFloatLE(&ok);
        s.ambientColor.x = r.readFloatLE(&ok);
        s.ambientColor.y = r.readFloatLE(&ok);
        s.ambientColor.z = r.readFloatLE(&ok);
        uint32_t sflags  = r.readUint32LE(&ok);
        s.lightmapped    = (sflags & 1u) != 0;
        s.render         = (sflags & 2u) != 0;
        s.hasTransparency = (sflags & 4u) != 0;
        s.indexOffset    = r.readUint32LE(&ok);
        s.indexCount     = r.readUint32LE(&ok);
    }

    if (!ok || !r.canRead(static_cast<size_t>(numVerts) * 40 + static_cast<size_t>(numIdx) * 2)) {
        if (err) *err = "Truncated K3DM geometry payload";
        return false;
    }

    outMdl.vertices.resize(numVerts);
    for (uint32_t i = 0; i < numVerts; ++i) {
        OdysseyVertex& v = outMdl.vertices[i];
        v.px = r.readFloatLE(&ok);
        v.py = r.readFloatLE(&ok);
        v.pz = r.readFloatLE(&ok);
        v.nx = r.readFloatLE(&ok);
        v.ny = r.readFloatLE(&ok);
        v.nz = r.readFloatLE(&ok);
        v.u0 = r.readFloatLE(&ok);
        v.v0 = r.readFloatLE(&ok);
        v.u1 = r.readFloatLE(&ok);
        v.v1 = r.readFloatLE(&ok);
    }

    outMdl.indices.resize(numIdx);
    for (uint32_t i = 0; i < numIdx; ++i) {
        outMdl.indices[i] = r.readUint16LE(&ok);
    }
    return ok;
}

bool CookedIO::saveK3DM(const std::string& path, const CookedModel& mdl, std::string* err) {
    std::vector<uint8_t> buf;
    serializeK3DM(mdl, buf);
    return writeBytesToFile(path, buf, err);
}

bool CookedIO::loadK3DM(const std::string& path, CookedModel& outMdl, std::string* err) {
    std::vector<uint8_t> buf;
    if (!BinaryReader::readFileBytes(path, buf)) {
        if (err) *err = "Failed to open K3DM: " + path;
        return false;
    }
    return deserializeK3DM(buf, outMdl, err);
}

bool CookedIO::saveManifestLyt(const std::string& path, const RoomLayout& layout, std::string* err) {
    std::string txt = "# kotor3ds cooked module layout\nbeginlayout\n";
    txt += "   roomcount " + std::to_string(layout.rooms.size()) + "\n";
    for (const auto& rm : layout.rooms) {
        char line[128];
        std::snprintf(line, sizeof(line), "      %s %.3f %.3f %.3f\n",
                      rm.modelName.c_str(), rm.position.x, rm.position.y, rm.position.z);
        txt += line;
    }
    txt += "donelayout\n";
    std::vector<uint8_t> bytes(txt.begin(), txt.end());
    return writeBytesToFile(path, bytes, err);
}

// ============================================================================
// Clean-Room Procedural Republic Cruiser Demo Generator (zero BioWare assets)
// ============================================================================
bool CookedIO::generateCleanRoomDemo(const std::string& outDir, std::string* err) {
    // 1. Procedural sci-fi bulkhead metal hull panel texture (128x128)
    DecodedImage wallImg;
    wallImg.width = 128;
    wallImg.height = 128;
    wallImg.rgba.resize(128 * 128 * 4, 255);
    for (int y = 0; y < 128; ++y) {
        for (int x = 0; x < 128; ++x) {
            uint8_t* p = &wallImg.rgba[(y * 128 + x) * 4];
            bool seam = (x % 64 < 3) || (y % 64 < 3);
            bool redStripe = (y >= 74 && y <= 88);
            bool amberGlow = (y >= 54 && y <= 58) && ((x % 32) >= 6 && (x % 32) <= 26);
            if (amberGlow) {
                p[0] = 255; p[1] = 196; p[2] = 72; p[3] = 255;
            } else if (redStripe && !seam) {
                // Classic Old Republic crimson hull accent stripe
                p[0] = 158; p[1] = 42; p[2] = 38; p[3] = 255;
            } else if (seam) {
                p[0] = 44; p[1] = 48; p[2] = 56; p[3] = 255;
            } else {
                uint8_t grit = static_cast<uint8_t>(((x * 17 + y * 31) & 15) - 7);
                p[0] = static_cast<uint8_t>(142 + grit);
                p[1] = static_cast<uint8_t>(148 + grit);
                p[2] = static_cast<uint8_t>(158 + grit);
                p[3] = 255;
            }
        }
    }
    if (!saveK3DT(outDir + "/rep_wall01.k3dt", cookImage(wallImg, 128), err)) return false;

    // 2. Procedural deck grating floor texture (128x128)
    DecodedImage floorImg;
    floorImg.width = 128;
    floorImg.height = 128;
    floorImg.rgba.resize(128 * 128 * 4, 255);
    for (int y = 0; y < 128; ++y) {
        for (int x = 0; x < 128; ++x) {
            uint8_t* p = &floorImg.rgba[(y * 128 + x) * 4];
            bool border = (x < 6 || x >= 122 || y < 6 || y >= 122);
            bool grateHole = !border && ((x % 16 >= 4 && x % 16 <= 11) && (y % 8 >= 2 && y % 8 <= 5));
            bool guideLine = (x >= 58 && x <= 70);
            if (guideLine) {
                p[0] = 185; p[1] = 148; p[2] = 64; p[3] = 255;
            } else if (border) {
                p[0] = 110; p[1] = 116; p[2] = 126; p[3] = 255;
            } else if (grateHole) {
                p[0] = 38; p[1] = 42; p[2] = 50; p[3] = 255;
            } else {
                p[0] = 88; p[1] = 94; p[2] = 104; p[3] = 255;
            }
        }
    }
    if (!saveK3DT(outDir + "/rep_floor01.k3dt", cookImage(floorImg, 128), err)) return false;

    // 3. Procedural warm corridor lightmap (64x64) with overhead pool & emergency red bounce
    DecodedImage lmImg;
    lmImg.width = 64;
    lmImg.height = 64;
    lmImg.rgba.resize(64 * 64 * 4, 255);
    for (int y = 0; y < 64; ++y) {
        for (int x = 0; x < 64; ++x) {
            float fx = (x - 31.5f) / 31.5f;
            float fy = (y - 31.5f) / 31.5f;
            float dist = std::sqrt(fx * fx + fy * fy);
            float spot = std::max(0.28f, std::min(1.0f, 1.15f - 0.72f * dist));
            float warmRed = std::max(0.0f, 0.22f * (1.0f - std::abs(fy)));
            uint8_t* p = &lmImg.rgba[(y * 64 + x) * 4];
            p[0] = static_cast<uint8_t>(std::min(255.0f, (spot + warmRed) * 245.0f));
            p[1] = static_cast<uint8_t>(std::min(255.0f, spot * 230.0f));
            p[2] = static_cast<uint8_t>(std::min(255.0f, spot * 215.0f));
            p[3] = 255;
        }
    }
    if (!saveK3DT(outDir + "/rep_lm01.k3dt", cookImage(lmImg, 64, false), err)) return false;

    // 4. Procedural astromech utility droid texture (64x64 blue/silver chassis)
    DecodedImage droidImg;
    droidImg.width = 64;
    droidImg.height = 64;
    droidImg.rgba.resize(64 * 64 * 4, 255);
    for (int y = 0; y < 64; ++y) {
        for (int x = 0; x < 64; ++x) {
            uint8_t* p = &droidImg.rgba[(y * 64 + x) * 4];
            bool bluePanel = ((x / 16 + y / 16) % 2 == 0);
            bool eye = (x >= 28 && x <= 36 && y >= 42 && y <= 50);
            if (eye) {
                p[0] = 64; p[1] = 220; p[2] = 255; p[3] = 255;
            } else if (bluePanel) {
                p[0] = 46; p[1] = 98; p[2] = 178; p[3] = 255;
            } else {
                p[0] = 210; p[1] = 216; p[2] = 224; p[3] = 255;
            }
        }
    }
    if (!saveK3DT(outDir + "/droid_tex01.k3dt", cookImage(droidImg, 64), err)) return false;

    // 5. Build Corridor Room Segment Model (cruiser_rm01.k3dm) — KotOR Z-up coordinates!
    // Width X in [-2.5, +2.5], Length Y in [0.0, 10.0], Height Z in [0.0, 3.2]
    auto buildCorridorSegment = [&](const std::string& name, bool withBulkheadArch) -> CookedModel {
        CookedModel m;
        m.name = name;
        m.classification = 2; // Tile
        m.bbMin = {-2.5f, 0.0f, 0.0f};
        m.bbMax = { 2.5f, 10.0f, 3.2f};
        m.radius = 6.0f;

        // Submesh 0: Floor & Ceiling (rep_floor01 + rep_lm01)
        ParsedSubmesh floorSub;
        floorSub.nodeName = "deck_grate";
        floorSub.diffuseTex = "rep_floor01";
        floorSub.lightmapTex = "rep_lm01";
        floorSub.lightmapped = true;
        floorSub.indexOffset = 0;

        appendQuad(m,
                   {-2.5f,  0.0f, 0.0f}, { 2.5f,  0.0f, 0.0f},
                   { 2.5f, 10.0f, 0.0f}, {-2.5f, 10.0f, 0.0f},
                   {0.0f, 0.0f, 1.0f}, 2.0f, 4.0f, 0.05f, 0.05f, 0.95f, 0.95f);
        // Ceiling
        appendQuad(m,
                   {-2.5f, 10.0f, 3.2f}, { 2.5f, 10.0f, 3.2f},
                   { 2.5f,  0.0f, 3.2f}, {-2.5f,  0.0f, 3.2f},
                   {0.0f, 0.0f, -1.0f}, 2.0f, 4.0f, 0.1f, 0.1f, 0.9f, 0.9f);
        floorSub.indexCount = static_cast<uint32_t>(m.indices.size());
        m.submeshes.push_back(floorSub);

        // Submesh 1: Angled Cruiser Walls & Bulkhead Rib Pillars (rep_wall01 + rep_lm01)
        ParsedSubmesh wallSub;
        wallSub.nodeName = "hull_walls";
        wallSub.diffuseTex = "rep_wall01";
        wallSub.lightmapTex = "rep_lm01";
        wallSub.lightmapped = true;
        wallSub.indexOffset = static_cast<uint32_t>(m.indices.size());

        // Left wall (-X, facing +X)
        appendQuad(m,
                   {-2.5f, 10.0f, 0.0f}, {-2.5f,  0.0f, 0.0f},
                   {-2.5f,  0.0f, 3.2f}, {-2.5f, 10.0f, 3.2f},
                   {1.0f, 0.0f, 0.0f}, 4.0f, 1.0f, 0.05f, 0.1f, 0.95f, 0.9f);
        // Right wall (+X, facing -X)
        appendQuad(m,
                   { 2.5f,  0.0f, 0.0f}, { 2.5f, 10.0f, 0.0f},
                   { 2.5f, 10.0f, 3.2f}, { 2.5f,  0.0f, 3.2f},
                   {-1.0f, 0.0f, 0.0f}, 4.0f, 1.0f, 0.05f, 0.1f, 0.95f, 0.9f);

        if (withBulkheadArch) {
            // Far blast-door end wall at Y = 10.0
            appendQuad(m,
                       {-2.5f, 10.0f, 0.0f}, {-2.5f, 10.0f, 3.2f},
                       { 2.5f, 10.0f, 3.2f}, { 2.5f, 10.0f, 0.0f},
                       {0.0f, -1.0f, 0.0f}, 2.0f, 1.0f, 0.15f, 0.15f, 0.85f, 0.85f);
        } else {
            // Entry blast-door wall at Y = 0.0
            appendQuad(m,
                       {-2.5f, 0.0f, 0.0f}, { 2.5f, 0.0f, 0.0f},
                       { 2.5f, 0.0f, 3.2f}, {-2.5f, 0.0f, 3.2f},
                       {0.0f, 1.0f, 0.0f}, 2.0f, 1.0f, 0.15f, 0.15f, 0.85f, 0.85f);
        }

        // Angled structural cruiser ribs at Y = 5.0
        appendQuad(m,
                   {-2.5f, 4.7f, 0.0f}, {-1.95f, 4.7f, 0.0f},
                   {-1.95f, 4.7f, 3.2f}, {-2.5f, 4.7f, 3.2f},
                   {0.0f, -1.0f, 0.0f}, 0.5f, 1.0f, 0.3f, 0.2f, 0.7f, 0.8f);
        appendQuad(m,
                   {-1.95f, 4.7f, 0.0f}, {-1.95f, 5.3f, 0.0f},
                   {-1.95f, 5.3f, 3.2f}, {-1.95f, 4.7f, 3.2f},
                   {1.0f, 0.0f, 0.0f}, 0.5f, 1.0f, 0.4f, 0.2f, 0.8f, 0.8f);
        appendQuad(m,
                   {1.95f, 5.3f, 0.0f}, {1.95f, 4.7f, 0.0f},
                   {1.95f, 4.7f, 3.2f}, {1.95f, 5.3f, 3.2f},
                   {-1.0f, 0.0f, 0.0f}, 0.5f, 1.0f, 0.4f, 0.2f, 0.8f, 0.8f);
        appendQuad(m,
                   {1.95f, 4.7f, 0.0f}, {2.5f, 4.7f, 0.0f},
                   {2.5f, 4.7f, 3.2f}, {1.95f, 4.7f, 3.2f},
                   {0.0f, -1.0f, 0.0f}, 0.5f, 1.0f, 0.3f, 0.2f, 0.7f, 0.8f);

        wallSub.indexCount = static_cast<uint32_t>(m.indices.size()) - wallSub.indexOffset;
        m.submeshes.push_back(wallSub);
        return m;
    };

    CookedModel rm1 = buildCorridorSegment("cruiser_rm01", false);
    CookedModel rm2 = buildCorridorSegment("cruiser_rm02", true);
    if (!saveK3DM(outDir + "/cruiser_rm01.k3dm", rm1, err)) return false;
    if (!saveK3DM(outDir + "/cruiser_rm02.k3dm", rm2, err)) return false;

    // 6. Build Utility Astromech Droid Model (astro_droid.k3dm) placed in the corridor
    CookedModel droid;
    droid.name = "astro_droid";
    droid.classification = 4; // Character
    droid.bbMin = {-0.45f, -0.45f, 0.0f};
    droid.bbMax = { 0.45f,  0.45f, 1.25f};
    droid.radius = 0.85f;

    ParsedSubmesh dsub;
    dsub.nodeName = "chassis";
    dsub.diffuseTex = "droid_tex01";
    dsub.lightmapped = false;
    dsub.indexOffset = 0;

    constexpr int kSides = 8;
    constexpr float kPi = 3.14159265f;
    for (int i = 0; i < kSides; ++i) {
        float a0 = (2.0f * kPi * i) / kSides;
        float a1 = (2.0f * kPi * (i + 1)) / kSides;
        float c0 = std::cos(a0), s0 = std::sin(a0);
        float c1 = std::cos(a1), s1 = std::sin(a1);
        Vec3 n{0.5f * (c0 + c1), 0.5f * (s0 + s1), 0.0f};

        // Cylindrical body (Z = 0.15 .. 0.85, R = 0.36)
        appendQuad(droid,
                   {0.36f * c0, 0.36f * s0, 0.15f},
                   {0.36f * c1, 0.36f * s1, 0.15f},
                   {0.36f * c1, 0.36f * s1, 0.85f},
                   {0.36f * c0, 0.36f * s0, 0.85f},
                   n, 1.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f);

        // Tapered dome head (Z = 0.85 .. 1.18)
        Vec3 dn{0.5f * (c0 + c1), 0.5f * (s0 + s1), 0.55f};
        appendQuad(droid,
                   {0.35f * c0, 0.35f * s0, 0.85f},
                   {0.35f * c1, 0.35f * s1, 0.85f},
                   {0.14f * c1, 0.14f * s1, 1.18f},
                   {0.14f * c0, 0.14f * s0, 1.18f},
                   dn, 1.0f, 0.6f, 0.0f, 0.0f, 1.0f, 1.0f);
    }
    dsub.indexCount = static_cast<uint32_t>(droid.indices.size());
    droid.submeshes.push_back(dsub);
    if (!saveK3DM(outDir + "/astro_droid.k3dm", droid, err)) return false;

    // 6b. Build Cruiser Blast Door Model (demo_door.k3dm) spanning X in [-1.95, +1.95] at Y = 0
    CookedModel doorMdl;
    doorMdl.name = "demo_door";
    doorMdl.classification = 2;
    doorMdl.bbMin = {-1.95f, -0.10f, 0.0f};
    doorMdl.bbMax = { 1.95f,  0.10f, 3.10f};
    doorMdl.radius = 2.5f;
    ParsedSubmesh doorSub;
    doorSub.nodeName = "blast_panel";
    doorSub.diffuseTex = "rep_wall01";
    doorSub.lightmapped = false;
    doorSub.indexOffset = 0;
    appendQuad(doorMdl,
               {-1.95f, -0.08f, 0.0f}, { 1.95f, -0.08f, 0.0f},
               { 1.95f, -0.08f, 3.1f}, {-1.95f, -0.08f, 3.1f},
               {0.0f, -1.0f, 0.0f}, 2.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f);
    appendQuad(doorMdl,
               { 1.95f,  0.08f, 0.0f}, {-1.95f,  0.08f, 0.0f},
               {-1.95f,  0.08f, 3.1f}, { 1.95f,  0.08f, 3.1f},
               {0.0f,  1.0f, 0.0f}, 2.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f);
    doorSub.indexCount = static_cast<uint32_t>(doorMdl.indices.size());
    doorMdl.submeshes.push_back(doorSub);
    if (!saveK3DM(outDir + "/demo_door.k3dm", doorMdl, err)) return false;

    // 7. Save module room layout manifest.lyt, interactive entities/dialogue K3DE, and walkable deck K3DW
    RoomLayout lyt;
    lyt.rooms.push_back({"cruiser_rm01", {0.0f,  0.0f, 0.0f}});
    lyt.rooms.push_back({"cruiser_rm02", {0.0f, 10.0f, 0.0f}});
    if (!saveManifestLyt(outDir + "/manifest.lyt", lyt, err)) return false;

    CookedModuleEntities demoEnts;
    CookedEntity droidEnt;
    droidEnt.kind = EntityKind::Creature;
    droidEnt.tag = "t3_astro";
    droidEnt.name = "Republic Utility Droid";
    droidEnt.modelName = "astro_droid";
    droidEnt.conversation = "demo_astro01";
    droidEnt.position = {0.85f, 7.6f, 0.0f};
    droidEnt.yawRad = 3.14159265f;
    demoEnts.entities.push_back(droidEnt);

    CookedEntity doorEnt;
    doorEnt.kind = EntityKind::Door;
    doorEnt.tag = "sec_bulkhead";
    doorEnt.name = "Sector Bulkhead Door";
    doorEnt.modelName = "demo_door";
    doorEnt.position = {0.0f, 10.0f, 0.0f};
    doorEnt.yawRad = 0.0f;
    demoEnts.entities.push_back(doorEnt);

    CookedDialogue demoDlg;
    demoDlg.resRef = "demo_astro01";
    demoDlg.startingEntries.push_back(0);
    demoDlg.entries.push_back({"t3_astro", "BEEP-BOOP! [Alert: Hull breach detected in forward cruiser corridor. Bulkhead door sealed.]", "", {0, 1}});
    demoDlg.entries.push_back({"t3_astro", "DWEE-BEEP! [Override accepted. Approach the bulkhead door and press A to slide it open!]", "", {}});
    demoDlg.replies.push_back({"Transmit Republic security override code.", {1}});
    demoDlg.replies.push_back({"Stand by, little droid. [End Dialogue]", {}});
    demoEnts.dialogues.push_back(demoDlg);

    if (!EntityIO::saveK3DE(outDir + "/module.k3de", demoEnts, err)) return false;

    CookedWalkmesh demoWm;
    demoWm.spawnPos = {0.0f, 1.5f, 0.0f};
    demoWm.spawnYawRad = 1.5707963f;
    // Room 0 floor: X in [-2.2, 2.2], Y in [0.3, 10.0]
    demoWm.walkableTris.push_back({{-2.2f, 0.3f, 0.0f}, {2.2f, 0.3f, 0.0f}, {2.2f, 10.0f, 0.0f}, 0, 10});
    demoWm.walkableTris.push_back({{-2.2f, 0.3f, 0.0f}, {2.2f, 10.0f, 0.0f}, {-2.2f, 10.0f, 0.0f}, 0, 10});
    // Room 1 floor: X in [-2.2, 2.2], Y in [10.0, 19.7]
    demoWm.walkableTris.push_back({{-2.2f, 10.0f, 0.0f}, {2.2f, 10.0f, 0.0f}, {2.2f, 19.7f, 0.0f}, 1, 10});
    demoWm.walkableTris.push_back({{-2.2f, 10.0f, 0.0f}, {2.2f, 19.7f, 0.0f}, {-2.2f, 19.7f, 0.0f}, 1, 10});
    return WalkmeshIO::saveK3DW(outDir + "/module.k3dw", demoWm, err);
}

} // namespace odyssey
