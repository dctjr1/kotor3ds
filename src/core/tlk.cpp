#include "odyssey/tlk.h"
#include "odyssey/binary_reader.h"

#include <cstdio>
#include <cstring>

namespace odyssey {

namespace {

uint32_t readU32LEBuf(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

} // namespace

bool TlkReader::loadFromFile(const std::string& path, std::string* err) {
    _filePath.clear();
    _memBytes.clear();
    _entryCount = 0;

    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) {
        if (err) *err = "Failed to open TLK file: " + path;
        return false;
    }
    uint8_t hdr[20];
    if (std::fread(hdr, 1, 20, f) != 20) {
        std::fclose(f);
        if (err) *err = "Truncated TLK V3.0 header: " + path;
        return false;
    }
    std::fclose(f);

    if (std::memcmp(hdr, "TLK V3.0", 8) != 0) {
        if (err) *err = "Invalid TLK V3.0 magic in " + path;
        return false;
    }

    _languageId    = readU32LEBuf(hdr + 8);
    _entryCount    = readU32LEBuf(hdr + 12);
    _stringsOffset = readU32LEBuf(hdr + 16);
    _filePath      = path;
    return true;
}

bool TlkReader::loadFromBytes(const std::vector<uint8_t>& bytes, std::string* err) {
    _filePath.clear();
    _memBytes.clear();
    _entryCount = 0;

    if (bytes.size() < 20 || std::memcmp(bytes.data(), "TLK V3.0", 8) != 0) {
        if (err) *err = "Invalid or truncated in-memory TLK V3.0 buffer";
        return false;
    }

    _languageId    = readU32LEBuf(bytes.data() + 8);
    _entryCount    = readU32LEBuf(bytes.data() + 12);
    _stringsOffset = readU32LEBuf(bytes.data() + 16);
    _memBytes      = bytes;
    return true;
}

bool TlkReader::getEntry(int32_t strRef, TlkEntry& outEntry) const {
    outEntry = TlkEntry{};
    if (strRef < 0 || static_cast<uint32_t>(strRef) >= _entryCount) {
        return false;
    }

    const size_t entryOff = 20u + static_cast<size_t>(strRef) * 40u;
    uint8_t rec[40];

    if (!_memBytes.empty()) {
        if (entryOff + 40 > _memBytes.size()) return false;
        std::memcpy(rec, &_memBytes[entryOff], 40);
    } else if (!_filePath.empty()) {
        FILE* f = std::fopen(_filePath.c_str(), "rb");
        if (!f) return false;
        if (std::fseek(f, static_cast<long>(entryOff), SEEK_SET) != 0 ||
            std::fread(rec, 1, 40, f) != 40) {
            std::fclose(f);
            return false;
        }
        outEntry.flags = readU32LEBuf(rec + 0);
        size_t sLen = 0;
        while (sLen < 16 && rec[4 + sLen] != 0) ++sLen;
        outEntry.soundResRef = toLowerAscii(std::string(reinterpret_cast<const char*>(rec + 4), sLen));

        uint32_t relOff = readU32LEBuf(rec + 28);
        uint32_t txtLen = readU32LEBuf(rec + 32);
        if ((outEntry.flags & 0x01u) && txtLen > 0 && txtLen < 65536u) {
            size_t absStrOff = static_cast<size_t>(_stringsOffset) + relOff;
            if (std::fseek(f, static_cast<long>(absStrOff), SEEK_SET) == 0) {
                outEntry.text.resize(txtLen);
                size_t got = std::fread(&outEntry.text[0], 1, txtLen, f);
                outEntry.text.resize(got);
            }
        }
        std::fclose(f);
        return true;
    } else {
        return false;
    }

    outEntry.flags = readU32LEBuf(rec + 0);
    size_t sLen = 0;
    while (sLen < 16 && rec[4 + sLen] != 0) ++sLen;
    outEntry.soundResRef = toLowerAscii(std::string(reinterpret_cast<const char*>(rec + 4), sLen));

    uint32_t relOff = readU32LEBuf(rec + 28);
    uint32_t txtLen = readU32LEBuf(rec + 32);
    if ((outEntry.flags & 0x01u) && txtLen > 0) {
        size_t absStrOff = static_cast<size_t>(_stringsOffset) + relOff;
        if (absStrOff + txtLen <= _memBytes.size()) {
            outEntry.text.assign(reinterpret_cast<const char*>(&_memBytes[absStrOff]), txtLen);
        }
    }
    return true;
}

std::string TlkReader::getString(int32_t strRef) const {
    TlkEntry e;
    return getEntry(strRef, e) ? e.text : std::string{};
}

} // namespace odyssey
