#include "renderer_3ds.h"
#include "odyssey/binary_reader.h"

#include "odyssey_shbin_shbin.h"

#include <cmath>
#include <cstring>
#include <dirent.h>

namespace odyssey::n3ds {

namespace {

constexpr uint32_t kClearColor = 0x0B0E18FFu; // Deep space navy clear color

constexpr uint32_t kDisplayTransferFlags =
    GX_TRANSFER_FLIP_VERT(0) |
    GX_TRANSFER_OUT_TILED(0) |
    GX_TRANSFER_RAW_COPY(0) |
    GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) |
    GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB8) |
    GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO);

} // namespace

bool OdysseyRenderer3DS::init() {
    if (!C3D_Init(C3D_DEFAULT_CMDBUF_SIZE * 2)) {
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
    C3D_BindProgram(&_program);

    _uLocProj     = shaderInstanceGetUniformLocation(_program.vertexShader, "projection");
    _uLocView     = shaderInstanceGetUniformLocation(_program.vertexShader, "viewMtx");
    _uLocModel    = shaderInstanceGetUniformLocation(_program.vertexShader, "modelMtx");
    _uLocLightDir = shaderInstanceGetUniformLocation(_program.vertexShader, "lightDir");
    _uLocMatAmb   = shaderInstanceGetUniformLocation(_program.vertexShader, "matAmbient");
    _uLocMatDif   = shaderInstanceGetUniformLocation(_program.vertexShader, "matDiffuse");

    C3D_AttrInfo* attrInfo = C3D_GetAttrInfo();
    AttrInfo_Init(attrInfo);
    AttrInfo_AddLoader(attrInfo, 0, GPU_FLOAT, 3); // v0 = position
    AttrInfo_AddLoader(attrInfo, 1, GPU_FLOAT, 3); // v1 = normal
    AttrInfo_AddLoader(attrInfo, 2, GPU_FLOAT, 2); // v2 = diffuse UV
    AttrInfo_AddLoader(attrInfo, 3, GPU_FLOAT, 2); // v3 = lightmap UV

    C3D_DepthTest(true, GPU_GEQUAL, GPU_WRITE_ALL);
    createFallbackWhiteTexture();
    return true;
}

void OdysseyRenderer3DS::shutdown() {
    unloadScene();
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
    constexpr size_t kBytes = 8 * 8 * 2; // 8x8 RGB565 white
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
    C3D_TexSetFilter(&_whiteTex.tex, GPU_NEAREST, GPU_NEAREST);
    C3D_TexSetWrap(&_whiteTex.tex, GPU_REPEAT, GPU_REPEAT);
    linearFree(staging);
    _whiteTex.initialized = true;
    _whiteTex.byteSize = kBytes;
}

void OdysseyRenderer3DS::unloadScene() {
    C3D_FrameSync();
    for (auto& inst : _instances) {
        if (inst.vboLinear) linearFree(inst.vboLinear);
        if (inst.iboLinear) linearFree(inst.iboLinear);
    }
    _instances.clear();

    for (auto& kv : _textures) {
        if (kv.second.initialized) {
            C3D_TexDelete(&kv.second.tex);
        }
    }
    _textures.clear();
    _stats = RenderStats{};
}

bool OdysseyRenderer3DS::uploadCookedTexture(const std::string& key, const CookedTexture& cooked) {
    if (cooked.swizzledData.empty()) return false;

    void* staging = linearAlloc(cooked.swizzledData.size());
    if (!staging) return false;
    std::memcpy(staging, cooked.swizzledData.data(), cooked.swizzledData.size());
    GSPGPU_FlushDataCache(staging, cooked.swizzledData.size());

    GPU_TEXCOLOR gpuFmt = static_cast<GPU_TEXCOLOR>(cooked.format);
    GpuTexture gtex{};
    // Prefer dedicated 6 MB VRAM for fast PICA200 texture cache; fall back to FCRAM if full
    if (C3D_TexInitVRAM(&gtex.tex, cooked.width, cooked.height, gpuFmt)) {
        gtex.inVram = true;
        _stats.vramBytesUsed += cooked.swizzledData.size();
    } else if (C3D_TexInit(&gtex.tex, cooked.width, cooked.height, gpuFmt)) {
        gtex.inVram = false;
        _stats.fcramTexBytesUsed += cooked.swizzledData.size();
    } else {
        linearFree(staging);
        return false;
    }

    C3D_TexUpload(&gtex.tex, staging);
    C3D_TexSetFilter(&gtex.tex, GPU_LINEAR, GPU_LINEAR);
    C3D_TexSetWrap(&gtex.tex, GPU_REPEAT, GPU_REPEAT);
    linearFree(staging);

    gtex.initialized = true;
    gtex.byteSize = cooked.swizzledData.size();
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

bool OdysseyRenderer3DS::loadCookedModuleDir(const std::string& dirPath, std::string* err) {
    unloadScene();

    RoomLayout layout;
    std::vector<uint8_t> lytBytes;
    std::string lytPath = dirPath + "/manifest.lyt";
    if (BinaryReader::readFileBytes(lytPath, lytBytes)) {
        LytReader::loadBytes(lytBytes, layout, nullptr);
    }

    // Fallback: if no manifest.lyt exists, scan directory for all *.k3dm files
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

    bool firstRoom = true;
    for (const auto& rm : layout.rooms) {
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

        if (firstRoom) {
            Vec3 center = (mdl.bbMin + mdl.bbMax) * 0.5f + rm.position;
            if (mdl.classification == 4 || mdl.radius < 2.5f) {
                // Character/prop view: step back along -Y looking at center
                _spawnPos = {center.x, center.y - (mdl.radius * 2.4f + 1.0f), center.z + 0.15f};
            } else {
                // Room interior view: eye height 1.65m near room entrance
                _spawnPos = {center.x, rm.position.y + 1.5f, rm.position.z + 1.65f};
            }
            firstRoom = false;
        }

        _instances.push_back(std::move(inst));
    }

    _stats.loadedRooms = _instances.size();
    return !_instances.empty();
}

void OdysseyRenderer3DS::renderEye(C3D_RenderTarget* target, const CameraState& cam, float iod) {
    C3D_RenderTargetClear(target, C3D_CLEAR_ALL, kClearColor, 0);
    C3D_FrameDrawOn(target);

    C3D_BindProgram(&_program);
    C3D_CullFace(_backfaceCull ? GPU_CULL_BACK_CCW : GPU_CULL_NONE);
    C3D_AlphaTest(true, GPU_GREATER, 0x10);

    C3D_Mtx proj;
    if (std::fabs(iod) > 1e-4f) {
        Mtx_PerspStereoTilt(&proj, C3D_AngleFromDegrees(cam.fovDeg), C3D_AspectRatioTop,
                            0.12f, 450.0f, iod, 2.5f, false);
    } else {
        Mtx_PerspTilt(&proj, C3D_AngleFromDegrees(cam.fovDeg), C3D_AspectRatioTop,
                      0.12f, 450.0f, false);
    }

    // KotOR Z-up camera forward vector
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
    // Warm overhead Star Wars corridor key light direction (normalized)
    C3D_FVUnifSet(GPU_VERTEX_SHADER, _uLocLightDir, 0.32f, -0.45f, 0.83f, 0.0f);

    // Stage 0 always modulates Texture0 (Diffuse) * Vertex Lighting
    C3D_TexEnv* env0 = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env0);
    C3D_TexEnvSrc(env0, C3D_Both, GPU_TEXTURE0, GPU_PRIMARY_COLOR, GPU_PRIMARY_COLOR);
    C3D_TexEnvFunc(env0, C3D_Both, GPU_MODULATE);

    for (const auto& inst : _instances) {
        C3D_Mtx modelMtx;
        Mtx_Identity(&modelMtx);
        Mtx_Translate(&modelMtx, inst.worldOffset.x, inst.worldOffset.y, inst.worldOffset.z, true);
        C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, _uLocModel, &modelMtx);

        C3D_BufInfo* bufInfo = C3D_GetBufInfo();
        BufInfo_Init(bufInfo);
        BufInfo_Add(bufInfo, inst.vboLinear, sizeof(OdysseyVertex), 4, 0x3210);

        for (const auto& sub : inst.submeshes) {
            // Bind diffuse texture (Unit 0)
            C3D_Tex* diffTex = &_whiteTex.tex;
            auto dit = _textures.find(sub.diffuseKey);
            if (dit != _textures.end() && dit->second.initialized) {
                diffTex = &dit->second.tex;
            }
            C3D_TexBind(0, diffTex);

            // Bind optional lightmap texture (Unit 1)
            bool hasLm = false;
            if (_useLightmaps && sub.lightmapped && !sub.lightmapKey.empty()) {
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
                // When lightmapped, keep vertex lighting high/neutral so baked lightmaps drive shading
                C3D_FVUnifSet(GPU_VERTEX_SHADER, _uLocMatAmb, 0.85f, 0.85f, 0.85f, 1.0f);
                C3D_FVUnifSet(GPU_VERTEX_SHADER, _uLocMatDif, 0.25f, 0.25f, 0.25f, 0.0f);
            } else {
                C3D_FVUnifSet(GPU_VERTEX_SHADER, _uLocMatAmb,
                              0.38f + 0.25f * sub.ambientColor.x,
                              0.38f + 0.25f * sub.ambientColor.y,
                              0.38f + 0.25f * sub.ambientColor.z,
                              1.0f);
                C3D_FVUnifSet(GPU_VERTEX_SHADER, _uLocMatDif,
                              0.65f * sub.diffuseColor.x,
                              0.65f * sub.diffuseColor.y,
                              0.65f * sub.diffuseColor.z,
                              0.0f);
            }

            C3D_DrawElements(GPU_TRIANGLES,
                             static_cast<int>(sub.indexCount),
                             C3D_UNSIGNED_SHORT,
                             inst.iboLinear + sub.indexOffset);

            ++_stats.drawCalls;
            _stats.trianglesDrawn += sub.indexCount / 3;
        }
    }
}

void OdysseyRenderer3DS::renderFrame(const CameraState& cam, float stereoSlider) {
    _stats.drawCalls = 0;
    _stats.trianglesDrawn = 0;

    const float iod = stereoSlider * 0.10f;
    C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
    renderEye(_targetLeft, cam, -iod);
    if (iod > 0.001f) {
        renderEye(_targetRight, cam, +iod);
    }
    C3D_FrameEnd(0);
}

} // namespace odyssey::n3ds
