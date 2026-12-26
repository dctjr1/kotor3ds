#include "renderer_3ds.h"

#include <3ds.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <dirent.h>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <vector>

using namespace odyssey;
using namespace odyssey::n3ds;

namespace {

struct SceneEntry {
    std::string modKey; // lowercase folder name, e.g. "end_m01aa"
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
        int32_t nextEntryIdx {-1}; // -1 = ends dialogue
    };
    std::vector<ChoiceOption> choices;
};

std::vector<SceneEntry> discoverCookedScenes() {
    std::vector<SceneEntry> list;
    struct stat st {};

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
                found.push_back({toLowerAscii(rawName), std::string(tag) + " " + rawName, subPath});
            }
        }
        closedir(d);
        std::sort(found.begin(), found.end(), [](const SceneEntry& a, const SceneEntry& b) {
            return a.label < b.label;
        });
        for (auto& e : found) list.push_back(std::move(e));
    };

    scanCookedRoot("romfs:/cooked", "[CIA]");
    scanCookedRoot("sdmc:/3ds/kotor3ds/cooked", "[SD]");

    DIR* demoDir = opendir("romfs:/demo");
    if (demoDir) {
        closedir(demoDir);
        list.push_back({"demo", "[Demo] Republic Cruiser Corridor", "romfs:/demo"});
    }
    return list;
}

// Word-wraps text cleanly to maxCols characters per line
std::vector<std::string> wrapTextLines(const std::string& text, size_t maxCols, size_t maxLines) {
    std::vector<std::string> lines;
    std::istringstream iss(text);
    std::string word;
    std::string cur;

    while (iss >> word) {
        // Strip verbose PC tutorial mouse instructions like "[Left-click ...]" if present
        if (!word.empty() && word.front() == '[' &&
            (word.find("Left-click") != std::string::npos || word.find("left-click") != std::string::npos)) {
            while (word.back() != ']' && (iss >> word)) {}
            continue;
        }
        if (cur.empty()) {
            cur = word.substr(0, maxCols);
        } else if (cur.size() + 1 + word.size() <= maxCols) {
            cur += " " + word;
        } else {
            lines.push_back(cur);
            if (lines.size() >= maxLines) return lines;
            cur = word.substr(0, maxCols);
        }
    }
    if (!cur.empty() && lines.size() < maxLines) {
        lines.push_back(cur);
    }
    return lines;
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

void drawDialogueBottomScreen(PrintConsole* con, const ActiveConversation& conv) {
    consoleSelect(con);
    std::printf("\x1b[1;1H\x1b[44;37;1m KOTOR DIALOGUE  %-21.21s \x1b[0m", conv.speakerName.c_str());

    std::string speech;
    if (conv.dlg && conv.currentEntryIdx >= 0 &&
        static_cast<size_t>(conv.currentEntryIdx) < conv.dlg->entries.size()) {
        speech = conv.dlg->entries[static_cast<size_t>(conv.currentEntryIdx)].text;
    }

    auto speechLines = wrapTextLines(speech, 38, 8);
    std::printf("\x1b[2;1H \x1b[33m--------------------------------------\x1b[0m");
    for (size_t i = 0; i < 8; ++i) {
        std::printf("\x1b[%zu;1H %-38.38s ", 3 + i, (i < speechLines.size()) ? speechLines[i].c_str() : "");
    }
    std::printf("\x1b[11;1H \x1b[33m--- RESPONSES (Tap or DPad + A) ------\x1b[0m");

    const size_t maxShown = std::min<size_t>(5, conv.choices.size());
    for (size_t c = 0; c < 5; ++c) {
        size_t r0 = 12 + c * 3;
        std::printf("\x1b[%zu;1H                                        ", r0);
        std::printf("\x1b[%zu;1H                                        ", r0 + 1);
        std::printf("\x1b[%zu;1H                                        ", r0 + 2);
        if (c < maxShown) {
            bool sel = (c == conv.selectedChoice);
            std::string prefix = std::to_string(c + 1) + ". ";
            auto cLines = wrapTextLines(prefix + conv.choices[c].label, 36, 2);
            const char* style = sel ? "\x1b[46;30;1m" : "\x1b[36m";
            std::printf("\x1b[%zu;1H %s%s%-36.36s\x1b[0m ",
                        r0, style, sel ? ">" : " ", cLines.empty() ? "" : cLines[0].c_str());
            if (cLines.size() > 1) {
                std::printf("\x1b[%zu;1H %s   %-34.34s\x1b[0m ",
                            r0 + 1, style, cLines[1].c_str());
            }
        }
    }

    std::printf("\x1b[27;1H                                        ");
    std::printf("\x1b[28;1H \x1b[42;30m [ (A) SELECT ] \x1b[0m   \x1b[41;37m [ (B) END TALK ] \x1b[0m ");
    std::printf("\x1b[29;1H \x1b[90mTap any response line directly on 3DS \x1b[0m");
}

void drawBottomTouchHud(PrintConsole* con,
                        const OdysseyRenderer3DS& renderer,
                        const CameraState& cam,
                        bool walkMode,
                        int nearbyEntIdx,
                        const std::vector<SceneEntry>& scenes,
                        size_t activeIdx,
                        bool isNew3DS,
                        const std::string& statusMsg) {
    consoleSelect(con);
    std::printf("\x1b[1;1H\x1b[44;37;1m KOTOR N3DS ODYSSEY ENGINE v0.3 (M3)   \x1b[0m");
    std::printf("\x1b[2;1H CPU: %-18s 3D: %-8s  ",
                isNew3DS ? "N3DS 804MHz L2 ON" : "O3DS 268MHzCompat",
                osGet3DSliderState() > 0.01f ? "STEREO" : "2D");

    const auto& st = renderer.stats();
    std::printf("\x1b[3;1H Rooms:%2zu/%-2zu NPC/Props:%2zu/%-2zu Rm:%-7.7s",
                st.visibleRooms, st.loadedRooms,
                st.visibleEntities, st.loadedEntities,
                renderer.activeRoomName().c_str());
    std::printf("\x1b[4;1H VRAM :%5.0f/6144KB (+%4.0fKB RAM) %3zutx",
                st.vramBytesUsed / 1024.0, st.fcramTexBytesUsed / 1024.0, st.loadedTextures);
    std::printf("\x1b[5;1H Draws:%-4zu Tris:%-6zu (%5.1f,%5.1f)  ",
                st.drawCalls, st.trianglesDrawn, cam.position.x, cam.position.y);

    // Interactive Target Scanner Box (rows 7..9)
    std::printf("\x1b[6;1H \x1b[33m--- TARGET SCANNER (Press A / Tap) ---\x1b[0m");
    if (nearbyEntIdx >= 0 && static_cast<size_t>(nearbyEntIdx) < renderer.entities().size()) {
        const auto& ent = renderer.entities()[static_cast<size_t>(nearbyEntIdx)];
        const char* actionVerb = "EXAMINE";
        if (ent.info.kind == EntityKind::Creature || !ent.info.conversation.empty()) {
            actionVerb = "TALK TO";
        } else if (ent.info.kind == EntityKind::Door) {
            if (!ent.info.linkedToModule.empty()) {
                actionVerb = "ENTER AREA";
            } else {
                actionVerb = ent.isOpen ? "CLOSE DOOR" : "OPEN DOOR";
            }
        } else if (ent.info.flags & EntityFlags::HasInventory) {
            actionVerb = "SEARCH";
        }
        std::printf("\x1b[7;1H \x1b[32;1mTARGET: %-29.29s\x1b[0m ", ent.info.name.c_str());
        std::printf("\x1b[8;1H \x1b[42;30;1m [ (A) %-10s %-18.18s ] \x1b[0m",
                    actionVerb, ent.info.name.c_str());
    } else {
        std::printf("\x1b[7;1H \x1b[90mNo NPC, door, or locker in reach      \x1b[0m");
        std::printf("\x1b[8;1H \x1b[90mWalk close to NPCs or blast doors     \x1b[0m");
    }

    std::printf("\x1b[10;1H \x1b[36m--- TOUCH / BUTTON CONTROLS ---\x1b[0m       ");
    std::printf("\x1b[11;1H \x1b[47;30m [ < PREV SCENE ] \x1b[0m  \x1b[47;30m [ NEXT SCENE > ] \x1b[0m");
    std::printf("\x1b[13;1H \x1b[42;30m [ LIGHTMAPS:%-3s] \x1b[0m  \x1b[46;30m [ VIS CULL :%-3s] \x1b[0m",
                renderer.lightmapsEnabled() ? "ON" : "OFF",
                renderer.visCullingEnabled() ? "ON" : "OFF");
    std::printf("\x1b[15;1H \x1b[45;37m [ MODE: %-6s ] \x1b[0m  \x1b[43;30m [ RESET SPAWN  ] \x1b[0m",
                (walkMode && renderer.hasWalkmesh()) ? "WALK" : "NOCLIP");

    std::printf("\x1b[17;1H \x1b[33m--- MODULES (%zu) [Tap to Load] ---\x1b[0m    ", scenes.size());
    for (size_t i = 0; i < 6; ++i) {
        std::printf("\x1b[%zu;1H                                        ", 18 + i);
        if (i < scenes.size()) {
            std::printf("\x1b[%zu;1H %s %-35.35s",
                        18 + i,
                        (i == activeIdx) ? "\x1b[32;1m>\x1b[0m" : " ",
                        scenes[i].label.c_str());
        }
    }

    std::printf("\x1b[25;1H \x1b[90mCPad:Move CStick/LR:Look A:Act ZR:Run \x1b[0m");
    std::printf("\x1b[26;1H                                        ");
    std::printf("\x1b[28;1H %-38.38s ", statusMsg.c_str());
    std::printf("\x1b[29;1H \x1b[31mPress HOME or START to exit           \x1b[0m");
}

} // namespace

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;

    bool isNew3DS = false;
    APT_CheckNew3DS(&isNew3DS);
    if (isNew3DS) {
        osSetSpeedupEnable(true);
        APT_SetAppCpuTimeLimit(30);
    }

    gfxInitDefault();
    gfxSet3D(true);

    PrintConsole bottomCon;
    consoleInit(GFX_BOTTOM, &bottomCon);

    bool hasRomfs = R_SUCCEEDED(romfsInit());

    OdysseyRenderer3DS renderer;
    if (!renderer.init()) {
        std::printf("FATAL: Failed initializing citro3d PICA200!\n");
        while (aptMainLoop()) {
            hidScanInput();
            if (hidKeysDown() & KEY_START) break;
            gfxFlushBuffers();
            gfxSwapBuffers();
            gspWaitForVBlank();
        }
        if (hasRomfs) romfsExit();
        gfxExit();
        return 1;
    }

    std::vector<SceneEntry> scenes = discoverCookedScenes();
    size_t activeScene = 0;
    CameraState cam;
    bool walkMode = true;
    std::string statusMsg = "Ready.";
    ActiveConversation conv;
    bool prevInDialogue = false;

    auto endConversation = [&]() {
        if (conv.active && conv.entityIdx >= 0 &&
            static_cast<size_t>(conv.entityIdx) < renderer.entities().size()) {
            auto& npc = renderer.entities()[static_cast<size_t>(conv.entityIdx)];
            npc.targetYaw = npc.info.yawRad;
        }
        conv = ActiveConversation{};
        consoleClear();
    };

    auto resetToSpawn = [&]() {
        endConversation();
        cam.position = renderer.suggestedSpawnEyePosition();
        cam.yawRad = renderer.suggestedSpawnYawRad();
        cam.pitchRad = -0.03f;
    };

    auto loadActiveScene = [&](size_t idx, const std::string& destTag = "") {
        endConversation();
        if (scenes.empty()) {
            statusMsg = "No scenes in sdmc:/ or romfs:/demo";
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
                cam.pitchRad = -0.03f;
                renderer.setActiveRoomIndex(tagRoom);
            } else {
                resetToSpawn();
            }
            walkMode = renderer.hasWalkmesh();
            statusMsg = "Loaded: " + scenes[activeScene].label;
        } else {
            statusMsg = "Err: " + err;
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
            statusMsg = "Door open (next: " + targetMod + ")";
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
                    consoleClear();
                    return;
                }
            }
        }

        // 3. Regular / Locked Blast Door
        if (ent.info.kind == EntityKind::Door) {
            ent.isOpen = !ent.isOpen;
            if (ent.isOpen && (ent.info.flags & EntityFlags::Locked)) {
                statusMsg = "Security override: " + ent.info.name + " opened";
            } else {
                statusMsg = ent.info.name + (ent.isOpen ? " opened." : " closed.");
            }
            return;
        }

        // 4. Placeable container / prop / NPC bark fallback
        if (ent.info.flags & EntityFlags::HasInventory) {
            ent.isOpen = true;
            statusMsg = "Searched " + ent.info.name + " (supplies logged)";
        } else {
            statusMsg = "Inspected: " + ent.info.name;
        }
    };

    auto selectDialogueOption = [&](size_t choiceIdx) {
        if (!conv.active || choiceIdx >= conv.choices.size() || !conv.dlg) {
            return;
        }
        int32_t nextEn = conv.choices[choiceIdx].nextEntryIdx;
        if (nextEn < 0) {
            statusMsg = "Ended talk with " + conv.speakerName;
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

    while (aptMainLoop()) {
        u64 nowTick = svcGetSystemTick();
        float dt = static_cast<float>(nowTick - prevTick) / static_cast<float>(SYSCLOCK_ARM11);
        prevTick = nowTick;
        if (dt > 0.1f) dt = 0.1f;

        hidScanInput();
        u32 kDown = hidKeysDown();
        u32 kHeld = hidKeysHeld();

        if (kDown & KEY_START) {
            break;
        }

        renderer.update(dt);

        if (conv.active) {
            // --- Interactive KotOR Dialogue Controls ---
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
            } else if (kDown & KEY_TOUCH) {
                touchPosition tp{};
                hidTouchRead(&tp);
                int row = tp.py / 8 + 1;
                int col = tp.px / 8 + 1;
                if (row >= 12 && row < 27) {
                    size_t tapped = static_cast<size_t>((row - 12) / 3);
                    if (tapped < conv.choices.size()) {
                        conv.selectedChoice = tapped;
                        selectDialogueOption(tapped);
                    }
                } else if (row == 28) {
                    if (col <= 19) {
                        selectDialogueOption(conv.selectedChoice);
                    } else {
                        endConversation();
                    }
                }
            }

            // Gently frame camera toward speaking NPC while in dialogue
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
            // --- 3D Exploration & Interaction Controls ---
            int nearbyEnt = renderer.findNearestInteractiveEntity(cam, 3.8f);

            if (kDown & KEY_A) {
                if (nearbyEnt >= 0) {
                    triggerInteraction(nearbyEnt);
                }
            }
            if ((kDown & KEY_DRIGHT) && !scenes.empty()) {
                loadActiveScene((activeScene + 1) % scenes.size());
            }
            if ((kDown & KEY_DLEFT) && !scenes.empty()) {
                loadActiveScene((activeScene + scenes.size() - 1) % scenes.size());
            }
            if (kDown & KEY_DUP) {
                renderer.setLightmapsEnabled(!renderer.lightmapsEnabled());
            }
            if (kDown & KEY_DDOWN) {
                resetToSpawn();
            }
            if (kDown & (KEY_SELECT | KEY_ZL)) {
                walkMode = !walkMode;
            }

            if (kDown & KEY_TOUCH) {
                touchPosition tp{};
                hidTouchRead(&tp);
                int row = tp.py / 8 + 1;
                int col = tp.px / 8 + 1;
                if (row >= 7 && row <= 9 && nearbyEnt >= 0) {
                    triggerInteraction(nearbyEnt);
                } else if (row == 11) {
                    if (col <= 20 && !scenes.empty()) {
                        loadActiveScene((activeScene + scenes.size() - 1) % scenes.size());
                    } else if (col > 20 && !scenes.empty()) {
                        loadActiveScene((activeScene + 1) % scenes.size());
                    }
                } else if (row == 13) {
                    if (col <= 20) {
                        renderer.setLightmapsEnabled(!renderer.lightmapsEnabled());
                    } else {
                        renderer.setVisCullingEnabled(!renderer.visCullingEnabled());
                    }
                } else if (row == 15) {
                    if (col <= 20) {
                        walkMode = !walkMode;
                    } else {
                        resetToSpawn();
                    }
                } else if (row >= 18 && row < 24) {
                    size_t tapped = static_cast<size_t>(row - 18);
                    if (tapped < scenes.size()) {
                        loadActiveScene(tapped);
                    }
                }
            }

            circlePosition cpad{}, cstick{};
            hidCircleRead(&cpad);
            irrstCstickRead(&cstick);

            float lookYawDelta = 0.0f;
            float lookPitchDelta = 0.0f;
            if (std::abs(cstick.dx) > 14) lookYawDelta   -= (cstick.dx / 154.0f) * 2.2f * dt;
            if (std::abs(cstick.dy) > 14) lookPitchDelta += (cstick.dy / 154.0f) * 1.8f * dt;

            // L/R shoulders provide crisp horizontal camera turn alongside C-Stick; X/Y adjust pitch
            if (walkMode) {
                if (kHeld & KEY_L) lookYawDelta += 1.9f * dt;
                if (kHeld & KEY_R) lookYawDelta -= 1.9f * dt;
            }
            if (kHeld & KEY_X) lookPitchDelta += 1.3f * dt;
            if (kHeld & KEY_Y) lookPitchDelta -= 1.3f * dt;

            cam.yawRad += lookYawDelta;
            cam.pitchRad = std::max(-1.35f, std::min(1.35f, cam.pitchRad + lookPitchDelta));

            const float speed = (kHeld & KEY_ZR) ? 10.5f : 4.8f;
            Vec3 forwardXY {std::cos(cam.yawRad), std::sin(cam.yawRad), 0.0f};
            Vec3 rightXY   {std::sin(cam.yawRad), -std::cos(cam.yawRad), 0.0f};

            Vec3 moveDelta {0.0f, 0.0f, 0.0f};
            if (std::abs(cpad.dy) > 16) {
                moveDelta = moveDelta + forwardXY * ((cpad.dy / 154.0f) * speed * dt);
            }
            if (std::abs(cpad.dx) > 16) {
                moveDelta = moveDelta + rightXY * ((cpad.dx / 154.0f) * speed * dt);
            }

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
        }

        if (conv.active != prevInDialogue) {
            consoleClear();
            prevInDialogue = conv.active;
        }
        if (conv.active) {
            drawDialogueBottomScreen(&bottomCon, conv);
        } else {
            int nearbyEnt = renderer.findNearestInteractiveEntity(cam, 3.8f);
            drawBottomTouchHud(&bottomCon, renderer, cam, walkMode, nearbyEnt, scenes, activeScene, isNew3DS, statusMsg);
        }

        renderer.renderFrame(cam, osGet3DSliderState());
    }

    renderer.shutdown();
    if (hasRomfs) romfsExit();
    gfxExit();
    return 0;
}
