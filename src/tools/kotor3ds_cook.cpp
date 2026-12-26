#include "odyssey/archive.h"
#include "odyssey/binary_reader.h"
#include "odyssey/cooked.h"
#include "odyssey/gff.h"
#include "odyssey/mdl.h"
#include "odyssey/tpc.h"
#include "odyssey/walkmesh.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_set>
#include <vector>
#include <sys/stat.h>

using namespace odyssey;

namespace {

void makeDirsRecursive(const std::string& dir) {
    std::string cur;
    for (size_t i = 0; i < dir.size(); ++i) {
        cur.push_back(dir[i]);
        if (dir[i] == '/' || i + 1 == dir.size()) {
            mkdir(cur.c_str(), 0755);
        }
    }
}

void printUsage(const char* prog) {
    std::printf(
        "kotor3ds_cook — Odyssey Archive Extractor & New 3DS PICA200 Asset Cooker\n\n"
        "Usage:\n"
        "  %s gen-demo <out_dir>\n"
        "      Generate clean-room procedural Republic Cruiser module (K3DM + K3DT + K3DW + LYT)\n\n"
        "  %s inspect <kotor_game_dir>\n"
        "      Inspect chitin.key, BIF archives, and available module .rim files\n\n"
        "  %s cook-module <kotor_game_dir> <module_name> <out_dir> [--max-tex N] [--max-lm N]\n"
        "      Cook an entire KotOR module (e.g. end_m01aa, tar_m02aa) including GFF IFO spawn,\n"
        "      room K3DM meshes, K3DT PICA200 textures, BWM .wok walkmesh (K3DW), and .vis graph\n\n"
        "  %s cook-model <kotor_game_dir> <model_resref> <out_dir> [--max-tex N]\n"
        "      Cook a single binary MDL/MDX model and all referenced TPC/TGA textures\n",
        prog, prog, prog, prog);
}

bool cookSingleTextureIfNeeded(const ResourceManager& resMgr,
                               const std::string& texName,
                               uint16_t maxDim,
                               bool isLightmap,
                               const std::string& outDir,
                               std::unordered_set<std::string>& cookedSet,
                               size_t& totalVramBytes) {
    if (texName.empty() || texName == "null") return true;
    std::string lower = toLowerAscii(texName);
    if (cookedSet.count(lower)) return true;

    std::vector<uint8_t> rawBytes;
    ResType foundType = ResType::Invalid;
    std::string err;
    if (!resMgr.loadTextureBytes(lower, rawBytes, &foundType, &err)) {
        return false;
    }

    DecodedImage decoded;
    bool ok = (foundType == ResType::Tpc)
        ? TpcReader::decodeTpc(rawBytes, decoded, &err)
        : TpcReader::decodeTga(rawBytes, decoded, &err);
    if (!ok) {
        std::fprintf(stderr, "  [warn] Failed decoding texture '%s': %s\n", lower.c_str(), err.c_str());
        return false;
    }

    // Generate full trilinear mipmaps for diffuse textures, but keep lightmap atlases single-level
    // so adjacent packed polygon islands never bleed across mip levels.
    CookedTexture cooked = CookedIO::cookImage(decoded, maxDim, /*generateMipmaps=*/!isLightmap);
    std::string outPath = outDir + "/" + lower + ".k3dt";
    if (!CookedIO::saveK3DT(outPath, cooked, &err)) {
        std::fprintf(stderr, "  [err] %s\n", err.c_str());
        return false;
    }

    cookedSet.insert(lower);
    totalVramBytes += cooked.swizzledData.size();
    return true;
}

bool cookSingleModel(const ResourceManager& resMgr,
                     const std::string& modelResRef,
                     uint16_t maxTexDim,
                     uint16_t maxLmDim,
                     const std::string& outDir,
                     std::unordered_set<std::string>& cookedTextures,
                     size_t& totalVramBytes) {
    std::string lower = toLowerAscii(modelResRef);
    std::vector<uint8_t> mdlBytes, mdxBytes;
    std::string err;
    if (!resMgr.loadResource({lower, ResType::Mdl}, mdlBytes, &err)) {
        std::fprintf(stderr, "  [warn] Missing MDL '%s': %s\n", lower.c_str(), err.c_str());
        return false;
    }
    resMgr.loadResource({lower, ResType::Mdx}, mdxBytes, nullptr);

    ParsedModel parsed;
    if (!MdlMdxReader::load(mdlBytes, mdxBytes, parsed, &err)) {
        std::fprintf(stderr, "  [warn] Failed parsing MDL '%s': %s\n", lower.c_str(), err.c_str());
        return false;
    }

    std::string outPath = outDir + "/" + lower + ".k3dm";
    if (!CookedIO::saveK3DM(outPath, parsed, &err)) {
        std::fprintf(stderr, "  [err] %s\n", err.c_str());
        return false;
    }

    std::printf("  [mdl] %-16s -> %5zu verts, %5zu tris, %2zu submeshes\n",
                lower.c_str(),
                parsed.vertices.size(),
                parsed.indices.size() / 3,
                parsed.submeshes.size());

    for (const auto& sub : parsed.submeshes) {
        cookSingleTextureIfNeeded(resMgr, sub.diffuseTex, maxTexDim, /*isLightmap=*/false, outDir, cookedTextures, totalVramBytes);
        if (sub.lightmapped) {
            cookSingleTextureIfNeeded(resMgr, sub.lightmapTex, maxLmDim, /*isLightmap=*/true, outDir, cookedTextures, totalVramBytes);
        }
    }
    return true;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        printUsage(argv[0]);
        return 1;
    }

    std::string cmd = argv[1];

    if (cmd == "gen-demo") {
        std::string outDir = argv[2];
        makeDirsRecursive(outDir);
        std::string err;
        if (!CookedIO::generateCleanRoomDemo(outDir, &err)) {
            std::fprintf(stderr, "Error generating demo assets: %s\n", err.c_str());
            return 1;
        }
        std::printf("Generated clean-room N3DS demo cruiser module in '%s'\n", outDir.c_str());
        return 0;
    }

    if (cmd == "inspect") {
        std::string gameDir = argv[2];
        ResourceManager mgr;
        std::string err;
        if (!mgr.initGameDirectory(gameDir, &err)) {
            std::fprintf(stderr, "Failed to initialize KotOR directory: %s\n", err.c_str());
            return 1;
        }
        size_t mdlCount = 0, wokCount = 0, ncsCount = 0;
        for (const auto& k : mgr.keyBif().keys()) {
            if (k.id.type == ResType::Mdl) ++mdlCount;
            else if (k.id.type == ResType::Wok) ++wokCount;
            else if (k.id.type == ResType::Ncs) ++ncsCount;
        }
        auto mods = mgr.listAvailableModules();
        std::printf("KotOR Installation Summary (%s):\n", gameDir.c_str());
        std::printf("  BIF Archives : %zu\n", mgr.keyBif().bifFiles().size());
        std::printf("  KEY Resources: %zu (MDLs: %zu, WOK walkmeshes: %zu, NCS scripts: %zu)\n",
                    mgr.keyBif().keys().size(), mdlCount, wokCount, ncsCount);
        std::printf("  Modules (.rim): %zu\n", mods.size());
        for (size_t i = 0; i < mods.size() && i < 16; ++i) {
            std::printf("    - %s\n", mods[i].c_str());
        }
        if (mods.size() > 16) {
            std::printf("    ... (%zu more)\n", mods.size() - 16);
        }
        return 0;
    }

    // Default N3DS 6MB VRAM-tuned dimensions: 256x256 diffuse (with hardware trilinear mipmaps) & 128x128 lightmap
    uint16_t maxTexDim = 256;
    uint16_t maxLmDim  = 128;
    for (int i = 5; i + 1 < argc; ++i) {
        if (std::strcmp(argv[i], "--max-tex") == 0) {
            maxTexDim = static_cast<uint16_t>(std::atoi(argv[++i]));
        } else if (std::strcmp(argv[i], "--max-lm") == 0) {
            maxLmDim = static_cast<uint16_t>(std::atoi(argv[++i]));
        }
    }

    if (cmd == "cook-model" && argc >= 5) {
        std::string gameDir = argv[2];
        std::string modelName = toLowerAscii(argv[3]);
        std::string outDir = argv[4];
        makeDirsRecursive(outDir);

        ResourceManager mgr;
        std::string err;
        if (!mgr.initGameDirectory(gameDir, &err)) {
            std::fprintf(stderr, "Error: %s\n", err.c_str());
            return 1;
        }
        std::unordered_set<std::string> cookedTex;
        size_t totalVram = 0;
        if (!cookSingleModel(mgr, modelName, maxTexDim, maxLmDim, outDir, cookedTex, totalVram)) {
            return 1;
        }
        RoomLayout singleLyt;
        singleLyt.rooms.push_back({modelName, {0.0f, 0.0f, 0.0f}});
        CookedIO::saveManifestLyt(outDir + "/manifest.lyt", singleLyt);
        std::printf("Cooked model '%s' (%zu textures, %.1f KB PICA200 VRAM)\n",
                    modelName.c_str(), cookedTex.size(), totalVram / 1024.0);
        return 0;
    }

    if (cmd == "cook-module" && argc >= 5) {
        std::string gameDir = argv[2];
        std::string modName = toLowerAscii(argv[3]);
        std::string outDir = argv[4];
        makeDirsRecursive(outDir);

        ResourceManager mgr;
        std::string err;
        if (!mgr.initGameDirectory(gameDir, &err)) {
            std::fprintf(stderr, "Error: %s\n", err.c_str());
            return 1;
        }
        if (!mgr.mountModule(modName, &err)) {
            std::fprintf(stderr, "Warning mounting module '%s': %s\n", modName.c_str(), err.c_str());
        }

        // 1. Parse module.ifo (GFF V3.2) from active module RIM to resolve entry area & player spawn!
        std::string areaResRef = modName;
        CookedWalkmesh cookedWm;
        std::vector<uint8_t> ifoBytes;
        if (mgr.loadResource({"module", ResType::Ifo}, ifoBytes, nullptr)) {
            ModuleIfoData ifo;
            if (GffReader::parseModuleIfo(ifoBytes, ifo, &err)) {
                areaResRef = ifo.entryArea;
                cookedWm.spawnPos = ifo.entryPosition;
                cookedWm.spawnYawRad = ifo.entryYawRad;
                std::printf("  [ifo] Entry Area: '%s', Spawn: (%.2f, %.2f, %.2f), Yaw: %.1f deg\n",
                            areaResRef.c_str(),
                            ifo.entryPosition.x, ifo.entryPosition.y, ifo.entryPosition.z,
                            ifo.entryYawRad * 57.29578f);
            }
        }

        // 2. Load <areaResRef>.lyt (falling back to stripped planet prefix if needed)
        std::vector<uint8_t> lytBytes;
        if (!mgr.loadResource({areaResRef, ResType::Lyt}, lytBytes, &err)) {
            size_t under = modName.find('_');
            if (under != std::string::npos) {
                areaResRef = modName.substr(under + 1);
            }
            if (!mgr.loadResource({areaResRef, ResType::Lyt}, lytBytes, &err)) {
                std::fprintf(stderr, "Failed to locate LYT for '%s' (area '%s'): %s\n",
                             modName.c_str(), areaResRef.c_str(), err.c_str());
                return 1;
            }
        }

        RoomLayout layout;
        if (!LytReader::loadBytes(lytBytes, layout, &err)) {
            std::fprintf(stderr, "Failed parsing %s.lyt: %s\n", areaResRef.c_str(), err.c_str());
            return 1;
        }

        std::printf("Cooking module '%s' -> area '%s' (%zu rooms, maxTex=%u, maxLm=%u)...\n",
                    modName.c_str(), areaResRef.c_str(), layout.rooms.size(), maxTexDim, maxLmDim);

        std::unordered_set<std::string> cookedTex;
        size_t totalVram = 0;
        RoomLayout validRooms;

        for (const auto& rm : layout.rooms) {
            uint16_t roomIdx = static_cast<uint16_t>(validRooms.rooms.size());
            if (cookSingleModel(mgr, rm.modelName, maxTexDim, maxLmDim, outDir, cookedTex, totalVram)) {
                validRooms.rooms.push_back(rm);

                // Extract room BWM V1.0 walkmesh (.wok) for floor collision & room tracking
                std::vector<uint8_t> wokBytes;
                if (mgr.loadResource({rm.modelName, ResType::Wok}, wokBytes, nullptr)) {
                    WalkmeshIO::appendBwmWok(wokBytes, roomIdx, cookedWm, nullptr);
                }
            }
        }

        // 3. Save manifest.lyt, module.k3dw (walkmesh + spawn), and module.vis (visibility graph)
        CookedIO::saveManifestLyt(outDir + "/manifest.lyt", validRooms, &err);
        if (!cookedWm.walkableTris.empty()) {
            WalkmeshIO::saveK3DW(outDir + "/module.k3dw", cookedWm, &err);
            std::printf("  [wok] Baked %zu walkable floor triangles into module.k3dw\n",
                        cookedWm.walkableTris.size());
        }

        std::vector<uint8_t> visBytes;
        if (mgr.loadResource({areaResRef, ResType::Vis}, visBytes, nullptr) && !visBytes.empty()) {
            FILE* vf = std::fopen((outDir + "/module.vis").c_str(), "wb");
            if (vf) {
                std::fwrite(visBytes.data(), 1, visBytes.size(), vf);
                std::fclose(vf);
                std::printf("  [vis] Saved portal visibility graph module.vis (%zu bytes)\n", visBytes.size());
            }
        }

        std::printf("Done! Cooked %zu/%zu rooms, %zu unique textures, %.2f MB PICA200 VRAM (N3DS dedicated VRAM: 6.00 MB)\n",
                    validRooms.rooms.size(), layout.rooms.size(), cookedTex.size(),
                    totalVram / (1024.0 * 1024.0));
        return 0;
    }

    printUsage(argv[0]);
    return 1;
}
