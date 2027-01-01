#pragma once

#include "odyssey/cooked.h"
#include "odyssey/entities.h"
#include "odyssey/mdl.h"
#include "odyssey/types.h"
#include "odyssey/walkmesh.h"

#include <3ds.h>
#include <citro3d.h>

#include <string>
#include <unordered_map>
#include <vector>

namespace odyssey::n3ds {

constexpr float kPlayerEyeHeight = 1.65f;

struct CameraState {
    Vec3 position {0.0f, -3.5f, kPlayerEyeHeight};
    float yawRad {1.5707963f};
    float pitchRad {-0.04f};
    float fovDeg {65.0f};
};

struct RenderStats {
    size_t loadedRooms {0};
    size_t visibleRooms {0};
    size_t loadedEntities {0};
    size_t visibleEntities {0};
    size_t loadedTextures {0};
    size_t walkmeshTris {0};
    size_t vramBytesUsed {0};
    size_t fcramTexBytesUsed {0};
    size_t drawCalls {0};
    size_t trianglesDrawn {0};
};

struct RuntimeEntity {
    CookedEntity info;
    int roomIndex {-1};
    bool isOpen {false};     // doors / looted containers
    float openAnim {0.0f};   // 0.0 = closed, 1.0 = fully retracted open
    float currentYaw {0.0f}; // allows NPCs to turn smoothly toward player during conversation
    float targetYaw {0.0f};
};

class OdysseyRenderer3DS {
public:
    bool init();
    void shutdown();

    void unloadScene(bool syncGpu = true);
    bool loadCookedModuleDir(const std::string& dirPath, std::string* err = nullptr);

    void update(float dt);
    // Draws stereoscopic 3D top screen inside an active C3D_FrameBegin..C3D_FrameEnd block
    void drawTop3D(const CameraState& cam, float stereoSlider, int highlightedEntityIdx = -1);

    bool lightmapsEnabled() const { return _useLightmaps; }
    void setLightmapsEnabled(bool en) { _useLightmaps = en; }

    bool backfaceCullEnabled() const { return _backfaceCull; }
    void setBackfaceCullEnabled(bool en) { _backfaceCull = en; }

    bool visCullingEnabled() const { return _useVisCulling; }
    void setVisCullingEnabled(bool en) { _useVisCulling = en; }

    bool hasWalkmesh() const { return !_walkmesh.walkableTris.empty(); }
    const CookedWalkmesh& walkmesh() const { return _walkmesh; }

    // Checks whether (x, y, footZ) intersects a currently closed blast door
    bool isBlockedByClosedDoor(float x, float y, float footZ) const;
    // Checks whether a 2D line-of-sight segment crosses any closed blast door
    bool isSegmentBlockedByClosedDoor(const Vec3& a, const Vec3& b) const;

    // Finds best nearby interactive entity (Creature, Door, Placeable) within maxDist meters
    int findNearestInteractiveEntity(const CameraState& cam, float maxDist = 3.6f) const;

    std::vector<RuntimeEntity>& entities() { return _entities; }
    const std::vector<RuntimeEntity>& entities() const { return _entities; }
    const CookedDialogue* findDialogue(const std::string& dlgResRef) const { return _entityPack.findDialogue(dlgResRef); }

    bool findSpawnForTag(const std::string& tag, Vec3& outEyePos, float& outYawRad, int& outRoomIdx) const;

    void setActiveRoomIndex(int idx) { _activeRoomIdx = idx; }
    int activeRoomIndex() const { return _activeRoomIdx; }
    std::string activeRoomName() const;

    const RenderStats& stats() const { return _stats; }
    Vec3 suggestedSpawnEyePosition() const { return _spawnEyePos; }
    float suggestedSpawnYawRad() const { return _spawnYawRad; }

private:
    struct GpuTexture {
        C3D_Tex tex {};
        bool initialized {false};
        bool inVram {false};
        bool hasAlpha {false};
        bool isAdditive {false};
        uint8_t mipLevels {1};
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
    bool loadSharedEntityMeshIfMissing(const std::string& dirPath, const std::string& modelName);
    void createFallbackWhiteTexture();
    void createTargetRingMesh();
    void bind3DPipelineState();
    bool isRoomVisible(size_t instIdx) const;
    bool isEntityVisible(const RuntimeEntity& ent, const Vec3& camPos) const;
    void renderEye(C3D_RenderTarget* target, const CameraState& cam, float iod, int highlightedEntityIdx);

    C3D_RenderTarget* _targetLeft {nullptr};
    C3D_RenderTarget* _targetRight {nullptr};
    DVLB_s* _vshDvlb {nullptr};
    shaderProgram_s _program {};
    C3D_AttrInfo _attrInfo3D {};
    C3D_BufInfo _bufInfo3D {};

    int _uLocProj {-1};
    int _uLocView {-1};
    int _uLocModel {-1};
    int _uLocLightDir {-1};
    int _uLocMatAmb {-1};
    int _uLocMatDif {-1};

    GpuTexture _whiteTex {};
    OdysseyVertex* _ringVbo {nullptr};
    uint16_t* _ringIbo {nullptr};
    uint32_t _ringIndexCount {0};

    std::unordered_map<std::string, GpuTexture> _textures;
    std::vector<GpuModelInstance> _instances;
    std::unordered_map<std::string, GpuModelInstance> _entityMeshes;
    CookedModuleEntities _entityPack {};
    std::vector<RuntimeEntity> _entities;
    CookedWalkmesh _walkmesh {};
    VisibilityGraph _visGraph {};
    int _activeRoomIdx {-1};
    float _animTime {0.0f};

    bool _useLightmaps {true};
    bool _backfaceCull {false};
    bool _useVisCulling {true};
    Vec3 _spawnEyePos {0.0f, 1.2f, kPlayerEyeHeight};
    float _spawnYawRad {1.5707963f};
    RenderStats _stats {};
};

} // namespace odyssey::n3ds
