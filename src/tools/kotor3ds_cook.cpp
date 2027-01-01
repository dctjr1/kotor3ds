#include "odyssey/archive.h"
#include "odyssey/binary_reader.h"
#include "odyssey/cooked.h"
#include "odyssey/entities.h"
#include "odyssey/gff.h"
#include "odyssey/mdl.h"
#include "odyssey/tlk.h"
#include "odyssey/tpc.h"
#include "odyssey/twoda.h"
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
        "      Generate clean-room procedural Republic Cruiser module (K3DM + K3DT + K3DW + K3DE + LYT)\n\n"
        "  %s inspect <kotor_game_dir>\n"
        "      Inspect chitin.key, BIF archives, and available module .rim files\n\n"
        "  %s cook-module <kotor_game_dir> <module_name> <out_dir> [--max-tex N] [--max-lm N] [--max-ent-tex N]\n"
        "      Cook an entire KotOR module (e.g. end_m01aa, tar_m02aa) including GFF IFO spawn,\n"
        "      room K3DM meshes, GIT doors/placeables/NPCs (body+head welded), DLG trees (K3DE),\n"
        "      K3DT PICA200 textures, BWM .wok walkmesh (K3DW), and .vis portal graph\n\n"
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

void resolveIdlePoseChain(const ResourceManager& resMgr,
                          const std::vector<uint8_t>& startMdlBytes,
                          MdlAnimPose& outPose) {
    outPose = MdlAnimPose{};
    std::string nextSuper;
    if (MdlMdxReader::extractAnimationPose(startMdlBytes, "pause1", outPose, &nextSuper)) {
        return;
    }
    for (int hop = 0; hop < 6 && !nextSuper.empty(); ++hop) {
        std::vector<uint8_t> supBytes;
        if (!resMgr.loadResource({nextSuper, ResType::Mdl}, supBytes, nullptr)) {
            break;
        }
        std::string parentSuper;
        if (MdlMdxReader::extractAnimationPose(supBytes, "pause1", outPose, &parentSuper)) {
            return;
        }
        nextSuper = parentSuper;
    }
}

bool cookEntityModelSpec(const ResourceManager& resMgr,
                         const EntityModelBuildSpec& spec,
                         uint16_t maxEntTexDim,
                         const std::string& outDir,
                         std::unordered_set<std::string>& cookedModels,
                         std::unordered_set<std::string>& cookedTextures,
                         size_t& totalVramBytes) {
    if (spec.cookedModelName.empty() || spec.bodyModel.empty()) return false;
    if (cookedModels.count(spec.cookedModelName)) return true;

    std::vector<uint8_t> bodyMdl, bodyMdx;
    std::string err;
    if (!resMgr.loadResource({spec.bodyModel, ResType::Mdl}, bodyMdl, &err)) {
        return false;
    }
    resMgr.loadResource({spec.bodyModel, ResType::Mdx}, bodyMdx, nullptr);

    // Evaluate natural standing KotOR idle pose ('pause1') via supermodel chain for characters/creatures
    MdlAnimPose idlePose;
    const bool isCharacter = !spec.headModel.empty() || (spec.cookedModelName.rfind("chr_", 0) == 0);
    if (isCharacter) {
        resolveIdlePoseChain(resMgr, bodyMdl, idlePose);
    }

    ParsedModel bodyParsed;
    if (!MdlMdxReader::load(bodyMdl, bodyMdx, bodyParsed, &err, idlePose.empty() ? nullptr : &idlePose)) {
        return false;
    }

    ParsedModel headParsed;
    const ParsedModel* headPtr = nullptr;
    if (!spec.headModel.empty()) {
        std::vector<uint8_t> headMdl, headMdx;
        if (resMgr.loadResource({spec.headModel, ResType::Mdl}, headMdl, nullptr)) {
            resMgr.loadResource({spec.headModel, ResType::Mdx}, headMdx, nullptr);
            if (MdlMdxReader::load(headMdl, headMdx, headParsed, nullptr)) {
                headPtr = &headParsed;
            }
        }
    }

    MdlMdxReader::weldHeadAndOverrideTextures(bodyParsed, headPtr, spec.bodyTexOverride, spec.headTexOverride);
    bodyParsed.name = spec.cookedModelName;

    std::string outPath = outDir + "/" + spec.cookedModelName + ".k3dm";
    if (!CookedIO::saveK3DM(outPath, bodyParsed, &err)) {
        return false;
    }

    cookedModels.insert(spec.cookedModelName);
    for (const auto& sub : bodyParsed.submeshes) {
        cookSingleTextureIfNeeded(resMgr, sub.diffuseTex, maxEntTexDim, /*isLightmap=*/false, outDir, cookedTextures, totalVramBytes);
    }
    return true;
}

bool loadTwoDAFromResMgr(const ResourceManager& mgr, const std::string& name, TwoDAReader& out2da) {
    std::vector<uint8_t> bytes;
    if (!mgr.loadResource({toLowerAscii(name), ResType::TwoDA}, bytes, nullptr)) {
        return false;
    }
    return out2da.loadFromBytes(bytes, nullptr);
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

    // Default N3DS VRAM-tuned dimensions:
    // - 256x256 room diffuse (trilinear mipmaps), 128x128 lightmaps, 128x128 NPC/door/prop diffuse (trilinear mipmaps)
    uint16_t maxTexDim    = 256;
    uint16_t maxLmDim     = 128;
    uint16_t maxEntTexDim = 128;
    for (int i = 5; i + 1 < argc; ++i) {
        if (std::strcmp(argv[i], "--max-tex") == 0) {
            maxTexDim = static_cast<uint16_t>(std::atoi(argv[++i]));
        } else if (std::strcmp(argv[i], "--max-lm") == 0) {
            maxLmDim = static_cast<uint16_t>(std::atoi(argv[++i]));
        } else if (std::strcmp(argv[i], "--max-ent-tex") == 0) {
            maxEntTexDim = static_cast<uint16_t>(std::atoi(argv[++i]));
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

        std::printf("Cooking module '%s' -> area '%s' (%zu rooms, maxTex=%u, maxLm=%u, maxEntTex=%u)...\n",
                    modName.c_str(), areaResRef.c_str(), layout.rooms.size(), maxTexDim, maxLmDim, maxEntTexDim);

        std::unordered_set<std::string> cookedTex;
        std::unordered_set<std::string> cookedModels;
        size_t totalVram = 0;
        RoomLayout validRooms;

        for (const auto& rm : layout.rooms) {
            uint16_t roomIdx = static_cast<uint16_t>(validRooms.rooms.size());
            if (cookSingleModel(mgr, rm.modelName, maxTexDim, maxLmDim, outDir, cookedTex, totalVram)) {
                cookedModels.insert(toLowerAscii(rm.modelName));
                validRooms.rooms.push_back(rm);

                // Extract room BWM V1.0 walkmesh (.wok) for floor collision & room tracking
                std::vector<uint8_t> wokBytes;
                if (mgr.loadResource({rm.modelName, ResType::Wok}, wokBytes, nullptr)) {
                    WalkmeshIO::appendBwmWok(wokBytes, roomIdx, cookedWm, nullptr);
                }
            }
        }

        // 3. Extract & cook GIT doors, placeables, composite NPCs (body+head), waypoints, and DLG trees!
        TwoDAReader app2da, heads2da, plc2da, doors2da;
        loadTwoDAFromResMgr(mgr, "appearance", app2da);
        loadTwoDAFromResMgr(mgr, "heads", heads2da);
        loadTwoDAFromResMgr(mgr, "placeables", plc2da);
        loadTwoDAFromResMgr(mgr, "genericdoors", doors2da);

        TlkReader tlk;
        const TlkReader* tlkPtr = nullptr;
        if (tlk.loadFromFile(gameDir + "/dialog.tlk") || tlk.loadFromFile(gameDir + "/Dialog.tlk")) {
            tlkPtr = &tlk;
        }

        CookedModuleEntities entPack;
        std::vector<EntityModelBuildSpec> entSpecs;
        if (EntityIO::extractModuleEntities(mgr, areaResRef, app2da, heads2da, plc2da, doors2da, tlkPtr, entPack, entSpecs, nullptr)) {
            size_t cookedEntModels = 0;
            for (const auto& spec : entSpecs) {
                if (cookEntityModelSpec(mgr, spec, maxEntTexDim, outDir, cookedModels, cookedTex, totalVram)) {
                    ++cookedEntModels;
                }
            }
            size_t nDoors = 0, nPlc = 0, nCre = 0, nWp = 0;
            for (const auto& e : entPack.entities) {
                if (e.kind == EntityKind::Door) ++nDoors;
                else if (e.kind == EntityKind::Placeable) ++nPlc;
                else if (e.kind == EntityKind::Creature) ++nCre;
                else if (e.kind == EntityKind::Waypoint) ++nWp;
            }
            EntityIO::saveK3DE(outDir + "/module.k3de", entPack, nullptr);
            std::printf("  [git] Baked %zu doors, %zu placeables, %zu NPCs, %zu waypoints (%zu unique entity models, %zu DLG trees) into module.k3de\n",
                        nDoors, nPlc, nCre, nWp, cookedEntModels, entPack.dialogues.size());
        }

        // 4. Save manifest.lyt, module.k3dw (walkmesh + spawn), and module.vis (visibility graph)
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

        std::printf("Done! Cooked %zu/%zu rooms, %zu unique textures, %.2f MB total texture footprint (N3DS: 6.00 MB VRAM + 32 MB DMA FCRAM)\n",
                    validRooms.rooms.size(), layout.rooms.size(), cookedTex.size(),
                    totalVram / (1024.0 * 1024.0));
        return 0;
    }

    printUsage(argv[0]);
    return 1;
}
