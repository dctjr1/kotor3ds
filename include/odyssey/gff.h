#pragma once

#include "odyssey/types.h"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace odyssey {

// BioWare GFF V3.2 field types (IFO, ARE, GIT, UTC, UTD, UTP, DLG, GUI)
enum class GffFieldType : uint32_t {
    Byte        = 0,
    Char        = 1,
    Word        = 2,
    Short       = 3,
    Dword       = 4,
    Int         = 5,
    Dword64     = 6,
    Int64       = 7,
    Float       = 8,
    Double      = 9,
    CExoString  = 10,
    ResRef      = 11,
    CExoLocStr  = 12,
    Void        = 13,
    Struct      = 14,
    List        = 15,
    Orientation = 16,
    Vector      = 17,
    StrRef      = 18
};

struct GffStruct;

struct GffField {
    GffFieldType type {GffFieldType::Int};
    double numVal {0.0};
    int64_t intVal {0};
    int32_t strRef {-1};
    std::string strVal;
    Vec3 vecVal {};
    std::vector<GffStruct> children; // 1 element for Struct, N elements for List
};

struct GffStruct {
    uint32_t structType {0};
    std::unordered_map<std::string, GffField> fields;

    const GffField* find(const std::string& label) const {
        auto it = fields.find(label);
        return (it != fields.end()) ? &it->second : nullptr;
    }

    float getFloat(const std::string& label, float defVal = 0.0f) const {
        const GffField* f = find(label);
        return f ? static_cast<float>(f->numVal) : defVal;
    }

    int32_t getInt(const std::string& label, int32_t defVal = 0) const {
        const GffField* f = find(label);
        return f ? static_cast<int32_t>(f->intVal) : defVal;
    }

    std::string getString(const std::string& label, const std::string& defVal = "") const {
        const GffField* f = find(label);
        return f ? f->strVal : defVal;
    }
};

struct ModuleIfoData {
    std::string entryArea; // lowercase resRef (e.g. "m01aa")
    Vec3 entryPosition {0.0f, 0.0f, 0.0f};
    float entryYawRad {1.5707963f};
};

class GffReader {
public:
    static bool load(const std::vector<uint8_t>& bytes, GffStruct& outRoot, std::string* outSignature = nullptr, std::string* err = nullptr);
    static bool parseModuleIfo(const std::vector<uint8_t>& ifoBytes, ModuleIfoData& outIfo, std::string* err = nullptr);
};

} // namespace odyssey
