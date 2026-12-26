#include "odyssey/mdl.h"
#include "odyssey/binary_reader.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <sstream>

namespace odyssey {

namespace {

struct ArrayDef {
    uint32_t offset {0};
    uint32_t count {0};
    uint32_t count2 {0};
};

ArrayDef readArrayDef(BinaryReader& r, bool* ok) {
    ArrayDef a;
    a.offset = r.readUint32LE(ok);
    if (ok && !*ok) return a;
    a.count  = r.readUint32LE(ok);
    if (ok && !*ok) return a;
    a.count2 = r.readUint32LE(ok);
    return a;
}

bool isTSLFuncPtr(uint32_t ptr) {
    return ptr == kMdlModelFuncPtr1TslPC || ptr == kMdlModelFuncPtr1TslXbox;
}

float readFloatFromBytesLE(const uint8_t* p) {
    uint32_t bits = static_cast<uint32_t>(p[0]) |
                    (static_cast<uint32_t>(p[1]) << 8) |
                    (static_cast<uint32_t>(p[2]) << 16) |
                    (static_cast<uint32_t>(p[3]) << 24);
    float f = 0.0f;
    std::memcpy(&f, &bits, sizeof(float));
    return f;
}

class MdlParserImpl {
public:
    MdlParserImpl(const std::vector<uint8_t>& mdlBytes,
                  const std::vector<uint8_t>& mdxBytes,
                  ParsedModel& out,
                  std::string* err)
        : _mdl(mdlBytes), _mdxBytes(mdxBytes), _out(out), _err(err) {}

    bool parse() {
        if (_mdl.size() < 196) {
            setErr("MDL buffer too small (< 196 bytes)");
            return false;
        }
        bool ok = false;
        uint32_t magicZero = _mdl.readUint32LE(&ok);
        if (!ok || magicZero != 0) {
            setErr("Invalid binary MDL header (first 4 bytes must be 0; ASCII MDLs not supported directly)");
            return false;
        }
        /*uint32_t mdlSize =*/ _mdl.readUint32LE(&ok);
        /*uint32_t mdxSize =*/ _mdl.readUint32LE(&ok);

        // Geometry header (offset 12 = kMdlDataOffset)
        uint32_t funcPtr1 = _mdl.readUint32LE(&ok);
        /*uint32_t funcPtr2 =*/ _mdl.readUint32LE(&ok);
        _out.name = toLowerAscii(_mdl.readFixedString(32, &ok));
        uint32_t offRootNode = _mdl.readUint32LE(&ok);
        _out.totalNodes = _mdl.readUint32LE(&ok);
        _mdl.skip(24);
        /*uint32_t refCount =*/ _mdl.readUint32LE(&ok);
        /*uint8_t modelType =*/ _mdl.readUint8(&ok);
        _mdl.skip(3);

        // Model header
        _out.classification = _mdl.readUint8(&ok);
        /*uint8_t subClass =*/ _mdl.readUint8(&ok);
        _mdl.skip(1);
        _out.affectedByFog = (_mdl.readUint8(&ok) != 0);
        /*uint32_t numChildModels =*/ _mdl.readUint32LE(&ok);
        /*ArrayDef animArray =*/ readArrayDef(_mdl, &ok);
        /*uint32_t superModelRef =*/ _mdl.readUint32LE(&ok);

        _out.bbMin.x = _mdl.readFloatLE(&ok);
        _out.bbMin.y = _mdl.readFloatLE(&ok);
        _out.bbMin.z = _mdl.readFloatLE(&ok);
        _out.bbMax.x = _mdl.readFloatLE(&ok);
        _out.bbMax.y = _mdl.readFloatLE(&ok);
        _out.bbMax.z = _mdl.readFloatLE(&ok);
        _out.radius  = _mdl.readFloatLE(&ok);
        /*float animScale =*/ _mdl.readFloatLE(&ok);
        _out.superModelName = toLowerAscii(_mdl.readFixedString(32, &ok));
        if (_out.superModelName == "null") {
            _out.superModelName.clear();
        }
        /*uint32_t offAnimRoot =*/ _mdl.readUint32LE(&ok);
        _mdl.skip(4);
        /*uint32_t mdxSize2 =*/ _mdl.readUint32LE(&ok);
        /*uint32_t mdxOffset =*/ _mdl.readUint32LE(&ok);
        ArrayDef nameArray = readArrayDef(_mdl, &ok);
        if (!ok) {
            setErr("Truncated MDL model header");
            return false;
        }

        _out.isTSL = isTSLFuncPtr(funcPtr1);

        // Read node name table
        std::vector<uint32_t> nameOffsets = _mdl.readUint32ArrayAt(kMdlDataOffset + nameArray.offset, nameArray.count, &ok);
        if (!ok) {
            setErr("Invalid MDL node name offset table");
            return false;
        }
        _nodeNames.reserve(nameOffsets.size());
        for (uint32_t off : nameOffsets) {
            _nodeNames.push_back(toLowerAscii(_mdl.readCStringAt(kMdlDataOffset + off, 32, &ok)));
        }

        _out.vertices.clear();
        _out.indices.clear();
        _out.submeshes.clear();

        _calcMin = {std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
        _calcMax = {std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest()};

        if (!readNodeRecursive(offRootNode, Mat4::identity(), 0)) {
            return false;
        }

        if (!_out.vertices.empty()) {
            _out.bbMin = _calcMin;
            _out.bbMax = _calcMax;
            Vec3 ext = _calcMax - _calcMin;
            _out.radius = 0.5f * std::sqrt(ext.x * ext.x + ext.y * ext.y + ext.z * ext.z);
        }
        return true;
    }

private:
    void setErr(const std::string& msg) {
        if (_err) *_err = msg;
    }

    bool readNodeRecursive(uint32_t relOffset, const Mat4& parentWorld, int depth) {
        if (depth > 256) {
            setErr("MDL node hierarchy exceeded maximum recursion depth");
            return false;
        }
        size_t absOffset = static_cast<size_t>(kMdlDataOffset) + relOffset;
        if (!_mdl.seek(absOffset)) {
            setErr("MDL node offset out of bounds");
            return false;
        }

        bool ok = false;
        uint16_t flags     = _mdl.readUint16LE(&ok);
        /*uint16_t nodeNum =*/ _mdl.readUint16LE(&ok);
        uint16_t nameIndex = _mdl.readUint16LE(&ok);
        _mdl.skip(2);
        /*uint32_t offRoot =*/ _mdl.readUint32LE(&ok);
        /*uint32_t offPar  =*/ _mdl.readUint32LE(&ok);

        Vec3 restPos;
        restPos.x = _mdl.readFloatLE(&ok);
        restPos.y = _mdl.readFloatLE(&ok);
        restPos.z = _mdl.readFloatLE(&ok);

        Quat restRot;
        restRot.w = _mdl.readFloatLE(&ok);
        restRot.x = _mdl.readFloatLE(&ok);
        restRot.y = _mdl.readFloatLE(&ok);
        restRot.z = _mdl.readFloatLE(&ok);

        ArrayDef childArray = readArrayDef(_mdl, &ok);
        /*ArrayDef ctrlArray =*/ readArrayDef(_mdl, &ok);
        /*ArrayDef ctrlData  =*/ readArrayDef(_mdl, &ok);
        if (!ok) {
            setErr("Truncated MDL node header");
            return false;
        }

        std::string nodeName = (nameIndex < _nodeNames.size()) ? _nodeNames[nameIndex] : "node";
        Mat4 worldMtx = parentWorld * Mat4::fromTRS(restPos, restRot);

        if (nodeName == "headhook") {
            _out.hasHeadHook = true;
            _out.headHookMtx = worldMtx;
        }

        // Read child pointer list now before any subheaders alter _mdl cursor
        std::vector<uint32_t> childOffsets;
        if (childArray.count > 0) {
            childOffsets = _mdl.readUint32ArrayAt(kMdlDataOffset + childArray.offset, childArray.count, &ok);
            if (!ok) {
                setErr("Invalid MDL child offset array");
                return false;
            }
        }

        // In BioWare MDL node layouts, light/emitter/reference headers precede mesh if combined,
        // though in practice nodes are one specialization; handle in exact order matching reone:
        if (flags & MdlNodeFlags::Mesh) {
            if (!readMeshNode(flags, nodeName, worldMtx)) {
                return false;
            }
        }

        for (uint32_t childOff : childOffsets) {
            if (!readNodeRecursive(childOff, worldMtx, depth + 1)) {
                return false;
            }
        }
        return true;
    }

    bool readMeshNode(uint16_t flags, const std::string& nodeName, const Mat4& worldMtx) {
        bool ok = false;
        /*uint32_t fp1 =*/ _mdl.readUint32LE(&ok);
        /*uint32_t fp2 =*/ _mdl.readUint32LE(&ok);
        ArrayDef faceArray = readArrayDef(_mdl, &ok);
        _mdl.skip(6 * 4); // mesh bounding box
        /*float radius =*/ _mdl.readFloatLE(&ok);
        _mdl.skip(3 * 4); // average
        Vec3 diffuse;
        diffuse.x = _mdl.readFloatLE(&ok);
        diffuse.y = _mdl.readFloatLE(&ok);
        diffuse.z = _mdl.readFloatLE(&ok);
        Vec3 ambient;
        ambient.x = _mdl.readFloatLE(&ok);
        ambient.y = _mdl.readFloatLE(&ok);
        ambient.z = _mdl.readFloatLE(&ok);
        uint32_t transparencyHint = _mdl.readUint32LE(&ok);

        std::string tex1 = toLowerAscii(_mdl.readFixedString(32, &ok));
        std::string tex2 = toLowerAscii(_mdl.readFixedString(32, &ok));
        /*std::string tex3 =*/ _mdl.readFixedString(12, &ok);
        /*std::string tex4 =*/ _mdl.readFixedString(12, &ok);
        if (tex1 == "null") tex1.clear();
        if (tex2 == "null") tex2.clear();

        /*ArrayDef idxCountArr =*/ readArrayDef(_mdl, &ok);
        ArrayDef idxOffArr = readArrayDef(_mdl, &ok);
        /*ArrayDef invCntArr =*/ readArrayDef(_mdl, &ok);
        _mdl.skip(20); // 3 * 4 + 8 unknown
        /*uint32_t animUV =*/ _mdl.readUint32LE(&ok);
        _mdl.skip(16); // uvDirX, uvDirY, uvJitter, uvJitterSpeed

        uint32_t mdxVertexSize = _mdl.readUint32LE(&ok);
        /*uint32_t mdxDataFlags =*/ _mdl.readUint32LE(&ok);
        int32_t offMdxPos   = _mdl.readInt32LE(&ok);
        int32_t offMdxNorm  = _mdl.readInt32LE(&ok);
        /*int32_t offMdxClr =*/ _mdl.readInt32LE(&ok);
        int32_t offMdxUV1   = _mdl.readInt32LE(&ok);
        int32_t offMdxUV2   = _mdl.readInt32LE(&ok);
        _mdl.skip(12); // uv3, uv4, tanSpace
        _mdl.skip(12); // 3 * 4 unknown

        uint16_t numVertices = _mdl.readUint16LE(&ok);
        /*uint16_t numTextures =*/ _mdl.readUint16LE(&ok);
        uint8_t lightmapped = _mdl.readUint8(&ok);
        /*uint8_t rotTex =*/ _mdl.readUint8(&ok);
        /*uint8_t bgGeom =*/ _mdl.readUint8(&ok);
        /*uint8_t shadow =*/ _mdl.readUint8(&ok);
        /*uint8_t beaming =*/ _mdl.readUint8(&ok);
        uint8_t renderFlag = _mdl.readUint8(&ok);
        _mdl.skip(2);
        /*float totalArea =*/ _mdl.readFloatLE(&ok);
        _mdl.skip(4);
        if (_out.isTSL) {
            _mdl.skip(8);
        }
        uint32_t offMdxData  = _mdl.readUint32LE(&ok);
        uint32_t offMdlVerts = _mdl.readUint32LE(&ok);
        if (!ok) {
            setErr("Truncated MDL mesh header");
            return false;
        }

        // Skip non-rendered collision/walkmesh/door-portal helper meshes
        const bool isWalkmesh = (flags & MdlNodeFlags::AABB) != 0;
        const bool isUntexturedPortal = tex1.empty() &&
            (nodeName == "trans" || nodeName.find("ignore") != std::string::npos);
        if (renderFlag == 0 || (isWalkmesh && tex1.empty()) || isUntexturedPortal || numVertices == 0) {
            return true;
        }

        // In Odyssey binary MDLs, both rigid and skin mesh vertices are authored in their node's rest space
        const bool isSaber = (flags & MdlNodeFlags::Saber) != 0;
        const Mat4& xform = worldMtx;

        std::vector<OdysseyVertex> localVerts;

        if (isSaber) {
            uint32_t offSaberVerts = _mdl.readUint32LE(&ok);
            uint32_t offSaberUVs   = _mdl.readUint32LE(&ok);
            uint32_t offSaberNorms = _mdl.readUint32LE(&ok);
            if (!ok) return true;

            std::vector<float> sv = _mdl.readFloatArrayAt(kMdlDataOffset + offSaberVerts, 3u * numVertices, &ok);
            std::vector<float> st = _mdl.readFloatArrayAt(kMdlDataOffset + offSaberUVs,   2u * numVertices, &ok);
            std::vector<float> sn = _mdl.readFloatArrayAt(kMdlDataOffset + offSaberNorms, 3u * numVertices, &ok);
            if (!ok) return true;

            localVerts.resize(numVertices);
            for (uint16_t i = 0; i < numVertices; ++i) {
                Vec3 p = xform.transformPoint({sv[3 * i], sv[3 * i + 1], sv[3 * i + 2]});
                Vec3 n = xform.transformNormal({sn[3 * i], sn[3 * i + 1], sn[3 * i + 2]});
                localVerts[i] = {p.x, p.y, p.z, n.x, n.y, n.z, st[2 * i], st[2 * i + 1], 0.0f, 0.0f};
            }
        } else if (mdxVertexSize > 0 && !_mdxBytes.empty()) {
            size_t totalMdxBytes = static_cast<size_t>(numVertices) * mdxVertexSize;
            if (static_cast<size_t>(offMdxData) + totalMdxBytes > _mdxBytes.size()) {
                setErr("MDX vertex slice out of bounds for node " + nodeName);
                return false;
            }
            localVerts.resize(numVertices);
            for (uint16_t i = 0; i < numVertices; ++i) {
                const uint8_t* base = _mdxBytes.data() + offMdxData + static_cast<size_t>(i) * mdxVertexSize;
                Vec3 p{0.0f, 0.0f, 0.0f};
                if (offMdxPos >= 0 && static_cast<uint32_t>(offMdxPos + 12) <= mdxVertexSize) {
                    p.x = readFloatFromBytesLE(base + offMdxPos + 0);
                    p.y = readFloatFromBytesLE(base + offMdxPos + 4);
                    p.z = readFloatFromBytesLE(base + offMdxPos + 8);
                }
                Vec3 n{0.0f, 0.0f, 1.0f};
                if (offMdxNorm >= 0 && static_cast<uint32_t>(offMdxNorm + 12) <= mdxVertexSize) {
                    n.x = readFloatFromBytesLE(base + offMdxNorm + 0);
                    n.y = readFloatFromBytesLE(base + offMdxNorm + 4);
                    n.z = readFloatFromBytesLE(base + offMdxNorm + 8);
                }
                float u0 = 0.0f, v0 = 0.0f;
                if (offMdxUV1 >= 0 && static_cast<uint32_t>(offMdxUV1 + 8) <= mdxVertexSize) {
                    u0 = readFloatFromBytesLE(base + offMdxUV1 + 0);
                    v0 = readFloatFromBytesLE(base + offMdxUV1 + 4);
                }
                float u1 = u0, v1 = v0;
                if (offMdxUV2 >= 0 && static_cast<uint32_t>(offMdxUV2 + 8) <= mdxVertexSize) {
                    u1 = readFloatFromBytesLE(base + offMdxUV2 + 0);
                    v1 = readFloatFromBytesLE(base + offMdxUV2 + 4);
                }

                Vec3 wp = xform.transformPoint(p);
                Vec3 wn = xform.transformNormal(n);
                localVerts[i] = {wp.x, wp.y, wp.z, wn.x, wn.y, wn.z, u0, v0, u1, v1};
            }
        } else if (offMdlVerts > 0) {
            // Fallback to MDL embedded vertex positions when MDX stride is 0
            std::vector<float> mv = _mdl.readFloatArrayAt(kMdlDataOffset + offMdlVerts, 3u * numVertices, &ok);
            if (!ok) return true;
            localVerts.resize(numVertices);
            for (uint16_t i = 0; i < numVertices; ++i) {
                Vec3 wp = xform.transformPoint({mv[3 * i], mv[3 * i + 1], mv[3 * i + 2]});
                localVerts[i] = {wp.x, wp.y, wp.z, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f};
            }
        } else {
            return true;
        }

        // Read triangle indices from indicesOffsetArrayDef (or face table fallback)
        std::vector<uint16_t> localIndices;
        if (!isSaber && faceArray.count > 0) {
            bool gotIdxArray = false;
            if (idxOffArr.count > 0) {
                std::vector<uint32_t> ptrs = _mdl.readUint32ArrayAt(kMdlDataOffset + idxOffArr.offset, 1, &ok);
                if (ok && !ptrs.empty() && _mdl.seek(kMdlDataOffset + ptrs[0])) {
                    size_t idxCount = static_cast<size_t>(faceArray.count) * 3;
                    if (_mdl.canRead(idxCount * 2)) {
                        localIndices.resize(idxCount);
                        for (size_t k = 0; k < idxCount; ++k) {
                            localIndices[k] = _mdl.readUint16LE(&ok);
                        }
                        gotIdxArray = ok;
                    }
                }
            }
            if (!gotIdxArray) {
                // Fallback: read directly from 32-byte MDL Face structs
                if (_mdl.seek(kMdlDataOffset + faceArray.offset) &&
                    _mdl.canRead(static_cast<size_t>(faceArray.count) * 32)) {
                    localIndices.reserve(static_cast<size_t>(faceArray.count) * 3);
                    for (uint32_t f = 0; f < faceArray.count; ++f) {
                        _mdl.skip(26); // normal(12) + dist(4) + mat(4) + adj(6)
                        localIndices.push_back(_mdl.readUint16LE(&ok));
                        localIndices.push_back(_mdl.readUint16LE(&ok));
                        localIndices.push_back(_mdl.readUint16LE(&ok));
                    }
                }
            }
        }

        if (localIndices.empty() || localVerts.empty()) {
            return true;
        }

        // PICA200 uses uint16_t indices; ensure combined buffer stays <= 65535 vertices
        if (_out.vertices.size() + localVerts.size() > 65535) {
            return true;
        }

        uint16_t baseVertex = static_cast<uint16_t>(_out.vertices.size());
        for (const auto& v : localVerts) {
            _calcMin.x = std::min(_calcMin.x, v.px);
            _calcMin.y = std::min(_calcMin.y, v.py);
            _calcMin.z = std::min(_calcMin.z, v.pz);
            _calcMax.x = std::max(_calcMax.x, v.px);
            _calcMax.y = std::max(_calcMax.y, v.py);
            _calcMax.z = std::max(_calcMax.z, v.pz);
            _out.vertices.push_back(v);
        }

        ParsedSubmesh sub;
        sub.nodeName = nodeName;
        sub.diffuseTex = tex1;
        sub.lightmapTex = tex2;
        sub.diffuseColor = diffuse;
        sub.ambientColor = ambient;
        sub.lightmapped = (lightmapped != 0) && !tex2.empty();
        sub.render = (renderFlag != 0);
        sub.transparencyHint = transparencyHint;
        sub.hasTransparency = (transparencyHint > 0);
        sub.indexOffset = static_cast<uint32_t>(_out.indices.size());

        for (uint16_t idx : localIndices) {
            uint16_t clamped = (idx < localVerts.size()) ? idx : 0;
            _out.indices.push_back(static_cast<uint16_t>(baseVertex + clamped));
        }
        sub.indexCount = static_cast<uint32_t>(_out.indices.size()) - sub.indexOffset;
        _out.submeshes.push_back(std::move(sub));
        return true;
    }

    BinaryReader _mdl;
    const std::vector<uint8_t>& _mdxBytes;
    ParsedModel& _out;
    std::string* _err;
    std::vector<std::string> _nodeNames;
    Vec3 _calcMin {};
    Vec3 _calcMax {};
};

} // namespace

bool MdlMdxReader::load(const std::vector<uint8_t>& mdlBytes,
                        const std::vector<uint8_t>& mdxBytes,
                        ParsedModel& outModel,
                        std::string* err) {
    MdlParserImpl parser(mdlBytes, mdxBytes, outModel, err);
    return parser.parse();
}

void MdlMdxReader::weldHeadAndOverrideTextures(ParsedModel& body,
                                               const ParsedModel* head,
                                               const std::string& bodyTexOverride,
                                               const std::string& headTexOverride) {
    auto findPrimaryTex = [](const ParsedModel& m, const char* preferredNode) -> std::string {
        for (const auto& s : m.submeshes) {
            if (!s.diffuseTex.empty() && s.nodeName.find(preferredNode) != std::string::npos) {
                return s.diffuseTex;
            }
        }
        std::string best;
        uint32_t bestCount = 0;
        for (const auto& s : m.submeshes) {
            if (!s.diffuseTex.empty() && s.indexCount >= bestCount) {
                bestCount = s.indexCount;
                best = s.diffuseTex;
            }
        }
        return best;
    };

    if (!bodyTexOverride.empty()) {
        std::string lowBodyTex = toLowerAscii(bodyTexOverride);
        std::string primary = findPrimaryTex(body, "torso");
        for (auto& s : body.submeshes) {
            if (!s.diffuseTex.empty() && (s.diffuseTex == primary || primary.empty())) {
                s.diffuseTex = lowBodyTex;
            }
        }
    }

    if (!head || head->vertices.empty() || head->indices.empty()) {
        return;
    }
    if (body.vertices.size() + head->vertices.size() > 65535) {
        return;
    }

    std::string headPrimary = findPrimaryTex(*head, "head");
    std::string lowHeadTex = toLowerAscii(headTexOverride);

    const Mat4 hookMtx = body.hasHeadHook
        ? body.headHookMtx
        : Mat4::fromTRS({0.0f, 0.04f, 1.54f}, {});

    uint16_t baseVertex = static_cast<uint16_t>(body.vertices.size());
    for (const auto& hv : head->vertices) {
        Vec3 wp = hookMtx.transformPoint({hv.px, hv.py, hv.pz});
        Vec3 wn = hookMtx.transformNormal({hv.nx, hv.ny, hv.nz});
        body.vertices.push_back({wp.x, wp.y, wp.z, wn.x, wn.y, wn.z, hv.u0, hv.v0, hv.u1, hv.v1});
        body.bbMin.x = std::min(body.bbMin.x, wp.x);
        body.bbMin.y = std::min(body.bbMin.y, wp.y);
        body.bbMin.z = std::min(body.bbMin.z, wp.z);
        body.bbMax.x = std::max(body.bbMax.x, wp.x);
        body.bbMax.y = std::max(body.bbMax.y, wp.y);
        body.bbMax.z = std::max(body.bbMax.z, wp.z);
    }

    for (const auto& hs : head->submeshes) {
        ParsedSubmesh ns = hs;
        if (!lowHeadTex.empty() && !ns.diffuseTex.empty() && ns.diffuseTex == headPrimary) {
            ns.diffuseTex = lowHeadTex;
        }
        uint32_t newOff = static_cast<uint32_t>(body.indices.size());
        for (uint32_t k = 0; k < hs.indexCount && (hs.indexOffset + k) < head->indices.size(); ++k) {
            body.indices.push_back(static_cast<uint16_t>(baseVertex + head->indices[hs.indexOffset + k]));
        }
        ns.indexOffset = newOff;
        body.submeshes.push_back(std::move(ns));
    }

    Vec3 ext = body.bbMax - body.bbMin;
    body.radius = 0.5f * std::sqrt(ext.x * ext.x + ext.y * ext.y + ext.z * ext.z);
}

bool LytReader::loadBytes(const std::vector<uint8_t>& bytes, RoomLayout& outLayout, std::string* err) {
    std::string text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    return load(text, outLayout, err);
}

bool LytReader::load(const std::string& text, RoomLayout& outLayout, std::string* err) {
    outLayout.rooms.clear();
    std::istringstream iss(text);
    std::string line;
    enum class State { None, Layout, Rooms } state = State::None;
    int expectedRooms = 0;

    while (std::getline(iss, line)) {
        // Strip comments or CR
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        std::istringstream ls(line);
        std::vector<std::string> toks;
        std::string tok;
        while (ls >> tok) {
            toks.push_back(tok);
        }
        if (toks.empty() || toks[0][0] == '#') {
            continue;
        }
        std::string first = toLowerAscii(toks[0]);
        if (state == State::None) {
            if (first == "beginlayout") {
                state = State::Layout;
            }
        } else if (state == State::Layout) {
            if (first == "donelayout") {
                state = State::None;
            } else if (first == "roomcount" && toks.size() >= 2) {
                expectedRooms = std::atoi(toks[1].c_str());
                if (expectedRooms > 0) {
                    outLayout.rooms.reserve(static_cast<size_t>(expectedRooms));
                    state = State::Rooms;
                }
            }
        } else if (state == State::Rooms) {
            if (first == "trackcount" || first == "obstaclecount" || first == "doorhookcount" || first == "donelayout") {
                state = (first == "donelayout") ? State::None : State::Layout;
                continue;
            }
            if (toks.size() >= 4) {
                LayoutRoom room;
                room.modelName = toLowerAscii(toks[0]);
                room.position.x = static_cast<float>(std::atof(toks[1].c_str()));
                room.position.y = static_cast<float>(std::atof(toks[2].c_str()));
                room.position.z = static_cast<float>(std::atof(toks[3].c_str()));
                outLayout.rooms.push_back(std::move(room));
                if (static_cast<int>(outLayout.rooms.size()) >= expectedRooms) {
                    state = State::Layout;
                }
            }
        }
    }

    if (outLayout.rooms.empty()) {
        if (err) *err = "No rooms found in LYT file";
        return false;
    }
    return true;
}

} // namespace odyssey
