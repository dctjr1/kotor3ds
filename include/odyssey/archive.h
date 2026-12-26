#pragma once

#include "odyssey/types.h"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace odyssey {

// KEY V1 + BIFFV1 container (chitin.key + data/*.bif)
class KeyBifArchive {
public:
    struct BifFileInfo {
        std::string relativePath; // normalized with '/'
        uint32_t fileSize {0};
    };

    struct KeyEntry {
        ResourceId id;
        uint32_t bifIndex {0};
        uint32_t resIndex {0};
    };

    struct BifResourceSlice {
        uint32_t offset {0};
        uint32_t size {0};
        uint32_t resType {0};
    };

    bool loadKeyFromMemory(const std::vector<uint8_t>& keyBytes, const std::string& gameRootDir, std::string* err = nullptr);
    bool loadKeyFromFile(const std::string& keyPath, const std::string& gameRootDir, std::string* err = nullptr);

    const std::vector<BifFileInfo>& bifFiles() const { return _bifs; }
    const std::vector<KeyEntry>& keys() const { return _keys; }

    bool contains(const ResourceId& id) const;
    bool extract(const ResourceId& id, std::vector<uint8_t>& outBytes, std::string* err = nullptr) const;

private:
    bool ensureBifTableLoaded(uint32_t bifIdx, std::string* err) const;

    std::string _gameRoot;
    std::vector<BifFileInfo> _bifs;
    std::vector<KeyEntry> _keys;
    std::unordered_map<ResourceId, size_t, ResourceIdHash> _lookup;
    mutable std::unordered_map<uint32_t, std::vector<BifResourceSlice>> _bifTables;
    mutable std::unordered_map<uint32_t, std::string> _resolvedBifPaths;
};

// RIM V1.0 module archive (modules/*.rim)
class RimArchive {
public:
    struct Entry {
        ResourceId id;
        uint32_t offset {0};
        uint32_t size {0};
    };

    bool loadFromMemory(const std::vector<uint8_t>& bytes, std::string* err = nullptr);
    bool loadFromFile(const std::string& path, std::string* err = nullptr);

    const std::vector<Entry>& entries() const { return _entries; }
    bool contains(const ResourceId& id) const;
    bool extract(const ResourceId& id, std::vector<uint8_t>& outBytes, std::string* err = nullptr) const;

private:
    std::string _filePath;
    std::vector<uint8_t> _memData;
    std::vector<Entry> _entries;
    std::unordered_map<ResourceId, size_t, ResourceIdHash> _lookup;
};

// ERF V1.0 / MOD V1.0 archive (texturepacks/*.erf, modules/*.mod)
class ErfArchive {
public:
    struct Entry {
        ResourceId id;
        uint32_t offset {0};
        uint32_t size {0};
    };

    bool loadFromMemory(const std::vector<uint8_t>& bytes, std::string* err = nullptr);
    bool loadFromFile(const std::string& path, std::string* err = nullptr);

    const std::vector<Entry>& entries() const { return _entries; }
    bool contains(const ResourceId& id) const;
    bool extract(const ResourceId& id, std::vector<uint8_t>& outBytes, std::string* err = nullptr) const;

private:
    std::string _filePath;
    std::vector<uint8_t> _memData;
    std::vector<Entry> _entries;
    std::unordered_map<ResourceId, size_t, ResourceIdHash> _lookup;
};

// Unified Odyssey resource resolver following BioWare override priority:
// Override folder -> active Module (.mod / .rim / _s.rim) -> TexturePack (.erf) -> chitin.key / BIF
class ResourceManager {
public:
    bool initGameDirectory(const std::string& gameRootDir, std::string* err = nullptr);
    bool mountModule(const std::string& moduleName, std::string* err = nullptr);

    bool hasResource(const ResourceId& id) const;
    bool loadResource(const ResourceId& id, std::vector<uint8_t>& outBytes, std::string* err = nullptr) const;

    // Convenience: tries TPC first, then TGA
    bool loadTextureBytes(const std::string& resRef, std::vector<uint8_t>& outBytes, ResType* outType, std::string* err = nullptr) const;

    const KeyBifArchive& keyBif() const { return _keyBif; }
    const std::vector<RimArchive>& moduleRims() const { return _moduleRims; }
    std::vector<std::string> listAvailableModules() const;

private:
    std::string _gameRoot;
    KeyBifArchive _keyBif;
    std::vector<ErfArchive> _texPacks;
    std::vector<RimArchive> _moduleRims;
    ErfArchive _moduleMod;
    bool _hasModuleMod {false};
};

} // namespace odyssey
