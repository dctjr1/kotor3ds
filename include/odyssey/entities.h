#pragma once

#include "odyssey/archive.h"
#include "odyssey/tlk.h"
#include "odyssey/twoda.h"
#include "odyssey/types.h"

#include <cstdint>
#include <string>
#include <vector>

namespace odyssey {

enum class EntityKind : uint8_t {
    Creature  = 0,
    Door      = 1,
    Placeable = 2,
    Waypoint  = 3
};

struct EntityFlags {
    static constexpr uint8_t InitiallyOpen = 0x01;
    static constexpr uint8_t Locked        = 0x02;
    static constexpr uint8_t HasInventory  = 0x04;
    static constexpr uint8_t Hostile       = 0x08;
};

struct CookedEntity {
    EntityKind kind {EntityKind::Placeable};
    uint8_t flags {0};
    std::string tag;
    std::string name;
    std::string modelName;      // cooked .k3dm base name in module dir (empty for waypoints)
    std::string conversation;   // lowercase .dlg resRef
    std::string linkedToModule; // target module resRef on transition doors (e.g. "end_m01ab")
    std::string linkedToTag;    // target waypoint/door tag in target module
    Vec3 position {0.0f, 0.0f, 0.0f};
    float yawRad {0.0f};        // rotation around +Z in radians
};

struct CookedDlgEntry {
    std::string speaker;
    std::string text;
    std::string voResRef;
    std::vector<int32_t> replyIndices;
};

struct CookedDlgReply {
    std::string text;
    std::vector<int32_t> nextEntryIndices;
};

struct CookedDialogue {
    std::string resRef;
    std::vector<int32_t> startingEntries;
    std::vector<CookedDlgEntry> entries;
    std::vector<CookedDlgReply> replies;

    // Steps through silent hub nodes (empty text + empty continue reply) to first spoken NPC entry
    int32_t resolveInitialEntry() const;
    int32_t stepPastSilentNodes(int32_t entryIdx) const;
};

struct CookedModuleEntities {
    std::vector<CookedEntity> entities;
    std::vector<CookedDialogue> dialogues;

    const CookedDialogue* findDialogue(const std::string& dlgResRef) const;
};

// Recipe used by kotor3ds_cook to build single or welded body+head .k3dm models
struct EntityModelBuildSpec {
    std::string cookedModelName;
    std::string bodyModel;
    std::string bodyTexOverride;
    std::string headModel;
    std::string headTexOverride;
};

class EntityIO {
public:
    static bool extractModuleEntities(const ResourceManager& resMgr,
                                      const std::string& areaResRef,
                                      const TwoDAReader& appearance2da,
                                      const TwoDAReader& heads2da,
                                      const TwoDAReader& placeables2da,
                                      const TwoDAReader& genericDoors2da,
                                      const TlkReader* tlk,
                                      CookedModuleEntities& outPack,
                                      std::vector<EntityModelBuildSpec>& outModelSpecs,
                                      std::string* err = nullptr);

    static bool parseDlgBytes(const std::string& resRef,
                              const std::vector<uint8_t>& dlgBytes,
                              const TlkReader* tlk,
                              CookedDialogue& outDlg,
                              std::string* err = nullptr);

    static bool serializeK3DE(const CookedModuleEntities& pack, std::vector<uint8_t>& outBytes);
    static bool deserializeK3DE(const std::vector<uint8_t>& bytes, CookedModuleEntities& outPack, std::string* err = nullptr);
    static bool saveK3DE(const std::string& path, const CookedModuleEntities& pack, std::string* err = nullptr);
    static bool loadK3DE(const std::string& path, CookedModuleEntities& outPack, std::string* err = nullptr);
};

} // namespace odyssey
