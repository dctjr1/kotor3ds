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
                  std::string* err,
                  const MdlAnimPose* pose)
        : _mdl(mdlBytes), _mdxBytes(mdxBytes), _out(out), _err(err), _pose(pose) {}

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

        _bindWorld.assign(_nodeNames.size(), Mat4::identity());
        _animWorld.assign(_nodeNames.size(), Mat4::identity());
        if (!buildSkeletonRecursive(offRootNode, Mat4::identity(), Mat4::identity(), 0)) {
            return false;
        }

        _out.vertices.clear();
        _out.indices.clear();
        _out.submeshes.clear();

        _calcMin = {std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
        _calcMax = {std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest()};

        if (!readNodeRecursive(offRootNode, Mat4::identity(), Mat4::identity(), 0)) {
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

    // Pass 1: Precompute both bind-pose and posed world matrices for every skeleton node
    bool buildSkeletonRecursive(uint32_t relOffset, const Mat4& parentBind, const Mat4& parentAnim, int depth) {
        if (depth > 256) return false;
        size_t absOffset = static_cast<size_t>(kMdlDataOffset) + relOffset;
        if (!_mdl.seek(absOffset)) return false;

        bool ok = false;
        /*uint16_t flags =*/ _mdl.readUint16LE(&ok);
        /*uint16_t nodeNum =*/ _mdl.readUint16LE(&ok);
        uint16_t nameIndex = _mdl.readUint16LE(&ok);
        _mdl.skip(10);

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
        if (!ok) return false;

        std::string nodeName = (nameIndex < _nodeNames.size()) ? _nodeNames[nameIndex] : "node";
        Mat4 bindMtx = parentBind * Mat4::fromTRS(restPos, restRot);

        Vec3 animPos = restPos;
        Quat animRot = restRot;
        if (_pose && !_pose->empty()) {
            if (nodeName != "rootdummy" && nodeName != "cutscenedummy") {
                auto pit = _pose->posOverrides.find(nodeName);
                if (pit != _pose->posOverrides.end()) {
                    animPos = pit->second;
                }
            }
            auto rit = _pose->rotOverrides.find(nodeName);
            if (rit != _pose->rotOverrides.end()) {
                animRot = rit->second;
            }
        }
        Mat4 animMtx = parentAnim * Mat4::fromTRS(animPos, animRot);

        if (nameIndex < _nodeNames.size()) {
            _bindWorld[nameIndex] = bindMtx;
            _animWorld[nameIndex] = animMtx;
        }
        if (nodeName == "headhook") {
            _out.hasHeadHook = true;
            _out.headHookMtx = animMtx;
        }

        std::vector<uint32_t> childOffsets;
        if (childArray.count > 0) {
            childOffsets = _mdl.readUint32ArrayAt(kMdlDataOffset + childArray.offset, childArray.count, &ok);
            if (!ok) return false;
        }
        for (uint32_t ch : childOffsets) {
            if (!buildSkeletonRecursive(ch, bindMtx, animMtx, depth + 1)) return false;
        }
        return true;
    }

    bool readNodeRecursive(uint32_t relOffset, const Mat4& parentBind, const Mat4& parentAnim, int depth) {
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
        Mat4 bindMtx = (nameIndex < _bindWorld.size()) ? _bindWorld[nameIndex] : (parentBind * Mat4::fromTRS(restPos, restRot));
        Mat4 animMtx = (nameIndex < _animWorld.size()) ? _animWorld[nameIndex] : (parentAnim * Mat4::fromTRS(restPos, restRot));

        std::vector<uint32_t> childOffsets;
        if (childArray.count > 0) {
            childOffsets = _mdl.readUint32ArrayAt(kMdlDataOffset + childArray.offset, childArray.count, &ok);
            if (!ok) {
                setErr("Invalid MDL child offset array");
                return false;
            }
        }

        if (flags & MdlNodeFlags::Mesh) {
            if (!readMeshNode(flags, nodeName, bindMtx, animMtx)) {
                return false;
            }
        }

        for (uint32_t childOff : childOffsets) {
            if (!readNodeRecursive(childOff, bindMtx, animMtx, depth + 1)) {
                return false;
            }
        }
        return true;
    }

    bool readMeshNode(uint16_t flags, const std::string& nodeName, const Mat4& bindMtx, const Mat4& animMtx) {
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

        const bool isSkin = (flags & MdlNodeFlags::Skin) != 0;
        uint32_t offMdxWeights = 0;
        uint32_t offMdxBones   = 0;
        std::vector<Mat4> boneDeltas;
        std::vector<bool> boneValid;

        if (isSkin && _pose && !_pose->empty()) {
            _mdl.skip(12); // unknown ArrayDef in Skin subheader
            offMdxWeights       = _mdl.readUint32LE(&ok);
            offMdxBones         = _mdl.readUint32LE(&ok);
            uint32_t offBoneMap = _mdl.readUint32LE(&ok);
            uint32_t numBones   = _mdl.readUint32LE(&ok);
            if (ok && numBones > 0 && numBones <= 256) {
                std::vector<float> bmap = _mdl.readFloatArrayAt(kMdlDataOffset + offBoneMap, numBones, &ok);
                if (ok) {
                    boneDeltas.assign(64, Mat4::identity());
                    boneValid.assign(64, false);
                    for (uint32_t nIdx = 0; nIdx < numBones && nIdx < _bindWorld.size(); ++nIdx) {
                        int bIdx = static_cast<int>(bmap[nIdx]);
                        if (bIdx >= 0 && bIdx < 64) {
                            boneDeltas[static_cast<size_t>(bIdx)] = _animWorld[nIdx] * _bindWorld[nIdx].inverseRigid();
                            boneValid[static_cast<size_t>(bIdx)] = true;
                        }
                    }
                }
            }
        }

        // Skip non-rendered collision/walkmesh/door-portal helper meshes
        const bool isWalkmesh = (flags & MdlNodeFlags::AABB) != 0;
        const bool isUntexturedPortal = tex1.empty() &&
            (nodeName == "trans" || nodeName.find("ignore") != std::string::npos);
        if (renderFlag == 0 || (isWalkmesh && tex1.empty()) || isUntexturedPortal || numVertices == 0) {
            return true;
        }

        const bool isSaber = (flags & MdlNodeFlags::Saber) != 0;
        const Mat4& rigidXform = animMtx;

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
                Vec3 p = rigidXform.transformPoint({sv[3 * i], sv[3 * i + 1], sv[3 * i + 2]});
                Vec3 n = rigidXform.transformNormal({sn[3 * i], sn[3 * i + 1], sn[3 * i + 2]});
                localVerts[i] = {p.x, p.y, p.z, n.x, n.y, n.z, st[2 * i], st[2 * i + 1], 0.0f, 0.0f};
            }
        } else if (mdxVertexSize > 0 && !_mdxBytes.empty()) {
            size_t totalMdxBytes = static_cast<size_t>(numVertices) * mdxVertexSize;
            if (static_cast<size_t>(offMdxData) + totalMdxBytes > _mdxBytes.size()) {
                setErr("MDX vertex slice out of bounds for node " + nodeName);
                return false;
            }
            const bool canSkin = isSkin && !boneDeltas.empty() &&
                                 (offMdxWeights + 16 <= mdxVertexSize) &&
                                 (offMdxBones + 16 <= mdxVertexSize);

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

                Vec3 wp, wn;
                if (canSkin) {
                    Vec3 bindPos = bindMtx.transformPoint(p);
                    Vec3 bindNrm = bindMtx.transformNormal(n);
                    Vec3 sumP{0.0f, 0.0f, 0.0f};
                    Vec3 sumN{0.0f, 0.0f, 0.0f};
                    float totalW = 0.0f;
                    for (int k = 0; k < 4; ++k) {
                        float w = readFloatFromBytesLE(base + offMdxWeights + k * 4);
                        int bIdx = static_cast<int>(readFloatFromBytesLE(base + offMdxBones + k * 4));
                        if (w > 1e-4f && bIdx >= 0 && static_cast<size_t>(bIdx) < boneValid.size() &&
                            boneValid[static_cast<size_t>(bIdx)]) {
                            const Mat4& dm = boneDeltas[static_cast<size_t>(bIdx)];
                            sumP = sumP + dm.transformPoint(bindPos) * w;
                            sumN = sumN + dm.transformNormal(bindNrm) * w;
                            totalW += w;
                        }
                    }
                    if (totalW > 1e-4f) {
                        wp = sumP * (1.0f / totalW);
                        float nl = std::sqrt(sumN.x * sumN.x + sumN.y * sumN.y + sumN.z * sumN.z);
                        wn = (nl > 1e-5f) ? (sumN * (1.0f / nl)) : bindNrm;
                    } else {
                        wp = bindPos;
                        wn = bindNrm;
                    }
                } else {
                    wp = rigidXform.transformPoint(p);
                    wn = rigidXform.transformNormal(n);
                }
                localVerts[i] = {wp.x, wp.y, wp.z, wn.x, wn.y, wn.z, u0, v0, u1, v1};
            }
        } else if (offMdlVerts > 0) {
            std::vector<float> mv = _mdl.readFloatArrayAt(kMdlDataOffset + offMdlVerts, 3u * numVertices, &ok);
            if (!ok) return true;
            localVerts.resize(numVertices);
            for (uint16_t i = 0; i < numVertices; ++i) {
                Vec3 wp = rigidXform.transformPoint({mv[3 * i], mv[3 * i + 1], mv[3 * i + 2]});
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
                if (_mdl.seek(kMdlDataOffset + faceArray.offset) &&
                    _mdl.canRead(static_cast<size_t>(faceArray.count) * 32)) {
                    localIndices.reserve(static_cast<size_t>(faceArray.count) * 3);
                    for (uint32_t f = 0; f < faceArray.count; ++f) {
                        _mdl.skip(26);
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
    const MdlAnimPose* _pose {nullptr};
    std::vector<std::string> _nodeNames;
    std::vector<Mat4> _bindWorld;
    std::vector<Mat4> _animWorld;
    Vec3 _calcMin {};
    Vec3 _calcMax {};
};

} // namespace

bool MdlMdxReader::load(const std::vector<uint8_t>& mdlBytes,
                        const std::vector<uint8_t>& mdxBytes,
                        ParsedModel& outModel,
                        std::string* err,
                        const MdlAnimPose* animPose) {
    MdlParserImpl parser(mdlBytes, mdxBytes, outModel, err, animPose);
    return parser.parse();
}

bool MdlMdxReader::extractAnimationPose(const std::vector<uint8_t>& mdlBytes,
                                        const std::string& animName,
                                        MdlAnimPose& outPose,
                                        std::string* outSuperModel) {
    outPose = MdlAnimPose{};
    if (mdlBytes.size() < 196) return false;

    BinaryReader r(mdlBytes);
    bool ok = false;
    if (r.readUint32LE(&ok) != 0 || !ok) return false;

    // Supermodel name at offset 12 + 80 + 56 = 148
    std::string superName = toLowerAscii(r.readCStringAt(kMdlDataOffset + 80 + 56, 32, &ok));
    if (superName == "null") superName.clear();
    if (outSuperModel) *outSuperModel = superName;

    // Node name table at offset 12 + 184 = 196
    if (!r.seek(kMdlDataOffset + 184)) return false;
    ArrayDef nameArr = readArrayDef(r, &ok);
    if (!ok || nameArr.count == 0) return false;
    std::vector<uint32_t> namePtrs = r.readUint32ArrayAt(kMdlDataOffset + nameArr.offset, nameArr.count, &ok);
    if (!ok) return false;

    std::vector<std::string> nodeNames;
    nodeNames.reserve(namePtrs.size());
    for (uint32_t off : namePtrs) {
        nodeNames.push_back(toLowerAscii(r.readCStringAt(kMdlDataOffset + off, 32, &ok)));
    }

    // Animation array at offset 12 + 80 + 8 = 100
    if (!r.seek(kMdlDataOffset + 88)) return false;
    ArrayDef animArr = readArrayDef(r, &ok);
    if (!ok || animArr.count == 0) return false;
    std::vector<uint32_t> animPtrs = r.readUint32ArrayAt(kMdlDataOffset + animArr.offset, animArr.count, &ok);
    if (!ok) return false;

    std::string targetAnim = toLowerAscii(animName);
    uint32_t chosenAnimOff = 0;
    bool found = false;

    for (uint32_t ap : animPtrs) {
        std::string nm = toLowerAscii(r.readCStringAt(kMdlDataOffset + ap + 8, 32, &ok));
        if (ok && nm == targetAnim) {
            chosenAnimOff = ap;
            found = true;
            break;
        }
    }
    if (!found) {
        for (uint32_t ap : animPtrs) {
            std::string nm = toLowerAscii(r.readCStringAt(kMdlDataOffset + ap + 8, 32, &ok));
            if (ok && (nm == "cpose1" || nm == "default" || nm == "pause2")) {
                chosenAnimOff = ap;
                found = true;
                break;
            }
        }
    }
    if (!found) return false;

    if (!r.seek(kMdlDataOffset + chosenAnimOff + 40)) return false;
    uint32_t animRootRel = r.readUint32LE(&ok);
    if (!ok) return false;

    // Traverse animation node tree and sample keyframe 0 for Position (type 8) & Orientation (type 20)
    std::vector<uint32_t> stack;
    stack.push_back(animRootRel);
    size_t visited = 0;
    while (!stack.empty() && visited < 2048) {
        uint32_t rel = stack.back();
        stack.pop_back();
        ++visited;

        if (!r.seek(kMdlDataOffset + rel)) continue;
        /*uint16_t fl =*/ r.readUint16LE(&ok);
        /*uint16_t nn =*/ r.readUint16LE(&ok);
        uint16_t nIdx = r.readUint16LE(&ok);
        if (!ok) continue;

        if (!r.seek(kMdlDataOffset + rel + 44)) continue;
        ArrayDef childArr = readArrayDef(r, &ok);
        ArrayDef ctrlArr  = readArrayDef(r, &ok);
        ArrayDef dataArr  = readArrayDef(r, &ok);
        if (!ok) continue;

        if (nIdx < nodeNames.size() && ctrlArr.count > 0 && dataArr.count > 0) {
            const std::string& bname = nodeNames[nIdx];
            for (uint32_t ki = 0; ki < ctrlArr.count; ++ki) {
                if (!r.seek(kMdlDataOffset + ctrlArr.offset + ki * 16)) break;
                uint32_t ctype = r.readUint32LE(&ok);
                /*uint16_t unk =*/ r.readUint16LE(&ok);
                uint16_t nrows = r.readUint16LE(&ok);
                /*uint16_t tkey =*/ r.readUint16LE(&ok);
                uint16_t dkey  = r.readUint16LE(&ok);
                uint8_t ncols  = r.readUint8(&ok);
                if (!ok || nrows == 0) continue;

                uint8_t baseCols = ncols & 0x0Fu;
                size_t dataPos = static_cast<size_t>(kMdlDataOffset) + dataArr.offset + static_cast<size_t>(dkey) * 4;
                if (ctype == 8 && baseCols == 3 && r.seek(dataPos)) {
                    Vec3 p;
                    p.x = r.readFloatLE(&ok);
                    p.y = r.readFloatLE(&ok);
                    p.z = r.readFloatLE(&ok);
                    if (ok) outPose.posOverrides[bname] = p;
                } else if (ctype == 20 && baseCols == 4 && r.seek(dataPos)) {
                    // Uncompressed orientation key stores (x, y, z, w)
                    Quat q;
                    q.x = r.readFloatLE(&ok);
                    q.y = r.readFloatLE(&ok);
                    q.z = r.readFloatLE(&ok);
                    q.w = r.readFloatLE(&ok);
                    if (ok) outPose.rotOverrides[bname] = q;
                } else if (ctype == 20 && baseCols == 2 && r.seek(dataPos)) {
                    // Compressed 32-bit 11-11-10 quaternion key
                    uint32_t pk = r.readUint32LE(&ok);
                    if (ok) {
                        Quat q;
                        q.x = 1.0f - static_cast<float>(pk & 0x7FFu) / 1023.0f;
                        q.y = 1.0f - static_cast<float>((pk >> 11) & 0x7FFu) / 1023.0f;
                        q.z = 1.0f - static_cast<float>(pk >> 22) / 511.0f;
                        float s2 = q.x * q.x + q.y * q.y + q.z * q.z;
                        q.w = (s2 < 1.0f) ? -std::sqrt(1.0f - s2) : 0.0f;
                        outPose.rotOverrides[bname] = q;
                    }
                }
            }
        }

        if (childArr.count > 0) {
            std::vector<uint32_t> ch = r.readUint32ArrayAt(kMdlDataOffset + childArr.offset, childArr.count, &ok);
            if (ok) {
                for (uint32_t c : ch) stack.push_back(c);
            }
        }
    }
    return !outPose.empty();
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
