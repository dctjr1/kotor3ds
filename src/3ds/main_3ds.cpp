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

    // 1. Built-in RomFS clean-room demo cruiser module
    struct stat st {};
    if (stat("romfs:/demo", &st) == 0) {
        list.push_back({"[RomFS] Republic Cruiser Demo", "romfs:/demo"});
    }

    // 2. User-cooked KotOR modules/models on SD card (sdmc:/3ds/kotor3ds/cooked/*)
    const char* sdRoot = "sdmc:/3ds/kotor3ds/cooked";
    DIR* d = opendir(sdRoot);
    if (d) {
        while (struct dirent* ent = readdir(d)) {
            if (ent->d_name[0] == '.') continue;
            std::string subPath = std::string(sdRoot) + "/" + ent->d_name;
            if (stat(subPath.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
                list.push_back({"[SD] " + std::string(ent->d_name), subPath});
            }
        }
        closedir(d);
    }
    return list;
}

void drawBottomTouchHud(PrintConsole* con,
                        const OdysseyRenderer3DS& renderer,
                        const CameraState& cam,
                        const std::vector<SceneEntry>& scenes,
                        size_t activeIdx,
                        bool isNew3DS,
                        const std::string& statusMsg) {
    consoleSelect(con);
    std::printf("\x1b[1;1H\x1b[44;37;1m KOTOR N3DS ODYSSEY ENGINE (M1)        \x1b[0m");
    std::printf("\x1b[2;1H CPU: %-18s 3D: %-8s",
                isNew3DS ? "N3DS 804MHz L2 ON" : "O3DS 268MHzCompat",
                osGet3DSliderState() > 0.01f ? "STEREO" : "2D");

    const auto& st = renderer.stats();
    std::printf("\x1b[4;1H \x1b[33m--- PICA200 GPU TELEMETRY ---\x1b[0m");
    std::printf("\x1b[5;1H Rooms/Meshes: %-4zu  Textures : %-4zu", st.loadedRooms, st.loadedTextures);
    std::printf("\x1b[6;1H VRAM Used   : %5.1f / 6144 KB       ", st.vramBytesUsed / 1024.0);
    std::printf("\x1b[7;1H Draw Calls  : %-5zu Tris/Frm : %-6zu", st.drawCalls, st.trianglesDrawn);
    std::printf("\x1b[8;1H Cam XYZ     : (%6.1f, %6.1f, %5.1f) ", cam.position.x, cam.position.y, cam.position.z);

    // Touch button bars (Rows 10..16, 8px per row -> y = 72..128)
    std::printf("\x1b[10;1H \x1b[36m--- TOUCH / D-PAD CONTROLS ---\x1b[0m");
    std::printf("\x1b[11;1H \x1b[47;30m [ < PREV SCENE ] \x1b[0m  \x1b[47;30m [ NEXT SCENE > ] \x1b[0m");
    std::printf("\x1b[13;1H \x1b[42;30m [ LIGHTMAPS: %-3s] \x1b[0m  \x1b[46;30m [ BFACE CULL:%-3s]\x1b[0m",
                renderer.lightmapsEnabled() ? "ON" : "OFF",
                renderer.backfaceCullEnabled() ? "ON" : "OFF");
    std::printf("\x1b[15;1H \x1b[43;30m [ RESET CAMERA TO MODULE SPAWN ]     \x1b[0m");

    std::printf("\x1b[17;1H \x1b[33m--- AVAILABLE MODULES (%zu) ---\x1b[0m", scenes.size());
    for (size_t i = 0; i < 6; ++i) {
        std::printf("\x1b[%zu;1H                                        ", 18 + i);
        if (i < scenes.size()) {
            std::printf("\x1b[%zu;1H %s %-35.35s",
                        18 + i,
                        (i == activeIdx) ? "\x1b[32;1m>\x1b[0m" : " ",
                        scenes[i].label.c_str());
        }
    }

    std::printf("\x1b[25;1H \x1b[90mCirclePad:Move CStick/ABXY:Look L/R:UpDn\x1b[0m");
    std::printf("\x1b[26;1H \x1b[90mCook PC files -> sdmc:/3ds/kotor3ds/cooked\x1b[0m");
    std::printf("\x1b[28;1H %-38.38s", statusMsg.c_str());
    std::printf("\x1b[29;1H \x1b[31mPress START to return to Homebrew Menu\x1b[0m");
}

} // namespace

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;

    // Unlock New 3DS 804 MHz ARM11 clock & extra L2 cache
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
    std::string statusMsg = "Ready.";

    auto loadActiveScene = [&](size_t idx) {
        if (scenes.empty()) {
            statusMsg = "No scenes in romfs:/demo or sdmc:/";
            return;
        }
        activeScene = idx % scenes.size();
        std::string err;
        if (renderer.loadCookedModuleDir(scenes[activeScene].path, &err)) {
            cam.position = renderer.suggestedSpawnPosition();
            cam.yawRad = 1.5707963f; // +Y
            cam.pitchRad = -0.04f;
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

        // Cycle scenes via D-Pad Left/Right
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
            cam.position = renderer.suggestedSpawnPosition();
            cam.yawRad = 1.5707963f;
            cam.pitchRad = -0.04f;
        }

        // Bottom Touchscreen button handling (320x240 -> 40x30 console cells of 8x8 px)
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
                    renderer.setBackfaceCullEnabled(!renderer.backfaceCullEnabled());
                }
            } else if (row == 15) {
                cam.position = renderer.suggestedSpawnPosition();
                cam.yawRad = 1.5707963f;
                cam.pitchRad = -0.04f;
            } else if (row >= 18 && row < 24) {
                size_t tapped = static_cast<size_t>(row - 18);
                if (tapped < scenes.size()) {
                    loadActiveScene(tapped);
                }
            }
        }

        // Circle Pad movement + New 3DS C-Stick (irrst) / ABXY look
        circlePosition cpad{}, cstick{};
        hidCircleRead(&cpad);
        irrstCstickRead(&cstick);

        float lookYawDelta = 0.0f;
        float lookPitchDelta = 0.0f;
        if (std::abs(cstick.dx) > 14) lookYawDelta   -= (cstick.dx / 154.0f) * 2.2f * dt;
        if (std::abs(cstick.dy) > 14) lookPitchDelta += (cstick.dy / 154.0f) * 1.8f * dt;

        // Fallback ABXY look for emulators without C-stick mapped
        if (kHeld & KEY_Y) lookYawDelta   += 1.8f * dt;
        if (kHeld & KEY_A) lookYawDelta   -= 1.8f * dt;
        if (kHeld & KEY_X) lookPitchDelta += 1.4f * dt;
        if (kHeld & KEY_B) lookPitchDelta -= 1.4f * dt;

        cam.yawRad += lookYawDelta;
        cam.pitchRad = std::max(-1.35f, std::min(1.35f, cam.pitchRad + lookPitchDelta));

        const float speed = ((kHeld & KEY_ZR) || (kHeld & KEY_SELECT)) ? 12.0f : 4.5f;
        Vec3 forwardXY {std::cos(cam.yawRad), std::sin(cam.yawRad), 0.0f};
        Vec3 rightXY   {std::sin(cam.yawRad), -std::cos(cam.yawRad), 0.0f};

        if (std::abs(cpad.dy) > 16) {
            cam.position = cam.position + forwardXY * ((cpad.dy / 154.0f) * speed * dt);
        }
        if (std::abs(cpad.dx) > 16) {
            cam.position = cam.position + rightXY * ((cpad.dx / 154.0f) * speed * dt);
        }
        if (kHeld & KEY_R) cam.position.z += 3.0f * dt;
        if (kHeld & KEY_L) cam.position.z -= 3.0f * dt;

        drawBottomTouchHud(&bottomCon, renderer, cam, scenes, activeScene, isNew3DS, statusMsg);
        renderer.renderFrame(cam, osGet3DSliderState());
    }

    renderer.shutdown();
    if (hasRomfs) romfsExit();
    gfxExit();
    return 0;
}
