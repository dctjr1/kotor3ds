#pragma once

#include "odyssey/types.h"

#include <cstdint>
#include <string>
#include <vector>

namespace odyssey {

struct DecodedImage {
    uint16_t width {0};
    uint16_t height {0};
    bool hasAlpha {false};
    bool isAdditive {false};
    bool isEnvMapped {false};
    bool isCubemap {false};
    std::vector<uint8_t> rgba; // width * height * 4 (bottom-up OpenGL row order: row 0 = V=0.0)
    std::string txiText;
};

// Decodes BioWare Odyssey .tpc (DXT1, DXT5, Grayscale, RGB8, RGBA8) and .tga (uncompressed/RLE 24/32-bit)
class TpcReader {
public:
    static bool decodeTpc(const std::vector<uint8_t>& bytes, DecodedImage& out, std::string* err = nullptr);
    static bool decodeTga(const std::vector<uint8_t>& bytes, DecodedImage& out, std::string* err = nullptr);

    // Software S3TC block decoders
    static void decompressDXT1(uint16_t width, uint16_t height, const uint8_t* src, size_t srcLen, uint8_t* dstRgba);
    static void decompressDXT5(uint16_t width, uint16_t height, const uint8_t* src, size_t srcLen, uint8_t* dstRgba);

    // Clamps dimensions to PICA200 power-of-two [8..maxDim] using high-quality box/bilinear resampling
    static DecodedImage resizeForPica(const DecodedImage& src, uint16_t maxDim = 256);

    // Generates a exact 2x2 box-filtered half-resolution mip level
    static DecodedImage downsample2x(const DecodedImage& src);

    // Chooses RGB565 (opaque), RGBA4 (smooth alpha), or RGBA5551 (cutout alpha)
    static PicaTexFormat chooseBest16BitFormat(const DecodedImage& img);
    static uint32_t mortonIndex8x8(uint32_t localX, uint32_t localY);

    // Swizzles bottom-up OpenGL RGBA8 image into PICA200 top-down 8x8 Morton-tiled VRAM layout
    static std::vector<uint8_t> swizzlePica200(const DecodedImage& potImg, PicaTexFormat fmt);
    static DecodedImage unswizzlePica200(uint16_t width, uint16_t height, PicaTexFormat fmt, const std::vector<uint8_t>& swizzled);
};

} // namespace odyssey
