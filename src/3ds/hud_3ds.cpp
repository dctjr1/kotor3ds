#include "hud_3ds.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace odyssey::n3ds {

namespace {

// Authentic KotOR 1 Old Republic Sci-Fi Holo-UI Palette
constexpr u32 kClrBgDeep     = C2D_Color32(6,  13, 24, 255);
constexpr u32 kClrBgGrid     = C2D_Color32(10, 22, 38, 255);
constexpr u32 kClrPanel      = C2D_Color32(12, 26, 46, 245);
constexpr u32 kClrPanelDark  = C2D_Color32(8,  17, 31, 250);
constexpr u32 kClrPanelSel   = C2D_Color32(22, 54, 88, 255);
constexpr u32 kClrBtnAction  = C2D_Color32(16, 68, 86, 255);
constexpr u32 kClrCyan       = C2D_Color32(42, 212, 245, 255);
constexpr u32 kClrCyanDim    = C2D_Color32(24, 102, 134, 255);
constexpr u32 kClrGold       = C2D_Color32(246, 194, 62, 255);
constexpr u32 kClrGoldDark   = C2D_Color32(82,  60,  16, 255);
constexpr u32 kClrCrimson    = C2D_Color32(220, 58,  54, 255);
constexpr u32 kClrCrimsonBg  = C2D_Color32(78,  20,  24, 255);
constexpr u32 kClrEmerald    = C2D_Color32(56, 218, 134, 255);
constexpr u32 kClrTextBright = C2D_Color32(236, 246, 255, 255);
constexpr u32 kClrTextSub    = C2D_Color32(138, 174, 198, 255);
constexpr u32 kClrMapFloor   = C2D_Color32(20,  62,  92, 220);
constexpr u32 kClrMapActive  = C2D_Color32(32,  96, 136, 240);

bool hitRect(int tx, int ty, float x, float y, float w, float h) {
    return tx >= static_cast<int>(x) && tx <= static_cast<int>(x + w) &&
           ty >= static_cast<int>(y) && ty <= static_cast<int>(y + h);
}

std::string cleanDialogueString(const std::string& raw) {
    // Strip verbose PC mouse tutorial brackets like "[Left-click ...]"
    std::string out;
    out.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '[') {
            size_t close = raw.find(']', i);
            if (close != std::string::npos) {
                std::string inside = raw.substr(i + 1, close - i - 1);
                if (inside.find("Left-click") != std::string::npos ||
                    inside.find("left-click") != std::string::npos) {
                    i = close;
                    continue;
                }
            }
        }
        out.push_back(raw[i]);
    }
    return out;
}

} // namespace

bool KotorHud3DS::init() {
    if (!C2D_Init(C2D_DEFAULT_MAX_OBJECTS)) {
        return false;
    }
    _c2dInitialized = true;

    _bottomTarget = C2D_CreateScreenTarget(GFX_BOTTOM, GFX_LEFT);
    if (!_bottomTarget) {
        return false;
    }

    _dynBuf = C2D_TextBufNew(4096);
    if (!_dynBuf) {
        return false;
    }

    _lootItems.push_back("Medpac x2");
    _lootItems.push_back("Security Spike x1");
    _journalLines.push_back("Endar Spire under Sith attack! Speak with Trask Ulgo.");
    return true;
}

void KotorHud3DS::shutdown() {
    if (_dynBuf) {
        C2D_TextBufDelete(_dynBuf);
        _dynBuf = nullptr;
    }
    // Note: _bottomTarget is freed before C2D_Fini / C3D_Fini without C3D_FrameSync
    if (_bottomTarget) {
        C3D_RenderTargetDelete(_bottomTarget);
        _bottomTarget = nullptr;
    }
    if (_c2dInitialized) {
        C2D_Fini();
        _c2dInitialized = false;
    }
}

void KotorHud3DS::addLogEntry(const std::string& entry) {
    if (entry.empty()) return;
    if (!_journalLines.empty() && _journalLines.back() == entry) return;
    _journalLines.push_back(entry);
    if (_journalLines.size() > 6) {
        _journalLines.erase(_journalLines.begin());
    }
}

void KotorHud3DS::addLootItem(const std::string& item) {
    if (item.empty()) return;
    _lootItems.push_back(item);
    if (_lootItems.size() > 6) {
        _lootItems.erase(_lootItems.begin());
    }
}

void KotorHud3DS::drawText(const std::string& str, float x, float y, float scale, u32 color, u32 extraFlags, float wrapW) {
    if (str.empty() || !_dynBuf) return;
    C2D_Text txt;
    C2D_TextParse(&txt, _dynBuf, str.c_str());
    C2D_TextOptimize(&txt);
    if (extraFlags & C2D_WordWrap) {
        C2D_DrawText(&txt, C2D_WithColor | extraFlags, x, y, 0.5f, scale, scale, color, wrapW);
    } else {
        C2D_DrawText(&txt, C2D_WithColor | extraFlags, x, y, 0.5f, scale, scale, color);
    }
}

void KotorHud3DS::drawBeveledPanel(float x, float y, float w, float h, u32 fillClr, u32 borderClr, float borderThick) {
    C2D_DrawRectSolid(x, y, 0.2f, w, h, fillClr);
    // Top, bottom, left, right holo-frame lines + corner accents
    C2D_DrawRectSolid(x, y, 0.3f, w, borderThick, borderClr);
    C2D_DrawRectSolid(x, y + h - borderThick, 0.3f, w, borderThick, borderClr);
    C2D_DrawRectSolid(x, y, 0.3f, borderThick, h, borderClr);
    C2D_DrawRectSolid(x + w - borderThick, y, 0.3f, borderThick, h, borderClr);
    // Subtle corner brackets
    C2D_DrawRectSolid(x, y, 0.35f, 6.0f, 3.0f, borderClr);
    C2D_DrawRectSolid(x + w - 6.0f, y, 0.35f, 6.0f, 3.0f, borderClr);
    C2D_DrawRectSolid(x, y + h - 3.0f, 0.35f, 6.0f, 3.0f, borderClr);
    C2D_DrawRectSolid(x + w - 6.0f, y + h - 3.0f, 0.35f, 6.0f, 3.0f, borderClr);
}

void KotorHud3DS::drawButton(float x, float y, float w, float h, const std::string& label,
                             u32 fillClr, u32 borderClr, u32 textClr, float textScale) {
    drawBeveledPanel(x, y, w, h, fillClr, borderClr, 1.5f);
    float textY = y + (h - 30.0f * textScale) * 0.5f - 1.0f;
    drawText(label, x + w * 0.5f, textY, textScale, textClr, C2D_AlignCenter);
}

HudTouchAction KotorHud3DS::handleTouch(int tx, int ty,
                                        const ActiveConversation& conv,
                                        int nearbyEntIdx,
                                        size_t sceneCount) {
    if (conv.active) {
        // Top-right "[ (B) EXIT ]" pill
        if (hitRect(tx, ty, 236.0f, 3.0f, 78.0f, 22.0f)) {
            return {HudTouchActionType::EndDialogue, 0};
        }
        // Up to 3 visible response cards (y = 116, 155, 194, height = 35)
        const size_t totalChoices = conv.choices.size();
        size_t windowStart = 0;
        if (totalChoices > 3 && conv.selectedChoice >= 2) {
            windowStart = std::min(conv.selectedChoice - 1, totalChoices - 3);
        }
        for (size_t slot = 0; slot < 3 && (windowStart + slot) < totalChoices; ++slot) {
            float cy = 116.0f + static_cast<float>(slot) * 39.0f;
            if (hitRect(tx, ty, 8.0f, cy, 304.0f, 35.0f)) {
                return {HudTouchActionType::SelectDialogueChoice, windowStart + slot};
            }
        }
        return {};
    }

    // Top Navigation Bar (4 tabs: HUD, MAP, LOG, AREAS)
    if (ty <= 28) {
        for (int i = 0; i < 4; ++i) {
            float bx = 4.0f + i * 79.0f;
            if (hitRect(tx, ty, bx, 2.0f, 75.0f, 25.0f)) {
                _tab = static_cast<HudTab>(i);
                return {};
            }
        }
    }

    if (_tab == HudTab::Explore) {
        // Primary Target Action Button
        if (nearbyEntIdx >= 0 && hitRect(tx, ty, 14.0f, 92.0f, 292.0f, 32.0f)) {
            return {HudTouchActionType::InteractTarget, 0};
        }
        // Bottom Quick-Action Deck buttons
        if (hitRect(tx, ty, 8.0f, 174.0f, 96.0f, 34.0f)) {
            _playerHp = 100;
            return {HudTouchActionType::UseMedpac, 0};
        }
        if (hitRect(tx, ty, 112.0f, 174.0f, 96.0f, 34.0f)) {
            return {HudTouchActionType::ToggleWalkMode, 0};
        }
        if (hitRect(tx, ty, 216.0f, 174.0f, 96.0f, 34.0f)) {
            _tab = HudTab::Map;
            return {};
        }
    } else if (_tab == HudTab::Map) {
        // Map Zoom [-] / [+] & Spawn buttons
        if (hitRect(tx, ty, 14.0f, 182.0f, 52.0f, 26.0f)) {
            _mapZoom = std::max(2.0f, _mapZoom * 0.75f);
        } else if (hitRect(tx, ty, 72.0f, 182.0f, 52.0f, 26.0f)) {
            _mapZoom = std::min(16.0f, _mapZoom * 1.33f);
        } else if (hitRect(tx, ty, 214.0f, 182.0f, 92.0f, 26.0f)) {
            return {HudTouchActionType::ResetSpawn, 0};
        }
    } else if (_tab == HudTab::Modules) {
        // Up to 4 module cards (y = 36, 68, 100, 132)
        for (size_t i = 0; i < 4 && i < sceneCount; ++i) {
            float cy = 35.0f + static_cast<float>(i) * 33.0f;
            if (hitRect(tx, ty, 8.0f, cy, 304.0f, 29.0f)) {
                return {HudTouchActionType::LoadModule, i};
            }
        }
        // Bottom Engine Toggles: Lightmaps, Vis Cull, Spawn
        if (hitRect(tx, ty, 8.0f, 174.0f, 98.0f, 34.0f)) {
            return {HudTouchActionType::ToggleLightmaps, 0};
        }
        if (hitRect(tx, ty, 111.0f, 174.0f, 98.0f, 34.0f)) {
            return {HudTouchActionType::ToggleVisCull, 0};
        }
        if (hitRect(tx, ty, 214.0f, 174.0f, 98.0f, 34.0f)) {
            return {HudTouchActionType::ResetSpawn, 0};
        }
    }

    return {};
}

void KotorHud3DS::drawExploreTab(const OdysseyRenderer3DS& renderer,
                                 const CameraState& cam,
                                 bool walkMode,
                                 int nearbyEntIdx,
                                 float fps) {
    // 1. Central Holo-Target Scanner Card (x=8, y=34, w=304, h=96)
    const bool hasTarget = (nearbyEntIdx >= 0 && static_cast<size_t>(nearbyEntIdx) < renderer.entities().size());
    u32 frameClr = hasTarget ? kClrCyan : kClrCyanDim;
    drawBeveledPanel(8.0f, 34.0f, 304.0f, 96.0f, kClrPanel, frameClr, 1.5f);

    // Left 46x46 Geometric Holo-Icon Emblem
    drawBeveledPanel(16.0f, 42.0f, 44.0f, 44.0f, kClrPanelDark, frameClr, 1.0f);

    if (hasTarget) {
        const auto& ent = renderer.entities()[static_cast<size_t>(nearbyEntIdx)];
        float dx = ent.info.position.x - cam.position.x;
        float dy = ent.info.position.y - cam.position.y;
        float dist = std::sqrt(dx * dx + dy * dy);

        std::string kindLabel = "OBJECT";
        std::string btnLabel  = "(A)  EXAMINE " + ent.info.name;
        u32 accentClr = kClrCyan;

        if (ent.info.kind == EntityKind::Creature) {
            bool hostile = (ent.info.flags & EntityFlags::Hostile) != 0;
            accentClr = hostile ? kClrCrimson : kClrEmerald;
            kindLabel = hostile ? "HOSTILE SITH" : "REPUBLIC / NPC";
            btnLabel  = ent.info.conversation.empty() ? ("(A)  INSPECT " + ent.info.name)
                                                      : ("(A)  SPEAK WITH " + ent.info.name);
            // Stylized character bust silhouette in emblem
            C2D_DrawRectSolid(33.0f, 49.0f, 0.4f, 10.0f, 10.0f, accentClr);
            C2D_DrawRectSolid(26.0f, 61.0f, 0.4f, 24.0f, 18.0f, accentClr);
        } else if (ent.info.kind == EntityKind::Door) {
            accentClr = kClrGold;
            if (!ent.info.linkedToModule.empty()) {
                kindLabel = "AREA TRANSITION -> " + ent.info.linkedToModule;
                btnLabel  = "(A)  ENTER " + ent.info.linkedToModule;
            } else {
                kindLabel = (ent.info.flags & EntityFlags::Locked) ? "SECURITY BLAST DOOR (OVERRIDE)" : "BLAST DOOR";
                btnLabel  = ent.isOpen ? "(A)  CLOSE BLAST DOOR" : "(A)  OPEN BLAST DOOR";
            }
            // Stylized double blast-door panels in emblem
            C2D_DrawRectSolid(22.0f, 48.0f, 0.4f, 14.0f, 32.0f, kClrGold);
            C2D_DrawRectSolid(40.0f, 48.0f, 0.4f, 14.0f, 32.0f, kClrGold);
        } else {
            accentClr = kClrCyan;
            bool container = (ent.info.flags & EntityFlags::HasInventory) != 0;
            kindLabel = container ? "SUPPLY CONTAINER" : "TERMINAL / PROP";
            btnLabel  = !ent.info.conversation.empty() ? ("(A)  USE " + ent.info.name)
                      : (container ? ("(A)  SEARCH " + ent.info.name) : ("(A)  INSPECT " + ent.info.name));
            // Stylized supply crate icon
            C2D_DrawRectSolid(24.0f, 54.0f, 0.4f, 28.0f, 20.0f, kClrCyan);
            C2D_DrawRectSolid(24.0f, 61.0f, 0.45f, 28.0f, 3.0f, kClrPanelDark);
        }

        drawText(ent.info.name, 68.0f, 42.0f, 0.54f, kClrGold);

        char subBuf[96];
        std::snprintf(subBuf, sizeof(subBuf), "%s  |  %.1f m", kindLabel.c_str(), dist);
        drawText(subBuf, 68.0f, 63.0f, 0.40f, kClrTextSub);

        drawButton(14.0f, 92.0f, 292.0f, 31.0f, btnLabel, kClrBtnAction, accentClr, kClrTextBright, 0.46f);
    } else {
        // Idle radar crosshair bars inside emblem
        C2D_DrawRectSolid(37.0f, 49.0f, 0.4f, 2.0f, 30.0f, kClrCyanDim);
        C2D_DrawRectSolid(23.0f, 63.0f, 0.4f, 30.0f, 2.0f, kClrCyanDim);

        drawText("SCANNER STANDBY", 68.0f, 44.0f, 0.50f, kClrTextSub);
        drawText("Approach any NPC, blast door, or container", 68.0f, 64.0f, 0.39f, kClrTextSub);
        drawButton(14.0f, 92.0f, 292.0f, 31.0f, "NO TARGET IN RANGE  (WALK CLOSER)", kClrPanelDark, kClrCyanDim, kClrTextSub, 0.41f);
    }

    // 2. Vitality / Force & Telemetry Status Strip (x=8, y=135, w=304, h=33)
    drawBeveledPanel(8.0f, 135.0f, 304.0f, 33.0f, kClrPanelDark, kClrCyanDim, 1.0f);
    // Vitality bar
    drawText("VIT", 15.0f, 140.0f, 0.38f, kClrCrimson);
    C2D_DrawRectSolid(40.0f, 142.0f, 0.3f, 84.0f, 7.0f, kClrCrimsonBg);
    C2D_DrawRectSolid(40.0f, 142.0f, 0.35f, 84.0f * (_playerHp / 100.0f), 7.0f, kClrCrimson);
    // Force bar
    drawText("FRC", 15.0f, 152.0f, 0.38f, kClrCyan);
    C2D_DrawRectSolid(40.0f, 154.0f, 0.3f, 84.0f, 7.0f, C2D_Color32(14, 46, 68, 255));
    C2D_DrawRectSolid(40.0f, 154.0f, 0.35f, 84.0f * (_playerFp / 100.0f), 7.0f, kClrCyan);

    const auto& st = renderer.stats();
    char tele1[64], tele2[64];
    std::snprintf(tele1, sizeof(tele1), "RM: %s  |  %.0f FPS", renderer.activeRoomName().c_str(), fps);
    std::snprintf(tele2, sizeof(tele2), "VRAM: %.1fMB  |  NPC/Props: %zu",
                  st.vramBytesUsed / (1024.0 * 1024.0), st.visibleEntities);
    drawText(tele1, 134.0f, 139.0f, 0.38f, kClrTextBright);
    drawText(tele2, 134.0f, 152.0f, 0.36f, kClrTextSub);

    // 3. Three Quick-Action Touch Buttons (y=174..208)
    drawButton(8.0f,   174.0f, 96.0f, 34.0f, "MEDPAC", kClrPanel, kClrCrimson, kClrTextBright, 0.43f);
    drawButton(112.0f, 174.0f, 96.0f, 34.0f,
               (walkMode && renderer.hasWalkmesh()) ? "MODE: WALK" : "MODE: FLY",
               kClrPanel, kClrGold, kClrGold, 0.42f);
    drawButton(216.0f, 174.0f, 96.0f, 34.0f, "AREA MAP", kClrPanel, kClrCyan, kClrCyan, 0.43f);
}

void KotorHud3DS::drawMapTab(const OdysseyRenderer3DS& renderer, const CameraState& cam) {
    // Live 2D Old Republic Area Radar Viewport (x=8, y=34, w=304, h=176)
    const float vx = 8.0f, vy = 34.0f, vw = 304.0f, vh = 176.0f;
    drawBeveledPanel(vx, vy, vw, vh, kClrPanelDark, kClrCyan, 1.5f);

    // Subtle holo-grid lines
    for (float gx = vx + 38.0f; gx < vx + vw - 10.0f; gx += 38.0f) {
        C2D_DrawRectSolid(gx, vy + 2.0f, 0.22f, 1.0f, vh - 4.0f, kClrBgGrid);
    }
    for (float gy = vy + 35.0f; gy < vy + vh - 10.0f; gy += 35.0f) {
        C2D_DrawRectSolid(vx + 2.0f, gy, 0.22f, vw - 4.0f, 1.0f, kClrBgGrid);
    }

    const float cx = vx + vw * 0.5f;
    const float cy = vy + vh * 0.5f;
    const float z = _mapZoom;

    auto toScreenX = [&](float wx) { return cx + (wx - cam.position.x) * z; };
    auto toScreenY = [&](float wy) { return cy - (wy - cam.position.y) * z; };
    auto inMapBox = [&](float sx, float sy) {
        return sx >= vx + 4.0f && sx <= vx + vw - 4.0f && sy >= vy + 4.0f && sy <= vy + vh - 4.0f;
    };

    // 1. Walkmesh Floor Geometry
    const auto& wm = renderer.walkmesh();
    const int activeRm = renderer.activeRoomIndex();
    for (const auto& tri : wm.walkableTris) {
        float x0 = toScreenX(tri.v0.x), y0 = toScreenY(tri.v0.y);
        float x1 = toScreenX(tri.v1.x), y1 = toScreenY(tri.v1.y);
        float x2 = toScreenX(tri.v2.x), y2 = toScreenY(tri.v2.y);
        if (!inMapBox(x0, y0) && !inMapBox(x1, y1) && !inMapBox(x2, y2)) continue;
        // Clamp vertices cleanly inside map frame
        x0 = std::max(vx + 2.0f, std::min(vx + vw - 2.0f, x0));
        x1 = std::max(vx + 2.0f, std::min(vx + vw - 2.0f, x1));
        x2 = std::max(vx + 2.0f, std::min(vx + vw - 2.0f, x2));
        y0 = std::max(vy + 2.0f, std::min(vy + vh - 2.0f, y0));
        y1 = std::max(vy + 2.0f, std::min(vy + vh - 2.0f, y1));
        y2 = std::max(vy + 2.0f, std::min(vy + vh - 2.0f, y2));
        u32 clr = (static_cast<int>(tri.roomIndex) == activeRm) ? kClrMapActive : kClrMapFloor;
        C2D_DrawTriangle(x0, y0, clr, x1, y1, clr, x2, y2, clr, 0.25f);
    }

    // 2. Doors, Containers, and NPC Blips
    for (const auto& ent : renderer.entities()) {
        if (ent.info.kind == EntityKind::Waypoint) continue;
        float sx = toScreenX(ent.info.position.x);
        float sy = toScreenY(ent.info.position.y);
        if (!inMapBox(sx, sy)) continue;

        if (ent.info.kind == EntityKind::Door) {
            float c = std::cos(ent.info.yawRad) * 1.9f * z;
            float s = std::sin(ent.info.yawRad) * 1.9f * z;
            u32 dclr = ent.isOpen ? kClrCyan : kClrGold;
            C2D_DrawLine(sx - c, sy + s, dclr, sx + c, sy - s, dclr, 2.5f, 0.35f);
        } else if (ent.info.kind == EntityKind::Creature) {
            u32 nclr = (ent.info.flags & EntityFlags::Hostile) ? kClrCrimson : kClrEmerald;
            C2D_DrawRectSolid(sx - 2.5f, sy - 2.5f, 0.4f, 5.0f, 5.0f, nclr);
        } else if (ent.info.flags & EntityFlags::HasInventory) {
            C2D_DrawRectSolid(sx - 2.0f, sy - 2.0f, 0.36f, 4.0f, 4.0f, kClrCyan);
        }
    }

    // 3. Player Directional Arrow & View Cone at Center
    float fx = std::cos(cam.yawRad), fy = -std::sin(cam.yawRad);
    float rx = -fy, ry = fx;
    C2D_DrawLine(cx, cy, C2D_Color32(255, 255, 255, 90),
                 cx + (fx * 18.0f + rx * 10.0f), cy + (fy * 18.0f + ry * 10.0f),
                 C2D_Color32(42, 212, 245, 0), 1.2f, 0.42f);
    C2D_DrawLine(cx, cy, C2D_Color32(255, 255, 255, 90),
                 cx + (fx * 18.0f - rx * 10.0f), cy + (fy * 18.0f - ry * 10.0f),
                 C2D_Color32(42, 212, 245, 0), 1.2f, 0.42f);
    C2D_DrawTriangle(cx + fx * 6.5f, cy + fy * 6.5f, kClrGold,
                     cx - fx * 4.5f + rx * 4.2f, cy - fy * 4.5f + ry * 4.2f, kClrGold,
                     cx - fx * 4.5f - rx * 4.2f, cy - fy * 4.5f - ry * 4.2f, kClrGold, 0.45f);

    // Map Legend + Zoom Touch Controls
    drawText("GREEN:NPC  RED:SITH  GOLD:DOOR", vx + 8.0f, vy + 5.0f, 0.36f, kClrTextSub);
    drawButton(14.0f,  182.0f, 52.0f, 23.0f, "ZOOM -", kClrPanel, kClrCyan, kClrTextBright, 0.38f);
    drawButton(72.0f,  182.0f, 52.0f, 23.0f, "ZOOM +", kClrPanel, kClrCyan, kClrTextBright, 0.38f);
    drawButton(214.0f, 182.0f, 92.0f, 23.0f, "TO SPAWN", kClrPanel, kClrGold, kClrGold, 0.38f);
}

void KotorHud3DS::drawJournalTab() {
    // Left Column: Equipment / Supplies
    drawBeveledPanel(8.0f, 34.0f, 128.0f, 174.0f, kClrPanel, kClrCyanDim, 1.5f);
    drawText("SUPPLIES", 16.0f, 40.0f, 0.46f, kClrGold);
    C2D_DrawRectSolid(14.0f, 57.0f, 0.3f, 116.0f, 1.0f, kClrCyanDim);
    for (size_t i = 0; i < _lootItems.size(); ++i) {
        drawText("- " + _lootItems[i], 14.0f, 63.0f + static_cast<float>(i) * 21.0f, 0.38f, kClrTextBright);
    }

    // Right Column: Mission & Dialogue Log
    drawBeveledPanel(142.0f, 34.0f, 170.0f, 174.0f, kClrPanel, kClrCyanDim, 1.5f);
    drawText("MISSION JOURNAL", 150.0f, 40.0f, 0.46f, kClrGold);
    C2D_DrawRectSolid(148.0f, 57.0f, 0.3f, 158.0f, 1.0f, kClrCyanDim);
    float curY = 63.0f;
    for (int i = static_cast<int>(_journalLines.size()) - 1; i >= 0 && curY < 192.0f; --i) {
        drawText(_journalLines[static_cast<size_t>(i)], 148.0f, curY, 0.37f, kClrTextBright, C2D_WordWrap, 156.0f);
        curY += 32.0f;
    }
}

void KotorHud3DS::drawModulesTab(const OdysseyRenderer3DS& renderer,
                                 const std::vector<SceneEntry>& scenes,
                                 size_t activeSceneIdx) {
    for (size_t i = 0; i < 4 && i < scenes.size(); ++i) {
        bool active = (i == activeSceneIdx);
        float cy = 35.0f + static_cast<float>(i) * 33.0f;
        drawBeveledPanel(8.0f, cy, 304.0f, 29.0f,
                         active ? kClrPanelSel : kClrPanel,
                         active ? kClrGold : kClrCyanDim, 1.5f);
        drawText(scenes[i].label, 18.0f, cy + 6.0f, 0.45f, active ? kClrGold : kClrTextBright);
        if (active) {
            drawText("ACTIVE", 260.0f, cy + 7.0f, 0.38f, kClrEmerald);
        }
    }

    // Engine Render Toggles
    drawButton(8.0f,   174.0f, 98.0f, 34.0f,
               renderer.lightmapsEnabled() ? "LMAP: ON" : "LMAP: OFF",
               kClrPanel, kClrCyan, kClrTextBright, 0.41f);
    drawButton(111.0f, 174.0f, 98.0f, 34.0f,
               renderer.visCullingEnabled() ? "VIS: ON" : "VIS: OFF",
               kClrPanel, kClrCyan, kClrTextBright, 0.41f);
    drawButton(214.0f, 174.0f, 98.0f, 34.0f, "SPAWN",
               kClrPanel, kClrGold, kClrGold, 0.42f);
}

void KotorHud3DS::drawDialogueOverlay(const ActiveConversation& conv) {
    // 1. Cinematic Top Header Bar
    drawBeveledPanel(4.0f, 2.0f, 228.0f, 24.0f, kClrGoldDark, kClrGold, 1.5f);
    drawText(conv.speakerName, 14.0f, 5.0f, 0.48f, kClrGold);
    drawButton(236.0f, 2.0f, 80.0f, 24.0f, "(B) EXIT", kClrCrimsonBg, kClrCrimson, kClrTextBright, 0.42f);

    // 2. Proportional Word-Wrapped NPC Speech Holo-Box (y = 30..112)
    drawBeveledPanel(8.0f, 30.0f, 304.0f, 82.0f, kClrPanel, kClrCyan, 1.5f);
    std::string speech;
    if (conv.dlg && conv.currentEntryIdx >= 0 &&
        static_cast<size_t>(conv.currentEntryIdx) < conv.dlg->entries.size()) {
        speech = cleanDialogueString(conv.dlg->entries[static_cast<size_t>(conv.currentEntryIdx)].text);
    }
    drawText(speech, 16.0f, 36.0f, 0.43f, kClrTextBright, C2D_WordWrap, 288.0f);

    // 3. Tappable Beveled Response Cards (up to 3 visible with smooth scrolling window)
    const size_t totalChoices = conv.choices.size();
    size_t windowStart = 0;
    if (totalChoices > 3 && conv.selectedChoice >= 2) {
        windowStart = std::min(conv.selectedChoice - 1, totalChoices - 3);
    }

    for (size_t slot = 0; slot < 3 && (windowStart + slot) < totalChoices; ++slot) {
        size_t cIdx = windowStart + slot;
        bool sel = (cIdx == conv.selectedChoice);
        float cy = 116.0f + static_cast<float>(slot) * 39.0f;

        drawBeveledPanel(8.0f, cy, 304.0f, 35.0f,
                         sel ? kClrPanelSel : kClrPanelDark,
                         sel ? kClrGold : kClrCyanDim,
                         sel ? 2.0f : 1.0f);

        // Number badge pill on left
        C2D_DrawRectSolid(13.0f, cy + 6.0f, 0.4f, 20.0f, 23.0f, sel ? kClrGold : kClrCyanDim);
        drawText(std::to_string(cIdx + 1), 23.0f, cy + 9.0f, 0.45f,
                 sel ? kClrBgDeep : kClrTextBright, C2D_AlignCenter);

        std::string cleanChoice = cleanDialogueString(conv.choices[cIdx].label);
        drawText(cleanChoice, 40.0f, cy + 4.0f, 0.40f,
                 sel ? kClrGold : kClrTextBright, C2D_WordWrap, 264.0f);
    }
}

void KotorHud3DS::drawBottom2D(const OdysseyRenderer3DS& renderer,
                               const CameraState& cam,
                               bool walkMode,
                               int nearbyEntIdx,
                               const ActiveConversation& conv,
                               const std::vector<SceneEntry>& scenes,
                               size_t activeSceneIdx,
                               float fps,
                               const std::string& statusMsg) {
    if (!_bottomTarget || !_dynBuf) return;

    C2D_TextBufClear(_dynBuf);

    // CRITICAL: C2D_Prepare() does NOT reset C3D_AlphaBlend or TexEnv(1..3)!
    // Our 3D pass ends with C3D_ColorLogicOp(GPU_LOGICOP_COPY), which disables alpha blending and
    // causes citro2d's A8/A4 font glyph quads to render as solid rectangular bars unless restored here.
    for (int stage = 0; stage < 6; ++stage) {
        C3D_TexEnvInit(C3D_GetTexEnv(stage));
    }
    C3D_FragOpMode(GPU_FRAGOPMODE_GL);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD,
                   GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA,
                   GPU_SRC_ALPHA, GPU_ONE_MINUS_SRC_ALPHA);

    C2D_Prepare();
    C2D_TargetClear(_bottomTarget, kClrBgDeep);
    C2D_SceneBegin(_bottomTarget);

    if (conv.active) {
        drawDialogueOverlay(conv);
        C2D_Flush();
        return;
    }

    // Top 4-Tab Bar
    const char* tabNames[4] = {"HUD", "MAP", "LOG", "AREAS"};
    for (int i = 0; i < 4; ++i) {
        bool sel = (static_cast<int>(_tab) == i);
        float bx = 4.0f + i * 79.0f;
        drawButton(bx, 3.0f, 75.0f, 25.0f, tabNames[i],
                   sel ? kClrPanelSel : kClrPanelDark,
                   sel ? kClrGold : kClrCyanDim,
                   sel ? kClrGold : kClrTextSub,
                   0.45f);
    }

    switch (_tab) {
    case HudTab::Explore:
        drawExploreTab(renderer, cam, walkMode, nearbyEntIdx, fps);
        break;
    case HudTab::Map:
        drawMapTab(renderer, cam);
        break;
    case HudTab::Journal:
        drawJournalTab();
        break;
    case HudTab::Modules:
        drawModulesTab(renderer, scenes, activeSceneIdx);
        break;
    }

    // Bottom Status Footer Bar (y = 214..238)
    C2D_DrawRectSolid(0.0f, 214.0f, 0.2f, 320.0f, 26.0f, kClrPanelDark);
    C2D_DrawRectSolid(0.0f, 214.0f, 0.3f, 320.0f, 1.0f, kClrCyanDim);
    drawText(statusMsg, 8.0f, 219.0f, 0.38f, kClrTextSub);
    drawText("A:Act  ZR:Run", 232.0f, 219.0f, 0.36f, kClrCyan);

    C2D_Flush();
}

} // namespace odyssey::n3ds
