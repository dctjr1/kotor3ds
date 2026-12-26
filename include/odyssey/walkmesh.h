#pragma once

#include "odyssey/types.h"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace odyssey {

struct WalkTriangle {
    Vec3 v0, v1, v2;
    uint16_t roomIndex {0};
    uint16_t material {0};
};

// Cooked module navigation + spawn package (K3DW v1)
struct CookedWalkmesh {
    Vec3 spawnPos {0.0f, 1.5f, 0.0f}; // Foot position (add +1.65m for eye height)
    float spawnYawRad {1.5707963f};
    std::vector<WalkTriangle> walkableTris;

    // Tests if (x, y) lies on a walkable triangle near currentFootZ (within step height)
    // Returns true and outputs exact interpolated floor Z and owning roomIndex
    bool sampleFloor(float x, float y, float currentFootZ, float& outFloorZ, uint16_t& outRoomIdx) const;
};

// Room-to-room visibility graph (.vis)
using VisibilityGraph = std::unordered_map<std::string, std::unordered_set<std::string>>;

class WalkmeshIO {
public:
    static bool isWalkableSurfaceMaterial(uint32_t matId);

    // Appends walkable triangles from a binary BWM V1.0 (.wok) resource into outWalk
    static bool appendBwmWok(const std::vector<uint8_t>& wokBytes,
                             uint16_t roomIndex,
                             CookedWalkmesh& outWalk,
                             std::string* err = nullptr);

    static bool saveK3DW(const std::string& path, const CookedWalkmesh& wm, std::string* err = nullptr);
    static bool loadK3DW(const std::string& path, CookedWalkmesh& outWm, std::string* err = nullptr);

    static bool parseVisText(const std::string& visText, VisibilityGraph& outVis);
    static bool parseVisBytes(const std::vector<uint8_t>& visBytes, VisibilityGraph& outVis);
};

} // namespace odyssey
