#include "odyssey/gff.h"
#include "odyssey/binary_reader.h"

#include <cmath>
#include <cstring>

namespace odyssey {

namespace {

class GffParserImpl {
public:
    GffParserImpl(const std::vector<uint8_t>& bytes, std::string* err)
        : _r(bytes), _bytes(bytes), _err(err) {}

    bool parse(GffStruct& outRoot, std::string* outSig) {
        if (_r.size() < 56) {
            if (_err) *_err = "GFF buffer smaller than 56-byte header";
            return false;
        }
        bool ok = false;
        std::string sig = _r.readFixedString(8, &ok);
        if (!ok || sig.size() < 8 || sig.substr(4, 4) != "V3.2") {
            if (_err) *_err = "Invalid GFF V3.2 signature: " + sig;
            return false;
        }
        if (outSig) *outSig = sig;

        _structOff     = _r.readUint32LE(&ok);
        _structCount   = _r.readUint32LE(&ok);
        _fieldOff      = _r.readUint32LE(&ok);
        _fieldCount    = _r.readUint32LE(&ok);
        _labelOff      = _r.readUint32LE(&ok);
        _labelCount    = _r.readUint32LE(&ok);
        _fieldDataOff  = _r.readUint32LE(&ok);
        _fieldDataSize = _r.readUint32LE(&ok);
        _fieldIdxOff   = _r.readUint32LE(&ok);
        _fieldIdxSize  = _r.readUint32LE(&ok);
        _listIdxOff    = _r.readUint32LE(&ok);
        _listIdxSize   = _r.readUint32LE(&ok);

        if (!ok || _structCount == 0) {
            if (_err) *_err = "Corrupt GFF header counts";
            return false;
        }

        return readStruct(0, outRoot, 0);
    }

private:
    uint32_t readU32At(size_t pos, bool& ok) const {
        if (pos + 4 > _bytes.size()) {
            ok = false;
            return 0;
        }
        return static_cast<uint32_t>(_bytes[pos]) |
               (static_cast<uint32_t>(_bytes[pos + 1]) << 8) |
               (static_cast<uint32_t>(_bytes[pos + 2]) << 16) |
               (static_cast<uint32_t>(_bytes[pos + 3]) << 24);
    }

    float readF32At(size_t pos, bool& ok) const {
        uint32_t bits = readU32At(pos, ok);
        float f = 0.0f;
        std::memcpy(&f, &bits, 4);
        return f;
    }

    bool readStruct(uint32_t structIdx, GffStruct& out, int depth) {
        if (depth > 32 || structIdx >= _structCount) {
            if (_err) *_err = "GFF struct recursion or index out of range";
            return false;
        }
        size_t sp = static_cast<size_t>(_structOff) + static_cast<size_t>(structIdx) * 12;
        bool ok = true;
        out.structType     = readU32At(sp + 0, ok);
        uint32_t dataOrOff = readU32At(sp + 4, ok);
        uint32_t numFields = readU32At(sp + 8, ok);
        if (!ok) return false;

        if (numFields == 0) {
            return true;
        } else if (numFields == 1) {
            return readFieldIntoStruct(dataOrOff, out, depth);
        } else {
            size_t idxPos = static_cast<size_t>(_fieldIdxOff) + dataOrOff;
            if (idxPos + static_cast<size_t>(numFields) * 4 > _bytes.size()) {
                if (_err) *_err = "GFF field indices out of bounds";
                return false;
            }
            for (uint32_t i = 0; i < numFields; ++i) {
                uint32_t fIdx = readU32At(idxPos + static_cast<size_t>(i) * 4, ok);
                if (!ok || !readFieldIntoStruct(fIdx, out, depth)) {
                    return false;
                }
            }
        }
        return true;
    }

    bool readFieldIntoStruct(uint32_t fieldIdx, GffStruct& parent, int depth) {
        if (fieldIdx >= _fieldCount) return false;
        size_t fp = static_cast<size_t>(_fieldOff) + static_cast<size_t>(fieldIdx) * 12;
        bool ok = true;
        uint32_t rawType   = readU32At(fp + 0, ok);
        uint32_t labelIdx  = readU32At(fp + 4, ok);
        uint32_t dataOrOff = readU32At(fp + 8, ok);
        if (!ok || labelIdx >= _labelCount) return false;

        std::string label = _r.readCStringAt(static_cast<size_t>(_labelOff) + static_cast<size_t>(labelIdx) * 16, 16, &ok);
        if (!ok) return false;

        GffField f;
        f.type = static_cast<GffFieldType>(rawType);

        switch (f.type) {
        case GffFieldType::Byte:
        case GffFieldType::Word:
        case GffFieldType::Dword:
            f.intVal = static_cast<int64_t>(dataOrOff);
            f.numVal = static_cast<double>(dataOrOff);
            break;
        case GffFieldType::Char:
            f.intVal = static_cast<int8_t>(dataOrOff & 0xFFu);
            f.numVal = static_cast<double>(f.intVal);
            break;
        case GffFieldType::Short:
            f.intVal = static_cast<int16_t>(dataOrOff & 0xFFFFu);
            f.numVal = static_cast<double>(f.intVal);
            break;
        case GffFieldType::Int:
            f.intVal = static_cast<int32_t>(dataOrOff);
            f.numVal = static_cast<double>(f.intVal);
            break;
        case GffFieldType::Float: {
            float fv = 0.0f;
            std::memcpy(&fv, &dataOrOff, 4);
            f.numVal = fv;
            break;
        }
        case GffFieldType::CExoString: {
            size_t dp = static_cast<size_t>(_fieldDataOff) + dataOrOff;
            uint32_t slen = readU32At(dp, ok);
            if (ok && dp + 4 + slen <= _bytes.size()) {
                f.strVal.assign(reinterpret_cast<const char*>(&_bytes[dp + 4]), slen);
            }
            break;
        }
        case GffFieldType::ResRef: {
            size_t dp = static_cast<size_t>(_fieldDataOff) + dataOrOff;
            if (dp < _bytes.size()) {
                uint8_t slen = _bytes[dp];
                if (dp + 1 + slen <= _bytes.size()) {
                    f.strVal = toLowerAscii(std::string(reinterpret_cast<const char*>(&_bytes[dp + 1]), slen));
                }
            }
            break;
        }
        case GffFieldType::CExoLocStr: {
            size_t dp = static_cast<size_t>(_fieldDataOff) + dataOrOff;
            /*uint32_t totalSz =*/ readU32At(dp, ok);
            f.strRef = static_cast<int32_t>(readU32At(dp + 4, ok));
            uint32_t subCount = readU32At(dp + 8, ok);
            if (ok && subCount > 0 && dp + 20 <= _bytes.size()) {
                uint32_t subLen = readU32At(dp + 16, ok);
                if (ok && dp + 20 + subLen <= _bytes.size()) {
                    f.strVal.assign(reinterpret_cast<const char*>(&_bytes[dp + 20]), subLen);
                }
            }
            break;
        }
        case GffFieldType::Vector: {
            size_t dp = static_cast<size_t>(_fieldDataOff) + dataOrOff;
            f.vecVal.x = readF32At(dp + 0, ok);
            f.vecVal.y = readF32At(dp + 4, ok);
            f.vecVal.z = readF32At(dp + 8, ok);
            break;
        }
        case GffFieldType::Struct: {
            GffStruct child;
            if (!readStruct(dataOrOff, child, depth + 1)) return false;
            f.children.push_back(std::move(child));
            break;
        }
        case GffFieldType::List: {
            size_t lp = static_cast<size_t>(_listIdxOff) + dataOrOff;
            uint32_t count = readU32At(lp, ok);
            if (!ok || lp + 4 + static_cast<size_t>(count) * 4 > _bytes.size()) return false;
            f.children.resize(count);
            for (uint32_t i = 0; i < count; ++i) {
                uint32_t sIdx = readU32At(lp + 4 + static_cast<size_t>(i) * 4, ok);
                if (!ok || !readStruct(sIdx, f.children[i], depth + 1)) return false;
            }
            break;
        }
        default:
            break;
        }

        parent.fields[std::move(label)] = std::move(f);
        return true;
    }

    BinaryReader _r;
    const std::vector<uint8_t>& _bytes;
    std::string* _err;

    uint32_t _structOff {0}, _structCount {0};
    uint32_t _fieldOff {0}, _fieldCount {0};
    uint32_t _labelOff {0}, _labelCount {0};
    uint32_t _fieldDataOff {0}, _fieldDataSize {0};
    uint32_t _fieldIdxOff {0}, _fieldIdxSize {0};
    uint32_t _listIdxOff {0}, _listIdxSize {0};
};

} // namespace

bool GffReader::load(const std::vector<uint8_t>& bytes, GffStruct& outRoot, std::string* outSignature, std::string* err) {
    GffParserImpl impl(bytes, err);
    return impl.parse(outRoot, outSignature);
}

bool GffReader::parseModuleIfo(const std::vector<uint8_t>& ifoBytes, ModuleIfoData& outIfo, std::string* err) {
    GffStruct root;
    std::string sig;
    if (!load(ifoBytes, root, &sig, err)) {
        return false;
    }
    outIfo.entryArea = toLowerAscii(root.getString("Mod_Entry_Area"));
    outIfo.entryPosition.x = root.getFloat("Mod_Entry_X", 0.0f);
    outIfo.entryPosition.y = root.getFloat("Mod_Entry_Y", 0.0f);
    outIfo.entryPosition.z = root.getFloat("Mod_Entry_Z", 0.0f);

    float dirX = root.getFloat("Mod_Entry_Dir_X", 0.0f);
    float dirY = root.getFloat("Mod_Entry_Dir_Y", 1.0f);
    outIfo.entryYawRad = std::atan2(dirY, dirX);
    return !outIfo.entryArea.empty();
}

} // namespace odyssey
