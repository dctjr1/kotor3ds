#include "hud_3ds.h"
#include "renderer_3ds.h"

#include <3ds.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <dirent.h>
#include <string>
#include <sys/stat.h>
#include <vector>

using namespace odyssey;
using namespace odyssey::n3ds;

namespace {

std::vector<SceneEntry> discoverCookedScenes() {
    std::vector<SceneEntry> list;
    struct stat st {};

    auto prettyModuleLabel = [](const std::string& raw, const char* tag) -> std::string {
        std::string low = toLowerAscii(raw);
        if (low == "end_m01aa") return std::string(tag) + " Endar Spire: Command";
        if (low == "end_m01ab") return std::string(tag) + " Endar Spire: Starboard";
        if (low == "tar_m02aa") return std::string(tag) + " Taris: Upper City South";
        return std::string(tag) + " " + raw;
    };

    auto scanCookedRoot = [&](const char* rootPath, const char* tag) {
        DIR* d = opendir(rootPath);
        if (!d) return;
        std::vector<SceneEntry> found;
        while (struct dirent* ent = readdir(d)) {
            if (ent->d_name[0] == '.') continue;
            std::string rawName = ent->d_name;
            std::string subPath = std::string(rootPath) + "/" + rawName;
            DIR* subDir = opendir(subPath.c_str());
            bool isDir = (subDir != nullptr) || (stat(subPath.c_str(), &st) == 0 && S_ISDIR(st.st_mode));
            if (subDir) closedir(subDir);
            if (isDir) {
                found.push_back({toLowerAscii(rawName), prettyModuleLabel(rawName, tag), subPath});
            }
        }
        closedir(d);
        std::sort(found.begin(), found.end(), [](const SceneEntry& a, const SceneEntry& b) {
            return a.modKey < b.modKey;
        });
        for (auto& e : found) list.push_back(std::move(e));
    };

    scanCookedRoot("romfs:/cooked", "[CIA]");
    scanCookedRoot("sdmc:/3ds/kotor3ds/cooked", "[SD]");

    DIR* demoDir = opendir("romfs:/demo");
    if (demoDir) {
        closedir(demoDir);
        list.push_back({"demo", "[Demo] Republic Cruiser", "romfs:/demo"});
    }
    return list;
}

// Radial deadzone with smooth quadratic ramp to eliminate physical N3DS Circle Pad / C-Stick drift
Vec2 applyRadialDeadzone(int rawDx, int rawDy, float tareX, float tareY, float deadzone, float maxRadius) {
    float dx = static_cast<float>(rawDx) - tareX;
    float dy = static_cast<float>(rawDy) - tareY;
    float mag = std::sqrt(dx * dx + dy * dy);
    if (mag <= deadzone) {
        return {0.0f, 0.0f};
    }
    float norm = std::min(1.0f, (mag - deadzone) / std::max(1.0f, maxRadius - deadzone));
    // Smooth curve: gentle precision near center, full speed at outer rim
    float curved = norm * (0.35f + 0.65f * norm);
    float scale = curved / mag;
    return {dx * scale, dy * scale};
}

void buildDialogueChoices(ActiveConversation& conv) {
    conv.choices.clear();
    conv.selectedChoice = 0;
    if (!conv.dlg || conv.currentEntryIdx < 0 ||
        static_cast<size_t>(conv.currentEntryIdx) >= conv.dlg->entries.size()) {
        conv.active = false;
        return;
    }

    const auto& entry = conv.dlg->entries[static_cast<size_t>(conv.currentEntryIdx)];
    int32_t silentNextEntry = -1;

    for (int32_t rIdx : entry.replyIndices) {
        if (rIdx < 0 || static_cast<size_t>(rIdx) >= conv.dlg->replies.size()) continue;
        const auto& rep = conv.dlg->replies[static_cast<size_t>(rIdx)];
        int32_t nextEn = rep.nextEntryIndices.empty() ? -1 : rep.nextEntryIndices[0];

        if (rep.text.empty()) {
            if (nextEn >= 0 && silentNextEntry < 0) {
                silentNextEntry = nextEn;
            }
        } else {
            conv.choices.push_back({rep.text, rIdx, nextEn});
        }
    }

    if (conv.choices.empty()) {
        if (silentNextEntry >= 0) {
            conv.choices.push_back({"[Continue]", -1, silentNextEntry});
        } else {
            conv.choices.push_back({"[End Dialogue]", -1, -1});
        }
    }
}

} // namespace

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;

    bool isNew3DS = false;
    APT_CheckNew3DS(&isNew3DS);
    if (isNew3DS) {
        osSetSpeedupEnable(true);
    }

    gfxInitDefault();
    gfxSet3D(true);

    bool hasRomfs = R_SUCCEEDED(romfsInit());

    OdysseyRenderer3DS renderer;
    if (!renderer.init()) {
        if (hasRomfs) romfsExit();
        gfxExit();
        return 1;
    }

    KotorHud3DS hud;
    if (!hud.init()) {
        renderer.shutdown();
        if (hasRomfs) romfsExit();
        gfxExit();
        return 1;
    }

    std::vector<SceneEntry> scenes = discoverCookedScenes();
    size_t activeScene = 0;
    CameraState cam;
    bool walkMode = true;
    std::string statusMsg = "Endar Spire ready.";
    ActiveConversation conv;

    // Auto-tare resting center for Circle Pad & C-Stick strain gauge on first 8 idle frames
    int tareSamples = 0;
    float cpadTareX = 0.0f, cpadTareY = 0.0f;
    float cstickTareX = 0.0f, cstickTareY = 0.0f;

    auto endConversation = [&]() {
        if (conv.active && conv.entityIdx >= 0 &&
            static_cast<size_t>(conv.entityIdx) < renderer.entities().size()) {
            auto& npc = renderer.entities()[static_cast<size_t>(conv.entityIdx)];
            npc.targetYaw = npc.info.yawRad;
        }
        conv = ActiveConversation{};
    };

    auto resetToSpawn = [&]() {
        endConversation();
        cam.position = renderer.suggestedSpawnEyePosition();
        cam.yawRad = renderer.suggestedSpawnYawRad();
        cam.pitchRad = -0.04f;
    };

    auto loadActiveScene = [&](size_t idx, const std::string& destTag = "") {
        endConversation();
        if (scenes.empty()) {
            statusMsg = "No cooked modules found.";
            return;
        }
        activeScene = idx % scenes.size();
        std::string err;
        if (renderer.loadCookedModuleDir(scenes[activeScene].path, &err)) {
            Vec3 tagEye{};
            float tagYaw = 0.0f;
            int tagRoom = -1;
            if (!destTag.empty() && renderer.findSpawnForTag(destTag, tagEye, tagYaw, tagRoom)) {
                cam.position = tagEye;
                cam.yawRad = tagYaw;
                cam.pitchRad = -0.04f;
                renderer.setActiveRoomIndex(tagRoom);
            } else {
                resetToSpawn();
            }
            walkMode = renderer.hasWalkmesh();
            statusMsg = scenes[activeScene].label;
            hud.addLogEntry("Entered " + scenes[activeScene].label);
        } else {
            statusMsg = "Load error: " + err;
        }
    };

    auto triggerInteraction = [&](int entIdx) {
        if (entIdx < 0 || static_cast<size_t>(entIdx) >= renderer.entities().size()) {
            return;
        }
        auto& ent = renderer.entities()[static_cast<size_t>(entIdx)];

        // 1. Module Transition Door (e.g. end_m01aa -> end_m01ab)
        if (ent.info.kind == EntityKind::Door && !ent.info.linkedToModule.empty()) {
            std::string targetMod = toLowerAscii(ent.info.linkedToModule);
            std::string targetTag = ent.info.linkedToTag;
            for (size_t s = 0; s < scenes.size(); ++s) {
                if (scenes[s].modKey == targetMod) {
                    loadActiveScene(s, targetTag);
                    return;
                }
            }
            ent.isOpen = !ent.isOpen;
            statusMsg = "Exit -> " + targetMod;
            return;
        }

        // 2. NPC or Terminal with DLG conversation tree
        if (!ent.info.conversation.empty()) {
            const CookedDialogue* dlg = renderer.findDialogue(ent.info.conversation);
            if (dlg) {
                int32_t startEntry = dlg->resolveInitialEntry();
                if (startEntry >= 0) {
                    if (ent.info.kind == EntityKind::Creature) {
                        float dx = cam.position.x - ent.info.position.x;
                        float dy = cam.position.y - ent.info.position.y;
                        ent.targetYaw = std::atan2(-dx, dy);
                    }
                    conv.active = true;
                    conv.entityIdx = entIdx;
                    conv.speakerName = ent.info.name;
                    conv.dlg = dlg;
                    conv.currentEntryIdx = startEntry;
                    buildDialogueChoices(conv);
                    hud.addLogEntry("Spoke with " + ent.info.name);
                    return;
                }
            }
        }

        // 3. Blast Door
        if (ent.info.kind == EntityKind::Door) {
            ent.isOpen = !ent.isOpen;
            if (ent.isOpen && (ent.info.flags & EntityFlags::Locked)) {
                statusMsg = "Security override: " + ent.info.name;
                hud.addLogEntry("Overrode locked " + ent.info.name);
            } else {
                statusMsg = ent.info.name + (ent.isOpen ? " opened." : " closed.");
            }
            return;
        }

        // 4. Container / Prop
        if (ent.info.flags & EntityFlags::HasInventory) {
            if (!ent.isOpen) {
                ent.isOpen = true;
                hud.addLootItem("Field Supplies (" + ent.info.name + ")");
                hud.addLogEntry("Looted " + ent.info.name);
                statusMsg = "Looted " + ent.info.name + "!";
            } else {
                statusMsg = ent.info.name + " is empty.";
            }
        } else {
            statusMsg = "Examined " + ent.info.name;
        }
    };

    auto selectDialogueOption = [&](size_t choiceIdx) {
        if (!conv.active || choiceIdx >= conv.choices.size() || !conv.dlg) {
            return;
        }
        int32_t nextEn = conv.choices[choiceIdx].nextEntryIdx;
        if (nextEn < 0) {
            statusMsg = "Finished speaking with " + conv.speakerName;
            endConversation();
            return;
        }
        int32_t resolved = conv.dlg->stepPastSilentNodes(nextEn);
        if (resolved < 0 || static_cast<size_t>(resolved) >= conv.dlg->entries.size()) {
            endConversation();
            return;
        }
        conv.currentEntryIdx = resolved;
        buildDialogueChoices(conv);
    };

    loadActiveScene(0);

    u64 prevTick = svcGetSystemTick();
    float smoothFps = 60.0f;

    while (aptMainLoop()) {
        u64 nowTick = svcGetSystemTick();
        float dt = static_cast<float>(nowTick - prevTick) / static_cast<float>(SYSCLOCK_ARM11);
        prevTick = nowTick;
        if (dt > 0.001f) {
            float instFps = std::min(60.0f, 1.0f / dt);
            smoothFps = smoothFps * 0.90f + instFps * 0.10f;
        }
        if (dt > 0.1f) dt = 0.1f;

        hidScanInput();
        u32 kDown = hidKeysDown();
        u32 kHeld = hidKeysHeld();

        if (kDown & KEY_START) {
            break;
        }

        circlePosition rawCpad{}, rawCstick{};
        hidCircleRead(&rawCpad);
        irrstCstickRead(&rawCstick);

        // Initial resting zero-tare calibration (or manual re-tare via SELECT)
        if (kDown & KEY_SELECT) {
            tareSamples = 0;
            cpadTareX = cpadTareY = cstickTareX = cstickTareY = 0.0f;
            statusMsg = "Recalibrated stick center.";
        }
        if (tareSamples < 8) {
            if (std::abs(rawCpad.dx) < 42 && std::abs(rawCpad.dy) < 42 &&
                std::abs(rawCstick.dx) < 46 && std::abs(rawCstick.dy) < 46) {
                float alpha = 1.0f / static_cast<float>(tareSamples + 1);
                cpadTareX   = cpadTareX   * (1.0f - alpha) + rawCpad.dx   * alpha;
                cpadTareY   = cpadTareY   * (1.0f - alpha) + rawCpad.dy   * alpha;
                cstickTareX = cstickTareX * (1.0f - alpha) + rawCstick.dx * alpha;
                cstickTareY = cstickTareY * (1.0f - alpha) + rawCstick.dy * alpha;
            }
            ++tareSamples;
        }

        renderer.update(dt);
        int nearbyEnt = conv.active ? conv.entityIdx : renderer.findNearestInteractiveEntity(cam, 3.6f);

        if (kDown & KEY_TOUCH) {
            touchPosition tp{};
            hidTouchRead(&tp);
            HudTouchAction act = hud.handleTouch(tp.px, tp.py, conv, nearbyEnt, scenes.size());
            switch (act.type) {
            case HudTouchActionType::InteractTarget:
                triggerInteraction(nearbyEnt);
                break;
            case HudTouchActionType::ToggleWalkMode:
                walkMode = !walkMode;
                break;
            case HudTouchActionType::UseMedpac:
                statusMsg = "Applied Medpac (+Vitality).";
                hud.addLogEntry("Used Medpac.");
                break;
            case HudTouchActionType::ResetSpawn:
                resetToSpawn();
                break;
            case HudTouchActionType::ToggleLightmaps:
                renderer.setLightmapsEnabled(!renderer.lightmapsEnabled());
                break;
            case HudTouchActionType::ToggleVisCull:
                renderer.setVisCullingEnabled(!renderer.visCullingEnabled());
                break;
            case HudTouchActionType::LoadModule:
                loadActiveScene(act.index);
                break;
            case HudTouchActionType::SelectDialogueChoice:
                conv.selectedChoice = act.index;
                selectDialogueOption(act.index);
                break;
            case HudTouchActionType::EndDialogue:
                endConversation();
                break;
            case HudTouchActionType::None:
                break;
            }
        }

        if (conv.active) {
            if (kDown & KEY_B) {
                endConversation();
            } else if (kDown & KEY_DUP) {
                if (!conv.choices.empty()) {
                    conv.selectedChoice = (conv.selectedChoice + conv.choices.size() - 1) % conv.choices.size();
                }
            } else if (kDown & KEY_DDOWN) {
                if (!conv.choices.empty()) {
                    conv.selectedChoice = (conv.selectedChoice + 1) % conv.choices.size();
                }
            } else if (kDown & KEY_A) {
                selectDialogueOption(conv.selectedChoice);
            }

            if (conv.active && conv.entityIdx >= 0 &&
                static_cast<size_t>(conv.entityIdx) < renderer.entities().size()) {
                const auto& npc = renderer.entities()[static_cast<size_t>(conv.entityIdx)];
                float dx = npc.info.position.x - cam.position.x;
                float dy = npc.info.position.y - cam.position.y;
                float desiredYaw = std::atan2(dy, dx);
                float diff = desiredYaw - cam.yawRad;
                while (diff > 3.14159265f) diff -= 6.28318531f;
                while (diff < -3.14159265f) diff += 6.28318531f;
                cam.yawRad += diff * std::min(1.0f, 4.5f * dt);
            }
        } else {
            if ((kDown & KEY_A) && nearbyEnt >= 0) {
                triggerInteraction(nearbyEnt);
            }
            if ((kDown & KEY_DRIGHT) && !scenes.empty()) {
                int nextTab = (static_cast<int>(hud.activeTab()) + 1) % 4;
                hud.setActiveTab(static_cast<HudTab>(nextTab));
            }
            if ((kDown & KEY_DLEFT) && !scenes.empty()) {
                int prevTab = (static_cast<int>(hud.activeTab()) + 3) % 4;
                hud.setActiveTab(static_cast<HudTab>(prevTab));
            }
            if (kDown & KEY_DDOWN) {
                resetToSpawn();
            }
            if (kDown & KEY_ZL) {
                walkMode = !walkMode;
            }

            // Calibrated radial deadzones: 30 counts (~20%) on Circle Pad, 35 counts (~23%) on C-Stick
            Vec2 moveStick = applyRadialDeadzone(rawCpad.dx, rawCpad.dy, cpadTareX, cpadTareY, 30.0f, 148.0f);
            Vec2 lookStick = applyRadialDeadzone(rawCstick.dx, rawCstick.dy, cstickTareX, cstickTareY, 35.0f, 146.0f);

            float lookYawDelta   = -lookStick.x * 2.3f * dt;
            float lookPitchDelta =  lookStick.y * 1.7f * dt;

            if (walkMode) {
                if (kHeld & KEY_L) lookYawDelta += 1.95f * dt;
                if (kHeld & KEY_R) lookYawDelta -= 1.95f * dt;
            }
            if (kHeld & KEY_X) lookPitchDelta += 1.3f * dt;
            if (kHeld & KEY_Y) lookPitchDelta -= 1.3f * dt;

            cam.yawRad += lookYawDelta;
            cam.pitchRad = std::max(-1.32f, std::min(1.32f, cam.pitchRad + lookPitchDelta));

            const float speed = (kHeld & KEY_ZR) ? 10.2f : 4.8f;
            Vec3 forwardXY {std::cos(cam.yawRad), std::sin(cam.yawRad), 0.0f};
            Vec3 rightXY   {std::sin(cam.yawRad), -std::cos(cam.yawRad), 0.0f};
            Vec3 moveDelta = forwardXY * (moveStick.y * speed * dt) + rightXY * (moveStick.x * speed * dt);

            if (walkMode && renderer.hasWalkmesh()) {
                const auto& wm = renderer.walkmesh();
                float footZ = cam.position.z - kPlayerEyeHeight;
                float newFloorZ = footZ;
                uint16_t newRoom = 0;

                auto canStepTo = [&](float nx, float ny) -> bool {
                    if (renderer.isBlockedByClosedDoor(nx, ny, footZ)) return false;
                    return wm.sampleFloor(nx, ny, footZ, newFloorZ, newRoom);
                };

                if (canStepTo(cam.position.x + moveDelta.x, cam.position.y + moveDelta.y)) {
                    cam.position.x += moveDelta.x;
                    cam.position.y += moveDelta.y;
                    cam.position.z = newFloorZ + kPlayerEyeHeight;
                    renderer.setActiveRoomIndex(static_cast<int>(newRoom));
                } else if (canStepTo(cam.position.x + moveDelta.x, cam.position.y)) {
                    cam.position.x += moveDelta.x;
                    cam.position.z = newFloorZ + kPlayerEyeHeight;
                    renderer.setActiveRoomIndex(static_cast<int>(newRoom));
                } else if (canStepTo(cam.position.x, cam.position.y + moveDelta.y)) {
                    cam.position.y += moveDelta.y;
                    cam.position.z = newFloorZ + kPlayerEyeHeight;
                    renderer.setActiveRoomIndex(static_cast<int>(newRoom));
                }
            } else {
                cam.position = cam.position + moveDelta;
                if (kHeld & KEY_R) cam.position.z += 3.5f * dt;
                if (kHeld & KEY_L) cam.position.z -= 3.5f * dt;
                renderer.setActiveRoomIndex(-1);
            }

            nearbyEnt = renderer.findNearestInteractiveEntity(cam, 3.6f);
        }

        // Single unified GPU frame: Stereoscopic 3D Top Screen (citro3d) + Holo-UI Bottom Screen (citro2d)
        C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
        renderer.drawTop3D(cam, osGet3DSliderState(), nearbyEnt);
        hud.drawBottom2D(renderer, cam, walkMode, nearbyEnt, conv, scenes, activeScene, smoothFps, statusMsg);
        C3D_FrameEnd(0);
    }

    // Clean, non-blocking shutdown order (never calls C3D_FrameSync after APT closes GSP!)
    hud.shutdown();
    renderer.shutdown();
    if (hasRomfs) romfsExit();
    gfxExit();
    return 0;
}
