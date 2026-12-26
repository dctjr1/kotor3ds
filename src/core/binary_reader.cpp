#include "odyssey/binary_reader.h"
#include "odyssey/types.h"

#include <cctype>
#include <cstdio>
#include <cstring>

namespace odyssey {

std::string toLowerAscii(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

const char* resTypeToExt(ResType type) {
    switch (type) {
    case ResType::Bmp:   return "bmp";
    case ResType::Tga:   return "tga";
    case ResType::Wav:   return "wav";
    case ResType::Ini:   return "ini";
    case ResType::Txt:   return "txt";
    case ResType::Mdl:   return "mdl";
    case ResType::Nss:   return "nss";
    case ResType::Ncs:   return "ncs";
    case ResType::Are:   return "are";
    case ResType::Ifo:   return "ifo";
    case ResType::Wok:   return "wok";
    case ResType::TwoDA: return "2da";
    case ResType::Tlk:   return "tlk";
    case ResType::Txi:   return "txi";
    case ResType::Git:   return "git";
    case ResType::Uti:   return "uti";
    case ResType::Utc:   return "utc";
    case ResType::Dlg:   return "dlg";
    case ResType::Utt:   return "utt";
    case ResType::Dds:   return "dds";
    case ResType::Uts:   return "uts";
    case ResType::Gff:   return "gff";
    case ResType::Ute:   return "ute";
    case ResType::Utd:   return "utd";
    case ResType::Utp:   return "utp";
    case ResType::Gui:   return "gui";
    case ResType::Utm:   return "utm";
    case ResType::Dwk:   return "dwk";
    case ResType::Pwk:   return "pwk";
    case ResType::Jrl:   return "jrl";
    case ResType::Mod:   return "mod";
    case ResType::Utw:   return "utw";
    case ResType::Ssf:   return "ssf";
    case ResType::Lyt:   return "lyt";
    case ResType::Vis:   return "vis";
    case ResType::Pth:   return "pth";
    case ResType::Lip:   return "lip";
    case ResType::Tpc:   return "tpc";
    case ResType::Mdx:   return "mdx";
    default:             return "bin";
    }
}

ResType extToResType(const std::string& rawExt) {
    std::string ext = toLowerAscii(rawExt);
    if (!ext.empty() && ext[0] == '.') {
        ext.erase(0, 1);
    }
    if (ext == "tga") return ResType::Tga;
    if (ext == "wav") return ResType::Wav;
    if (ext == "mdl") return ResType::Mdl;
    if (ext == "mdx") return ResType::Mdx;
    if (ext == "tpc") return ResType::Tpc;
    if (ext == "txi") return ResType::Txi;
    if (ext == "lyt") return ResType::Lyt;
    if (ext == "vis") return ResType::Vis;
    if (ext == "wok") return ResType::Wok;
    if (ext == "2da") return ResType::TwoDA;
    if (ext == "tlk") return ResType::Tlk;
    if (ext == "ncs") return ResType::Ncs;
    if (ext == "are") return ResType::Are;
    if (ext == "git") return ResType::Git;
    if (ext == "ifo") return ResType::Ifo;
    if (ext == "dlg") return ResType::Dlg;
    if (ext == "gui") return ResType::Gui;
    if (ext == "utc") return ResType::Utc;
    if (ext == "utp") return ResType::Utp;
    if (ext == "utd") return ResType::Utd;
    return ResType::Invalid;
}

bool BinaryReader::seek(size_t offset) {
    if (offset > _size) {
        return false;
    }
    _pos = offset;
    return true;
}

bool BinaryReader::skip(size_t bytes) {
    if (!canRead(bytes)) {
        return false;
    }
    _pos += bytes;
    return true;
}

uint8_t BinaryReader::readUint8(bool* ok) {
    if (!canRead(1)) {
        if (ok) *ok = false;
        return 0;
    }
    if (ok) *ok = true;
    return _data[_pos++];
}

uint16_t BinaryReader::readUint16LE(bool* ok) {
    if (!canRead(2)) {
        if (ok) *ok = false;
        return 0;
    }
    uint16_t v = static_cast<uint16_t>(_data[_pos]) |
                 (static_cast<uint16_t>(_data[_pos + 1]) << 8);
    _pos += 2;
    if (ok) *ok = true;
    return v;
}

uint32_t BinaryReader::readUint32LE(bool* ok) {
    if (!canRead(4)) {
        if (ok) *ok = false;
        return 0;
    }
    uint32_t v = static_cast<uint32_t>(_data[_pos]) |
                 (static_cast<uint32_t>(_data[_pos + 1]) << 8) |
                 (static_cast<uint32_t>(_data[_pos + 2]) << 16) |
                 (static_cast<uint32_t>(_data[_pos + 3]) << 24);
    _pos += 4;
    if (ok) *ok = true;
    return v;
}

int32_t BinaryReader::readInt32LE(bool* ok) {
    return static_cast<int32_t>(readUint32LE(ok));
}

float BinaryReader::readFloatLE(bool* ok) {
    uint32_t bits = readUint32LE(ok);
    float f = 0.0f;
    std::memcpy(&f, &bits, sizeof(float));
    return f;
}

std::string BinaryReader::readFixedString(size_t len, bool* ok) {
    if (!canRead(len)) {
        if (ok) *ok = false;
        return {};
    }
    size_t actualLen = 0;
    while (actualLen < len && _data[_pos + actualLen] != '\0') {
        ++actualLen;
    }
    std::string s(reinterpret_cast<const char*>(_data + _pos), actualLen);
    _pos += len;
    if (ok) *ok = true;
    return s;
}

std::string BinaryReader::readCStringAt(size_t offset, size_t maxLen, bool* ok) const {
    if (offset >= _size) {
        if (ok) *ok = false;
        return {};
    }
    size_t avail = _size - offset;
    size_t limit = avail < maxLen ? avail : maxLen;
    size_t actualLen = 0;
    while (actualLen < limit && _data[offset + actualLen] != '\0') {
        ++actualLen;
    }
    if (ok) *ok = true;
    return std::string(reinterpret_cast<const char*>(_data + offset), actualLen);
}

std::vector<uint8_t> BinaryReader::readBytes(size_t count, bool* ok) {
    if (!canRead(count)) {
        if (ok) *ok = false;
        return {};
    }
    std::vector<uint8_t> out(_data + _pos, _data + _pos + count);
    _pos += count;
    if (ok) *ok = true;
    return out;
}

std::vector<uint32_t> BinaryReader::readUint32ArrayAt(size_t offset, size_t count, bool* ok) const {
    if (offset > _size || count > (_size - offset) / 4) {
        if (ok) *ok = false;
        return {};
    }
    std::vector<uint32_t> out(count);
    for (size_t i = 0; i < count; ++i) {
        size_t p = offset + i * 4;
        out[i] = static_cast<uint32_t>(_data[p]) |
                 (static_cast<uint32_t>(_data[p + 1]) << 8) |
                 (static_cast<uint32_t>(_data[p + 2]) << 16) |
                 (static_cast<uint32_t>(_data[p + 3]) << 24);
    }
    if (ok) *ok = true;
    return out;
}

std::vector<float> BinaryReader::readFloatArrayAt(size_t offset, size_t count, bool* ok) const {
    if (offset > _size || count > (_size - offset) / 4) {
        if (ok) *ok = false;
        return {};
    }
    std::vector<float> out(count);
    for (size_t i = 0; i < count; ++i) {
        size_t p = offset + i * 4;
        uint32_t bits = static_cast<uint32_t>(_data[p]) |
                        (static_cast<uint32_t>(_data[p + 1]) << 8) |
                        (static_cast<uint32_t>(_data[p + 2]) << 16) |
                        (static_cast<uint32_t>(_data[p + 3]) << 24);
        std::memcpy(&out[i], &bits, sizeof(float));
    }
    if (ok) *ok = true;
    return out;
}

bool BinaryReader::readFileBytes(const std::string& path, std::vector<uint8_t>& out) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) {
        return false;
    }
    if (std::fseek(f, 0, SEEK_END) != 0) {
        std::fclose(f);
        return false;
    }
    long sz = std::ftell(f);
    if (sz < 0) {
        std::fclose(f);
        return false;
    }
    std::rewind(f);
    out.resize(static_cast<size_t>(sz));
    if (sz > 0) {
        size_t readCount = std::fread(out.data(), 1, static_cast<size_t>(sz), f);
        if (readCount != static_cast<size_t>(sz)) {
            std::fclose(f);
            return false;
        }
    }
    std::fclose(f);
    return true;
}

bool BinaryReader::readFileSlice(const std::string& path, size_t offset, size_t size, std::vector<uint8_t>& out) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) {
        return false;
    }
    if (std::fseek(f, static_cast<long>(offset), SEEK_SET) != 0) {
        std::fclose(f);
        return false;
    }
    out.resize(size);
    if (size > 0) {
        size_t readCount = std::fread(out.data(), 1, size, f);
        if (readCount != size) {
            std::fclose(f);
            return false;
        }
    }
    std::fclose(f);
    return true;
}

} // namespace odyssey
