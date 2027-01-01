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

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <sys/stat.h>

#define TEST_REQUIRE(expr)                                                                 \
    do {                                                                                   \
        if (!(expr)) {                                                                     \
            std::fprintf(stderr, "TEST FAILED at %s:%d: %s\n", __FILE__, __LINE__, #expr); \
            std::abort();                                                                  \
        }                                                                                  \
    } while (0)

using namespace odyssey;

namespace {

void pushU16(std::vector<uint8_t>& b, uint16_t v) {
    b.push_back(static_cast<uint8_t>(v & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
}

void pushU32(std::vector<uint8_t>& b, uint32_t v) {
    b.push_back(static_cast<uint8_t>(v & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}

void writeU32At(std::vector<uint8_t>& b, size_t pos, uint32_t v) {
    b[pos + 0] = static_cast<uint8_t>(v & 0xFFu);
    b[pos + 1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    b[pos + 2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    b[pos + 3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

void pushFloat(std::vector<uint8_t>& b, float f) {
    uint32_t bits = 0;
    std::memcpy(&bits, &f, 4);
    pushU32(b, bits);
}

void pushStr(std::vector<uint8_t>& b, const std::string& s, size_t fixedLen) {
    for (size_t i = 0; i < fixedLen; ++i) {
        b.push_back(i < s.size() ? static_cast<uint8_t>(s[i]) : 0u);
    }
}

void testRimAndErfArchives() {
    const std::string lytPayload =
        "beginlayout\n"
        "   roomcount 2\n"
        "      end_m01aa_01a 0.0 0.0 0.0\n"
        "      end_m01aa_01b 0.0 12.5 0.0\n"
        "donelayout\n";

    std::vector<uint8_t> rimBuf;
    pushStr(rimBuf, "RIM V1.0", 8);
    pushU32(rimBuf, 0);
    pushU32(rimBuf, 1);
    pushU32(rimBuf, 120);
    rimBuf.resize(120, 0);

    uint32_t dataOff = 120 + 32;
    pushStr(rimBuf, "END_M01AA", 16);
    pushU16(rimBuf, static_cast<uint16_t>(ResType::Lyt));
    pushU32(rimBuf, 0);
    pushU16(rimBuf, 0);
    pushU32(rimBuf, dataOff);
    pushU32(rimBuf, static_cast<uint32_t>(lytPayload.size()));
    rimBuf.insert(rimBuf.end(), lytPayload.begin(), lytPayload.end());

    RimArchive rim;
    std::string err;
    TEST_REQUIRE(rim.loadFromMemory(rimBuf, &err));
    TEST_REQUIRE(rim.contains({"end_m01aa", ResType::Lyt}));

    std::vector<uint8_t> extracted;
    TEST_REQUIRE(rim.extract({"end_m01aa", ResType::Lyt}, extracted, &err));

    RoomLayout layout;
    TEST_REQUIRE(LytReader::loadBytes(extracted, layout, &err));
    TEST_REQUIRE(layout.rooms.size() == 2);
    TEST_REQUIRE(layout.rooms[0].modelName == "end_m01aa_01a");
    TEST_REQUIRE(layout.rooms[1].modelName == "end_m01aa_01b");
    TEST_REQUIRE(std::fabs(layout.rooms[1].position.y - 12.5f) < 1e-4f);

    std::vector<uint8_t> erfBuf;
    pushStr(erfBuf, "ERF V1.0", 8);
    pushU32(erfBuf, 0);
    pushU32(erfBuf, 0);
    pushU32(erfBuf, 1);
    pushU32(erfBuf, 160);
    pushU32(erfBuf, 160);
    pushU32(erfBuf, 184);
    erfBuf.resize(160, 0);

    pushStr(erfBuf, "lda_wall01", 16);
    pushU32(erfBuf, 0);
    pushU16(erfBuf, static_cast<uint16_t>(ResType::Txi));
    pushU16(erfBuf, 0);

    const std::string txiStr = "envmaptexture CM_BareMetal\n";
    pushU32(erfBuf, 192);
    pushU32(erfBuf, static_cast<uint32_t>(txiStr.size()));
    erfBuf.insert(erfBuf.end(), txiStr.begin(), txiStr.end());

    ErfArchive erf;
    TEST_REQUIRE(erf.loadFromMemory(erfBuf, &err));
    TEST_REQUIRE(erf.contains({"lda_wall01", ResType::Txi}));
    std::vector<uint8_t> outTxi;
    TEST_REQUIRE(erf.extract({"lda_wall01", ResType::Txi}, outTxi, &err));
    TEST_REQUIRE(std::string(outTxi.begin(), outTxi.end()) == txiStr);
    std::printf("[PASS] RIM V1.0, ERF V1.0, and LYT parsing\n");
}

void testKeyBifRoundTrip() {
    mkdir("/tmp/kotor3ds_test_game", 0755);
    mkdir("/tmp/kotor3ds_test_game/data", 0755);

    const std::string payload = "HELLO_ODYSSEY_BIF";
    std::vector<uint8_t> bif;
    pushStr(bif, "BIFFV1  ", 8);
    pushU32(bif, 1);
    pushU32(bif, 0);
    pushU32(bif, 20);
    pushU32(bif, 0);
    pushU32(bif, 36);
    pushU32(bif, static_cast<uint32_t>(payload.size()));
    pushU32(bif, static_cast<uint32_t>(ResType::Txt));
    bif.insert(bif.end(), payload.begin(), payload.end());

    FILE* bf = std::fopen("/tmp/kotor3ds_test_game/data/models.bif", "wb");
    TEST_REQUIRE(bf != nullptr);
    std::fwrite(bif.data(), 1, bif.size(), bf);
    std::fclose(bf);

    const std::string bifName = "data\\models.bif";
    std::vector<uint8_t> key;
    pushStr(key, "KEY V1  ", 8);
    pushU32(key, 1);
    pushU32(key, 1);
    pushU32(key, 64);
    pushU32(key, 96);
    key.resize(64, 0);

    pushU32(key, static_cast<uint32_t>(bif.size()));
    pushU32(key, 76);
    pushU16(key, static_cast<uint16_t>(bifName.size()));
    pushU16(key, 1);
    pushStr(key, bifName, 20);

    pushStr(key, "TEST_RES", 16);
    pushU16(key, static_cast<uint16_t>(ResType::Txt));
    pushU32(key, (0u << 20) | 0u);

    KeyBifArchive kb;
    std::string err;
    TEST_REQUIRE(kb.loadKeyFromMemory(key, "/tmp/kotor3ds_test_game", &err));
    TEST_REQUIRE(kb.contains({"test_res", ResType::Txt}));

    std::vector<uint8_t> extracted;
    TEST_REQUIRE(kb.extract({"test_res", ResType::Txt}, extracted, &err));
    TEST_REQUIRE(std::string(extracted.begin(), extracted.end()) == payload);
    std::printf("[PASS] KEY V1 + BIFFV1 case-normalized extraction\n");
}

void testTpcDxtAndPicaSwizzle() {
    std::vector<uint8_t> tpc(128, 0);
    tpc[0] = 32;
    tpc[8] = 8;
    tpc[10] = 8;
    tpc[12] = 2;
    tpc[13] = 1;

    const uint16_t colors[4] = {0xF800u, 0x07E0u, 0x001Fu, 0xFFFFu};
    for (int i = 0; i < 4; ++i) {
        pushU16(tpc, colors[i]);
        pushU16(tpc, 0x0000u);
        pushU32(tpc, 0x00000000u);
    }
    const std::string txi = "bumpmapscaling 1";
    tpc.insert(tpc.end(), txi.begin(), txi.end());

    DecodedImage img;
    std::string err;
    TEST_REQUIRE(TpcReader::decodeTpc(tpc, img, &err));
    TEST_REQUIRE(img.width == 8 && img.height == 8);
    TEST_REQUIRE(!img.hasAlpha);
    TEST_REQUIRE(img.txiText == txi);
    TEST_REQUIRE(img.rgba[0] >= 248 && img.rgba[1] == 0 && img.rgba[2] == 0);
    TEST_REQUIRE(img.rgba[4 * 4 + 0] == 0 && img.rgba[4 * 4 + 1] >= 252 && img.rgba[4 * 4 + 2] == 0);

    CookedTexture cooked = CookedIO::cookImage(img, 256);
    TEST_REQUIRE(cooked.format == PicaTexFormat::RGB565);
    TEST_REQUIRE(cooked.mipLevels == 1);
    TEST_REQUIRE(cooked.swizzledData.size() == 8 * 8 * 2);

    // Verify PICA200 hardware vertical Y-flip: OpenGL bottom row (y=0, red) must map to PICA200 row H-1 (y=7)
    // In an 8x8 Morton tile, (x=0, y=7) has morton indexinterleave(0,7) = (1<<1)|(1<<3)|(1<<5) = 42 -> byte offset 84
    uint16_t picaBottomLeft565 = static_cast<uint16_t>(cooked.swizzledData[84]) |
                                 (static_cast<uint16_t>(cooked.swizzledData[85]) << 8);
    TEST_REQUIRE(((picaBottomLeft565 >> 11) & 0x1Fu) == 0x1Fu); // pure red in RGB565

    std::vector<uint8_t> k3dtBytes;
    CookedIO::serializeK3DT(cooked, k3dtBytes);
    CookedTexture reloaded;
    TEST_REQUIRE(CookedIO::deserializeK3DT(k3dtBytes, reloaded, &err));

    DecodedImage unswizzled = TpcReader::unswizzlePica200(
        reloaded.width, reloaded.height, reloaded.format, reloaded.swizzledData);
    TEST_REQUIRE(unswizzled.rgba[0] >= 248 && unswizzled.rgba[1] == 0);
    TEST_REQUIRE(unswizzled.rgba[4 * 4 + 1] >= 252 && unswizzled.rgba[4 * 4 + 0] == 0);

    // Verify multi-level mipmap generation (32x32 -> levels 32x32, 16x16, 8x8 = 3 mip levels)
    DecodedImage mipSrc;
    mipSrc.width = 32;
    mipSrc.height = 32;
    mipSrc.rgba.resize(32 * 32 * 4, 200);
    CookedTexture mipCooked = CookedIO::cookImage(mipSrc, 256, /*generateMipmaps=*/true);
    TEST_REQUIRE(mipCooked.mipLevels == 3);
    TEST_REQUIRE(mipCooked.swizzledData.size() == (32 * 32 + 16 * 16 + 8 * 8) * 2);

    std::vector<uint8_t> mipK3dt;
    CookedIO::serializeK3DT(mipCooked, mipK3dt);
    CookedTexture mipReloaded;
    TEST_REQUIRE(CookedIO::deserializeK3DT(mipK3dt, mipReloaded, &err));
    TEST_REQUIRE(mipReloaded.mipLevels == 3);
    TEST_REQUIRE(mipReloaded.swizzledData.size() == mipCooked.swizzledData.size());

    // Verify Odyssey TXI envmaptexture metallic sheen mask (DXT5 alpha < 255 must stay opaque RGB565!)
    std::vector<uint8_t> envTpc(128, 0);
    envTpc[0] = 16; // 1 DXT5 4x4 block = 16 bytes
    envTpc[8] = 4;
    envTpc[10] = 4;
    envTpc[12] = 4; // RGBA / DXT5
    envTpc[13] = 1;
    // Alpha block: alpha0 = 64, alpha1 = 64 (metallic sheen mask), indices = 0
    envTpc.push_back(64);
    envTpc.push_back(64);
    for (int i = 0; i < 6; ++i) envTpc.push_back(0);
    pushU16(envTpc, 0x07E0u); // green
    pushU16(envTpc, 0x07E0u);
    pushU32(envTpc, 0x00000000u);
    const std::string envTxi = "envmaptexture CM_Endar\n";
    envTpc.insert(envTpc.end(), envTxi.begin(), envTxi.end());

    DecodedImage envImg;
    TEST_REQUIRE(TpcReader::decodeTpc(envTpc, envImg, &err));
    TEST_REQUIRE(envImg.isEnvMapped);
    TEST_REQUIRE(!envImg.hasAlpha);
    CookedTexture envCooked = CookedIO::cookImage(envImg, 256, false);
    TEST_REQUIRE(envCooked.format == PicaTexFormat::RGB565);
    TEST_REQUIRE(!envCooked.hasAlpha);

    std::printf("[PASS] TPC DXT1/DXT5 decode, TXI envmap classification, PICA200 Y-flip & mipmap K3DT v2 round-trip\n");
}

void testBinaryKotORMdlMdxParser() {
    std::vector<uint8_t> mdx;
    const float verts[3][8] = {
        {0.0f, 0.0f, 0.0f,  0.0f, 0.0f, 1.0f,  0.0f, 0.0f},
        {2.0f, 0.0f, 0.0f,  0.0f, 0.0f, 1.0f,  1.0f, 0.0f},
        {0.0f, 3.0f, 0.0f,  0.0f, 0.0f, 1.0f,  0.0f, 1.0f}
    };
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 8; ++j) {
            pushFloat(mdx, verts[i][j]);
        }
    }

    std::vector<uint8_t> data;

    // Geometry Header (80 bytes, rel 0..80)
    pushU32(data, kMdlModelFuncPtr1KotorPC);
    pushU32(data, kMdlModelFuncPtr2KotorPC);
    pushStr(data, "test_spire_rm", 32);
    size_t patchOffRootNode = data.size();
    pushU32(data, 0); // patched below
    pushU32(data, 1); // numNodes = 1
    for (int i = 0; i < 6; ++i) pushU32(data, 0);
    pushU32(data, 0);
    data.push_back(2);
    data.push_back(0); data.push_back(0); data.push_back(0);
    TEST_REQUIRE(data.size() == 80);

    // Model Header (116 bytes, rel 80..196)
    data.push_back(2);
    data.push_back(0);
    data.push_back(0);
    data.push_back(1);
    pushU32(data, 0);
    pushU32(data, 0); pushU32(data, 0); pushU32(data, 0); // animArrayDef
    pushU32(data, 0);
    pushFloat(data, 0.0f); pushFloat(data, 0.0f); pushFloat(data, 0.0f);
    pushFloat(data, 2.0f); pushFloat(data, 3.0f); pushFloat(data, 0.0f);
    pushFloat(data, 2.5f);
    pushFloat(data, 1.0f);
    pushStr(data, "NULL", 32);
    size_t patchOffAnimRoot = data.size();
    pushU32(data, 0); // offAnimRoot patched below
    pushU32(data, 0);
    pushU32(data, static_cast<uint32_t>(mdx.size()));
    pushU32(data, 0);
    size_t patchNameArrOff = data.size();
    pushU32(data, 0); // nameArrayDef.offset patched below
    pushU32(data, 1);
    pushU32(data, 1);
    TEST_REQUIRE(data.size() == 196);

    // Name offset table
    uint32_t nameArrOff = static_cast<uint32_t>(data.size());
    writeU32At(data, patchNameArrOff, nameArrOff);
    pushU32(data, nameArrOff + 4);
    pushStr(data, "root_floor_mesh", 32);

    // Root Node Header (80 bytes)
    uint32_t offRootNode = static_cast<uint32_t>(data.size());
    writeU32At(data, patchOffRootNode, offRootNode);
    writeU32At(data, patchOffAnimRoot, offRootNode);

    pushU16(data, MdlNodeFlags::Header | MdlNodeFlags::Mesh);
    pushU16(data, 0);
    pushU16(data, 0);
    pushU16(data, 0);
    pushU32(data, 0);
    pushU32(data, 0);
    pushFloat(data, 1.0f); pushFloat(data, 2.0f); pushFloat(data, 0.5f);
    pushFloat(data, 1.0f); pushFloat(data, 0.0f); pushFloat(data, 0.0f); pushFloat(data, 0.0f);
    for (int i = 0; i < 9; ++i) pushU32(data, 0);

    // Common KotOR 1 Mesh Header (332 bytes)
    pushU32(data, 4216656u);
    pushU32(data, 4216672u);
    size_t patchFaceArrOff = data.size();
    pushU32(data, 0); pushU32(data, 1); pushU32(data, 1);
    for (int i = 0; i < 6; ++i) pushFloat(data, 0.0f);
    pushFloat(data, 2.5f);
    for (int i = 0; i < 3; ++i) pushFloat(data, 0.0f);
    pushFloat(data, 0.9f); pushFloat(data, 0.9f); pushFloat(data, 1.0f);
    pushFloat(data, 0.3f); pushFloat(data, 0.3f); pushFloat(data, 0.3f);
    pushU32(data, 0);
    pushStr(data, "LDA_Floor01", 32);
    pushStr(data, "LDA_Floor01_LM", 32);
    pushStr(data, "", 12);
    pushStr(data, "", 12);
    pushU32(data, 0); pushU32(data, 0); pushU32(data, 0);
    size_t patchIdxOffArr = data.size();
    pushU32(data, 0); pushU32(data, 1); pushU32(data, 1);
    pushU32(data, 0); pushU32(data, 0); pushU32(data, 0);
    for (int i = 0; i < 20; ++i) data.push_back(0);
    pushU32(data, 0);
    for (int i = 0; i < 4; ++i) pushFloat(data, 0.0f);
    pushU32(data, 32);
    pushU32(data, 0x23);
    pushU32(data, 0);
    pushU32(data, 12);
    pushU32(data, 0xFFFFFFFFu);
    pushU32(data, 24);
    pushU32(data, 0xFFFFFFFFu);
    for (int i = 0; i < 6; ++i) pushU32(data, 0xFFFFFFFFu);
    pushU16(data, 3);
    pushU16(data, 2);
    data.push_back(1);
    data.push_back(0);
    data.push_back(0);
    data.push_back(0);
    data.push_back(0);
    data.push_back(1);
    data.push_back(0); data.push_back(0);
    pushFloat(data, 3.0f);
    pushU32(data, 0);
    pushU32(data, 0);
    pushU32(data, 0);

    // 1 Face (32 bytes)
    uint32_t offFaceArr = static_cast<uint32_t>(data.size());
    writeU32At(data, patchFaceArrOff, offFaceArr);
    pushFloat(data, 0.0f); pushFloat(data, 0.0f); pushFloat(data, 1.0f);
    pushFloat(data, 0.0f);
    pushU32(data, 0);
    pushU16(data, 0xFFFFu); pushU16(data, 0xFFFFu); pushU16(data, 0xFFFFu);
    pushU16(data, 0); pushU16(data, 1); pushU16(data, 2);

    // indicesOffsetArrayDef payload
    uint32_t offIdxPtr = static_cast<uint32_t>(data.size());
    writeU32At(data, patchIdxOffArr, offIdxPtr);
    pushU32(data, offIdxPtr + 4);
    pushU16(data, 0); pushU16(data, 1); pushU16(data, 2);

    std::vector<uint8_t> mdl;
    pushU32(mdl, 0);
    pushU32(mdl, static_cast<uint32_t>(data.size()));
    pushU32(mdl, static_cast<uint32_t>(mdx.size()));
    mdl.insert(mdl.end(), data.begin(), data.end());

    ParsedModel parsed;
    std::string err;
    TEST_REQUIRE(MdlMdxReader::load(mdl, mdx, parsed, &err));
    TEST_REQUIRE(parsed.name == "test_spire_rm");
    TEST_REQUIRE(!parsed.isTSL);
    TEST_REQUIRE(parsed.submeshes.size() == 1);
    TEST_REQUIRE(parsed.submeshes[0].diffuseTex == "lda_floor01");
    TEST_REQUIRE(parsed.submeshes[0].lightmapTex == "lda_floor01_lm");
    TEST_REQUIRE(parsed.submeshes[0].lightmapped);
    TEST_REQUIRE(parsed.vertices.size() == 3);
    TEST_REQUIRE(parsed.indices.size() == 3);
    TEST_REQUIRE(std::fabs(parsed.vertices[1].px - 3.0f) < 1e-4f);
    TEST_REQUIRE(std::fabs(parsed.vertices[1].py - 2.0f) < 1e-4f);
    TEST_REQUIRE(std::fabs(parsed.vertices[1].pz - 0.5f) < 1e-4f);

    std::vector<uint8_t> k3dmBytes;
    CookedIO::serializeK3DM(parsed, k3dmBytes);
    CookedModel reloaded;
    TEST_REQUIRE(CookedIO::deserializeK3DM(k3dmBytes, reloaded, &err));
    TEST_REQUIRE(reloaded.name == "test_spire_rm");
    TEST_REQUIRE(reloaded.vertices.size() == 3);
    TEST_REQUIRE(reloaded.submeshes[0].diffuseTex == "lda_floor01");
    std::printf("[PASS] Binary KotOR 1 MDL+MDX hierarchy parser & K3DM round-trip\n");
}

void testWalkmeshAndVisCulling() {
    // Build synthetic BWM V1.0 (.wok) with 1 walkable Metal (mat=10) floor triangle
    std::vector<uint8_t> wok;
    pushStr(wok, "BWM V1.0", 8);
    pushU32(wok, 1); // world WOK
    for (int i = 0; i < 15; ++i) pushFloat(wok, 0.0f); // 48B hooks + 12B pos
    pushU32(wok, 3);   // numVerts = 3
    pushU32(wok, 136); // offVerts = 136
    pushU32(wok, 1);   // numFaces = 1
    pushU32(wok, 172); // offIdx = 136 + 36
    pushU32(wok, 184); // offMats = 172 + 12
    wok.resize(136, 0);

    // 3 vertices at Z = -1.275
    pushFloat(wok, 10.0f); pushFloat(wok, 20.0f); pushFloat(wok, -1.275f);
    pushFloat(wok, 20.0f); pushFloat(wok, 20.0f); pushFloat(wok, -1.275f);
    pushFloat(wok, 10.0f); pushFloat(wok, 30.0f); pushFloat(wok, -1.275f);
    pushU32(wok, 0); pushU32(wok, 1); pushU32(wok, 2);
    pushU32(wok, 10); // Metal (walkable)

    CookedWalkmesh wm;
    std::string err;
    TEST_REQUIRE(WalkmeshIO::appendBwmWok(wok, 2, wm, &err));
    TEST_REQUIRE(wm.walkableTris.size() == 1);

    float fz = 0.0f;
    uint16_t rIdx = 99;
    TEST_REQUIRE(wm.sampleFloor(12.0f, 22.0f, -1.2f, fz, rIdx));
    TEST_REQUIRE(std::fabs(fz - (-1.275f)) < 1e-4f);
    TEST_REQUIRE(rIdx == 2);
    TEST_REQUIRE(!wm.sampleFloor(50.0f, 50.0f, -1.2f, fz, rIdx));

    VisibilityGraph vis;
    TEST_REQUIRE(WalkmeshIO::parseVisText("m01aa_01a 2\n  m01aa_02a\n  m01aa_03a\n", vis));
    TEST_REQUIRE(vis["m01aa_01a"].count("m01aa_01a") == 1);
    TEST_REQUIRE(vis["m01aa_01a"].count("m01aa_02a") == 1);
    std::printf("[PASS] BWM V1.0 (.wok) walkmesh collision & .vis portal visibility graph\n");
}

void testTwoDaTlkAndEntities() {
    // 1. Synthetic 2DA V2.b table (2 rows, 3 cols: label, modeltype, modela)
    std::vector<uint8_t> tda;
    const std::string hdrCols = "2DA V2.b\nlabel\tmodeltype\tmodela\t";
    tda.insert(tda.end(), hdrCols.begin(), hdrCols.end());
    tda.push_back(0); // null terminator after columns
    pushU32(tda, 2);  // 2 rows
    const std::string rowLbls = "0\t1\t";
    tda.insert(tda.end(), rowLbls.begin(), rowLbls.end());

    // String pool: "Unique_Trask\0B\0N_RepSold\0****\0F\0P_T3M3\0"
    const std::string pool = std::string("Unique_Trask\0B\0N_RepSold\0****\0F\0P_T3M3\0", 39);
    // Offsets: 0, 13, 15, 25, 30, 32
    const uint16_t offs[6] = {0, 13, 15, 25, 30, 32};
    for (uint16_t o : offs) pushU16(tda, o);
    pushU16(tda, static_cast<uint16_t>(pool.size()));
    tda.insert(tda.end(), pool.begin(), pool.end());

    TwoDAReader r2da;
    std::string err;
    TEST_REQUIRE(r2da.loadFromBytes(tda, &err));
    TEST_REQUIRE(r2da.rowCount() == 2 && r2da.colCount() == 3);
    TEST_REQUIRE(r2da.getString(0, "label") == "Unique_Trask");
    TEST_REQUIRE(r2da.getString(0, "modeltype") == "B");
    TEST_REQUIRE(r2da.getString(0, "modela") == "N_RepSold");
    TEST_REQUIRE(r2da.getString(1, "label") == ""); // "****" normalized to empty
    TEST_REQUIRE(r2da.getString(1, "modela") == "P_T3M3");

    // 2. Synthetic TLK V3.0 string table
    std::vector<uint8_t> tlkBuf;
    pushStr(tlkBuf, "TLK V3.0", 8);
    pushU32(tlkBuf, 0);  // English
    pushU32(tlkBuf, 1);  // 1 entry
    pushU32(tlkBuf, 60); // stringsOffset = 20 + 40
    const std::string line0 = "The Endar Spire is under attack!";
    pushU32(tlkBuf, 0x07); // flags (text + sound)
    pushStr(tlkBuf, "N_M1ANTRAS01", 16);
    pushU32(tlkBuf, 0);
    pushU32(tlkBuf, 0);
    pushU32(tlkBuf, 0); // rel offset 0
    pushU32(tlkBuf, static_cast<uint32_t>(line0.size()));
    pushFloat(tlkBuf, 2.5f);
    tlkBuf.insert(tlkBuf.end(), line0.begin(), line0.end());

    TlkReader tlk;
    TEST_REQUIRE(tlk.loadFromBytes(tlkBuf, &err));
    TlkEntry te;
    TEST_REQUIRE(tlk.getEntry(0, te));
    TEST_REQUIRE(te.text == line0);
    TEST_REQUIRE(te.soundResRef == "n_m1antras01");

    // 3. Head-hook character welding + K3DE silent-node dialogue traversal & binary round-trip
    ParsedModel bodyMdl;
    bodyMdl.name = "n_repsold";
    bodyMdl.hasHeadHook = true;
    bodyMdl.headHookMtx = Mat4::fromTRS({0.0f, 0.05f, 1.55f}, {});
    bodyMdl.vertices.push_back({0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f});
    bodyMdl.vertices.push_back({0.2f, 0.0f, 1.5f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f});
    bodyMdl.vertices.push_back({0.0f, 0.2f, 1.5f, 0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f});
    bodyMdl.indices = {0, 1, 2};
    ParsedSubmesh bsub;
    bsub.nodeName = "torso";
    bsub.diffuseTex = "n_repsold01";
    bsub.indexOffset = 0;
    bsub.indexCount = 3;
    bodyMdl.submeshes.push_back(bsub);

    ParsedModel headMdl;
    headMdl.name = "n_traskh";
    headMdl.vertices.push_back({0.0f, 0.0f, 0.10f, 0.0f, 1.0f, 0.0f, 0.5f, 0.5f, 0.0f, 0.0f});
    headMdl.vertices.push_back({0.1f, 0.0f, 0.25f, 0.0f, 1.0f, 0.0f, 0.6f, 0.6f, 0.0f, 0.0f});
    headMdl.vertices.push_back({-0.1f, 0.0f, 0.25f, 0.0f, 1.0f, 0.0f, 0.4f, 0.6f, 0.0f, 0.0f});
    headMdl.indices = {0, 1, 2};
    ParsedSubmesh hsub;
    hsub.nodeName = "head";
    hsub.diffuseTex = "n_traskh";
    hsub.indexOffset = 0;
    hsub.indexCount = 3;
    headMdl.submeshes.push_back(hsub);

    MdlMdxReader::weldHeadAndOverrideTextures(bodyMdl, &headMdl, "n_repsold02", "");
    TEST_REQUIRE(bodyMdl.submeshes.size() == 2);
    TEST_REQUIRE(bodyMdl.submeshes[0].diffuseTex == "n_repsold02");
    TEST_REQUIRE(bodyMdl.vertices.size() == 6);
    TEST_REQUIRE(std::fabs(bodyMdl.vertices[3].pz - 1.65f) < 1e-4f); // 1.55 + 0.10

    CookedModuleEntities pack;
    CookedEntity ce;
    ce.kind = EntityKind::Creature;
    ce.tag = "end_trask";
    ce.name = "Trask Ulgo";
    ce.modelName = "chr_n_repsold_n_traskh";
    ce.conversation = "end_trask01";
    ce.position = {22.88f, 20.61f, -1.275f};
    ce.yawRad = 1.96f;
    pack.entities.push_back(ce);

    CookedDialogue dlg;
    dlg.resRef = "end_trask01";
    dlg.startingEntries.push_back(0);
    // Entry 0 is a silent script hub pointing via silent Reply 0 -> spoken Entry 1
    dlg.entries.push_back({"end_trask", "", "", {0}});
    dlg.entries.push_back({"end_trask", line0, "n_m1antras01", {1}});
    dlg.replies.push_back({"", {1}});
    dlg.replies.push_back({"Who are you?", {}});
    pack.dialogues.push_back(dlg);

    std::vector<uint8_t> k3deBytes;
    TEST_REQUIRE(EntityIO::serializeK3DE(pack, k3deBytes));
    CookedModuleEntities reloaded;
    TEST_REQUIRE(EntityIO::deserializeK3DE(k3deBytes, reloaded, &err));
    TEST_REQUIRE(reloaded.entities.size() == 1);
    TEST_REQUIRE(reloaded.entities[0].name == "Trask Ulgo");
    const CookedDialogue* foundDlg = reloaded.findDialogue("END_TRASK01");
    TEST_REQUIRE(foundDlg != nullptr);
    TEST_REQUIRE(foundDlg->resolveInitialEntry() == 1);

    // Verify rigid-body bone bind-pose inversion (M * M^-1 == I)
    Mat4 boneM = Mat4::fromTRS({0.42f, -0.18f, 1.13f}, {0.8660254f, 0.0f, 0.5f, 0.0f});
    Mat4 prod  = boneM * boneM.inverseRigid();
    Vec3 testPt = prod.transformPoint({1.5f, -2.2f, 0.7f});
    TEST_REQUIRE(std::fabs(testPt.x - 1.5f) < 1e-4f &&
                 std::fabs(testPt.y - (-2.2f)) < 1e-4f &&
                 std::fabs(testPt.z - 0.7f) < 1e-4f);

    std::printf("[PASS] 2DA V2.b, TLK V3.0, headhook NPC welding, rigid skinning inverse, and K3DE pipeline\n");
}

} // namespace

int main() {
    testRimAndErfArchives();
    testKeyBifRoundTrip();
    testTpcDxtAndPicaSwizzle();
    testBinaryKotORMdlMdxParser();
    testWalkmeshAndVisCulling();
    testTwoDaTlkAndEntities();
    std::printf("All Odyssey -> New 3DS asset pipeline unit tests passed!\n");
    return 0;
}
