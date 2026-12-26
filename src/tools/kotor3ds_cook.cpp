#include "odyssey/archive.h"
#include "odyssey/binary_reader.h"
#include "odyssey/cooked.h"
#include "odyssey/mdl.h"
#include "odyssey/tpc.h"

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
        "      Generate clean-room procedural Republic Cruiser module (K3DM + K3DT + LYT)\n\n"
        "  %s inspect <kotor_game_dir>\n"
        "      Inspect chitin.key, BIF archives, and available module .rim files\n\n"
        "  %s cook-module <kotor_game_dir> <module_name> <out_dir> [--max-tex N] [--max-lm N]\n"
        "      Cook an entire KotOR module (e.g. end_m01aa, tar_m02aa, danm13) to K3DM + K3DT + manifest.lyt\n\n"
        "  %s cook-model <kotor_game_dir> <model_resref> <out_dir> [--max-tex N]\n"
        "      Cook a single binary MDL/MDX model and all referenced TPC/TGA textures\n",
        prog, prog, prog, prog);
}

bool cookSingleTextureIfNeeded(const ResourceManager& resMgr,
                               const std::string& texName,
                               uint16_t maxDim,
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
        std::fprintf(stderr, "  [warn] Missing texture '%s' (%s)\n", lower.c_str(), err.c_str());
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

    CookedTexture cooked = CookedIO::cookImage(decoded, maxDim);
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
    // Some helper models have empty MDX; ignore failure if missing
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
        cookSingleTextureIfNeeded(resMgr, sub.diffuseTex, maxTexDim, outDir, cookedTextures, totalVramBytes);
        if (sub.lightmapped) {
            cookSingleTextureIfNeeded(resMgr, sub.lightmapTex, maxLmDim, outDir, cookedTextures, totalVramBytes);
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
        size_t mdlCount = 0, tpcCount = 0, ncsCount = 0;
        for (const auto& k : mgr.keyBif().keys()) {
            if (k.id.type == ResType::Mdl) ++mdlCount;
            else if (k.id.type == ResType::Tpc) ++tpcCount;
            else if (k.id.type == ResType::Ncs) ++ncsCount;
        }
        auto mods = mgr.listAvailableModules();
        std::printf("KotOR Installation Summary (%s):\n", gameDir.c_str());
        std::printf("  BIF Archives : %zu\n", mgr.keyBif().bifFiles().size());
        std::printf("  KEY Resources: %zu (MDLs: %zu, TPCs: %zu, NCS scripts: %zu)\n",
                    mgr.keyBif().keys().size(), mdlCount, tpcCount, ncsCount);
        std::printf("  Modules (.rim): %zu\n", mods.size());
        for (size_t i = 0; i < mods.size() && i < 16; ++i) {
            std::printf("    - %s\n", mods[i].c_str());
        }
        if (mods.size() > 16) {
            std::printf("    ... (%zu more)\n", mods.size() - 16);
        }
        return 0;
    }

    uint16_t maxTexDim = 256;
    uint16_t maxLmDim = 128;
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
            std::fprintf(stderr, "Warning mounting module '%s': %s (continuing with KEY/BIF)\n",
                         modName.c_str(), err.c_str());
        }

        std::vector<uint8_t> lytBytes;
        if (!mgr.loadResource({modName, ResType::Lyt}, lytBytes, &err)) {
            std::fprintf(stderr, "Failed to locate %s.lyt: %s\n", modName.c_str(), err.c_str());
            return 1;
        }

        RoomLayout layout;
        if (!LytReader::loadBytes(lytBytes, layout, &err)) {
            std::fprintf(stderr, "Failed parsing %s.lyt: %s\n", modName.c_str(), err.c_str());
            return 1;
        }

        std::printf("Cooking module '%s' (%zu rooms, maxTex=%u, maxLm=%u)...\n",
                    modName.c_str(), layout.rooms.size(), maxTexDim, maxLmDim);

        std::unordered_set<std::string> cookedTex;
        size_t totalVram = 0;
        RoomLayout validRooms;

        for (const auto& rm : layout.rooms) {
            if (cookSingleModel(mgr, rm.modelName, maxTexDim, maxLmDim, outDir, cookedTex, totalVram)) {
                validRooms.rooms.push_back(rm);
            }
        }

        CookedIO::saveManifestLyt(outDir + "/manifest.lyt", validRooms, &err);
        std::printf("Done! Cooked %zu/%zu rooms, %zu unique textures, %.2f MB PICA200 VRAM (N3DS VRAM budget: 6.00 MB)\n",
                    validRooms.rooms.size(), layout.rooms.size(), cookedTex.size(),
                    totalVram / (1024.0 * 1024.0));
        return 0;
    }

    printUsage(argv[0]);
    return 1;
}
