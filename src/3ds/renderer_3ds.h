#pragma once

#include "odyssey/cooked.h"
#include "odyssey/mdl.h"
#include "odyssey/types.h"

#include <3ds.h>
#include <citro3d.h>

#include <string>
#include <unordered_map>
#include <vector>

namespace odyssey::n3ds {

struct CameraState {
    Vec3 position {0.0f, -3.5f, 1.65f}; // KotOR Z-up eye height (~1.65m)
    float yawRad {1.5707963f};          // Facing +Y down corridor
    float pitchRad {-0.05f};
    float fovDeg {65.0f};
};

struct RenderStats {
    size_t loadedRooms {0};
    size_t loadedTextures {0};
    size_t vramBytesUsed {0};
    size_t fcramTexBytesUsed {0};
    size_t drawCalls {0};
    size_t trianglesDrawn {0};
};

class OdysseyRenderer3DS {
public:
    bool init();
    void shutdown();

    void unloadScene();
    bool loadCookedModuleDir(const std::string& dirPath, std::string* err = nullptr);

    void renderFrame(const CameraState& cam, float stereoSlider);

    bool lightmapsEnabled() const { return _useLightmaps; }
    void setLightmapsEnabled(bool en) { _useLightmaps = en; }

    bool backfaceCullEnabled() const { return _backfaceCull; }
    void setBackfaceCullEnabled(bool en) { _backfaceCull = en; }

    const RenderStats& stats() const { return _stats; }
    Vec3 suggestedSpawnPosition() const { return _spawnPos; }

private:
    struct GpuTexture {
        C3D_Tex tex {};
        bool initialized {false};
        bool inVram {false};
        size_t byteSize {0};
    };

    struct GpuSubmesh {
        std::string diffuseKey;
        std::string lightmapKey;
        Vec3 diffuseColor {1.0f, 1.0f, 1.0f};
        Vec3 ambientColor {0.35f, 0.35f, 0.35f};
        bool lightmapped {false};
        bool hasTransparency {false};
        uint32_t indexOffset {0};
        uint32_t indexCount {0};
    };

    struct GpuModelInstance {
        std::string name;
        Vec3 worldOffset {0.0f, 0.0f, 0.0f};
        OdysseyVertex* vboLinear {nullptr};
        uint16_t* iboLinear {nullptr};
        uint32_t vertexCount {0};
        uint32_t indexCount {0};
        std::vector<GpuSubmesh> submeshes;
    };

    bool uploadCookedTexture(const std::string& key, const CookedTexture& cooked);
    bool loadTextureIfMissing(const std::string& dirPath, const std::string& key);
    void createFallbackWhiteTexture();
    void renderEye(C3D_RenderTarget* target, const CameraState& cam, float iod);

    C3D_RenderTarget* _targetLeft {nullptr};
    C3D_RenderTarget* _targetRight {nullptr};
    DVLB_s* _vshDvlb {nullptr};
    shaderProgram_s _program {};

    int _uLocProj {-1};
    int _uLocView {-1};
    int _uLocModel {-1};
    int _uLocLightDir {-1};
    int _uLocMatAmb {-1};
    int _uLocMatDif {-1};

    GpuTexture _whiteTex {};
    std::unordered_map<std::string, GpuTexture> _textures;
    std::vector<GpuModelInstance> _instances;

    bool _useLightmaps {true};
    bool _backfaceCull {false};
    Vec3 _spawnPos {0.0f, 1.2f, 1.65f};
    RenderStats _stats {};
};

} // namespace odyssey::n3ds
