#pragma once

#include "odyssey/types.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace odyssey {

// Parses BioWare binary "2DA V2.b" tables (appearance.2da, heads.2da, placeables.2da, genericdoors.2da)
class TwoDAReader {
public:
    bool loadFromBytes(const std::vector<uint8_t>& bytes, std::string* err = nullptr);

    size_t rowCount() const { return _rowCount; }
    size_t colCount() const { return _columns.size(); }
    bool empty() const { return _rowCount == 0 || _columns.empty(); }

    std::string getString(size_t row, const std::string& colName, const std::string& defVal = "") const;
    int32_t getInt(size_t row, const std::string& colName, int32_t defVal = -1) const;
    float getFloat(size_t row, const std::string& colName, float defVal = 0.0f) const;

private:
    size_t _rowCount {0};
    std::vector<std::string> _columns;
    std::unordered_map<std::string, size_t> _colIndex;
    std::vector<std::string> _cells; // row-major: row * _columns.size() + col
};

} // namespace odyssey
