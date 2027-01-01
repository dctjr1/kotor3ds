#pragma once

#include "odyssey/types.h"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace odyssey {

// Interleaved 40-byte vertex ready for PICA200 VBO upload
struct OdysseyVertex {
    float px, py, pz;    // 12B: position (model space)
    float nx, ny, nz;    // 12B: normal (model space)
    float u0, v0;        // 8B:  diffuse UV
    float u1, v1;        // 8B:  lightmap UV
};
static_assert(sizeof(OdysseyVertex) == 40, "OdysseyVertex must be tightly packed to 40 bytes");

struct ParsedSubmesh {
    std::string nodeName;
    std::string diffuseTex;
    std::string lightmapTex;
    Vec3 diffuseColor {1.0f, 1.0f, 1.0f};
    Vec3 ambientColor {0.25f, 0.25f, 0.25f};
    bool lightmapped {false};
    bool render {true};
    bool hasTransparency {false};
    uint32_t transparencyHint {0};
    uint32_t indexOffset {0};
    uint32_t indexCount {0};
};

struct ParsedModel {
    std::string name;
    std::string superModelName;
    uint8_t classification {0};
    bool isTSL {false};
    bool affectedByFog {false};
    Vec3 bbMin {0.0f, 0.0f, 0.0f};
    Vec3 bbMax {0.0f, 0.0f, 0.0f};
    float radius {1.0f};
    uint32_t totalNodes {0};
    bool hasHeadHook {false};
    Mat4 headHookMtx {Mat4::identity()};

    std::vector<OdysseyVertex> vertices;
    std::vector<uint16_t> indices;
    std::vector<ParsedSubmesh> submeshes;
};

struct MdlAnimPose {
    std::unordered_map<std::string, Vec3> posOverrides;
    std::unordered_map<std::string, Quat> rotOverrides;

    bool empty() const { return posOverrides.empty() && rotOverrides.empty(); }
};

// Parses binary KotOR 1 & KotOR 2 (TSL) PC/Xbox .mdl + .mdx pairs
class MdlMdxReader {
public:
    static bool load(const std::vector<uint8_t>& mdlBytes,
                     const std::vector<uint8_t>& mdxBytes,
                     ParsedModel& outModel,
                     std::string* err = nullptr,
                     const MdlAnimPose* animPose = nullptr);

    // Extracts initial keyframe bone pose for a named animation (e.g. "pause1") from a model or supermodel
    static bool extractAnimationPose(const std::vector<uint8_t>& mdlBytes,
                                     const std::string& animName,
                                     MdlAnimPose& outPose,
                                     std::string* outSuperModel = nullptr);

    // Welds an NPC/player head model onto body's 'headhook' transform and applies optional texture overrides
    static void weldHeadAndOverrideTextures(ParsedModel& body,
                                            const ParsedModel* head,
                                            const std::string& bodyTexOverride = "",
                                            const std::string& headTexOverride = "");
};

struct LayoutRoom {
    std::string modelName; // lowercase resRef
    Vec3 position;
};

struct RoomLayout {
    std::vector<LayoutRoom> rooms;
};

// Parses ASCII .lyt module room placement files
class LytReader {
public:
    static bool load(const std::string& text, RoomLayout& outLayout, std::string* err = nullptr);
    static bool loadBytes(const std::vector<uint8_t>& bytes, RoomLayout& outLayout, std::string* err = nullptr);
};

} // namespace odyssey
