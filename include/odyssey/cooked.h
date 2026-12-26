#pragma once

#include "odyssey/mdl.h"
#include "odyssey/tpc.h"
#include "odyssey/types.h"

#include <cstdint>
#include <string>
#include <vector>

namespace odyssey {

// K3DT v1: Pre-downscaled, 8x8 Morton-swizzled PICA200 texture
struct CookedTexture {
    uint16_t width {0};
    uint16_t height {0};
    PicaTexFormat format {PicaTexFormat::RGB565};
    bool hasAlpha {false};
    std::vector<uint8_t> swizzledData;
};

// K3DM v1: Pre-transformed, cache-friendly PICA200 model
using CookedModel = ParsedModel;

class CookedIO {
public:
    static CookedTexture cookImage(const DecodedImage& src, uint16_t maxDim = 256);

    static bool saveK3DT(const std::string& path, const CookedTexture& tex, std::string* err = nullptr);
    static bool loadK3DT(const std::string& path, CookedTexture& outTex, std::string* err = nullptr);
    static bool serializeK3DT(const CookedTexture& tex, std::vector<uint8_t>& outBytes);
    static bool deserializeK3DT(const std::vector<uint8_t>& bytes, CookedTexture& outTex, std::string* err = nullptr);

    static bool saveK3DM(const std::string& path, const CookedModel& mdl, std::string* err = nullptr);
    static bool loadK3DM(const std::string& path, CookedModel& outMdl, std::string* err = nullptr);
    static bool serializeK3DM(const CookedModel& mdl, std::vector<uint8_t>& outBytes);
    static bool deserializeK3DM(const std::vector<uint8_t>& bytes, CookedModel& outMdl, std::string* err = nullptr);

    static bool saveManifestLyt(const std::string& path, const RoomLayout& layout, std::string* err = nullptr);

    // Generates a clean-room Star Wars cruiser corridor ("demo_spire") with diffuse + lightmap K3DTs,
    // two connected K3DM room segments + astro-droid centerpiece, and a manifest.lyt for out-of-the-box 3DS testing
    static bool generateCleanRoomDemo(const std::string& outDir, std::string* err = nullptr);
};

} // namespace odyssey
