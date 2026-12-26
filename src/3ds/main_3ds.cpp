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

struct SceneEntry {
    std::string label;
    std::string path;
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
            std::string subPath = std::string(rootPath) + "/" + ent->d_name;
            // Note: romfs dirent/stat supports directories via opendir fallback too
            DIR* subDir = opendir(subPath.c_str());
            bool isDir = (subDir != nullptr) || (stat(subPath.c_str(), &st) == 0 && S_ISDIR(st.st_mode));
            if (subDir) closedir(subDir);
            if (isDir) {
                found.push_back({std::string(tag) + " " + std::string(ent->d_name), subPath});
            }
        }
        closedir(d);
        std::sort(found.begin(), found.end(), [](const SceneEntry& a, const SceneEntry& b) {
            return a.label < b.label;
        });
        for (auto& e : found) list.push_back(std::move(e));
    };

    // 1. Modules baked directly inside the .cia RomFS (romfs:/cooked/*)
    scanCookedRoot("romfs:/cooked", "[CIA]");

    // 2. Optional override/extra modules on SD card (sdmc:/3ds/kotor3ds/cooked/*)
    scanCookedRoot("sdmc:/3ds/kotor3ds/cooked", "[SD]");

    // 3. Built-in clean-room demo cruiser module (if present)
    DIR* demoDir = opendir("romfs:/demo");
    if (demoDir) {
        closedir(demoDir);
        list.push_back({"[Demo] Republic Cruiser Corridor", "romfs:/demo"});
    }
    return list;
}

void drawBottomTouchHud(PrintConsole* con,
                        const OdysseyRenderer3DS& renderer,
                        const CameraState& cam,
                        bool walkMode,
                        const std::vector<SceneEntry>& scenes,
                        size_t activeIdx,
                        bool isNew3DS,
                        const std::string& statusMsg) {
    consoleSelect(con);
    std::printf("\x1b[1;1H\x1b[44;37;1m KOTOR N3DS ODYSSEY ENGINE (M2)        \x1b[0m");
    std::printf("\x1b[2;1H CPU: %-18s 3D: %-8s",
                isNew3DS ? "N3DS 804MHz L2 ON" : "O3DS 268MHzCompat",
                osGet3DSliderState() > 0.01f ? "STEREO" : "2D");

    const auto& st = renderer.stats();
    std::printf("\x1b[4;1H \x1b[33m--- PICA200 & PORTAL TELEMETRY ---\x1b[0m");
    std::printf("\x1b[5;1H Rooms Vis/Ld: %2zu/%-2zu  Room: %-10.10s",
                st.visibleRooms, st.loadedRooms, renderer.activeRoomName().c_str());
    std::printf("\x1b[6;1H VRAM Used   : %5.1f / 6144 KB (%zu tex)",
                st.vramBytesUsed / 1024.0, st.loadedTextures);
    std::printf("\x1b[7;1H Draw Calls  : %-5zu Tris/Frm : %-6zu", st.drawCalls, st.trianglesDrawn);
    std::printf("\x1b[8;1H Pos XYZ     : (%6.1f, %6.1f, %5.1f) ", cam.position.x, cam.position.y, cam.position.z);

    std::printf("\x1b[10;1H \x1b[36m--- TOUCH / BUTTON CONTROLS ---\x1b[0m");
    std::printf("\x1b[11;1H \x1b[47;30m [ < PREV SCENE ] \x1b[0m  \x1b[47;30m [ NEXT SCENE > ] \x1b[0m");
    std::printf("\x1b[13;1H \x1b[42;30m [ LIGHTMAPS:%-3s] \x1b[0m  \x1b[46;30m [ VIS CULL :%-3s] \x1b[0m",
                renderer.lightmapsEnabled() ? "ON" : "OFF",
                renderer.visCullingEnabled() ? "ON" : "OFF");
    std::printf("\x1b[15;1H \x1b[45;37m [ MODE: %-6s ] \x1b[0m  \x1b[43;30m [ RESET SPAWN  ] \x1b[0m",
                (walkMode && renderer.hasWalkmesh()) ? "WALK" : "NOCLIP");

    std::printf("\x1b[17;1H \x1b[33m--- MODULES (%zu) [Tap to Load] ---\x1b[0m", scenes.size());
    for (size_t i = 0; i < 6; ++i) {
        std::printf("\x1b[%zu;1H                                        ", 18 + i);
        if (i < scenes.size()) {
            std::printf("\x1b[%zu;1H %s %-35.35s",
                        18 + i,
                        (i == activeIdx) ? "\x1b[32;1m>\x1b[0m" : " ",
                        scenes[i].label.c_str());
        }
    }

    std::printf("\x1b[25;1H \x1b[90mCPad:Walk/Move CStick/ABXY:Look SEL:Fly\x1b[0m");
    std::printf("\x1b[26;1H \x1b[90mSD path: sdmc:/3ds/kotor3ds/cooked/    \x1b[0m");
    std::printf("\x1b[28;1H %-38.38s", statusMsg.c_str());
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

    auto resetToSpawn = [&]() {
        cam.position = renderer.suggestedSpawnEyePosition();
        cam.yawRad = renderer.suggestedSpawnYawRad();
        cam.pitchRad = -0.03f;
    };

    auto loadActiveScene = [&](size_t idx) {
        if (scenes.empty()) {
            statusMsg = "No scenes in sdmc:/ or romfs:/demo";
            return;
        }
        activeScene = idx % scenes.size();
        std::string err;
        if (renderer.loadCookedModuleDir(scenes[activeScene].path, &err)) {
            resetToSpawn();
            walkMode = renderer.hasWalkmesh();
            statusMsg = "Loaded: " + scenes[activeScene].label;
        } else {
            statusMsg = "Err: " + err;
        }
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
        if (kDown & KEY_SELECT) {
            walkMode = !walkMode;
        }

        if (kDown & KEY_TOUCH) {
            touchPosition tp{};
            hidTouchRead(&tp);
            int row = tp.py / 8 + 1;
            int col = tp.px / 8 + 1;
            if (row == 11) {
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

        if (kHeld & KEY_Y) lookYawDelta   += 1.8f * dt;
        if (kHeld & KEY_A) lookYawDelta   -= 1.8f * dt;
        if (kHeld & KEY_X) lookPitchDelta += 1.4f * dt;
        if (kHeld & KEY_B) lookPitchDelta -= 1.4f * dt;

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

            // Full XY step, with axis-separated wall sliding fallback against bulkheads/doors
            if (wm.sampleFloor(cam.position.x + moveDelta.x, cam.position.y + moveDelta.y, footZ, newFloorZ, newRoom)) {
                cam.position.x += moveDelta.x;
                cam.position.y += moveDelta.y;
                cam.position.z = newFloorZ + kPlayerEyeHeight;
                renderer.setActiveRoomIndex(static_cast<int>(newRoom));
            } else if (wm.sampleFloor(cam.position.x + moveDelta.x, cam.position.y, footZ, newFloorZ, newRoom)) {
                cam.position.x += moveDelta.x;
                cam.position.z = newFloorZ + kPlayerEyeHeight;
                renderer.setActiveRoomIndex(static_cast<int>(newRoom));
            } else if (wm.sampleFloor(cam.position.x, cam.position.y + moveDelta.y, footZ, newFloorZ, newRoom)) {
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

        drawBottomTouchHud(&bottomCon, renderer, cam, walkMode, scenes, activeScene, isNew3DS, statusMsg);
        renderer.renderFrame(cam, osGet3DSliderState());
    }

    renderer.shutdown();
    if (hasRomfs) romfsExit();
    gfxExit();
    return 0;
}
