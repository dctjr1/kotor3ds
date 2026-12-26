#include "odyssey/twoda.h"
#include "odyssey/binary_reader.h"

#include <cstdlib>
#include <cstring>

namespace odyssey {

bool TwoDAReader::loadFromBytes(const std::vector<uint8_t>& bytes, std::string* err) {
    _rowCount = 0;
    _columns.clear();
    _colIndex.clear();
    _cells.clear();

    if (bytes.size() < 16) {
        if (err) *err = "2DA buffer too small";
        return false;
    }

    if (std::memcmp(bytes.data(), "2DA V2.b", 8) != 0) {
        if (err) *err = "Unsupported 2DA header (expected '2DA V2.b')";
        return false;
    }

    size_t pos = 8;
    // Skip newline ('\n' or '\r\n')
    while (pos < bytes.size() && (bytes[pos] == '\r' || bytes[pos] == '\n')) {
        ++pos;
    }

    // Null-terminated tab-separated column header block
    size_t colEnd = pos;
    while (colEnd < bytes.size() && bytes[colEnd] != 0) {
        ++colEnd;
    }
    if (colEnd >= bytes.size()) {
        if (err) *err = "Unterminated 2DA V2.b column list";
        return false;
    }

    size_t tokStart = pos;
    for (size_t i = pos; i <= colEnd; ++i) {
        if (i == colEnd || bytes[i] == '\t') {
            if (i > tokStart) {
                std::string col = toLowerAscii(std::string(
                    reinterpret_cast<const char*>(&bytes[tokStart]), i - tokStart));
                _colIndex[col] = _columns.size();
                _columns.push_back(std::move(col));
            }
            tokStart = i + 1;
        }
    }
    pos = colEnd + 1;

    if (pos + 4 > bytes.size()) {
        if (err) *err = "Truncated 2DA V2.b row count";
        return false;
    }
    uint32_t numRows = static_cast<uint32_t>(bytes[pos]) |
                       (static_cast<uint32_t>(bytes[pos + 1]) << 8) |
                       (static_cast<uint32_t>(bytes[pos + 2]) << 16) |
                       (static_cast<uint32_t>(bytes[pos + 3]) << 24);
    pos += 4;

    // Skip numRows tab-terminated row index labels
    for (uint32_t r = 0; r < numRows; ++r) {
        while (pos < bytes.size() && bytes[pos] != '\t') {
            ++pos;
        }
        if (pos >= bytes.size()) {
            if (err) *err = "Truncated 2DA V2.b row labels";
            return false;
        }
        ++pos; // consume '\t'
    }

    const size_t numCols = _columns.size();
    const size_t numCells = static_cast<size_t>(numRows) * numCols;
    if (pos + numCells * 2 + 2 > bytes.size()) {
        if (err) *err = "Truncated 2DA V2.b cell offset table";
        return false;
    }

    const size_t offsetsBase = pos;
    pos += numCells * 2;
    uint16_t dataSize = static_cast<uint16_t>(bytes[pos]) |
                        (static_cast<uint16_t>(bytes[pos + 1]) << 8);
    pos += 2;

    const size_t poolBase = pos;
    const size_t poolAvail = bytes.size() - poolBase;
    const size_t poolLen = (dataSize <= poolAvail) ? dataSize : poolAvail;

    _rowCount = numRows;
    _cells.resize(numCells);

    for (size_t idx = 0; idx < numCells; ++idx) {
        uint16_t cellOff = static_cast<uint16_t>(bytes[offsetsBase + idx * 2]) |
                           (static_cast<uint16_t>(bytes[offsetsBase + idx * 2 + 1]) << 8);
        if (cellOff < poolLen) {
            const char* strPtr = reinterpret_cast<const char*>(&bytes[poolBase + cellOff]);
            size_t maxLen = poolLen - cellOff;
            size_t slen = 0;
            while (slen < maxLen && strPtr[slen] != '\0') {
                ++slen;
            }
            std::string val(strPtr, slen);
            if (val != "****") {
                _cells[idx] = std::move(val);
            }
        }
    }
    return true;
}

std::string TwoDAReader::getString(size_t row, const std::string& colName, const std::string& defVal) const {
    if (row >= _rowCount) return defVal;
    auto it = _colIndex.find(toLowerAscii(colName));
    if (it == _colIndex.end()) return defVal;
    const std::string& v = _cells[row * _columns.size() + it->second];
    return v.empty() ? defVal : v;
}

int32_t TwoDAReader::getInt(size_t row, const std::string& colName, int32_t defVal) const {
    std::string s = getString(row, colName);
    if (s.empty()) return defVal;
    char* endPtr = nullptr;
    long v = std::strtol(s.c_str(), &endPtr, 0);
    return (endPtr && endPtr != s.c_str()) ? static_cast<int32_t>(v) : defVal;
}

float TwoDAReader::getFloat(size_t row, const std::string& colName, float defVal) const {
    std::string s = getString(row, colName);
    if (s.empty()) return defVal;
    char* endPtr = nullptr;
    float v = std::strtof(s.c_str(), &endPtr);
    return (endPtr && endPtr != s.c_str()) ? v : defVal;
}

} // namespace odyssey
