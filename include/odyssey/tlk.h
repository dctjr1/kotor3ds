#pragma once

#include "odyssey/types.h"

#include <cstdint>
#include <string>
#include <vector>

namespace odyssey {

struct TlkEntry {
    std::string text;
    std::string soundResRef;
    uint32_t flags {0};
};

// Parses BioWare "TLK V3.0" string tables (dialog.tlk)
class TlkReader {
public:
    bool loadFromFile(const std::string& path, std::string* err = nullptr);
    bool loadFromBytes(const std::vector<uint8_t>& bytes, std::string* err = nullptr);

    uint32_t entryCount() const { return _entryCount; }
    std::string getString(int32_t strRef) const;
    bool getEntry(int32_t strRef, TlkEntry& outEntry) const;

private:
    std::string _filePath;
    std::vector<uint8_t> _memBytes;
    uint32_t _languageId {0};
    uint32_t _entryCount {0};
    uint32_t _stringsOffset {0};
};

} // namespace odyssey
