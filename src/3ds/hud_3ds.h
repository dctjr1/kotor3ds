#pragma once

#include "renderer_3ds.h"

#include <3ds.h>
#include <citro2d.h>

#include <string>
#include <vector>

namespace odyssey::n3ds {

struct SceneEntry {
    std::string modKey;
    std::string label;
    std::string path;
};

struct ActiveConversation {
    bool active {false};
    int entityIdx {-1};
    std::string speakerName;
    const CookedDialogue* dlg {nullptr};
    int32_t currentEntryIdx {-1};
    size_t selectedChoice {0};

    struct ChoiceOption {
        std::string label;
        int32_t replyIdx {-1};
        int32_t nextEntryIdx {-1};
    };
    std::vector<ChoiceOption> choices;
};

enum class HudTab : uint8_t {
    Explore = 0,
    Map     = 1,
    Journal = 2,
    Modules = 3
};

enum class HudTouchActionType : uint8_t {
    None = 0,
    InteractTarget,
    ToggleWalkMode,
    UseMedpac,
    ResetSpawn,
    ToggleLightmaps,
    ToggleVisCull,
    LoadModule,
    SelectDialogueChoice,
    EndDialogue
};

struct HudTouchAction {
    HudTouchActionType type {HudTouchActionType::None};
    size_t index {0};
};

class KotorHud3DS {
public:
    bool init();
    void shutdown();

    void addLogEntry(const std::string& entry);
    void addLootItem(const std::string& item);

    HudTab activeTab() const { return _tab; }
    void setActiveTab(HudTab t) { _tab = t; }

    HudTouchAction handleTouch(int tx, int ty,
                               const ActiveConversation& conv,
                               int nearbyEntIdx,
                               size_t sceneCount);

    // Renders the 320x240 bottom screen using citro2d inside an active C3D_FrameBegin..C3D_FrameEnd block
    void drawBottom2D(const OdysseyRenderer3DS& renderer,
                      const CameraState& cam,
                      bool walkMode,
                      int nearbyEntIdx,
                      const ActiveConversation& conv,
                      const std::vector<SceneEntry>& scenes,
                      size_t activeSceneIdx,
                      float fps,
                      const std::string& statusMsg);

private:
    void drawText(const std::string& str, float x, float y, float scale, u32 color, u32 extraFlags = 0, float wrapW = 0.0f);
    void drawBeveledPanel(float x, float y, float w, float h, u32 fillClr, u32 borderClr, float borderThick = 1.5f);
    void drawButton(float x, float y, float w, float h, const std::string& label, u32 fillClr, u32 borderClr, u32 textClr, float textScale = 0.45f);

    void drawExploreTab(const OdysseyRenderer3DS& renderer, const CameraState& cam, bool walkMode, int nearbyEntIdx, float fps);
    void drawMapTab(const OdysseyRenderer3DS& renderer, const CameraState& cam);
    void drawJournalTab();
    void drawModulesTab(const OdysseyRenderer3DS& renderer, const std::vector<SceneEntry>& scenes, size_t activeSceneIdx);
    void drawDialogueOverlay(const ActiveConversation& conv);

    C3D_RenderTarget* _bottomTarget {nullptr};
    C2D_TextBuf _dynBuf {nullptr};
    bool _c2dInitialized {false};

    HudTab _tab {HudTab::Explore};
    float _mapZoom {5.2f}; // pixels per world meter
    int _playerHp {100};
    int _playerFp {65};
    std::vector<std::string> _journalLines;
    std::vector<std::string> _lootItems;
};

} // namespace odyssey::n3ds
