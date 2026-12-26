#include "odyssey/tpc.h"
#include "odyssey/binary_reader.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace odyssey {

namespace {

enum class TpcEncoding : uint8_t {
    Grayscale = 1,
    RGB       = 2, // Uncompressed RGB8 or DXT1 when compressed
    RGBA      = 4, // Uncompressed RGBA8 or DXT5 when compressed
    BGRA      = 12
};

inline void unpack565(uint16_t c, uint8_t& r, uint8_t& g, uint8_t& b) {
    uint8_t r5 = static_cast<uint8_t>((c >> 11) & 0x1F);
    uint8_t g6 = static_cast<uint8_t>((c >> 5)  & 0x3F);
    uint8_t b5 = static_cast<uint8_t>(c & 0x1F);
    r = static_cast<uint8_t>((r5 << 3) | (r5 >> 2));
    g = static_cast<uint8_t>((g6 << 2) | (g6 >> 4));
    b = static_cast<uint8_t>((b5 << 3) | (b5 >> 2));
}

size_t computeTpcMipSize(int w, int h, bool compressed, TpcEncoding enc) {
    if (compressed) {
        int bw = std::max(1, (w + 3) / 4);
        int bh = std::max(1, (h + 3) / 4);
        if (enc == TpcEncoding::RGB) {
            return static_cast<size_t>(bw) * static_cast<size_t>(bh) * 8;
        }
        return static_cast<size_t>(bw) * static_cast<size_t>(bh) * 16;
    }
    switch (enc) {
    case TpcEncoding::Grayscale:
        return static_cast<size_t>(w) * static_cast<size_t>(h);
    case TpcEncoding::RGB:
        return static_cast<size_t>(w) * static_cast<size_t>(h) * 3;
    case TpcEncoding::RGBA:
    case TpcEncoding::BGRA:
    default:
        return static_cast<size_t>(w) * static_cast<size_t>(h) * 4;
    }
}

uint16_t clampPowerOfTwo(uint16_t v, uint16_t maxDim) {
    if (maxDim < 8) maxDim = 8;
    if (maxDim > 1024) maxDim = 1024;
    uint16_t clamped = v < 8 ? 8 : (v > maxDim ? maxDim : v);
    uint16_t pot = 8;
    while (pot < clamped && pot < maxDim) {
        if (static_cast<uint32_t>(pot) * 2 > clamped) {
            uint16_t nextPot = static_cast<uint16_t>(pot * 2);
            if (nextPot <= maxDim && (clamped - pot) > (nextPot - clamped)) {
                pot = nextPot;
            }
            break;
        }
        pot = static_cast<uint16_t>(pot * 2);
    }
    return pot;
}

void classifyTxiMetadata(DecodedImage& img) {
    std::string lower = toLowerAscii(img.txiText);
    img.isAdditive = (lower.find("additive") != std::string::npos);
    bool hasEnvOrBump = (lower.find("envmaptexture") != std::string::npos) ||
                        (lower.find("bumpmaptexture") != std::string::npos);
    bool hasExplicitAlphaBlend = (lower.find("punchthrough") != std::string::npos) || img.isAdditive;
    img.isEnvMapped = hasEnvOrBump && !hasExplicitAlphaBlend;

    if (img.isEnvMapped) {
        // In Odyssey Engine, DXT5/RGBA textures with envmaptexture store metallic reflectivity
        // in (1 - alpha), NOT transparency! Bake subtle metallic sheen and force opaque alpha=255.
        for (size_t i = 0; i + 3 < img.rgba.size(); i += 4) {
            uint32_t invA = 255u - img.rgba[i + 3];
            uint32_t lift = invA / 9u; // subtle cool steel highlight lift
            img.rgba[i + 0] = static_cast<uint8_t>(std::min<uint32_t>(255u, static_cast<uint32_t>(img.rgba[i + 0]) + lift));
            img.rgba[i + 1] = static_cast<uint8_t>(std::min<uint32_t>(255u, static_cast<uint32_t>(img.rgba[i + 1]) + lift));
            img.rgba[i + 2] = static_cast<uint8_t>(std::min<uint32_t>(255u, static_cast<uint32_t>(img.rgba[i + 2]) + (lift * 5u) / 4u));
            img.rgba[i + 3] = 255u;
        }
        img.hasAlpha = false;
    }
}

} // namespace

void TpcReader::decompressDXT1(uint16_t width, uint16_t height, const uint8_t* src, size_t srcLen, uint8_t* dstRgba) {
    const int blocksX = (width + 3) / 4;
    const int blocksY = (height + 3) / 4;
    size_t offset = 0;

    for (int by = 0; by < blocksY; ++by) {
        for (int bx = 0; bx < blocksX; ++bx) {
            if (offset + 8 > srcLen) return;
            const uint8_t* blk = src + offset;
            offset += 8;

            uint16_t c0 = static_cast<uint16_t>(blk[0]) | (static_cast<uint16_t>(blk[1]) << 8);
            uint16_t c1 = static_cast<uint16_t>(blk[2]) | (static_cast<uint16_t>(blk[3]) << 8);
            uint32_t lut = static_cast<uint32_t>(blk[4]) |
                           (static_cast<uint32_t>(blk[5]) << 8) |
                           (static_cast<uint32_t>(blk[6]) << 16) |
                           (static_cast<uint32_t>(blk[7]) << 24);

            uint8_t pal[4][4];
            unpack565(c0, pal[0][0], pal[0][1], pal[0][2]);
            pal[0][3] = 255;
            unpack565(c1, pal[1][0], pal[1][1], pal[1][2]);
            pal[1][3] = 255;

            if (c0 > c1) {
                for (int ch = 0; ch < 3; ++ch) {
                    pal[2][ch] = static_cast<uint8_t>((2 * pal[0][ch] + pal[1][ch] + 1) / 3);
                    pal[3][ch] = static_cast<uint8_t>((pal[0][ch] + 2 * pal[1][ch] + 1) / 3);
                }
                pal[2][3] = 255;
                pal[3][3] = 255;
            } else {
                for (int ch = 0; ch < 3; ++ch) {
                    pal[2][ch] = static_cast<uint8_t>((pal[0][ch] + pal[1][ch]) / 2);
                    pal[3][ch] = 0;
                }
                pal[2][3] = 255;
                pal[3][3] = 0;
            }

            for (int py = 0; py < 4; ++py) {
                int y = by * 4 + py;
                if (y >= height) continue;
                for (int px = 0; px < 4; ++px) {
                    int x = bx * 4 + px;
                    if (x >= width) continue;
                    uint32_t code = (lut >> (2 * (py * 4 + px))) & 0x3u;
                    uint8_t* dst = dstRgba + (static_cast<size_t>(y) * width + x) * 4;
                    dst[0] = pal[code][0];
                    dst[1] = pal[code][1];
                    dst[2] = pal[code][2];
                    dst[3] = pal[code][3];
                }
            }
        }
    }
}

void TpcReader::decompressDXT5(uint16_t width, uint16_t height, const uint8_t* src, size_t srcLen, uint8_t* dstRgba) {
    const int blocksX = (width + 3) / 4;
    const int blocksY = (height + 3) / 4;
    size_t offset = 0;

    for (int by = 0; by < blocksY; ++by) {
        for (int bx = 0; bx < blocksX; ++bx) {
            if (offset + 16 > srcLen) return;
            const uint8_t* ablk = src + offset;
            const uint8_t* cblk = src + offset + 8;
            offset += 16;

            uint8_t a[8];
            a[0] = ablk[0];
            a[1] = ablk[1];
            if (a[0] > a[1]) {
                for (int i = 1; i <= 6; ++i) {
                    a[i + 1] = static_cast<uint8_t>(((7 - i) * a[0] + i * a[1] + 3) / 7);
                }
            } else {
                for (int i = 1; i <= 4; ++i) {
                    a[i + 1] = static_cast<uint8_t>(((5 - i) * a[0] + i * a[1] + 2) / 5);
                }
                a[6] = 0;
                a[7] = 255;
            }

            uint64_t alphaBits = 0;
            for (int i = 0; i < 6; ++i) {
                alphaBits |= (static_cast<uint64_t>(ablk[2 + i]) << (8 * i));
            }

            uint16_t c0 = static_cast<uint16_t>(cblk[0]) | (static_cast<uint16_t>(cblk[1]) << 8);
            uint16_t c1 = static_cast<uint16_t>(cblk[2]) | (static_cast<uint16_t>(cblk[3]) << 8);
            uint32_t lut = static_cast<uint32_t>(cblk[4]) |
                           (static_cast<uint32_t>(cblk[5]) << 8) |
                           (static_cast<uint32_t>(cblk[6]) << 16) |
                           (static_cast<uint32_t>(cblk[7]) << 24);

            uint8_t pal[4][3];
            unpack565(c0, pal[0][0], pal[0][1], pal[0][2]);
            unpack565(c1, pal[1][0], pal[1][1], pal[1][2]);
            for (int ch = 0; ch < 3; ++ch) {
                pal[2][ch] = static_cast<uint8_t>((2 * pal[0][ch] + pal[1][ch] + 1) / 3);
                pal[3][ch] = static_cast<uint8_t>((pal[0][ch] + 2 * pal[1][ch] + 1) / 3);
            }

            for (int py = 0; py < 4; ++py) {
                int y = by * 4 + py;
                if (y >= height) continue;
                for (int px = 0; px < 4; ++px) {
                    int x = bx * 4 + px;
                    if (x >= width) continue;
                    int pixIdx = py * 4 + px;
                    uint32_t cCode = (lut >> (2 * pixIdx)) & 0x3u;
                    uint32_t aCode = static_cast<uint32_t>((alphaBits >> (3 * pixIdx)) & 0x7u);
                    uint8_t* dst = dstRgba + (static_cast<size_t>(y) * width + x) * 4;
                    dst[0] = pal[cCode][0];
                    dst[1] = pal[cCode][1];
                    dst[2] = pal[cCode][2];
                    dst[3] = a[aCode];
                }
            }
        }
    }
}

bool TpcReader::decodeTpc(const std::vector<uint8_t>& bytes, DecodedImage& out, std::string* err) {
    if (bytes.size() < 128) {
        if (err) *err = "TPC buffer smaller than 128-byte header";
        return false;
    }

    BinaryReader r(bytes);
    bool ok = false;
    uint32_t dataSize = r.readUint32LE(&ok);
    r.skip(4);
    uint16_t width  = r.readUint16LE(&ok);
    uint16_t height = r.readUint16LE(&ok);
    uint8_t encByte = r.readUint8(&ok);
    uint8_t numMips = r.readUint8(&ok);
    if (!ok || width == 0 || height == 0) {
        if (err) *err = "Invalid TPC dimensions";
        return false;
    }
    if (numMips == 0) numMips = 1;

    TpcEncoding enc = static_cast<TpcEncoding>(encByte);
    if (enc != TpcEncoding::Grayscale && enc != TpcEncoding::RGB &&
        enc != TpcEncoding::RGBA && enc != TpcEncoding::BGRA) {
        if (err) *err = "Unsupported TPC encoding byte: " + std::to_string(encByte);
        return false;
    }

    bool cubemap = (height / width == 6) && (height % width == 0);
    int numLayers = cubemap ? 6 : 1;
    uint16_t faceW = width;
    uint16_t faceH = cubemap ? width : height;

    bool compressed = (dataSize > 0);
    size_t topMipBytes = compressed ? dataSize : computeTpcMipSize(faceW, faceH, false, enc);

    if (!r.seek(128) || !r.canRead(topMipBytes)) {
        if (err) *err = "TPC pixel data truncated";
        return false;
    }

    std::vector<uint8_t> face0 = r.readBytes(topMipBytes, &ok);

    for (int j = 1; j < numMips; ++j) {
        int mw = std::max(1, faceW >> j);
        int mh = std::max(1, faceH >> j);
        size_t msz = computeTpcMipSize(mw, mh, compressed, enc);
        if (!r.skip(msz)) break;
    }
    for (int layer = 1; layer < numLayers; ++layer) {
        for (int j = 0; j < numMips; ++j) {
            int mw = std::max(1, faceW >> j);
            int mh = std::max(1, faceH >> j);
            size_t msz = (j == 0 && compressed) ? topMipBytes : computeTpcMipSize(mw, mh, compressed, enc);
            if (!r.skip(msz)) break;
        }
    }

    out.width = faceW;
    out.height = faceH;
    out.isCubemap = cubemap;
    out.isAdditive = false;
    out.isEnvMapped = false;
    out.rgba.assign(static_cast<size_t>(faceW) * faceH * 4, 255);

    if (compressed) {
        if (enc == TpcEncoding::RGB) {
            decompressDXT1(faceW, faceH, face0.data(), face0.size(), out.rgba.data());
        } else if (enc == TpcEncoding::RGBA) {
            decompressDXT5(faceW, faceH, face0.data(), face0.size(), out.rgba.data());
        } else {
            if (err) *err = "Unsupported compressed TPC encoding";
            return false;
        }
    } else {
        const size_t pxCount = static_cast<size_t>(faceW) * faceH;
        if (enc == TpcEncoding::Grayscale) {
            for (size_t i = 0; i < pxCount; ++i) {
                uint8_t v = face0[i];
                out.rgba[i * 4 + 0] = v;
                out.rgba[i * 4 + 1] = v;
                out.rgba[i * 4 + 2] = v;
                out.rgba[i * 4 + 3] = 255;
            }
        } else if (enc == TpcEncoding::RGB) {
            for (size_t i = 0; i < pxCount; ++i) {
                out.rgba[i * 4 + 0] = face0[i * 3 + 0];
                out.rgba[i * 4 + 1] = face0[i * 3 + 1];
                out.rgba[i * 4 + 2] = face0[i * 3 + 2];
                out.rgba[i * 4 + 3] = 255;
            }
        } else if (enc == TpcEncoding::RGBA) {
            std::memcpy(out.rgba.data(), face0.data(), pxCount * 4);
        } else if (enc == TpcEncoding::BGRA) {
            for (size_t i = 0; i < pxCount; ++i) {
                out.rgba[i * 4 + 0] = face0[i * 4 + 2];
                out.rgba[i * 4 + 1] = face0[i * 4 + 1];
                out.rgba[i * 4 + 2] = face0[i * 4 + 0];
                out.rgba[i * 4 + 3] = face0[i * 4 + 3];
            }
        }
    }

    out.hasAlpha = false;
    for (size_t i = 3; i < out.rgba.size(); i += 4) {
        if (out.rgba[i] < 250) {
            out.hasAlpha = true;
            break;
        }
    }

    out.txiText.clear();
    if (!r.eof()) {
        size_t rem = r.size() - r.position();
        std::vector<uint8_t> txiBytes = r.readBytes(rem);
        size_t actual = 0;
        while (actual < txiBytes.size() && txiBytes[actual] != '\0') {
            ++actual;
        }
        out.txiText.assign(reinterpret_cast<const char*>(txiBytes.data()), actual);
    }

    classifyTxiMetadata(out);
    return true;
}

bool TpcReader::decodeTga(const std::vector<uint8_t>& bytes, DecodedImage& out, std::string* err) {
    if (bytes.size() < 18) {
        if (err) *err = "TGA file too small";
        return false;
    }
    BinaryReader r(bytes);
    uint8_t idLen     = r.readUint8();
    uint8_t cmapType  = r.readUint8();
    uint8_t imgType   = r.readUint8();
    r.skip(5);
    r.skip(4);
    uint16_t width    = r.readUint16LE();
    uint16_t height   = r.readUint16LE();
    uint8_t bpp       = r.readUint8();
    uint8_t desc      = r.readUint8();

    if (cmapType != 0 || width == 0 || height == 0) {
        if (err) *err = "Unsupported TGA colormap or zero dimensions";
        return false;
    }
    if (!r.skip(idLen)) {
        if (err) *err = "Truncated TGA ID field";
        return false;
    }

    const int channels = bpp / 8;
    if ((imgType != 2 && imgType != 3 && imgType != 10) ||
        (channels != 1 && channels != 3 && channels != 4)) {
        if (err) *err = "Unsupported TGA type/bpp";
        return false;
    }

    const size_t totalPx = static_cast<size_t>(width) * height;
    std::vector<uint8_t> rawRgba(totalPx * 4, 255);

    auto readPixel = [&](uint8_t* dst) -> bool {
        if (!r.canRead(channels)) return false;
        if (channels == 1) {
            uint8_t g = r.readUint8();
            dst[0] = dst[1] = dst[2] = g;
            dst[3] = 255;
        } else if (channels == 3) {
            uint8_t b = r.readUint8();
            uint8_t g = r.readUint8();
            uint8_t rd = r.readUint8();
            dst[0] = rd; dst[1] = g; dst[2] = b; dst[3] = 255;
        } else {
            uint8_t b = r.readUint8();
            uint8_t g = r.readUint8();
            uint8_t rd = r.readUint8();
            uint8_t a = r.readUint8();
            dst[0] = rd; dst[1] = g; dst[2] = b; dst[3] = a;
        }
        return true;
    };

    if (imgType == 2 || imgType == 3) {
        for (size_t i = 0; i < totalPx; ++i) {
            if (!readPixel(&rawRgba[i * 4])) {
                if (err) *err = "Truncated TGA pixel stream";
                return false;
            }
        }
    } else {
        size_t px = 0;
        while (px < totalPx) {
            if (!r.canRead(1)) {
                if (err) *err = "Truncated TGA RLE packet";
                return false;
            }
            uint8_t hdr = r.readUint8();
            size_t count = (hdr & 0x7Fu) + 1;
            if (hdr & 0x80u) {
                uint8_t sample[4];
                if (!readPixel(sample)) return false;
                for (size_t k = 0; k < count && px < totalPx; ++k, ++px) {
                    std::memcpy(&rawRgba[px * 4], sample, 4);
                }
            } else {
                for (size_t k = 0; k < count && px < totalPx; ++k, ++px) {
                    if (!readPixel(&rawRgba[px * 4])) return false;
                }
            }
        }
    }

    const bool topOrigin = (desc & 0x20u) != 0;
    out.width = width;
    out.height = height;
    out.isCubemap = false;
    out.isAdditive = false;
    out.isEnvMapped = false;
    out.txiText.clear();

    if (topOrigin) {
        out.rgba.resize(totalPx * 4);
        const size_t rowBytes = static_cast<size_t>(width) * 4;
        for (uint16_t y = 0; y < height; ++y) {
            std::memcpy(&out.rgba[static_cast<size_t>(y) * rowBytes],
                        &rawRgba[static_cast<size_t>(height - 1 - y) * rowBytes],
                        rowBytes);
        }
    } else {
        out.rgba = std::move(rawRgba);
    }

    out.hasAlpha = false;
    for (size_t i = 3; i < out.rgba.size(); i += 4) {
        if (out.rgba[i] < 250) {
            out.hasAlpha = true;
            break;
        }
    }
    return true;
}

DecodedImage TpcReader::downsample2x(const DecodedImage& src) {
    uint16_t dstW = std::max<uint16_t>(1, src.width / 2);
    uint16_t dstH = std::max<uint16_t>(1, src.height / 2);
    DecodedImage dst;
    dst.width = dstW;
    dst.height = dstH;
    dst.hasAlpha = src.hasAlpha;
    dst.isAdditive = src.isAdditive;
    dst.isEnvMapped = src.isEnvMapped;
    dst.txiText = src.txiText;
    dst.rgba.resize(static_cast<size_t>(dstW) * dstH * 4);

    for (uint16_t y = 0; y < dstH; ++y) {
        int y0 = std::min<int>(src.height - 1, y * 2);
        int y1 = std::min<int>(src.height - 1, y * 2 + 1);
        for (uint16_t x = 0; x < dstW; ++x) {
            int x0 = std::min<int>(src.width - 1, x * 2);
            int x1 = std::min<int>(src.width - 1, x * 2 + 1);
            const uint8_t* p00 = &src.rgba[(static_cast<size_t>(y0) * src.width + x0) * 4];
            const uint8_t* p10 = &src.rgba[(static_cast<size_t>(y0) * src.width + x1) * 4];
            const uint8_t* p01 = &src.rgba[(static_cast<size_t>(y1) * src.width + x0) * 4];
            const uint8_t* p11 = &src.rgba[(static_cast<size_t>(y1) * src.width + x1) * 4];
            uint8_t* outPx = &dst.rgba[(static_cast<size_t>(y) * dstW + x) * 4];
            for (int c = 0; c < 4; ++c) {
                outPx[c] = static_cast<uint8_t>((p00[c] + p10[c] + p01[c] + p11[c] + 2) >> 2);
            }
        }
    }
    return dst;
}

DecodedImage TpcReader::resizeForPica(const DecodedImage& src, uint16_t maxDim) {
    uint16_t dstW = clampPowerOfTwo(src.width, maxDim);
    uint16_t dstH = clampPowerOfTwo(src.height, maxDim);

    if (dstW == src.width && dstH == src.height) {
        return src;
    }

    // Use exact iterative 2x2 box-filter steps when power-of-two halving (prevents sampling aliasing!)
    DecodedImage cur = src;
    while (cur.width >= dstW * 2 && cur.height >= dstH * 2) {
        cur = downsample2x(cur);
    }
    if (cur.width == dstW && cur.height == dstH) {
        return cur;
    }

    DecodedImage dst;
    dst.width = dstW;
    dst.height = dstH;
    dst.hasAlpha = cur.hasAlpha;
    dst.isAdditive = cur.isAdditive;
    dst.isEnvMapped = cur.isEnvMapped;
    dst.txiText = cur.txiText;
    dst.rgba.resize(static_cast<size_t>(dstW) * dstH * 4);

    // Bilinear resampling for any remaining non-2x adjustment
    for (uint16_t y = 0; y < dstH; ++y) {
        float fy = ((y + 0.5f) * cur.height) / dstH - 0.5f;
        int y0 = std::max(0, std::min<int>(cur.height - 1, static_cast<int>(std::floor(fy))));
        int y1 = std::min<int>(cur.height - 1, y0 + 1);
        float ty = std::max(0.0f, std::min(1.0f, fy - y0));

        for (uint16_t x = 0; x < dstW; ++x) {
            float fx = ((x + 0.5f) * cur.width) / dstW - 0.5f;
            int x0 = std::max(0, std::min<int>(cur.width - 1, static_cast<int>(std::floor(fx))));
            int x1 = std::min<int>(cur.width - 1, x0 + 1);
            float tx = std::max(0.0f, std::min(1.0f, fx - x0));

            const uint8_t* p00 = &cur.rgba[(static_cast<size_t>(y0) * cur.width + x0) * 4];
            const uint8_t* p10 = &cur.rgba[(static_cast<size_t>(y0) * cur.width + x1) * 4];
            const uint8_t* p01 = &cur.rgba[(static_cast<size_t>(y1) * cur.width + x0) * 4];
            const uint8_t* p11 = &cur.rgba[(static_cast<size_t>(y1) * cur.width + x1) * 4];

            uint8_t* outPx = &dst.rgba[(static_cast<size_t>(y) * dstW + x) * 4];
            for (int c = 0; c < 4; ++c) {
                float top = p00[c] * (1.0f - tx) + p10[c] * tx;
                float bot = p01[c] * (1.0f - tx) + p11[c] * tx;
                outPx[c] = static_cast<uint8_t>(std::min(255.0f, std::max(0.0f, top * (1.0f - ty) + bot * ty + 0.5f)));
            }
        }
    }
    return dst;
}

PicaTexFormat TpcReader::chooseBest16BitFormat(const DecodedImage& img) {
    if (!img.hasAlpha || img.isEnvMapped) {
        return PicaTexFormat::RGB565;
    }
    size_t midAlphaCount = 0;
    for (size_t i = 3; i < img.rgba.size(); i += 4) {
        uint8_t a = img.rgba[i];
        if (a > 24 && a < 232) {
            ++midAlphaCount;
        }
    }
    return (midAlphaCount > (img.rgba.size() / 4) / 32)
        ? PicaTexFormat::RGBA4
        : PicaTexFormat::RGBA5551;
}

uint32_t TpcReader::mortonIndex8x8(uint32_t lx, uint32_t ly) {
    return (lx & 1u) |
           ((ly & 1u) << 1) |
           ((lx & 2u) << 1) |
           ((ly & 2u) << 2) |
           ((lx & 4u) << 2) |
           ((ly & 4u) << 3);
}

std::vector<uint8_t> TpcReader::swizzlePica200(const DecodedImage& potImg, PicaTexFormat fmt) {
    const uint32_t w = potImg.width;
    const uint32_t h = potImg.height;
    const uint32_t tilesX = w / 8;
    const size_t bpp = (fmt == PicaTexFormat::RGBA8) ? 4 : 2;
    std::vector<uint8_t> out(static_cast<size_t>(w) * h * bpp, 0);

    // PICA200 VRAM row y=0 corresponds to OpenGL V=1.0 (top row srcY = h - 1),
    // while y=h-1 corresponds to OpenGL V=0.0 (bottom row srcY = 0).
    for (uint32_t y = 0; y < h; ++y) {
        const uint32_t srcY = (h - 1u) - y;
        const uint32_t ty = y / 8;
        const uint32_t ly = y & 7u;
        for (uint32_t x = 0; x < w; ++x) {
            const uint32_t tx = x / 8;
            const uint32_t lx = x & 7u;
            const uint32_t dstIdx = (ty * tilesX + tx) * 64u + mortonIndex8x8(lx, ly);
            const uint8_t* src = &potImg.rgba[(static_cast<size_t>(srcY) * w + x) * 4];
            uint8_t r = src[0], g = src[1], b = src[2], a = src[3];

            if (fmt == PicaTexFormat::RGBA8) {
                uint8_t* d = &out[static_cast<size_t>(dstIdx) * 4];
                d[0] = a;
                d[1] = b;
                d[2] = g;
                d[3] = r;
            } else {
                uint16_t packed = 0;
                if (fmt == PicaTexFormat::RGB565) {
                    packed = static_cast<uint16_t>(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
                } else if (fmt == PicaTexFormat::RGBA5551) {
                    packed = static_cast<uint16_t>(((r >> 3) << 11) | ((g >> 3) << 6) | ((b >> 3) << 1) | (a >= 128 ? 1 : 0));
                } else {
                    packed = static_cast<uint16_t>(((r >> 4) << 12) | ((g >> 4) << 8) | ((b >> 4) << 4) | (a >> 4));
                }
                uint8_t* d = &out[static_cast<size_t>(dstIdx) * 2];
                d[0] = static_cast<uint8_t>(packed & 0xFFu);
                d[1] = static_cast<uint8_t>((packed >> 8) & 0xFFu);
            }
        }
    }
    return out;
}

DecodedImage TpcReader::unswizzlePica200(uint16_t width, uint16_t height, PicaTexFormat fmt, const std::vector<uint8_t>& swizzled) {
    DecodedImage out;
    out.width = width;
    out.height = height;
    out.hasAlpha = (fmt != PicaTexFormat::RGB565 && fmt != PicaTexFormat::RGB8);
    out.rgba.resize(static_cast<size_t>(width) * height * 4, 255);

    const uint32_t tilesX = width / 8;
    for (uint32_t y = 0; y < height; ++y) {
        const uint32_t dstY = (height - 1u) - y;
        for (uint32_t x = 0; x < width; ++x) {
            uint32_t srcIdx = ((y / 8) * tilesX + (x / 8)) * 64u + mortonIndex8x8(x & 7u, y & 7u);
            uint8_t* dst = &out.rgba[(static_cast<size_t>(dstY) * width + x) * 4];
            if (fmt == PicaTexFormat::RGBA8) {
                const uint8_t* s = &swizzled[static_cast<size_t>(srcIdx) * 4];
                dst[0] = s[3];
                dst[1] = s[2];
                dst[2] = s[1];
                dst[3] = s[0];
            } else {
                const uint8_t* s = &swizzled[static_cast<size_t>(srcIdx) * 2];
                uint16_t packed = static_cast<uint16_t>(s[0]) | (static_cast<uint16_t>(s[1]) << 8);
                if (fmt == PicaTexFormat::RGB565) {
                    unpack565(packed, dst[0], dst[1], dst[2]);
                    dst[3] = 255;
                } else if (fmt == PicaTexFormat::RGBA5551) {
                    uint8_t r5 = static_cast<uint8_t>((packed >> 11) & 0x1F);
                    uint8_t g5 = static_cast<uint8_t>((packed >> 6)  & 0x1F);
                    uint8_t b5 = static_cast<uint8_t>((packed >> 1)  & 0x1F);
                    dst[0] = static_cast<uint8_t>((r5 << 3) | (r5 >> 2));
                    dst[1] = static_cast<uint8_t>((g5 << 3) | (g5 >> 2));
                    dst[2] = static_cast<uint8_t>((b5 << 3) | (b5 >> 2));
                    dst[3] = (packed & 1u) ? 255 : 0;
                } else {
                    uint8_t r4 = static_cast<uint8_t>((packed >> 12) & 0xF);
                    uint8_t g4 = static_cast<uint8_t>((packed >> 8)  & 0xF);
                    uint8_t b4 = static_cast<uint8_t>((packed >> 4)  & 0xF);
                    uint8_t a4 = static_cast<uint8_t>(packed & 0xF);
                    dst[0] = static_cast<uint8_t>((r4 << 4) | r4);
                    dst[1] = static_cast<uint8_t>((g4 << 4) | g4);
                    dst[2] = static_cast<uint8_t>((b4 << 4) | b4);
                    dst[3] = static_cast<uint8_t>((a4 << 4) | a4);
                }
            }
        }
    }
    return out;
}

} // namespace odyssey
