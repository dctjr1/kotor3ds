#include "odyssey/archive.h"
#include "odyssey/binary_reader.h"

#include <algorithm>
#include <cstdio>
#include <dirent.h>
#include <sys/stat.h>

namespace odyssey {

namespace {

bool fileExists(const std::string& path) {
    struct stat st {};
    return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

std::string joinPath(const std::string& a, const std::string& b) {
    if (a.empty()) return b;
    if (a.back() == '/') return a + b;
    return a + "/" + b;
}

// Case-insensitive path resolver for Linux/3DS SD cards when Windows KotOR paths use mixed case
std::string resolveCaseInsensitivePath(const std::string& root, const std::string& relPath) {
    std::string direct = joinPath(root, relPath);
    if (fileExists(direct)) {
        return direct;
    }

    std::string cur = root;
    size_t start = 0;
    while (start < relPath.size()) {
        size_t slash = relPath.find('/', start);
        std::string part = (slash == std::string::npos)
            ? relPath.substr(start)
            : relPath.substr(start, slash - start);
        start = (slash == std::string::npos) ? relPath.size() : slash + 1;
        if (part.empty()) continue;

        std::string candidate = joinPath(cur, part);
        struct stat st {};
        if (stat(candidate.c_str(), &st) == 0) {
            cur = candidate;
            continue;
        }

        // Scan directory for case-insensitive match
        DIR* dir = opendir(cur.c_str());
        if (!dir) {
            return direct;
        }
        std::string partLower = toLowerAscii(part);
        std::string matched;
        while (struct dirent* ent = readdir(dir)) {
            if (toLowerAscii(ent->d_name) == partLower) {
                matched = ent->d_name;
                break;
            }
        }
        closedir(dir);
        if (matched.empty()) {
            return direct;
        }
        cur = joinPath(cur, matched);
    }
    return cur;
}

} // namespace

// ============================================================================
// KeyBifArchive
// ============================================================================

bool KeyBifArchive::loadKeyFromFile(const std::string& keyPath, const std::string& gameRootDir, std::string* err) {
    std::vector<uint8_t> bytes;
    if (!BinaryReader::readFileBytes(keyPath, bytes)) {
        if (err) *err = "Failed to open KEY file: " + keyPath;
        return false;
    }
    return loadKeyFromMemory(bytes, gameRootDir, err);
}

bool KeyBifArchive::loadKeyFromMemory(const std::vector<uint8_t>& keyBytes, const std::string& gameRootDir, std::string* err) {
    _gameRoot = gameRootDir;
    _bifs.clear();
    _keys.clear();
    _lookup.clear();
    _bifTables.clear();
    _resolvedBifPaths.clear();

    BinaryReader r(keyBytes);
    bool ok = false;
    std::string sig = r.readFixedString(8, &ok);
    if (!ok || sig != "KEY V1  ") {
        if (err) *err = "Invalid KEY signature (expected 'KEY V1  ')";
        return false;
    }

    uint32_t numBifs  = r.readUint32LE(&ok);
    uint32_t numKeys  = r.readUint32LE(&ok);
    uint32_t offFiles = r.readUint32LE(&ok);
    uint32_t offKeys  = r.readUint32LE(&ok);
    if (!ok) {
        if (err) *err = "Truncated KEY header";
        return false;
    }

    if (!r.seek(offFiles)) {
        if (err) *err = "Invalid KEY file table offset";
        return false;
    }

    _bifs.reserve(numBifs);
    for (uint32_t i = 0; i < numBifs; ++i) {
        uint32_t fileSize = r.readUint32LE(&ok);
        uint32_t offName  = r.readUint32LE(&ok);
        uint16_t nameSize = r.readUint16LE(&ok);
        /*uint16_t drives =*/ r.readUint16LE(&ok);
        if (!ok) {
            if (err) *err = "Truncated KEY file entry";
            return false;
        }
        std::string fname = r.readCStringAt(offName, nameSize, &ok);
        for (char& c : fname) {
            if (c == '\\') c = '/';
        }
        while (!fname.empty() && fname.front() == '/') {
            fname.erase(0, 1);
        }
        _bifs.push_back(BifFileInfo{fname, fileSize});
    }

    if (!r.seek(offKeys)) {
        if (err) *err = "Invalid KEY key-table offset";
        return false;
    }

    _keys.reserve(numKeys);
    for (uint32_t i = 0; i < numKeys; ++i) {
        std::string resRef = toLowerAscii(r.readFixedString(16, &ok));
        uint16_t resType   = r.readUint16LE(&ok);
        uint32_t resId     = r.readUint32LE(&ok);
        if (!ok) {
            if (err) *err = "Truncated KEY resource entry";
            return false;
        }
        KeyEntry ke;
        ke.id = ResourceId{resRef, static_cast<ResType>(resType)};
        ke.bifIndex = resId >> 20;
        ke.resIndex = resId & 0xFFFFFu;
        _lookup[ke.id] = _keys.size();
        _keys.push_back(std::move(ke));
    }

    return true;
}

bool KeyBifArchive::contains(const ResourceId& id) const {
    return _lookup.find(id) != _lookup.end();
}

bool KeyBifArchive::ensureBifTableLoaded(uint32_t bifIdx, std::string* err) const {
    if (_bifTables.find(bifIdx) != _bifTables.end()) {
        return true;
    }
    if (bifIdx >= _bifs.size()) {
        if (err) *err = "BIF index out of range";
        return false;
    }

    std::string bifPath = resolveCaseInsensitivePath(_gameRoot, _bifs[bifIdx].relativePath);
    std::vector<uint8_t> headerBuf;
    if (!BinaryReader::readFileSlice(bifPath, 0, 20, headerBuf)) {
        if (err) *err = "Failed to open BIF archive: " + bifPath;
        return false;
    }

    BinaryReader hr(headerBuf);
    bool ok = false;
    std::string sig = hr.readFixedString(8, &ok);
    if (!ok || sig != "BIFFV1  ") {
        if (err) *err = "Invalid BIF signature in " + bifPath;
        return false;
    }
    uint32_t numVarRes   = hr.readUint32LE(&ok);
    /*uint32_t numFix =*/  hr.readUint32LE(&ok);
    uint32_t offVarTable = hr.readUint32LE(&ok);
    if (!ok) {
        if (err) *err = "Corrupt BIF header in " + bifPath;
        return false;
    }

    std::vector<uint8_t> tableBuf;
    if (!BinaryReader::readFileSlice(bifPath, offVarTable, static_cast<size_t>(numVarRes) * 16, tableBuf)) {
        if (err) *err = "Failed to read BIF resource table in " + bifPath;
        return false;
    }

    BinaryReader tr(tableBuf);
    std::vector<BifResourceSlice> slices(numVarRes);
    for (uint32_t i = 0; i < numVarRes; ++i) {
        /*uint32_t id =*/ tr.readUint32LE(&ok);
        slices[i].offset  = tr.readUint32LE(&ok);
        slices[i].size    = tr.readUint32LE(&ok);
        slices[i].resType = tr.readUint32LE(&ok);
    }

    _resolvedBifPaths[bifIdx] = std::move(bifPath);
    _bifTables[bifIdx] = std::move(slices);
    return true;
}

bool KeyBifArchive::extract(const ResourceId& id, std::vector<uint8_t>& outBytes, std::string* err) const {
    auto it = _lookup.find(id);
    if (it == _lookup.end()) {
        if (err) *err = "Resource not found in KEY: " + id.resRef;
        return false;
    }
    const KeyEntry& ke = _keys[it->second];
    if (!ensureBifTableLoaded(ke.bifIndex, err)) {
        return false;
    }
    const auto& table = _bifTables.at(ke.bifIndex);
    if (ke.resIndex >= table.size()) {
        if (err) *err = "BIF resource index out of bounds";
        return false;
    }
    const BifResourceSlice& slice = table[ke.resIndex];
    const std::string& bifPath = _resolvedBifPaths.at(ke.bifIndex);
    if (!BinaryReader::readFileSlice(bifPath, slice.offset, slice.size, outBytes)) {
        if (err) *err = "Failed reading BIF payload from " + bifPath;
        return false;
    }
    return true;
}

// ============================================================================
// RimArchive
// ============================================================================

bool RimArchive::loadFromFile(const std::string& path, std::string* err) {
    _filePath = path;
    _memData.clear();
    std::vector<uint8_t> bytes;
    if (!BinaryReader::readFileBytes(path, bytes)) {
        if (err) *err = "Failed to open RIM file: " + path;
        return false;
    }
    // Parse table, release body if backed by file
    if (!loadFromMemory(bytes, err)) {
        return false;
    }
    _filePath = path;
    _memData.clear();
    return true;
}

bool RimArchive::loadFromMemory(const std::vector<uint8_t>& bytes, std::string* err) {
    _filePath.clear();
    _memData = bytes;
    _entries.clear();
    _lookup.clear();

    BinaryReader r(bytes);
    bool ok = false;
    std::string sig = r.readFixedString(8, &ok);
    if (!ok || sig != "RIM V1.0") {
        if (err) *err = "Invalid RIM signature (expected 'RIM V1.0')";
        return false;
    }
    r.skip(4);
    uint32_t numRes = r.readUint32LE(&ok);
    uint32_t offRes = r.readUint32LE(&ok);
    if (!ok || !r.seek(offRes)) {
        if (err) *err = "Invalid RIM header";
        return false;
    }

    _entries.reserve(numRes);
    for (uint32_t i = 0; i < numRes; ++i) {
        std::string resRef = toLowerAscii(r.readFixedString(16, &ok));
        uint16_t type = r.readUint16LE(&ok);
        r.skip(6); // resId (4) + padding (2)
        uint32_t offset = r.readUint32LE(&ok);
        uint32_t size   = r.readUint32LE(&ok);
        if (!ok) {
            if (err) *err = "Truncated RIM resource entry";
            return false;
        }
        Entry e{ResourceId{resRef, static_cast<ResType>(type)}, offset, size};
        _lookup[e.id] = _entries.size();
        _entries.push_back(std::move(e));
    }
    return true;
}

bool RimArchive::contains(const ResourceId& id) const {
    return _lookup.find(id) != _lookup.end();
}

bool RimArchive::extract(const ResourceId& id, std::vector<uint8_t>& outBytes, std::string* err) const {
    auto it = _lookup.find(id);
    if (it == _lookup.end()) {
        if (err) *err = "Resource not in RIM: " + id.resRef;
        return false;
    }
    const Entry& e = _entries[it->second];
    if (!_memData.empty()) {
        if (static_cast<size_t>(e.offset) + e.size > _memData.size()) {
            if (err) *err = "RIM slice out of bounds";
            return false;
        }
        outBytes.assign(_memData.begin() + e.offset, _memData.begin() + e.offset + e.size);
        return true;
    }
    if (!BinaryReader::readFileSlice(_filePath, e.offset, e.size, outBytes)) {
        if (err) *err = "Failed reading RIM slice from " + _filePath;
        return false;
    }
    return true;
}

// ============================================================================
// ErfArchive
// ============================================================================

bool ErfArchive::loadFromFile(const std::string& path, std::string* err) {
    std::vector<uint8_t> headerBuf;
    if (!BinaryReader::readFileSlice(path, 0, 160, headerBuf)) {
        if (err) *err = "Failed to open ERF/MOD file: " + path;
        return false;
    }
    BinaryReader hr(headerBuf);
    bool ok = false;
    std::string sig = hr.readFixedString(8, &ok);
    if (!ok || (sig != "ERF V1.0" && sig != "MOD V1.0")) {
        if (err) *err = "Invalid ERF/MOD signature: " + sig;
        return false;
    }
    hr.skip(8);
    uint32_t numEntries = hr.readUint32LE(&ok);
    hr.skip(4);
    uint32_t offKeys = hr.readUint32LE(&ok);
    uint32_t offRes  = hr.readUint32LE(&ok);
    if (!ok) {
        if (err) *err = "Truncated ERF header";
        return false;
    }

    std::vector<uint8_t> keyBuf;
    std::vector<uint8_t> resBuf;
    if (!BinaryReader::readFileSlice(path, offKeys, static_cast<size_t>(numEntries) * 24, keyBuf) ||
        !BinaryReader::readFileSlice(path, offRes, static_cast<size_t>(numEntries) * 8, resBuf)) {
        if (err) *err = "Failed reading ERF index tables from " + path;
        return false;
    }

    _filePath = path;
    _memData.clear();
    _entries.clear();
    _lookup.clear();
    _entries.reserve(numEntries);

    BinaryReader kr(keyBuf);
    BinaryReader rr(resBuf);
    for (uint32_t i = 0; i < numEntries; ++i) {
        std::string resRef = toLowerAscii(kr.readFixedString(16, &ok));
        /*uint32_t resId =*/ kr.readUint32LE(&ok);
        uint16_t resType   = kr.readUint16LE(&ok);
        kr.skip(2);

        uint32_t offset = rr.readUint32LE(&ok);
        uint32_t size   = rr.readUint32LE(&ok);
        if (!ok) {
            if (err) *err = "Corrupt ERF table entry";
            return false;
        }
        Entry e{ResourceId{resRef, static_cast<ResType>(resType)}, offset, size};
        _lookup[e.id] = _entries.size();
        _entries.push_back(std::move(e));
    }
    return true;
}

bool ErfArchive::loadFromMemory(const std::vector<uint8_t>& bytes, std::string* err) {
    _filePath.clear();
    _memData = bytes;
    _entries.clear();
    _lookup.clear();

    BinaryReader r(bytes);
    bool ok = false;
    std::string sig = r.readFixedString(8, &ok);
    if (!ok || (sig != "ERF V1.0" && sig != "MOD V1.0")) {
        if (err) *err = "Invalid ERF/MOD signature";
        return false;
    }
    r.skip(8);
    uint32_t numEntries = r.readUint32LE(&ok);
    r.skip(4);
    uint32_t offKeys = r.readUint32LE(&ok);
    uint32_t offRes  = r.readUint32LE(&ok);
    if (!ok) {
        if (err) *err = "Truncated ERF header";
        return false;
    }

    std::vector<ResourceId> ids(numEntries);
    if (!r.seek(offKeys)) return false;
    for (uint32_t i = 0; i < numEntries; ++i) {
        std::string resRef = toLowerAscii(r.readFixedString(16, &ok));
        r.skip(4);
        uint16_t resType = r.readUint16LE(&ok);
        r.skip(2);
        ids[i] = ResourceId{resRef, static_cast<ResType>(resType)};
    }

    if (!r.seek(offRes)) return false;
    _entries.reserve(numEntries);
    for (uint32_t i = 0; i < numEntries; ++i) {
        uint32_t offset = r.readUint32LE(&ok);
        uint32_t size   = r.readUint32LE(&ok);
        if (!ok) return false;
        Entry e{ids[i], offset, size};
        _lookup[e.id] = _entries.size();
        _entries.push_back(std::move(e));
    }
    return true;
}

bool ErfArchive::contains(const ResourceId& id) const {
    return _lookup.find(id) != _lookup.end();
}

bool ErfArchive::extract(const ResourceId& id, std::vector<uint8_t>& outBytes, std::string* err) const {
    auto it = _lookup.find(id);
    if (it == _lookup.end()) {
        if (err) *err = "Resource not in ERF: " + id.resRef;
        return false;
    }
    const Entry& e = _entries[it->second];
    if (!_memData.empty()) {
        if (static_cast<size_t>(e.offset) + e.size > _memData.size()) {
            if (err) *err = "ERF slice out of bounds";
            return false;
        }
        outBytes.assign(_memData.begin() + e.offset, _memData.begin() + e.offset + e.size);
        return true;
    }
    if (!BinaryReader::readFileSlice(_filePath, e.offset, e.size, outBytes)) {
        if (err) *err = "Failed reading ERF slice from " + _filePath;
        return false;
    }
    return true;
}

// ============================================================================
// ResourceManager
// ============================================================================

bool ResourceManager::initGameDirectory(const std::string& gameRootDir, std::string* err) {
    _gameRoot = gameRootDir;
    _moduleRims.clear();
    _hasModuleMod = false;
    _texPacks.clear();

    std::string keyPath = resolveCaseInsensitivePath(_gameRoot, "chitin.key");
    if (!_keyBif.loadKeyFromFile(keyPath, _gameRoot, err)) {
        return false;
    }

    const char* kErfCandidates[5] = {
        "patch.erf",
        "texturepacks/swpc_tex_tpa.erf",
        "texturepacks/swpc_tex_tpb.erf",
        "texturepacks/swpc_tex_tpc.erf",
        "texturepacks/swpc_tex_gui.erf"
    };
    for (const char* rel : kErfCandidates) {
        std::string tpPath = resolveCaseInsensitivePath(_gameRoot, rel);
        if (fileExists(tpPath)) {
            ErfArchive erf;
            if (erf.loadFromFile(tpPath)) {
                _texPacks.push_back(std::move(erf));
            }
        }
    }
    return true;
}

bool ResourceManager::mountModule(const std::string& moduleName, std::string* err) {
    _moduleRims.clear();
    _hasModuleMod = false;

    std::string lowerMod = toLowerAscii(moduleName);
    std::string modPath = resolveCaseInsensitivePath(_gameRoot, "modules/" + lowerMod + ".mod");
    if (fileExists(modPath)) {
        if (!_moduleMod.loadFromFile(modPath, err)) {
            return false;
        }
        _hasModuleMod = true;
    }

    const std::string rimCandidates[2] = {
        "modules/" + lowerMod + ".rim",
        "modules/" + lowerMod + "_s.rim"
    };
    for (const auto& rel : rimCandidates) {
        std::string p = resolveCaseInsensitivePath(_gameRoot, rel);
        if (fileExists(p)) {
            RimArchive rim;
            if (!rim.loadFromFile(p, err)) {
                return false;
            }
            _moduleRims.push_back(std::move(rim));
        }
    }

    if (!_hasModuleMod && _moduleRims.empty()) {
        if (err) *err = "No .mod or .rim archives found for module: " + moduleName;
        return false;
    }
    return true;
}

bool ResourceManager::hasResource(const ResourceId& id) const {
    std::string ovrRel = std::string("Override/") + id.resRef + "." + resTypeToExt(id.type);
    if (fileExists(resolveCaseInsensitivePath(_gameRoot, ovrRel))) {
        return true;
    }
    if (_hasModuleMod && _moduleMod.contains(id)) {
        return true;
    }
    for (const auto& rim : _moduleRims) {
        if (rim.contains(id)) return true;
    }
    for (const auto& tp : _texPacks) {
        if (tp.contains(id)) return true;
    }
    return _keyBif.contains(id);
}

bool ResourceManager::loadResource(const ResourceId& id, std::vector<uint8_t>& outBytes, std::string* err) const {
    ResourceId norm{toLowerAscii(id.resRef), id.type};

    // 1. Override folder
    std::string ovrPath = resolveCaseInsensitivePath(
        _gameRoot, std::string("Override/") + norm.resRef + "." + resTypeToExt(norm.type));
    if (fileExists(ovrPath)) {
        return BinaryReader::readFileBytes(ovrPath, outBytes);
    }

    // 2. Active .mod
    if (_hasModuleMod && _moduleMod.contains(norm)) {
        return _moduleMod.extract(norm, outBytes, err);
    }

    // 3. Active .rim + _s.rim
    for (const auto& rim : _moduleRims) {
        if (rim.contains(norm)) {
            return rim.extract(norm, outBytes, err);
        }
    }

    // 4. Texture packs (tpa -> tpb -> tpc -> gui)
    for (const auto& tp : _texPacks) {
        if (tp.contains(norm)) {
            return tp.extract(norm, outBytes, err);
        }
    }

    // 5. Global chitin.key + data/*.bif
    return _keyBif.extract(norm, outBytes, err);
}

bool ResourceManager::loadTextureBytes(const std::string& resRef, std::vector<uint8_t>& outBytes, ResType* outType, std::string* err) const {
    std::string lower = toLowerAscii(resRef);
    ResourceId tpcId{lower, ResType::Tpc};
    if (hasResource(tpcId) && loadResource(tpcId, outBytes, err)) {
        if (outType) *outType = ResType::Tpc;
        return true;
    }
    ResourceId tgaId{lower, ResType::Tga};
    if (hasResource(tgaId) && loadResource(tgaId, outBytes, err)) {
        if (outType) *outType = ResType::Tga;
        return true;
    }
    if (err) *err = "Texture resource not found (TPC/TGA): " + lower;
    return false;
}

std::vector<std::string> ResourceManager::listAvailableModules() const {
    std::vector<std::string> mods;
    std::string modDir = resolveCaseInsensitivePath(_gameRoot, "modules");
    DIR* dir = opendir(modDir.c_str());
    if (!dir) return mods;

    while (struct dirent* ent = readdir(dir)) {
        std::string name = toLowerAscii(ent->d_name);
        if (name.size() > 4 && name.substr(name.size() - 4) == ".rim") {
            std::string stem = name.substr(0, name.size() - 4);
            if (stem.size() > 2 && stem.substr(stem.size() - 2) == "_s") {
                continue;
            }
            mods.push_back(stem);
        }
    }
    closedir(dir);
    std::sort(mods.begin(), mods.end());
    mods.erase(std::unique(mods.begin(), mods.end()), mods.end());
    return mods;
}

} // namespace odyssey
