#include "renderer_3ds.h"
#include "odyssey/binary_reader.h"

#include "odyssey_shbin_shbin.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <dirent.h>

namespace odyssey::n3ds {

namespace {

constexpr uint32_t kClearColor = 0x0B0E18FFu;

constexpr uint32_t kDisplayTransferFlags =
    GX_TRANSFER_FLIP_VERT(0) |
    GX_TRANSFER_OUT_TILED(0) |
    GX_TRANSFER_RAW_COPY(0) |
    GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) |
    GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB8) |
    GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO);

float wrapAnglePi(float a) {
    constexpr float kPi = 3.14159265f;
    constexpr float kTwoPi = 6.28318531f;
    while (a > kPi) a -= kTwoPi;
    while (a < -kPi) a += kTwoPi;
    return a;
}

} // namespace

bool OdysseyRenderer3DS::init() {
    if (!C3D_Init(C3D_DEFAULT_CMDBUF_SIZE * 4)) {
        return false;
    }

    _targetLeft = C3D_RenderTargetCreate(240, 400, GPU_RB_RGBA8, GPU_RB_DEPTH24_STENCIL8);
    _targetRight = C3D_RenderTargetCreate(240, 400, GPU_RB_RGBA8, GPU_RB_DEPTH24_STENCIL8);
    if (!_targetLeft || !_targetRight) {
        return false;
    }
    C3D_RenderTargetSetOutput(_targetLeft,  GFX_TOP, GFX_LEFT,  kDisplayTransferFlags);
    C3D_RenderTargetSetOutput(_targetRight, GFX_TOP, GFX_RIGHT, kDisplayTransferFlags);

    _vshDvlb = DVLB_ParseFile((u32*)odyssey_shbin_shbin, odyssey_shbin_shbin_size);
    if (!_vshDvlb) {
        return false;
    }
    shaderProgramInit(&_program);
    shaderProgramSetVsh(&_program, &_vshDvlb->DVLE[0]);

    _uLocProj     = shaderInstanceGetUniformLocation(_program.vertexShader, "projection");
    _uLocView     = shaderInstanceGetUniformLocation(_program.vertexShader, "viewMtx");
    _uLocModel    = shaderInstanceGetUniformLocation(_program.vertexShader, "modelMtx");
    _uLocLightDir = shaderInstanceGetUniformLocation(_program.vertexShader, "lightDir");
    _uLocMatAmb   = shaderInstanceGetUniformLocation(_program.vertexShader, "matAmbient");
    _uLocMatDif   = shaderInstanceGetUniformLocation(_program.vertexShader, "matDiffuse");

    bind3DPipelineState();
    createFallbackWhiteTexture();
    createTargetRingMesh();
    return true;
}

void OdysseyRenderer3DS::bind3DPipelineState() {
    C3D_BindProgram(&_program);

    // Re-bind 40-byte OdysseyVertex attribute loaders every 3D pass so citro2d 2D pass never clobbers them
    C3D_AttrInfo* attrInfo = C3D_GetAttrInfo();
    AttrInfo_Init(attrInfo);
    AttrInfo_AddLoader(attrInfo, 0, GPU_FLOAT, 3);
    AttrInfo_AddLoader(attrInfo, 1, GPU_FLOAT, 3);
    AttrInfo_AddLoader(attrInfo, 2, GPU_FLOAT, 2);
    AttrInfo_AddLoader(attrInfo, 3, GPU_FLOAT, 2);

    // Reset unused TexEnv stages (2..5) to clean pass-through after citro2d text/tint rendering
    for (int stage = 2; stage < 6; ++stage) {
        C3D_TexEnvInit(C3D_GetTexEnv(stage));
    }
}

void OdysseyRenderer3DS::shutdown() {
    // CRITICAL: Do NOT call C3D_FrameSync() here! When closing from the 3DS HOME Menu,
    // APT has already stopped GSP VBlank events before aptMainLoop() returns false,
    // so C3D_FrameSync() would spin forever on "Closing software...".
    unloadScene(/*syncGpu=*/false);

    if (_ringVbo) {
        linearFree(_ringVbo);
        _ringVbo = nullptr;
    }
    if (_ringIbo) {
        linearFree(_ringIbo);
        _ringIbo = nullptr;
    }
    if (_whiteTex.initialized) {
        C3D_TexDelete(&_whiteTex.tex);
        _whiteTex.initialized = false;
    }
    shaderProgramFree(&_program);
    if (_vshDvlb) {
        DVLB_Free(_vshDvlb);
        _vshDvlb = nullptr;
    }
    if (_targetLeft) {
        C3D_RenderTargetDelete(_targetLeft);
        _targetLeft = nullptr;
    }
    if (_targetRight) {
        C3D_RenderTargetDelete(_targetRight);
        _targetRight = nullptr;
    }
    C3D_Fini();
}

void OdysseyRenderer3DS::createFallbackWhiteTexture() {
    constexpr size_t kBytes = 8 * 8 * 2;
    void* staging = linearAlloc(kBytes);
    if (!staging) return;
    std::memset(staging, 0xFF, kBytes);
    GSPGPU_FlushDataCache(staging, kBytes);

    if (C3D_TexInitVRAM(&_whiteTex.tex, 8, 8, GPU_RGB565)) {
        _whiteTex.inVram = true;
    } else {
        C3D_TexInit(&_whiteTex.tex, 8, 8, GPU_RGB565);
        _whiteTex.inVram = false;
    }
    C3D_TexUpload(&_whiteTex.tex, staging);
    C3D_TexFlush(&_whiteTex.tex);
    C3D_TexSetFilter(&_whiteTex.tex, GPU_NEAREST, GPU_NEAREST);
    C3D_TexSetWrap(&_whiteTex.tex, GPU_REPEAT, GPU_REPEAT);
    linearFree(staging);
    _whiteTex.initialized = true;
    _whiteTex.byteSize = kBytes;
}

void OdysseyRenderer3DS::createTargetRingMesh() {
    // Segmented sci-fi holo-ring (4 disconnected 60-deg arcs on XY plane at Z=0.05)
    constexpr int kSegments = 16;
    constexpr float kInnerR = 0.44f;
    constexpr float kOuterR = 0.56f;
    constexpr float kTwoPi  = 6.28318531f;

    std::vector<OdysseyVertex> verts;
    std::vector<uint16_t> idxs;
    for (int i = 0; i < kSegments; ++i) {
        // Leave 4 sleek sci-fi reticle gaps
        if ((i % 4) == 3) continue;
        float a0 = (kTwoPi * i) / kSegments;
        float a1 = (kTwoPi * (i + 1)) / kSegments;
        float c0 = std::cos(a0), s0 = std::sin(a0);
        float c1 = std::cos(a1), s1 = std::sin(a1);

        uint16_t base = static_cast<uint16_t>(verts.size());
        verts.push_back({kInnerR * c0, kInnerR * s0, 0.05f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f});
        verts.push_back({kOuterR * c0, kOuterR * s0, 0.05f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f});
        verts.push_back({kOuterR * c1, kOuterR * s1, 0.05f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 0.0f, 0.0f});
        verts.push_back({kInnerR * c1, kInnerR * s1, 0.05f, 0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f});

        idxs.push_back(base + 0); idxs.push_back(base + 1); idxs.push_back(base + 2);
        idxs.push_back(base + 0); idxs.push_back(base + 2); idxs.push_back(base + 3);
    }

    _ringVbo = static_cast<OdysseyVertex*>(linearAlloc(verts.size() * sizeof(OdysseyVertex)));
    _ringIbo = static_cast<uint16_t*>(linearAlloc(idxs.size() * sizeof(uint16_t)));
    if (_ringVbo && _ringIbo) {
        std::memcpy(_ringVbo, verts.data(), verts.size() * sizeof(OdysseyVertex));
        std::memcpy(_ringIbo, idxs.data(), idxs.size() * sizeof(uint16_t));
        GSPGPU_FlushDataCache(_ringVbo, verts.size() * sizeof(OdysseyVertex));
        GSPGPU_FlushDataCache(_ringIbo, idxs.size() * sizeof(uint16_t));
        _ringIndexCount = static_cast<uint32_t>(idxs.size());
    }
}

void OdysseyRenderer3DS::unloadScene(bool syncGpu) {
    if (syncGpu && aptIsActive()) {
        C3D_FrameSync();
    }
    for (auto& inst : _instances) {
        if (inst.vboLinear) linearFree(inst.vboLinear);
        if (inst.iboLinear) linearFree(inst.iboLinear);
    }
    _instances.clear();

    for (auto& kv : _entityMeshes) {
        if (kv.second.vboLinear) linearFree(kv.second.vboLinear);
        if (kv.second.iboLinear) linearFree(kv.second.iboLinear);
    }
    _entityMeshes.clear();
    _entityPack = CookedModuleEntities{};
    _entities.clear();

    for (auto& kv : _textures) {
        if (kv.second.initialized) {
            C3D_TexDelete(&kv.second.tex);
        }
    }
    _textures.clear();
    _walkmesh = CookedWalkmesh{};
    _visGraph.clear();
    _activeRoomIdx = -1;
    _stats = RenderStats{};
}

std::string OdysseyRenderer3DS::activeRoomName() const {
    if (_activeRoomIdx >= 0 && static_cast<size_t>(_activeRoomIdx) < _instances.size()) {
        return _instances[static_cast<size_t>(_activeRoomIdx)].name;
    }
    return "all";
}

bool OdysseyRenderer3DS::isRoomVisible(size_t instIdx) const {
    if (!_useVisCulling || _visGraph.empty() || _activeRoomIdx < 0 ||
        static_cast<size_t>(_activeRoomIdx) >= _instances.size()) {
        return true;
    }
    if (static_cast<int>(instIdx) == _activeRoomIdx) {
        return true;
    }
    const std::string& curName = _instances[static_cast<size_t>(_activeRoomIdx)].name;
    const std::string& candName = _instances[instIdx].name;
    if (candName.find("sky") != std::string::npos) {
        return true;
    }
    auto it = _visGraph.find(curName);
    if (it == _visGraph.end()) {
        return true;
    }
    return it->second.find(candName) != it->second.end();
}

bool OdysseyRenderer3DS::isEntityVisible(const RuntimeEntity& ent, const Vec3& camPos) const {
    if (ent.info.kind == EntityKind::Waypoint || ent.info.modelName.empty()) {
        return false;
    }
    float dx = ent.info.position.x - camPos.x;
    float dy = ent.info.position.y - camPos.y;
    float distSq = dx * dx + dy * dy;

    if (distSq <= 20.0f * 20.0f) {
        return true;
    }
    if (distSq > 75.0f * 75.0f) {
        return false;
    }
    if (ent.roomIndex >= 0 && static_cast<size_t>(ent.roomIndex) < _instances.size()) {
        return isRoomVisible(static_cast<size_t>(ent.roomIndex));
    }
    return true;
}

bool OdysseyRenderer3DS::uploadCookedTexture(const std::string& key, const CookedTexture& cooked) {
    if (cooked.swizzledData.empty() || cooked.width < 8 || cooked.height < 8) return false;

    void* staging = linearAlloc(cooked.swizzledData.size());
    if (!staging) return false;
    std::memcpy(staging, cooked.swizzledData.data(), cooked.swizzledData.size());
    GSPGPU_FlushDataCache(staging, cooked.swizzledData.size());

    int hwMaxLvl = C3D_TexCalcMaxLevel(cooked.width, cooked.height);
    if (hwMaxLvl < 0) hwMaxLvl = 0;
    int reqMaxLvl = (cooked.mipLevels > 1) ? static_cast<int>(cooked.mipLevels - 1) : 0;
    u8 maxLvl = static_cast<u8>(reqMaxLvl < hwMaxLvl ? reqMaxLvl : hwMaxLvl);

    GPU_TEXCOLOR gpuFmt = static_cast<GPU_TEXCOLOR>(cooked.format);
    GpuTexture gtex{};

    C3D_TexInitParams params{};
    params.width = cooked.width;
    params.height = cooked.height;
    params.maxLevel = maxLvl;
    params.format = gpuFmt;
    params.type = GPU_TEX_2D;
    params.onVram = true;

    if (C3D_TexInitWithParams(&gtex.tex, nullptr, params)) {
        gtex.inVram = true;
    } else {
        params.onVram = false;
        if (!C3D_TexInitWithParams(&gtex.tex, nullptr, params)) {
            linearFree(staging);
            return false;
        }
        gtex.inVram = false;
    }

    size_t totalGpuBytes = C3D_TexCalcTotalSize(gtex.tex.size, maxLvl);
    if (gtex.inVram) {
        _stats.vramBytesUsed += totalGpuBytes;
    } else {
        _stats.fcramTexBytesUsed += totalGpuBytes;
    }

    size_t offset = 0;
    const uint8_t* stagingBytes = static_cast<const uint8_t*>(staging);
    for (int lvl = 0; lvl <= static_cast<int>(maxLvl); ++lvl) {
        u32 lvlBytes = C3D_TexCalcLevelSize(gtex.tex.size, lvl);
        if (offset + lvlBytes > cooked.swizzledData.size()) {
            break;
        }
        C3D_TexLoadImage(&gtex.tex, stagingBytes + offset, GPU_TEXFACE_2D, lvl);
        offset += lvlBytes;
    }

    // CRITICAL: When onVram == false (FCRAM fallback), C3D_TexLoadImage uses CPU memcpy without
    // flushing ARM11 data cache! Always flush so PICA200 reads clean texels from physical FCRAM.
    C3D_TexFlush(&gtex.tex);

    C3D_TexSetFilter(&gtex.tex, GPU_LINEAR, GPU_LINEAR);
    if (maxLvl > 0) {
        C3D_TexSetFilterMipmap(&gtex.tex, GPU_LINEAR);
    }
    C3D_TexSetWrap(&gtex.tex, GPU_REPEAT, GPU_REPEAT);
    linearFree(staging);

    gtex.initialized = true;
    gtex.hasAlpha = cooked.hasAlpha;
    gtex.isAdditive = cooked.isAdditive;
    gtex.mipLevels = static_cast<uint8_t>(maxLvl + 1);
    gtex.byteSize = totalGpuBytes;
    _textures[key] = gtex;
    _stats.loadedTextures = _textures.size();
    return true;
}

bool OdysseyRenderer3DS::loadTextureIfMissing(const std::string& dirPath, const std::string& key) {
    if (key.empty() || key == "null") return true;
    std::string lower = toLowerAscii(key);
    if (_textures.find(lower) != _textures.end()) return true;

    CookedTexture cooked;
    std::string texPath = dirPath + "/" + lower + ".k3dt";
    if (!CookedIO::loadK3DT(texPath, cooked)) {
        return false;
    }
    return uploadCookedTexture(lower, cooked);
}

bool OdysseyRenderer3DS::loadSharedEntityMeshIfMissing(const std::string& dirPath, const std::string& modelName) {
    if (modelName.empty()) return false;
    std::string lower = toLowerAscii(modelName);
    if (_entityMeshes.find(lower) != _entityMeshes.end()) return true;

    CookedModel mdl;
    if (!CookedIO::loadK3DM(dirPath + "/" + lower + ".k3dm", mdl, nullptr)) {
        return false;
    }
    if (mdl.vertices.empty() || mdl.indices.empty()) {
        return false;
    }

    size_t vboBytes = mdl.vertices.size() * sizeof(OdysseyVertex);
    size_t iboBytes = mdl.indices.size() * sizeof(uint16_t);
    auto* vbo = static_cast<OdysseyVertex*>(linearAlloc(vboBytes));
    auto* ibo = static_cast<uint16_t*>(linearAlloc(iboBytes));
    if (!vbo || !ibo) {
        if (vbo) linearFree(vbo);
        if (ibo) linearFree(ibo);
        return false;
    }

    std::memcpy(vbo, mdl.vertices.data(), vboBytes);
    std::memcpy(ibo, mdl.indices.data(), iboBytes);
    GSPGPU_FlushDataCache(vbo, vboBytes);
    GSPGPU_FlushDataCache(ibo, iboBytes);

    GpuModelInstance mesh;
    mesh.name = lower;
    mesh.vboLinear = vbo;
    mesh.iboLinear = ibo;
    mesh.vertexCount = static_cast<uint32_t>(mdl.vertices.size());
    mesh.indexCount = static_cast<uint32_t>(mdl.indices.size());

    for (const auto& s : mdl.submeshes) {
        if (!s.render || s.indexCount == 0) continue;
        loadTextureIfMissing(dirPath, s.diffuseTex);
        GpuSubmesh gsub;
        gsub.diffuseKey = toLowerAscii(s.diffuseTex);
        gsub.diffuseColor = s.diffuseColor;
        gsub.ambientColor = s.ambientColor;
        gsub.lightmapped = false;
        gsub.hasTransparency = s.hasTransparency;
        gsub.indexOffset = s.indexOffset;
        gsub.indexCount = s.indexCount;
        mesh.submeshes.push_back(std::move(gsub));
    }

    _entityMeshes[lower] = std::move(mesh);
    return true;
}

bool OdysseyRenderer3DS::loadCookedModuleDir(const std::string& dirPath, std::string* err) {
    unloadScene(/*syncGpu=*/true);

    RoomLayout layout;
    std::vector<uint8_t> lytBytes;
    std::string lytPath = dirPath + "/manifest.lyt";
    if (BinaryReader::readFileBytes(lytPath, lytBytes)) {
        LytReader::loadBytes(lytBytes, layout, nullptr);
    }

    if (layout.rooms.empty()) {
        DIR* d = opendir(dirPath.c_str());
        if (d) {
            while (struct dirent* ent = readdir(d)) {
                std::string fname = toLowerAscii(ent->d_name);
                if (fname.size() > 5 && fname.substr(fname.size() - 5) == ".k3dm") {
                    layout.rooms.push_back({fname.substr(0, fname.size() - 5), {0.0f, 0.0f, 0.0f}});
                }
            }
            closedir(d);
        }
    }

    if (layout.rooms.empty()) {
        if (err) *err = "No manifest.lyt or .k3dm models in " + dirPath;
        return false;
    }

    bool hasK3dw = WalkmeshIO::loadK3DW(dirPath + "/module.k3dw", _walkmesh, nullptr);
    _stats.walkmeshTris = _walkmesh.walkableTris.size();

    std::vector<uint8_t> visBytes;
    if (BinaryReader::readFileBytes(dirPath + "/module.vis", visBytes)) {
        WalkmeshIO::parseVisBytes(visBytes, _visGraph);
    }

    std::vector<int> roomIdxMap(layout.rooms.size(), -1);

    bool firstRoom = true;
    for (size_t rIdx = 0; rIdx < layout.rooms.size(); ++rIdx) {
        const auto& rm = layout.rooms[rIdx];
        CookedModel mdl;
        std::string mdlPath = dirPath + "/" + rm.modelName + ".k3dm";
        if (!CookedIO::loadK3DM(mdlPath, mdl, err)) {
            continue;
        }
        if (mdl.vertices.empty() || mdl.indices.empty()) {
            continue;
        }

        size_t vboBytes = mdl.vertices.size() * sizeof(OdysseyVertex);
        size_t iboBytes = mdl.indices.size() * sizeof(uint16_t);
        auto* vbo = static_cast<OdysseyVertex*>(linearAlloc(vboBytes));
        auto* ibo = static_cast<uint16_t*>(linearAlloc(iboBytes));
        if (!vbo || !ibo) {
            if (vbo) linearFree(vbo);
            if (ibo) linearFree(ibo);
            if (err) *err = "Out of linearAlloc DMA RAM loading " + rm.modelName;
            break;
        }

        std::memcpy(vbo, mdl.vertices.data(), vboBytes);
        std::memcpy(ibo, mdl.indices.data(), iboBytes);
        GSPGPU_FlushDataCache(vbo, vboBytes);
        GSPGPU_FlushDataCache(ibo, iboBytes);

        GpuModelInstance inst;
        inst.name = rm.modelName;
        inst.worldOffset = rm.position;
        inst.vboLinear = vbo;
        inst.iboLinear = ibo;
        inst.vertexCount = static_cast<uint32_t>(mdl.vertices.size());
        inst.indexCount = static_cast<uint32_t>(mdl.indices.size());

        for (const auto& s : mdl.submeshes) {
            if (!s.render || s.indexCount == 0) continue;
            loadTextureIfMissing(dirPath, s.diffuseTex);
            if (s.lightmapped && !s.lightmapTex.empty()) {
                if (loadTextureIfMissing(dirPath, s.lightmapTex)) {
                    auto it = _textures.find(toLowerAscii(s.lightmapTex));
                    if (it != _textures.end()) {
                        C3D_TexSetWrap(&it->second.tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
                    }
                }
            }
            GpuSubmesh gsub;
            gsub.diffuseKey = toLowerAscii(s.diffuseTex);
            gsub.lightmapKey = toLowerAscii(s.lightmapTex);
            gsub.diffuseColor = s.diffuseColor;
            gsub.ambientColor = s.ambientColor;
            gsub.lightmapped = s.lightmapped;
            gsub.hasTransparency = s.hasTransparency;
            gsub.indexOffset = s.indexOffset;
            gsub.indexCount = s.indexCount;
            inst.submeshes.push_back(std::move(gsub));
        }

        if (firstRoom && !hasK3dw) {
            Vec3 center = (mdl.bbMin + mdl.bbMax) * 0.5f + rm.position;
            if (mdl.classification == 4 || mdl.radius < 2.5f) {
                _spawnEyePos = {center.x, center.y - (mdl.radius * 2.4f + 1.0f), center.z + 0.15f};
                _spawnYawRad = 1.5707963f;
            } else {
                _spawnEyePos = {center.x, rm.position.y + 1.5f, rm.position.z + kPlayerEyeHeight};
                _spawnYawRad = 1.5707963f;
            }
            firstRoom = false;
        }

        roomIdxMap[rIdx] = static_cast<int>(_instances.size());
        _instances.push_back(std::move(inst));
    }

    if (hasK3dw) {
        for (auto& tri : _walkmesh.walkableTris) {
            if (tri.roomIndex < roomIdxMap.size() && roomIdxMap[tri.roomIndex] >= 0) {
                tri.roomIndex = static_cast<uint16_t>(roomIdxMap[tri.roomIndex]);
            }
        }
        float floorZ = _walkmesh.spawnPos.z;
        uint16_t rmIdx = 0;
        if (_walkmesh.sampleFloor(_walkmesh.spawnPos.x, _walkmesh.spawnPos.y, _walkmesh.spawnPos.z, floorZ, rmIdx)) {
            _activeRoomIdx = static_cast<int>(rmIdx);
        }
        _spawnEyePos = {_walkmesh.spawnPos.x, _walkmesh.spawnPos.y, floorZ + kPlayerEyeHeight};
        _spawnYawRad = _walkmesh.spawnYawRad;
    }

    // Load module.k3de (NPCs, doors, placeables, waypoints, and localized DLG trees)
    if (EntityIO::loadK3DE(dirPath + "/module.k3de", _entityPack, nullptr)) {
        size_t drawEntCount = 0;
        for (const auto& ce : _entityPack.entities) {
            RuntimeEntity re;
            re.info = ce;

            // In end_m01aa's opening cutscene script, Trask Ulgo enters the player's bunk cabin
            // (moving from outside end_door01 at X=22.88 to inside the cabin at X=18.55 facing the bunk)
            if (re.info.tag == "end_trask" && std::fabs(re.info.position.x - 22.88f) < 1.5f) {
                re.info.position = {18.55f, 20.35f, -1.275f};
                float dx = _spawnEyePos.x - re.info.position.x;
                float dy = _spawnEyePos.y - re.info.position.y;
                re.info.yawRad = std::atan2(-dx, dy);
                // Face player toward Trask on Endar Spire spawn so he is immediately in view!
                _spawnYawRad = std::atan2(re.info.position.y - _spawnEyePos.y,
                                          re.info.position.x - _spawnEyePos.x);
            }

            re.isOpen = (re.info.flags & EntityFlags::InitiallyOpen) != 0;
            re.openAnim = re.isOpen ? 1.0f : 0.0f;
            re.currentYaw = re.info.yawRad;
            re.targetYaw = re.info.yawRad;

            if (!re.info.modelName.empty() && re.info.kind != EntityKind::Waypoint) {
                if (loadSharedEntityMeshIfMissing(dirPath, re.info.modelName)) {
                    ++drawEntCount;
                }
            }
            if (hasK3dw) {
                float fz = re.info.position.z;
                uint16_t rIdx = 0;
                if (_walkmesh.sampleFloor(re.info.position.x, re.info.position.y, re.info.position.z + 0.35f, fz, rIdx)) {
                    re.roomIndex = static_cast<int>(rIdx);
                }
            }
            _entities.push_back(std::move(re));
        }
        _stats.loadedEntities = drawEntCount;
    }

    _stats.loadedRooms = _instances.size();
    return !_instances.empty();
}

void OdysseyRenderer3DS::update(float dt) {
    _animTime += dt;
    for (auto& ent : _entities) {
        if (ent.info.kind == EntityKind::Door) {
            float goal = ent.isOpen ? 1.0f : 0.0f;
            if (ent.openAnim < goal) {
                ent.openAnim = std::min(goal, ent.openAnim + 2.3f * dt);
            } else if (ent.openAnim > goal) {
                ent.openAnim = std::max(goal, ent.openAnim - 2.3f * dt);
            }
        } else if (ent.info.kind == EntityKind::Creature) {
            float diff = wrapAnglePi(ent.targetYaw - ent.currentYaw);
            if (std::fabs(diff) > 0.005f) {
                float step = 5.5f * dt;
                if (std::fabs(diff) <= step) {
                    ent.currentYaw = ent.targetYaw;
                } else {
                    ent.currentYaw += (diff > 0.0f ? step : -step);
                }
            }
        }
    }
}

bool OdysseyRenderer3DS::isBlockedByClosedDoor(float x, float y, float footZ) const {
    for (const auto& ent : _entities) {
        if (ent.info.kind != EntityKind::Door || ent.openAnim >= 0.65f) {
            continue;
        }
        if (std::fabs(footZ - ent.info.position.z) > 2.4f) {
            continue;
        }
        float dx = x - ent.info.position.x;
        float dy = y - ent.info.position.y;
        float c = std::cos(-ent.info.yawRad);
        float s = std::sin(-ent.info.yawRad);
        float localX = dx * c - dy * s;
        float localY = dx * s + dy * c;
        if (std::fabs(localX) < 2.05f && std::fabs(localY) < 0.52f) {
            return true;
        }
    }
    return false;
}

bool OdysseyRenderer3DS::isSegmentBlockedByClosedDoor(const Vec3& a, const Vec3& b) const {
    for (const auto& ent : _entities) {
        if (ent.info.kind != EntityKind::Door || ent.openAnim >= 0.65f) {
            continue;
        }
        if (std::fabs(a.z - (ent.info.position.z + 1.2f)) > 2.8f) {
            continue;
        }
        float c = std::cos(-ent.info.yawRad);
        float s = std::sin(-ent.info.yawRad);
        float ax = (a.x - ent.info.position.x) * c - (a.y - ent.info.position.y) * s;
        float ay = (a.x - ent.info.position.x) * s + (a.y - ent.info.position.y) * c;
        float bx = (b.x - ent.info.position.x) * c - (b.y - ent.info.position.y) * s;
        float by = (b.x - ent.info.position.x) * s + (b.y - ent.info.position.y) * c;

        // Check if segment crosses the door plane (localY == 0) within door width [-2.2, +2.2]
        if ((ay <= 0.0f && by >= 0.0f) || (ay >= 0.0f && by <= 0.0f)) {
            float denom = by - ay;
            float t = (std::fabs(denom) > 1e-5f) ? (-ay / denom) : 0.5f;
            if (t >= 0.0f && t <= 1.0f) {
                float hitX = ax + t * (bx - ax);
                if (std::fabs(hitX) <= 2.25f) {
                    return true;
                }
            }
        }
    }
    return false;
}

int OdysseyRenderer3DS::findNearestInteractiveEntity(const CameraState& cam, float maxDist) const {
    Vec3 fwdXY {std::cos(cam.yawRad), std::sin(cam.yawRad), 0.0f};
    int bestIdx = -1;
    float bestScore = maxDist * maxDist + 100.0f;

    for (size_t i = 0; i < _entities.size(); ++i) {
        const auto& ent = _entities[i];
        if (ent.info.kind == EntityKind::Waypoint || ent.info.modelName.empty()) continue;

        bool isPrimary = (ent.info.kind == EntityKind::Door) ||
                         (ent.info.kind == EntityKind::Creature) ||
                         !ent.info.conversation.empty() ||
                         ((ent.info.flags & EntityFlags::HasInventory) != 0);
        if (!isPrimary && ent.info.name.empty()) continue;

        float dx = ent.info.position.x - cam.position.x;
        float dy = ent.info.position.y - cam.position.y;
        float dz = (ent.info.position.z + 1.0f) - cam.position.z;
        float distSq = dx * dx + dy * dy;
        if (distSq > maxDist * maxDist || std::fabs(dz) > 2.8f) {
            continue;
        }

        // Never target NPCs or containers through a closed blast door or in an unrevealed room across a door!
        if (ent.info.kind != EntityKind::Door) {
            if (isSegmentBlockedByClosedDoor(cam.position, ent.info.position)) {
                continue;
            }
            if (_activeRoomIdx >= 0 && ent.roomIndex >= 0 && ent.roomIndex != _activeRoomIdx && distSq > 2.3f * 2.3f) {
                continue;
            }
        }

        float dist = std::sqrt(std::max(0.001f, distSq));
        float dotFwd = (dx * fwdXY.x + dy * fwdXY.y) / dist;
        if (dotFwd < 0.22f && dist > 1.25f) {
            continue;
        }

        float anglePenalty = (1.0f - dotFwd) * 2.2f;
        float typePenalty  = isPrimary ? 0.0f : 2.6f;
        float score = dist + anglePenalty + typePenalty;
        if (score < bestScore) {
            bestScore = score;
            bestIdx = static_cast<int>(i);
        }
    }
    return bestIdx;
}

bool OdysseyRenderer3DS::findSpawnForTag(const std::string& tag, Vec3& outEyePos, float& outYawRad, int& outRoomIdx) const {
    if (tag.empty()) return false;
    std::string lower = toLowerAscii(tag);
    for (const auto& ent : _entities) {
        if (ent.info.tag == lower) {
            Vec3 pos = ent.info.position;
            float yaw = ent.info.yawRad;
            if (ent.info.kind == EntityKind::Door) {
                pos.x += -std::sin(yaw) * 1.45f;
                pos.y +=  std::cos(yaw) * 1.45f;
            }
            float fz = pos.z;
            uint16_t rIdx = 0;
            if (!_walkmesh.walkableTris.empty() &&
                _walkmesh.sampleFloor(pos.x, pos.y, pos.z + 0.4f, fz, rIdx)) {
                outRoomIdx = static_cast<int>(rIdx);
            } else {
                outRoomIdx = ent.roomIndex;
            }
            outYawRad = yaw + 1.5707963f;
            outEyePos = {pos.x, pos.y, fz + kPlayerEyeHeight};
            return true;
        }
    }
    return false;
}

void OdysseyRenderer3DS::renderEye(C3D_RenderTarget* target, const CameraState& cam, float iod, int highlightedEntityIdx) {
    C3D_RenderTargetClear(target, C3D_CLEAR_ALL, kClearColor, 0);
    C3D_FrameDrawOn(target);

    bind3DPipelineState();
    C3D_CullFace(_backfaceCull ? GPU_CULL_BACK_CCW : GPU_CULL_NONE);
    C3D_FragOpMode(GPU_FRAGOPMODE_GL);

    C3D_Mtx proj;
    if (std::fabs(iod) > 1e-4f) {
        Mtx_PerspStereoTilt(&proj, C3D_AngleFromDegrees(cam.fovDeg), C3D_AspectRatioTop,
                            0.12f, 450.0f, iod, 2.5f, false);
    } else {
        Mtx_PerspTilt(&proj, C3D_AngleFromDegrees(cam.fovDeg), C3D_AspectRatioTop,
                      0.12f, 450.0f, false);
    }

    float cosP = std::cos(cam.pitchRad);
    Vec3 fwd {
        std::cos(cam.yawRad) * cosP,
        std::sin(cam.yawRad) * cosP,
        std::sin(cam.pitchRad)
    };
    Vec3 targetPt = cam.position + fwd;

    C3D_Mtx view;
    Mtx_LookAt(&view,
               FVec3_New(cam.position.x, cam.position.y, cam.position.z),
               FVec3_New(targetPt.x, targetPt.y, targetPt.z),
               FVec3_New(0.0f, 0.0f, 1.0f),
               false);

    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, _uLocProj, &proj);
    C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, _uLocView, &view);
    C3D_FVUnifSet(GPU_VERTEX_SHADER, _uLocLightDir, 0.32f, -0.45f, 0.83f, 0.0f);

    C3D_TexEnv* env0 = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env0);
    C3D_TexEnvSrc(env0, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
    C3D_TexEnvFunc(env0, C3D_Both, GPU_MODULATE);

    auto drawMeshPass = [&](const GpuModelInstance& inst, const C3D_Mtx& modelMtx, int pass, bool isEntity, bool isHighlighted) {
        bool bound = false;
        for (const auto& sub : inst.submeshes) {
            const GpuTexture* diffGpu = &_whiteTex;
            auto dit = _textures.find(sub.diffuseKey);
            if (dit != _textures.end() && dit->second.initialized) {
                diffGpu = &dit->second;
            }

            bool isTransparentSub = diffGpu->isAdditive || sub.hasTransparency || diffGpu->hasAlpha;
            if ((pass == 0 && isTransparentSub) || (pass == 1 && !isTransparentSub)) {
                continue;
            }

            if (!bound) {
                C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, _uLocModel, &modelMtx);
                C3D_BufInfo* bufInfo = C3D_GetBufInfo();
                BufInfo_Init(bufInfo);
                BufInfo_Add(bufInfo, inst.vboLinear, sizeof(OdysseyVertex), 4, 0x3210);
                bound = true;
            }

            if (pass == 1) {
                if (diffGpu->isAdditive) {
                    C3D_AlphaTest(false, GPU_GREATER, 0);
                    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
                                   GPU_ONE, GPU_ONE,
                                   GPU_ONE, GPU_ONE);
                } else {
                    C3D_AlphaTest(true, GPU_GREATER, 0x08);
                    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
                                   GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA,
                                   GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);
                }
            }

            C3D_TexBind(0, const_cast<C3D_Tex*>(&diffGpu->tex));

            bool hasLm = false;
            if (!isEntity && _useLightmaps && sub.lightmapped && !sub.lightmapKey.empty()) {
                auto lmit = _textures.find(sub.lightmapKey);
                if (lmit != _textures.end() && lmit->second.initialized) {
                    C3D_TexBind(1, &lmit->second.tex);
                    hasLm = true;
                }
            }

            C3D_TexEnv* env1 = C3D_GetTexEnv(1);
            C3D_TexEnvInit(env1);
            if (hasLm) {
                C3D_TexEnvSrc(env1, C3D_Both, GPU_PREVIOUS, GPU_TEXTURE1, GPU_PRIMARY_COLOR);
                C3D_TexEnvFunc(env1, C3D_Both, GPU_MODULATE);
                C3D_FVUnifSet(GPU_VERTEX_SHADER, _uLocMatAmb, 1.0f, 1.0f, 1.0f, 1.0f);
                C3D_FVUnifSet(GPU_VERTEX_SHADER, _uLocMatDif, 0.0f, 0.0f, 0.0f, 0.0f);
            } else if (diffGpu->isAdditive) {
                C3D_FVUnifSet(GPU_VERTEX_SHADER, _uLocMatAmb, 1.0f, 1.0f, 1.0f, 1.0f);
                C3D_FVUnifSet(GPU_VERTEX_SHADER, _uLocMatDif, 0.0f, 0.0f, 0.0f, 0.0f);
            } else {
                float pulse = isHighlighted ? (0.14f + 0.06f * std::sin(_animTime * 6.0f)) : 0.0f;
                float baseAmb = (isEntity ? 0.58f : 0.38f) + pulse;
                float baseDif = isEntity ? 0.52f : 0.65f;
                C3D_FVUnifSet(GPU_VERTEX_SHADER, _uLocMatAmb,
                              baseAmb + 0.25f * sub.ambientColor.x,
                              baseAmb + 0.25f * sub.ambientColor.y,
                              baseAmb + 0.25f * sub.ambientColor.z,
                              1.0f);
                C3D_FVUnifSet(GPU_VERTEX_SHADER, _uLocMatDif,
                              baseDif * sub.diffuseColor.x,
                              baseDif * sub.diffuseColor.y,
                              baseDif * sub.diffuseColor.z,
                              0.0f);
            }

            C3D_DrawElements(GPU_TRIANGLES,
                             static_cast<int>(sub.indexCount),
                             C3D_UNSIGNED_SHORT,
                             inst.iboLinear + sub.indexOffset);

            ++_stats.drawCalls;
            _stats.trianglesDrawn += sub.indexCount / 3;
        }
    };

    size_t visRooms = 0;
    size_t visEnts  = 0;

    for (int pass = 0; pass < 2; ++pass) {
        if (pass == 0) {
            C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_ALL);
            C3D_AlphaTest(false, GPU_GREATER, 0);
            C3D_ColorLogicOp(GPU_LOGICOP_COPY);
        } else {
            C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_COLOR);
        }

        // 1. Rooms
        for (size_t idx = 0; idx < _instances.size(); ++idx) {
            if (!isRoomVisible(idx)) continue;
            if (pass == 0) ++visRooms;
            const auto& inst = _instances[idx];

            C3D_Mtx modelMtx;
            Mtx_Identity(&modelMtx);
            Mtx_Translate(&modelMtx, inst.worldOffset.x, inst.worldOffset.y, inst.worldOffset.z, true);
            drawMeshPass(inst, modelMtx, pass, /*isEntity=*/false, /*isHighlighted=*/false);
        }

        // 2. Oriented 3D Entities (NPCs, animated blast doors, lockers, consoles, corpses)
        for (size_t eIdx = 0; eIdx < _entities.size(); ++eIdx) {
            const auto& ent = _entities[eIdx];
            if (!isEntityVisible(ent, cam.position)) continue;
            auto mit = _entityMeshes.find(ent.info.modelName);
            if (mit == _entityMeshes.end()) continue;
            if (pass == 0) ++visEnts;

            float posZ = ent.info.position.z;
            float yaw  = ent.info.yawRad;
            if (ent.info.kind == EntityKind::Door) {
                posZ += ent.openAnim * 2.65f;
            } else if (ent.info.kind == EntityKind::Creature) {
                posZ += 0.008f * std::sin(_animTime * 2.3f + static_cast<float>(eIdx) * 1.7f);
                yaw = ent.currentYaw + 0.025f * std::sin(_animTime * 1.2f + static_cast<float>(eIdx));
            }

            C3D_Mtx modelMtx;
            Mtx_Identity(&modelMtx);
            Mtx_Translate(&modelMtx, ent.info.position.x, ent.info.position.y, posZ, true);
            Mtx_RotateZ(&modelMtx, yaw, true);
            drawMeshPass(mit->second, modelMtx, pass, /*isEntity=*/true,
                         /*isHighlighted=*/(static_cast<int>(eIdx) == highlightedEntityIdx));
        }
    }

    // Draw glowing 3D KotOR target selection ring under the currently targeted NPC / Door / Container
    if (highlightedEntityIdx >= 0 &&
        static_cast<size_t>(highlightedEntityIdx) < _entities.size() &&
        _ringVbo && _ringIbo && _ringIndexCount > 0) {
        const auto& targetEnt = _entities[static_cast<size_t>(highlightedEntityIdx)];
        C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_COLOR);
        C3D_AlphaTest(false, GPU_GREATER, 0);
        C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ONE, GPU_ONE, GPU_ONE);

        C3D_Mtx ringMtx;
        Mtx_Identity(&ringMtx);
        Mtx_Translate(&ringMtx, targetEnt.info.position.x, targetEnt.info.position.y, targetEnt.info.position.z + 0.04f, true);
        Mtx_RotateZ(&ringMtx, _animTime * 1.4f, true);
        float scale = (targetEnt.info.kind == EntityKind::Door) ? 1.55f : 1.0f;
        Mtx_Scale(&ringMtx, scale, scale, 1.0f);
        C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, _uLocModel, &ringMtx);

        C3D_BufInfo* bufInfo = C3D_GetBufInfo();
        BufInfo_Init(bufInfo);
        BufInfo_Add(bufInfo, _ringVbo, sizeof(OdysseyVertex), 4, 0x3210);

        C3D_TexBind(0, &_whiteTex.tex);
        C3D_TexEnvInit(C3D_GetTexEnv(1));

        float glow = 0.65f + 0.25f * std::sin(_animTime * 5.0f);
        if (targetEnt.info.flags & EntityFlags::Hostile) {
            C3D_FVUnifSet(GPU_VERTEX_SHADER, _uLocMatAmb, 0.95f * glow, 0.22f * glow, 0.18f * glow, 1.0f);
        } else if (targetEnt.info.kind == EntityKind::Door) {
            C3D_FVUnifSet(GPU_VERTEX_SHADER, _uLocMatAmb, 0.95f * glow, 0.75f * glow, 0.20f * glow, 1.0f);
        } else {
            C3D_FVUnifSet(GPU_VERTEX_SHADER, _uLocMatAmb, 0.18f * glow, 0.85f * glow, 0.98f * glow, 1.0f);
        }
        C3D_FVUnifSet(GPU_VERTEX_SHADER, _uLocMatDif, 0.0f, 0.0f, 0.0f, 0.0f);
        C3D_DrawElements(GPU_TRIANGLES, static_cast<int>(_ringIndexCount), C3D_UNSIGNED_SHORT, _ringIbo);
    }

    C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_ALL);
    C3D_AlphaTest(false, GPU_GREATER, 0);
    C3D_ColorLogicOp(GPU_LOGICOP_COPY);
    _stats.visibleRooms = visRooms;
    _stats.visibleEntities = visEnts;
}

void OdysseyRenderer3DS::drawTop3D(const CameraState& cam, float stereoSlider, int highlightedEntityIdx) {
    _stats.drawCalls = 0;
    _stats.trianglesDrawn = 0;

    const float iod = stereoSlider * 0.10f;
    renderEye(_targetLeft, cam, -iod, highlightedEntityIdx);
    if (iod > 0.001f) {
        renderEye(_targetRight, cam, +iod, highlightedEntityIdx);
    }
}

} // namespace odyssey::n3ds
