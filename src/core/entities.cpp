#include "odyssey/entities.h"
#include "odyssey/binary_reader.h"
#include "odyssey/gff.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <unordered_set>

namespace odyssey {

namespace {

void writeU8(std::vector<uint8_t>& b, uint8_t v) {
    b.push_back(v);
}

void writeU16LE(std::vector<uint8_t>& b, uint16_t v) {
    b.push_back(static_cast<uint8_t>(v & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
}

void writeU32LE(std::vector<uint8_t>& b, uint32_t v) {
    b.push_back(static_cast<uint8_t>(v & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}

void writeI32LE(std::vector<uint8_t>& b, int32_t v) {
    writeU32LE(b, static_cast<uint32_t>(v));
}

void writeFloatLE(std::vector<uint8_t>& b, float f) {
    uint32_t bits = 0;
    std::memcpy(&bits, &f, sizeof(float));
    writeU32LE(b, bits);
}

void writeStr16(std::vector<uint8_t>& b, const std::string& s) {
    uint16_t len = static_cast<uint16_t>(s.size() > 65535u ? 65535u : s.size());
    writeU16LE(b, len);
    b.insert(b.end(), s.begin(), s.begin() + len);
}

std::string readStr16(BinaryReader& r, bool* ok) {
    uint16_t len = r.readUint16LE(ok);
    if (ok && !*ok) return {};
    if (!r.canRead(len)) {
        if (ok) *ok = false;
        return {};
    }
    std::vector<uint8_t> bytes = r.readBytes(len, ok);
    return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}

std::string sanitizeAsciiText(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(raw[i]);
        if (c == '\r') continue;
        if (c == '\n' || c == '\t') {
            out.push_back(' ');
        } else if (c == 0x91 || c == 0x92) {
            out.push_back('\''); // Windows-1252 smart apostrophe -> ASCII
        } else if (c == 0x93 || c == 0x94) {
            out.push_back('"');
        } else if (c == 0x96 || c == 0x97) {
            out.push_back('-');
        } else if (c >= 32 && c < 127) {
            out.push_back(static_cast<char>(c));
        }
    }
    return out;
}

std::string resolveLocString(const GffStruct& st, const std::string& fieldName, const TlkReader* tlk) {
    const GffField* f = st.find(fieldName);
    if (!f) return {};
    if (!f->strVal.empty()) {
        return sanitizeAsciiText(f->strVal);
    }
    if (tlk && f->strRef >= 0) {
        return sanitizeAsciiText(tlk->getString(f->strRef));
    }
    return {};
}

// Resolves appearance.2da + heads.2da + BodyVariation/TextureVar into body + optional head model/textures
bool resolveCreatureModelSpec(const ResourceManager& resMgr,
                              const TwoDAReader& app2da,
                              const TwoDAReader& heads2da,
                              int32_t appearanceRow,
                              int32_t bodyVariation,
                              int32_t textureVar,
                              EntityModelBuildSpec& outSpec) {
    outSpec = EntityModelBuildSpec{};
    if (appearanceRow < 0 || static_cast<size_t>(appearanceRow) >= app2da.rowCount()) {
        return false;
    }
    const size_t row = static_cast<size_t>(appearanceRow);
    std::string modelType = toLowerAscii(app2da.getString(row, "modeltype", "f"));
    int texIdx = (textureVar > 0) ? textureVar : 1;

    if (modelType == "b" || modelType == "p") {
        // Composite body + head appearance (modela..modelj, texa..texj, normalhead -> heads.2da)
        int varIdx = (bodyVariation >= 1 && bodyVariation <= 10) ? bodyVariation : 1;
        char colChar = static_cast<char>('a' + (varIdx - 1));
        std::string mdlCol = std::string("model") + colChar;
        std::string texCol = std::string("tex") + colChar;

        std::string bodyMdl = toLowerAscii(app2da.getString(row, mdlCol));
        std::string texPrefix = toLowerAscii(app2da.getString(row, texCol));
        if (bodyMdl.empty()) {
            bodyMdl = toLowerAscii(app2da.getString(row, "modela"));
            texPrefix = toLowerAscii(app2da.getString(row, "texa"));
        }
        if (bodyMdl.empty()) {
            bodyMdl = toLowerAscii(app2da.getString(row, "race"));
            texPrefix = toLowerAscii(app2da.getString(row, "racetex"));
        }
        if (bodyMdl.empty()) return false;
        outSpec.bodyModel = bodyMdl;

        if (!texPrefix.empty()) {
            char candidate[64];
            std::snprintf(candidate, sizeof(candidate), "%s%02d", texPrefix.c_str(), texIdx);
            std::vector<uint8_t> probe;
            if (resMgr.loadTextureBytes(candidate, probe, nullptr)) {
                outSpec.bodyTexOverride = candidate;
            } else if (resMgr.loadTextureBytes(texPrefix, probe, nullptr)) {
                outSpec.bodyTexOverride = texPrefix;
            }
        }

        int32_t headIdx = app2da.getInt(row, "normalhead", -1);
        if (headIdx < 0) {
            headIdx = app2da.getInt(row, "backuphead", -1);
        }
        if (headIdx >= 0 && static_cast<size_t>(headIdx) < heads2da.rowCount()) {
            outSpec.headModel = toLowerAscii(heads2da.getString(static_cast<size_t>(headIdx), "head"));
        }
    } else {
        // Full single-mesh creature / droid / alien (race + racetex)
        std::string raceMdl = toLowerAscii(app2da.getString(row, "race"));
        if (raceMdl.empty()) {
            raceMdl = toLowerAscii(app2da.getString(row, "modela"));
        }
        if (raceMdl.empty()) return false;
        outSpec.bodyModel = raceMdl;

        std::string raceTex = toLowerAscii(app2da.getString(row, "racetex"));
        if (!raceTex.empty()) {
            char candidate[64];
            std::snprintf(candidate, sizeof(candidate), "%s%02d", raceTex.c_str(), texIdx);
            std::vector<uint8_t> probe;
            if (resMgr.loadTextureBytes(candidate, probe, nullptr)) {
                outSpec.bodyTexOverride = candidate;
            } else if (resMgr.loadTextureBytes(raceTex, probe, nullptr)) {
                outSpec.bodyTexOverride = raceTex;
            }
        }
    }

    if (outSpec.headModel.empty() && outSpec.bodyTexOverride.empty()) {
        outSpec.cookedModelName = outSpec.bodyModel;
    } else {
        std::string key = "chr_" + outSpec.bodyModel;
        if (!outSpec.bodyTexOverride.empty() && outSpec.bodyTexOverride != outSpec.bodyModel) {
            key += "_" + outSpec.bodyTexOverride;
        }
        if (!outSpec.headModel.empty()) {
            key += "_" + outSpec.headModel;
        }
        outSpec.cookedModelName = key;
    }
    return !outSpec.bodyModel.empty();
}

} // namespace

int32_t CookedDialogue::stepPastSilentNodes(int32_t entryIdx) const {
    int32_t cur = entryIdx;
    for (int depth = 0; depth < 8; ++depth) {
        if (cur < 0 || static_cast<size_t>(cur) >= entries.size()) {
            return -1;
        }
        const auto& en = entries[static_cast<size_t>(cur)];
        if (!en.text.empty()) {
            return cur;
        }
        // Silent hub entry: advance via first silent reply that leads to another entry
        int32_t nextEn = -1;
        for (int32_t rIdx : en.replyIndices) {
            if (rIdx >= 0 && static_cast<size_t>(rIdx) < replies.size()) {
                const auto& rep = replies[static_cast<size_t>(rIdx)];
                if (rep.text.empty() && !rep.nextEntryIndices.empty()) {
                    nextEn = rep.nextEntryIndices[0];
                    break;
                }
            }
        }
        if (nextEn < 0) {
            return cur;
        }
        cur = nextEn;
    }
    return cur;
}

int32_t CookedDialogue::resolveInitialEntry() const {
    for (int32_t sIdx : startingEntries) {
        int32_t resolved = stepPastSilentNodes(sIdx);
        if (resolved >= 0 && static_cast<size_t>(resolved) < entries.size() &&
            !entries[static_cast<size_t>(resolved)].text.empty()) {
            return resolved;
        }
    }
    for (size_t i = 0; i < entries.size(); ++i) {
        if (!entries[i].text.empty()) {
            return static_cast<int32_t>(i);
        }
    }
    return -1;
}

const CookedDialogue* CookedModuleEntities::findDialogue(const std::string& dlgResRef) const {
    std::string lower = toLowerAscii(dlgResRef);
    for (const auto& d : dialogues) {
        if (d.resRef == lower) return &d;
    }
    return nullptr;
}

bool EntityIO::parseDlgBytes(const std::string& resRef,
                             const std::vector<uint8_t>& dlgBytes,
                             const TlkReader* tlk,
                             CookedDialogue& outDlg,
                             std::string* err) {
    outDlg = CookedDialogue{};
    outDlg.resRef = toLowerAscii(resRef);

    GffStruct root;
    if (!GffReader::load(dlgBytes, root, nullptr, err)) {
        return false;
    }

    if (const GffField* startList = root.find("StartingList")) {
        for (const auto& st : startList->children) {
            int32_t idx = st.getInt("Index", -1);
            if (idx >= 0) {
                outDlg.startingEntries.push_back(idx);
            }
        }
    }

    if (const GffField* entryList = root.find("EntryList")) {
        outDlg.entries.reserve(entryList->children.size());
        for (const auto& en : entryList->children) {
            CookedDlgEntry ce;
            ce.speaker = toLowerAscii(en.getString("Speaker"));
            ce.text = resolveLocString(en, "Text", tlk);
            ce.voResRef = toLowerAscii(en.getString("VO_ResRef"));
            if (ce.voResRef.empty()) {
                ce.voResRef = toLowerAscii(en.getString("Sound"));
            }
            if (const GffField* rl = en.find("RepliesList")) {
                for (const auto& rlink : rl->children) {
                    int32_t ridx = rlink.getInt("Index", -1);
                    if (ridx >= 0) ce.replyIndices.push_back(ridx);
                }
            }
            outDlg.entries.push_back(std::move(ce));
        }
    }

    if (const GffField* replyList = root.find("ReplyList")) {
        outDlg.replies.reserve(replyList->children.size());
        for (const auto& rp : replyList->children) {
            CookedDlgReply cr;
            cr.text = resolveLocString(rp, "Text", tlk);
            if (const GffField* el = rp.find("EntriesList")) {
                for (const auto& elink : el->children) {
                    int32_t eidx = elink.getInt("Index", -1);
                    if (eidx >= 0) cr.nextEntryIndices.push_back(eidx);
                }
            }
            outDlg.replies.push_back(std::move(cr));
        }
    }

    return !outDlg.entries.empty();
}

bool EntityIO::extractModuleEntities(const ResourceManager& resMgr,
                                     const std::string& areaResRef,
                                     const TwoDAReader& appearance2da,
                                     const TwoDAReader& heads2da,
                                     const TwoDAReader& placeables2da,
                                     const TwoDAReader& genericDoors2da,
                                     const TlkReader* tlk,
                                     CookedModuleEntities& outPack,
                                     std::vector<EntityModelBuildSpec>& outModelSpecs,
                                     std::string* err) {
    outPack = CookedModuleEntities{};
    outModelSpecs.clear();

    std::vector<uint8_t> gitBytes;
    if (!resMgr.loadResource({toLowerAscii(areaResRef), ResType::Git}, gitBytes, err)) {
        return false;
    }

    GffStruct gitRoot;
    if (!GffReader::load(gitBytes, gitRoot, nullptr, err)) {
        return false;
    }

    std::unordered_set<std::string> registeredModels;
    std::unordered_set<std::string> loadedDialogues;

    auto registerSpec = [&](const EntityModelBuildSpec& spec) {
        if (spec.cookedModelName.empty() || spec.bodyModel.empty()) return;
        if (registeredModels.insert(spec.cookedModelName).second) {
            outModelSpecs.push_back(spec);
        }
    };

    auto registerSimpleModel = [&](const std::string& mdlName) {
        std::string low = toLowerAscii(mdlName);
        if (low.empty() || low == "plc_invis") return;
        EntityModelBuildSpec spec;
        spec.cookedModelName = low;
        spec.bodyModel = low;
        registerSpec(spec);
    };

    auto extractDialogueIfNeeded = [&](const std::string& dlgName) {
        std::string low = toLowerAscii(dlgName);
        if (low.empty() || !loadedDialogues.insert(low).second) return;
        std::vector<uint8_t> dlgBytes;
        if (resMgr.loadResource({low, ResType::Dlg}, dlgBytes, nullptr)) {
            CookedDialogue cd;
            if (parseDlgBytes(low, dlgBytes, tlk, cd, nullptr)) {
                outPack.dialogues.push_back(std::move(cd));
            }
        }
    };

    // 1. Doors (Door List + .utd + genericdoors.2da)
    if (const GffField* doorList = gitRoot.find("Door List")) {
        for (const auto& di : doorList->children) {
            CookedEntity ent;
            ent.kind = EntityKind::Door;
            ent.position = {di.getFloat("X"), di.getFloat("Y"), di.getFloat("Z")};
            ent.yawRad = di.getFloat("Bearing", 0.0f);
            ent.tag = toLowerAscii(di.getString("Tag"));
            ent.linkedToModule = toLowerAscii(di.getString("LinkedToModule"));
            ent.linkedToTag = toLowerAscii(di.getString("LinkedTo"));

            std::string tmpl = toLowerAscii(di.getString("TemplateResRef"));
            std::vector<uint8_t> utdBytes;
            if (!tmpl.empty() && resMgr.loadResource({tmpl, ResType::Utd}, utdBytes, nullptr)) {
                GffStruct utd;
                if (GffReader::load(utdBytes, utd)) {
                    if (ent.tag.empty()) ent.tag = toLowerAscii(utd.getString("Tag"));
                    ent.name = resolveLocString(utd, "LocName", tlk);
                    ent.conversation = toLowerAscii(utd.getString("Conversation"));
                    int32_t animState = utd.getInt("AnimationState", 0);
                    if (animState == 1 || animState == 2) ent.flags |= EntityFlags::InitiallyOpen;
                    if (utd.getInt("Locked", 0) != 0) ent.flags |= EntityFlags::Locked;

                    int32_t genType = utd.getInt("GenericType", -1);
                    if (genType >= 0 && static_cast<size_t>(genType) < genericDoors2da.rowCount()) {
                        ent.modelName = toLowerAscii(genericDoors2da.getString(static_cast<size_t>(genType), "modelname"));
                        if (ent.name.empty() && tlk) {
                            int32_t sr = genericDoors2da.getInt(static_cast<size_t>(genType), "strref", -1);
                            if (sr >= 0) ent.name = sanitizeAsciiText(tlk->getString(sr));
                        }
                    }
                }
            }
            if (ent.name.empty()) ent.name = ent.linkedToModule.empty() ? "Blast Door" : ("Exit to " + ent.linkedToModule);
            if (!ent.modelName.empty()) {
                registerSimpleModel(ent.modelName);
                extractDialogueIfNeeded(ent.conversation);
                outPack.entities.push_back(std::move(ent));
            }
        }
    }

    // 2. Placeables (Placeable List + .utp + placeables.2da)
    if (const GffField* plcList = gitRoot.find("Placeable List")) {
        for (const auto& pi : plcList->children) {
            CookedEntity ent;
            ent.kind = EntityKind::Placeable;
            ent.position = {pi.getFloat("X"), pi.getFloat("Y"), pi.getFloat("Z")};
            ent.yawRad = pi.getFloat("Bearing", 0.0f);

            std::string tmpl = toLowerAscii(pi.getString("TemplateResRef"));
            std::vector<uint8_t> utpBytes;
            if (!tmpl.empty() && resMgr.loadResource({tmpl, ResType::Utp}, utpBytes, nullptr)) {
                GffStruct utp;
                if (GffReader::load(utpBytes, utp)) {
                    ent.tag = toLowerAscii(utp.getString("Tag"));
                    ent.name = resolveLocString(utp, "LocName", tlk);
                    ent.conversation = toLowerAscii(utp.getString("Conversation"));
                    if (utp.getInt("HasInventory", 0) != 0) ent.flags |= EntityFlags::HasInventory;

                    int32_t appIdx = utp.getInt("Appearance", -1);
                    if (appIdx >= 0 && static_cast<size_t>(appIdx) < placeables2da.rowCount()) {
                        ent.modelName = toLowerAscii(placeables2da.getString(static_cast<size_t>(appIdx), "modelname"));
                        if (ent.name.empty() && tlk) {
                            int32_t sr = placeables2da.getInt(static_cast<size_t>(appIdx), "strref", -1);
                            if (sr >= 0) ent.name = sanitizeAsciiText(tlk->getString(sr));
                        }
                    }
                }
            }
            if (ent.modelName.empty() || ent.modelName == "plc_invis") {
                continue;
            }
            if (ent.name.empty()) ent.name = !ent.tag.empty() ? ent.tag : "Object";
            registerSimpleModel(ent.modelName);
            extractDialogueIfNeeded(ent.conversation);
            outPack.entities.push_back(std::move(ent));
        }
    }

    // 3. Creatures / NPCs (Creature List + .utc + appearance.2da + heads.2da)
    if (const GffField* creList = gitRoot.find("Creature List")) {
        for (const auto& ci : creList->children) {
            CookedEntity ent;
            ent.kind = EntityKind::Creature;
            ent.position = {ci.getFloat("XPosition"), ci.getFloat("YPosition"), ci.getFloat("ZPosition")};
            float fx = ci.getFloat("XOrientation", 0.0f);
            float fy = ci.getFloat("YOrientation", 1.0f);
            // Model forward in KotOR MDLs is +Y; rotating (0, +1) by yaw around +Z gives (-sin(yaw), cos(yaw))
            ent.yawRad = std::atan2(-fx, fy);

            std::string tmpl = toLowerAscii(ci.getString("TemplateResRef"));
            std::vector<uint8_t> utcBytes;
            if (!tmpl.empty() && resMgr.loadResource({tmpl, ResType::Utc}, utcBytes, nullptr)) {
                GffStruct utc;
                if (GffReader::load(utcBytes, utc)) {
                    ent.tag = toLowerAscii(utc.getString("Tag"));
                    std::string first = resolveLocString(utc, "FirstName", tlk);
                    std::string last  = resolveLocString(utc, "LastName", tlk);
                    ent.name = first;
                    if (!last.empty()) {
                        if (!ent.name.empty()) ent.name += " ";
                        ent.name += last;
                    }
                    ent.conversation = toLowerAscii(utc.getString("Conversation"));
                    if (utc.getInt("FactionID", 0) == 1) {
                        ent.flags |= EntityFlags::Hostile;
                    }

                    int32_t appRow = utc.getInt("Appearance_Type", -1);
                    int32_t bodyVar = utc.getInt("BodyVariation", 1);
                    int32_t texVar  = utc.getInt("TextureVar", 1);
                    EntityModelBuildSpec spec;
                    if (resolveCreatureModelSpec(resMgr, appearance2da, heads2da, appRow, bodyVar, texVar, spec)) {
                        ent.modelName = spec.cookedModelName;
                        registerSpec(spec);
                    }
                    if (ent.name.empty() && tlk && appRow >= 0 && static_cast<size_t>(appRow) < appearance2da.rowCount()) {
                        int32_t sr = appearance2da.getInt(static_cast<size_t>(appRow), "string_ref", -1);
                        if (sr >= 0) ent.name = sanitizeAsciiText(tlk->getString(sr));
                    }
                }
            }
            if (ent.modelName.empty()) continue;
            if (ent.name.empty()) ent.name = !ent.tag.empty() ? ent.tag : "Character";
            extractDialogueIfNeeded(ent.conversation);
            outPack.entities.push_back(std::move(ent));
        }
    }

    // 4. Waypoints (WaypointList — used for LinkedTo door transitions between modules)
    if (const GffField* wpList = gitRoot.find("WaypointList")) {
        for (const auto& wi : wpList->children) {
            CookedEntity ent;
            ent.kind = EntityKind::Waypoint;
            ent.tag = toLowerAscii(wi.getString("Tag"));
            ent.name = resolveLocString(wi, "LocalizedName", tlk);
            ent.position = {wi.getFloat("XPosition"), wi.getFloat("YPosition"), wi.getFloat("ZPosition")};
            float fx = wi.getFloat("XOrientation", 0.0f);
            float fy = wi.getFloat("YOrientation", 1.0f);
            ent.yawRad = std::atan2(-fx, fy);
            if (!ent.tag.empty()) {
                outPack.entities.push_back(std::move(ent));
            }
        }
    }

    return true;
}

bool EntityIO::serializeK3DE(const CookedModuleEntities& pack, std::vector<uint8_t>& outBytes) {
    outBytes.clear();
    outBytes.reserve(64 + pack.entities.size() * 96 + pack.dialogues.size() * 512);

    outBytes.push_back('K'); outBytes.push_back('3'); outBytes.push_back('D'); outBytes.push_back('E');
    writeU16LE(outBytes, 1); // version 1
    writeU16LE(outBytes, 0); // reserved
    writeU32LE(outBytes, static_cast<uint32_t>(pack.entities.size()));
    writeU32LE(outBytes, static_cast<uint32_t>(pack.dialogues.size()));

    for (const auto& e : pack.entities) {
        writeU8(outBytes, static_cast<uint8_t>(e.kind));
        writeU8(outBytes, e.flags);
        writeStr16(outBytes, e.tag);
        writeStr16(outBytes, e.name);
        writeStr16(outBytes, e.modelName);
        writeStr16(outBytes, e.conversation);
        writeStr16(outBytes, e.linkedToModule);
        writeStr16(outBytes, e.linkedToTag);
        writeFloatLE(outBytes, e.position.x);
        writeFloatLE(outBytes, e.position.y);
        writeFloatLE(outBytes, e.position.z);
        writeFloatLE(outBytes, e.yawRad);
    }

    for (const auto& d : pack.dialogues) {
        writeStr16(outBytes, d.resRef);
        writeU32LE(outBytes, static_cast<uint32_t>(d.startingEntries.size()));
        for (int32_t s : d.startingEntries) writeI32LE(outBytes, s);

        writeU32LE(outBytes, static_cast<uint32_t>(d.entries.size()));
        for (const auto& en : d.entries) {
            writeStr16(outBytes, en.speaker);
            writeStr16(outBytes, en.text);
            writeStr16(outBytes, en.voResRef);
            writeU32LE(outBytes, static_cast<uint32_t>(en.replyIndices.size()));
            for (int32_t ri : en.replyIndices) writeI32LE(outBytes, ri);
        }

        writeU32LE(outBytes, static_cast<uint32_t>(d.replies.size()));
        for (const auto& rp : d.replies) {
            writeStr16(outBytes, rp.text);
            writeU32LE(outBytes, static_cast<uint32_t>(rp.nextEntryIndices.size()));
            for (int32_t ei : rp.nextEntryIndices) writeI32LE(outBytes, ei);
        }
    }
    return true;
}

bool EntityIO::deserializeK3DE(const std::vector<uint8_t>& bytes, CookedModuleEntities& outPack, std::string* err) {
    outPack = CookedModuleEntities{};
    if (bytes.size() < 16) {
        if (err) *err = "K3DE buffer too small";
        return false;
    }

    BinaryReader r(bytes);
    bool ok = false;
    std::string magic = r.readFixedString(4, &ok);
    uint16_t ver = r.readUint16LE(&ok);
    /*uint16_t pad =*/ r.readUint16LE(&ok);
    uint32_t numEnt = r.readUint32LE(&ok);
    uint32_t numDlg = r.readUint32LE(&ok);

    if (!ok || magic != "K3DE" || ver != 1 || numEnt > 16384u || numDlg > 4096u) {
        if (err) *err = "Invalid K3DE header";
        return false;
    }

    outPack.entities.resize(numEnt);
    for (uint32_t i = 0; i < numEnt; ++i) {
        CookedEntity& e = outPack.entities[i];
        e.kind           = static_cast<EntityKind>(r.readUint8(&ok));
        e.flags          = r.readUint8(&ok);
        e.tag            = readStr16(r, &ok);
        e.name           = readStr16(r, &ok);
        e.modelName      = readStr16(r, &ok);
        e.conversation   = readStr16(r, &ok);
        e.linkedToModule = readStr16(r, &ok);
        e.linkedToTag    = readStr16(r, &ok);
        e.position.x     = r.readFloatLE(&ok);
        e.position.y     = r.readFloatLE(&ok);
        e.position.z     = r.readFloatLE(&ok);
        e.yawRad         = r.readFloatLE(&ok);
        if (!ok) {
            if (err) *err = "Truncated K3DE entity table";
            return false;
        }
    }

    outPack.dialogues.resize(numDlg);
    for (uint32_t i = 0; i < numDlg; ++i) {
        CookedDialogue& d = outPack.dialogues[i];
        d.resRef = readStr16(r, &ok);
        uint32_t nStart = r.readUint32LE(&ok);
        if (!ok || nStart > 4096u) return false;
        d.startingEntries.resize(nStart);
        for (uint32_t k = 0; k < nStart; ++k) d.startingEntries[k] = r.readInt32LE(&ok);

        uint32_t nEnt = r.readUint32LE(&ok);
        if (!ok || nEnt > 16384u) return false;
        d.entries.resize(nEnt);
        for (uint32_t k = 0; k < nEnt; ++k) {
            CookedDlgEntry& en = d.entries[k];
            en.speaker  = readStr16(r, &ok);
            en.text     = readStr16(r, &ok);
            en.voResRef = readStr16(r, &ok);
            uint32_t nR = r.readUint32LE(&ok);
            if (!ok || nR > 4096u) return false;
            en.replyIndices.resize(nR);
            for (uint32_t m = 0; m < nR; ++m) en.replyIndices[m] = r.readInt32LE(&ok);
        }

        uint32_t nRep = r.readUint32LE(&ok);
        if (!ok || nRep > 16384u) return false;
        d.replies.resize(nRep);
        for (uint32_t k = 0; k < nRep; ++k) {
            CookedDlgReply& rp = d.replies[k];
            rp.text = readStr16(r, &ok);
            uint32_t nE = r.readUint32LE(&ok);
            if (!ok || nE > 4096u) return false;
            rp.nextEntryIndices.resize(nE);
            for (uint32_t m = 0; m < nE; ++m) rp.nextEntryIndices[m] = r.readInt32LE(&ok);
        }
        if (!ok) {
            if (err) *err = "Truncated K3DE dialogue table";
            return false;
        }
    }
    return true;
}

bool EntityIO::saveK3DE(const std::string& path, const CookedModuleEntities& pack, std::string* err) {
    std::vector<uint8_t> bytes;
    serializeK3DE(pack, bytes);
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) {
        if (err) *err = "Failed to open K3DE for writing: " + path;
        return false;
    }
    if (!bytes.empty() && std::fwrite(bytes.data(), 1, bytes.size(), f) != bytes.size()) {
        std::fclose(f);
        if (err) *err = "Short write to K3DE: " + path;
        return false;
    }
    std::fclose(f);
    return true;
}

bool EntityIO::loadK3DE(const std::string& path, CookedModuleEntities& outPack, std::string* err) {
    std::vector<uint8_t> bytes;
    if (!BinaryReader::readFileBytes(path, bytes)) {
        if (err) *err = "Failed to open K3DE: " + path;
        return false;
    }
    return deserializeK3DE(bytes, outPack, err);
}

} // namespace odyssey
