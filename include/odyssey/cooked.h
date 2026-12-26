#pragma once

#include "odyssey/mdl.h"
#include "odyssey/tpc.h"
#include "odyssey/types.h"

#include <cstdint>
#include <string>
#include <vector>

namespace odyssey {

// K3DT: Pre-downscaled, 8x8 Morton-swizzled PICA200 texture (with optional hardware mipmap chain)
struct CookedTexture {
    uint16_t width {0};
    uint16_t height {0};
    PicaTexFormat format {PicaTexFormat::RGB565};
    bool hasAlpha {false};
    bool isAdditive {false};
    uint8_t mipLevels {1}; // 1 = base image only (lightmaps), >1 = full pyramid down to 8x8 (diffuse)
    std::vector<uint8_t> swizzledData;
};

using CookedModel = ParsedModel;

class CookedIO {
public:
    static CookedTexture cookImage(const DecodedImage& src, uint16_t maxDim = 256, bool generateMipmaps = true);

    static bool saveK3DT(const std::string& path, const CookedTexture& tex, std::string* err = nullptr);
    static bool loadK3DT(const std::string& path, CookedTexture& outTex, std::string* err = nullptr);
    static bool serializeK3DT(const CookedTexture& tex, std::vector<uint8_t>& outBytes);
    static bool deserializeK3DT(const std::vector<uint8_t>& bytes, CookedTexture& outTex, std::string* err = nullptr);

    static bool saveK3DM(const std::string& path, const CookedModel& mdl, std::string* err = nullptr);
    static bool loadK3DM(const std::string& path, CookedModel& outMdl, std::string* err = nullptr);
    static bool serializeK3DM(const CookedModel& mdl, std::vector<uint8_t>& outBytes);
    static bool deserializeK3DM(const std::vector<uint8_t>& bytes, CookedModel& outMdl, std::string* err = nullptr);

    static bool saveManifestLyt(const std::string& path, const RoomLayout& layout, std::string* err = nullptr);
    static bool generateCleanRoomDemo(const std::string& outDir, std::string* err = nullptr);
};

} // namespace odyssey
