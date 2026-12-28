#include "Errors.h"
#include "Psd.h"
#include "PsdInternal.h"
#include "Text.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>

namespace Psd {
namespace {

using namespace Internal;

bool isPsbLongKey(uint32_t key) {
    switch (key) {
    case fourCC("LMsk"):
    case fourCC("Lr16"):
    case fourCC("Lr32"):
    case fourCC("Layr"):
    case fourCC("Mt16"):
    case fourCC("Mt32"):
    case fourCC("Mtrn"):
    case fourCC("Alph"):
    case fourCC("FMsk"):
    case fourCC("lnk2"):
    case fourCC("FEid"):
    case fourCC("FXid"):
    case fourCC("PxSD"):
        return true;
    default:
        return false;
    }
}

bool isTagSignature(const uint8_t *p, uint64_t pos, uint64_t end) {
    if (pos + 4 > end) return false;
    return std::memcmp(p + pos, "8BIM", 4) == 0 || std::memcmp(p + pos, "8B64", 4) == 0;
}

uint64_t nextBlockPos(const uint8_t *p, uint64_t body, uint64_t size, uint64_t end, bool document) {
    const uint64_t exact = body + size;
    const uint64_t pad2 = body + ((size + 1) & ~1ULL);
    const uint64_t pad4 = body + ((size + 3) & ~3ULL);
    if (document) {
        if (pad4 <= end && (pad4 == end || isTagSignature(p, pad4, end))) return pad4;
        if (pad2 <= end && (pad2 == end || isTagSignature(p, pad2, end))) return pad2;
        return std::min(exact, end);
    }
    if (exact <= end && (exact == end || isTagSignature(p, exact, end))) return exact;
    if (pad2 <= end && (pad2 == end || isTagSignature(p, pad2, end))) return pad2;
    if (pad4 <= end && (pad4 == end || isTagSignature(p, pad4, end))) return pad4;
    return std::min(pad2, end);
}

double beDouble(const uint8_t *p) {
    const uint64_t bits = Endian::be64(p);
    double v = 0.0;
    std::memcpy(&v, &bits, 8);
    return v;
}

wxString decodeUtf16Be(const uint8_t *p, uint64_t units) {
    // Trim trailing NULs that some writers include inside `luni`.
    while (units > 0 && Endian::be16(p + (units - 1) * 2) == 0) --units;
    wxString out;
    out.reserve(size_t(units));
    for (uint64_t i = 0; i < units; ++i) {
        const uint16_t u = Endian::be16(p + i * 2);
        if (u >= 0xD800 && u <= 0xDBFF && i + 1 < units) {
            const uint16_t lo = Endian::be16(p + (i + 1) * 2);
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                const uint32_t cp = 0x10000u + ((uint32_t(u - 0xD800) << 10) | uint32_t(lo - 0xDC00));
                out += wxUniChar(cp);
                ++i;
                continue;
            }
        }
        out += wxUniChar(u);
    }
    return out;
}

// ---- Minimal Photoshop Descriptor reader (for `SoCo` fill color and `lfx2`/`lmfx` active check)

struct DescReader {
    const uint8_t *p = nullptr;
    uint64_t pos = 0, end = 0;

    bool has(uint64_t n) const { return pos <= end && n <= end - pos; }
    bool u8(uint8_t &v) {
        if (!has(1)) return false;
        v = p[pos++];
        return true;
    }
    bool u32(uint32_t &v) {
        if (!has(4)) return false;
        v = Endian::be32(p + pos);
        pos += 4;
        return true;
    }
    bool f64(double &v) {
        if (!has(8)) return false;
        v = beDouble(p + pos);
        pos += 8;
        return true;
    }
    bool skip(uint64_t n) {
        if (!has(n)) return false;
        pos += n;
        return true;
    }
    bool unicodeString() {
        uint32_t units = 0;
        if (!u32(units)) return false;
        return skip(uint64_t(units) * 2);
    }
    bool key(std::string &out) {
        uint32_t len = 0;
        if (!u32(len)) return false;
        const uint64_t n = len == 0 ? 4 : len;
        if (!has(n)) return false;
        out.assign(reinterpret_cast<const char *>(p + pos), size_t(n));
        pos += n;
        return true;
    }

    struct Object {
        std::string classId;
        std::map<std::string, bool> bools;
        std::map<std::string, double> doubles;
        std::vector<std::pair<std::string, Object>> objects;
    };

    bool skipValue(uint32_t type, int depth);
    bool readObject(Object &obj, int depth);
};

bool DescReader::skipValue(uint32_t type, int depth) {
    if (depth > 16) return false;
    std::string tmp;
    uint32_t count = 0;
    switch (type) {
    case fourCC("obj "): {
        if (!u32(count) || count > 1024) return false;
        for (uint32_t i = 0; i < count; ++i) {
            uint32_t form = 0;
            if (!u32(form)) return false;
            switch (form) {
            case fourCC("prop"):
                if (!unicodeString() || !key(tmp) || !key(tmp)) return false;
                break;
            case fourCC("Clss"):
                if (!unicodeString() || !key(tmp)) return false;
                break;
            case fourCC("Enmr"):
                if (!unicodeString() || !key(tmp) || !key(tmp) || !key(tmp)) return false;
                break;
            case fourCC("rele"):
                if (!unicodeString() || !key(tmp) || !skip(4)) return false;
                break;
            case fourCC("Idnt"):
            case fourCC("indx"):
                if (!skip(4)) return false;
                break;
            case fourCC("name"):
                if (!unicodeString()) return false;
                break;
            default:
                return false;
            }
        }
        return true;
    }
    case fourCC("Objc"):
    case fourCC("GlbO"): {
        Object ignored;
        return readObject(ignored, depth + 1);
    }
    case fourCC("VlLs"): {
        if (!u32(count) || count > 4096) return false;
        for (uint32_t i = 0; i < count; ++i) {
            uint32_t itemType = 0;
            if (!u32(itemType) || !skipValue(itemType, depth + 1)) return false;
        }
        return true;
    }
    case fourCC("doub"):
    case fourCC("comp"):
        return skip(8);
    case fourCC("UntF"):
        return skip(12);
    case fourCC("TEXT"):
        return unicodeString();
    case fourCC("enum"):
        return key(tmp) && key(tmp);
    case fourCC("long"):
        return skip(4);
    case fourCC("bool"):
        return skip(1);
    case fourCC("type"):
    case fourCC("GlbC"):
        return unicodeString() && key(tmp);
    case fourCC("alis"):
    case fourCC("tdta"):
    case fourCC("Pth "):
        return u32(count) && skip(count);
    default:
        return false;
    }
}

bool DescReader::readObject(Object &obj, int depth) {
    if (depth > 16) return false;
    if (!unicodeString() || !key(obj.classId)) return false;
    uint32_t count = 0;
    if (!u32(count) || count > 4096) return false;
    for (uint32_t i = 0; i < count; ++i) {
        std::string k;
        uint32_t type = 0;
        if (!key(k) || !u32(type)) return false;
        if (type == fourCC("bool")) {
            uint8_t b = 0;
            if (!u8(b)) return false;
            obj.bools[k] = b != 0;
        } else if (type == fourCC("doub")) {
            double v = 0;
            if (!f64(v)) return false;
            obj.doubles[k] = v;
        } else if (type == fourCC("UntF")) {
            double v = 0;
            if (!skip(4) || !f64(v)) return false;
            obj.doubles[k] = v;
        } else if (type == fourCC("Objc") || type == fourCC("GlbO")) {
            Object child;
            if (!readObject(child, depth + 1)) return false;
            obj.objects.emplace_back(k, std::move(child));
        } else if (type == fourCC("VlLs")) {
            uint32_t listCount = 0;
            if (!u32(listCount) || listCount > 4096) return false;
            for (uint32_t j = 0; j < listCount; ++j) {
                uint32_t itemType = 0;
                if (!u32(itemType)) return false;
                if (itemType == fourCC("Objc") || itemType == fourCC("GlbO")) {
                    Object child;
                    if (!readObject(child, depth + 1)) return false;
                    obj.objects.emplace_back(k, std::move(child));
                } else if (!skipValue(itemType, depth + 1)) {
                    return false;
                }
            }
        } else if (!skipValue(type, depth + 1)) {
            return false;
        }
    }
    return true;
}

std::optional<SolidColor> parseSolidColor(const uint8_t *p, uint64_t body, uint64_t size) {
    if (size < 4 || Endian::be32(p + body) != 16) return std::nullopt;
    DescReader reader{p, body + 4, body + size};
    DescReader::Object root;
    if (!reader.readObject(root, 0)) return std::nullopt;
    const DescReader::Object *clr = nullptr;
    for (const auto &entry : root.objects)
        if (entry.first == "Clr ") {
            clr = &entry.second;
            break;
        }
    if (!clr) return std::nullopt;
    auto clampByte = [](double v) { return uint8_t(std::clamp<long>(std::lround(v), 0, 255)); };
    if (clr->classId == "RGBC" || (clr->doubles.count("Rd  ") && clr->doubles.count("Grn ") && clr->doubles.count("Bl  "))) {
        const auto r = clr->doubles.find("Rd  "), g = clr->doubles.find("Grn "), b = clr->doubles.find("Bl  ");
        if (r != clr->doubles.end() && g != clr->doubles.end() && b != clr->doubles.end())
            return SolidColor{clampByte(r->second), clampByte(g->second), clampByte(b->second)};
    } else if (clr->classId == "Grsc") {
        const auto k = clr->doubles.find("Gry ");
        if (k != clr->doubles.end()) {
            const uint8_t g = clampByte((100.0 - k->second) * 2.55);
            return SolidColor{g, g, g};
        }
    } else if (clr->classId == "CMYC") {
        const auto c = clr->doubles.find("Cyn "), m = clr->doubles.find("Mgnt"), y = clr->doubles.find("Ylw "), k = clr->doubles.find("Blck");
        if (c != clr->doubles.end() && m != clr->doubles.end() && y != clr->doubles.end() && k != clr->doubles.end()) {
            const double kf = 1.0 - std::clamp(k->second / 100.0, 0.0, 1.0);
            return SolidColor{clampByte((1.0 - std::clamp(c->second / 100.0, 0.0, 1.0)) * kf * 255.0),
                              clampByte((1.0 - std::clamp(m->second / 100.0, 0.0, 1.0)) * kf * 255.0),
                              clampByte((1.0 - std::clamp(y->second / 100.0, 0.0, 1.0)) * kf * 255.0)};
        }
    } else if (clr->classId == "HSBC") {
        const auto h = clr->doubles.find("H   "), s = clr->doubles.find("Strt"), v = clr->doubles.find("Brgh");
        if (h != clr->doubles.end() && s != clr->doubles.end() && v != clr->doubles.end()) {
            const double hue = std::fmod(std::fmod(h->second, 360.0) + 360.0, 360.0) / 60.0;
            const double sat = std::clamp(s->second / 100.0, 0.0, 1.0);
            const double val = std::clamp(v->second / 100.0, 0.0, 1.0);
            const int sector = int(std::floor(hue)) % 6;
            const double f = hue - std::floor(hue);
            const double p0 = val * (1.0 - sat), q0 = val * (1.0 - sat * f), t0 = val * (1.0 - sat * (1.0 - f));
            double r = val, g = t0, b = p0;
            if (sector == 1) { r = q0; g = val; b = p0; }
            else if (sector == 2) { r = p0; g = val; b = t0; }
            else if (sector == 3) { r = p0; g = q0; b = val; }
            else if (sector == 4) { r = t0; g = p0; b = val; }
            else if (sector == 5) { r = val; g = p0; b = q0; }
            return SolidColor{clampByte(r * 255.0), clampByte(g * 255.0), clampByte(b * 255.0)};
        }
    }
    return std::nullopt;
}

bool parseObjectEffectsEnabled(const uint8_t *p, uint64_t body, uint64_t size) {
    // `lfx2` / `lmfx`: 4-byte objectEffectsVersion (0) + 4-byte descriptorVersion (16) + Descriptor.
    if (size < 8) return true;
    uint64_t descStart = body + 8;
    if (Endian::be32(p + body + 4) != 16) {
        if (Endian::be32(p + body) == 16) descStart = body + 4;
        else return true;
    }
    DescReader reader{p, descStart, body + size};
    DescReader::Object root;
    if (!reader.readObject(root, 0)) return true; // Conservative: unknown structure might have active FX.
    const auto master = root.bools.find("masterFXSwitch");
    if (master != root.bools.end() && !master->second) return false;
    bool sawEffect = false;
    for (const auto &entry : root.objects) {
        const auto enab = entry.second.bools.find("enab");
        if (enab == entry.second.bools.end()) continue;
        sawEffect = true;
        const auto present = entry.second.bools.find("present");
        if (enab->second && (present == entry.second.bools.end() || present->second)) return true;
    }
    return !sawEffect && (master == root.bools.end() || master->second);
}

bool parseLegacyEffectsEnabled(const uint8_t *p, uint64_t body, uint64_t size) {
    if (size < 4) return false;
    const uint16_t count = Endian::be16(p + body + 2);
    uint64_t pos = body + 4;
    const uint64_t end = body + size;
    bool commonVisible = true;
    bool anyActive = false;
    for (uint16_t i = 0; i < count; ++i) {
        if (pos + 12 > end || std::memcmp(p + pos, "8BIM", 4) != 0) return true;
        const uint32_t key = Endian::be32(p + pos + 4);
        const uint64_t len = Endian::be32(p + pos + 8);
        pos += 12;
        if (len > end - pos) return true;
        if (key == fourCC("cmnS") && len >= 5) {
            commonVisible = p[pos + 4] != 0;
        } else if (key == fourCC("dsdw") || key == fourCC("isdw")) {
            if (len >= 40 && p[pos + 39] != 0) anyActive = true;
        } else if (key == fourCC("oglw")) {
            if (len >= 32 && p[pos + 31] != 0) anyActive = true;
        } else if (key == fourCC("iglw")) {
            if (len >= 32 && p[pos + 31] != 0) anyActive = true;
        } else if (key == fourCC("bevl")) {
            if (len >= 57 && p[pos + 56] != 0) anyActive = true;
        } else if (key == fourCC("sofi")) {
            if (len >= 19 && p[pos + 18] != 0) anyActive = true;
        }
        pos += len;
    }
    return commonVisible && anyActive;
}

const char *adjustmentLabel(uint32_t key) {
    switch (key) {
    case fourCC("levl"): return "레벨";
    case fourCC("curv"): return "곡선";
    case fourCC("expA"): return "노출";
    case fourCC("vibA"): return "활기";
    case fourCC("hue "):
    case fourCC("hue2"): return "색조/채도";
    case fourCC("blnc"): return "색상 균형";
    case fourCC("blwh"): return "흑백";
    case fourCC("phfl"): return "포토 필터";
    case fourCC("mixr"): return "채널 혼합";
    case fourCC("clrL"): return "색상 검색";
    case fourCC("nvrt"): return "반전";
    case fourCC("post"): return "포스터화";
    case fourCC("thrs"): return "한계값";
    case fourCC("grdm"): return "그라데이션 맵";
    case fourCC("selc"): return "선택 색상";
    case fourCC("brit"): return "명도/대비";
    default: return nullptr;
    }
}

struct RawLayerRecord {
    Layer layer;
    int sectionType = 0; // 0 normal, 1 open group, 2 closed group, 3 bounding divider
    bool hasLfx2 = false;
    bool legacyFx = false;
    bool vectorMaskEnabled = false;
};

struct LayerInfoSlice {
    uint64_t start = 0;
    uint64_t end = 0;
};

std::optional<LayerInfoSlice> locateLayerInfo(const Bytes &bytes, const Sections &layout) {
    const uint8_t *p = bytes.data();
    const uint64_t start = layout.layers, end = layout.layersEnd;
    if (start >= end) return std::nullopt;
    const uint64_t lenSize = layout.psb ? 8 : 4;
    if (end - start < lenSize) return std::nullopt;
    const uint64_t infoLen = layout.psb ? Endian::be64(p + start) : Endian::be32(p + start);
    const uint64_t infoStart = start + lenSize;
    if (infoLen > end - infoStart) return std::nullopt;
    const uint64_t infoEnd = infoStart + infoLen;

    // Check top-level Layer Info first when non-empty and layer count > 0.
    if (infoLen >= 2) {
        const int count = std::abs(int(int16_t(Endian::be16(p + infoStart))));
        if (count > 0) return LayerInfoSlice{infoStart, infoEnd};
    }

    // 16-bit and 32-bit documents store layer records in `Lr16` / `Lr32` (or `Layr`) tagged blocks.
    uint64_t pos = infoEnd + (infoLen % 2);
    if (pos > end) pos = infoEnd;
    if (pos + 4 <= end) {
        const uint64_t globalMaskLen = Endian::be32(p + pos);
        pos += 4;
        if (globalMaskLen > end - pos) return std::nullopt;
        pos += globalMaskLen;
    }
    while (pos + 12 <= end && isTagSignature(p, pos, end)) {
        const uint32_t key = Endian::be32(p + pos + 4);
        const uint64_t blockLenSize = (layout.psb && isPsbLongKey(key)) ? 8 : 4;
        if (end - pos < 8 + blockLenSize) break;
        const uint64_t size = blockLenSize == 8 ? Endian::be64(p + pos + 8) : Endian::be32(p + pos + 8);
        const uint64_t body = pos + 8 + blockLenSize;
        if (size > end - body) break;
        if (key == fourCC("Lr16") || key == fourCC("Lr32") || key == fourCC("Layr")) {
            if (size >= 2 && std::abs(int(int16_t(Endian::be16(p + body)))) > 0) return LayerInfoSlice{body, body + size};
        }
        pos = nextBlockPos(p, body, size, end, true);
    }
    return std::nullopt;
}

int safeExtent(int32_t start, int32_t finish) {
    const int64_t diff = int64_t(finish) - int64_t(start);
    return diff <= 0 ? 0 : int(std::min<int64_t>(diff, 300000));
}

bool parseRecords(const Bytes &bytes, const LayerInfoSlice &slice, bool psb, std::vector<RawLayerRecord> &out) {
    const uint8_t *p = bytes.data();
    const uint64_t end = slice.end;
    if (slice.end - slice.start < 2) return false;
    const int count = std::abs(int(int16_t(Endian::be16(p + slice.start))));
    if (count == 0) return true;
    uint64_t pos = slice.start + 2;
    out.clear();
    out.reserve(size_t(count));
    const uint64_t chanLenSize = psb ? 8 : 4;

    for (int i = 0; i < count; ++i) {
        if (end - pos < 18) return false;
        RawLayerRecord rec;
        const int32_t top = int32_t(Endian::be32(p + pos));
        const int32_t left = int32_t(Endian::be32(p + pos + 4));
        const int32_t bottom = int32_t(Endian::be32(p + pos + 8));
        const int32_t right = int32_t(Endian::be32(p + pos + 12));
        rec.layer.bounds = wxRect(left, top, safeExtent(left, right), safeExtent(top, bottom));
        const uint16_t numChannels = Endian::be16(p + pos + 16);
        pos += 18;
        const uint64_t chanEntrySize = 2 + chanLenSize;
        if (uint64_t(numChannels) * chanEntrySize > end - pos) return false;
        bool hasRealMaskChannel = false;
        bool hasUserMaskChannel = false;
        rec.layer.channels.reserve(numChannels);
        for (uint16_t c = 0; c < numChannels; ++c) {
            ChannelSlice ch;
            ch.id = int16_t(Endian::be16(p + pos));
            ch.length = psb ? Endian::be64(p + pos + 2) : Endian::be32(p + pos + 2);
            if (ch.id == -2) hasUserMaskChannel = true;
            if (ch.id == -3) hasRealMaskChannel = true;
            rec.layer.channels.push_back(ch);
            pos += chanEntrySize;
        }

        // Blend mode signature (4), blend mode key (4), opacity (1), clipping (1), flags (1), filler (1), extraSize (4).
        if (end - pos < 16) return false;
        if (std::memcmp(p + pos, "8BIM", 4) != 0) return false;
        rec.layer.blend = Endian::be32(p + pos + 4);
        rec.layer.opacity = p[pos + 8];
        rec.layer.clipped = p[pos + 9] != 0;
        const uint8_t flags = p[pos + 10];
        rec.layer.hidden = (flags & 0x02) != 0;
        const uint64_t extraSize = Endian::be32(p + pos + 12);
        pos += 16;
        if (extraSize > end - pos) return false;
        const uint64_t extraEnd = pos + extraSize;

        if (extraSize > 0) {
            uint64_t epos = pos;
            // 1. Layer mask / adjustment layer data.
            if (extraEnd - epos < 4) return false;
            const uint64_t maskSize = Endian::be32(p + epos);
            epos += 4;
            if (maskSize > extraEnd - epos) return false;
            if (maskSize >= 20) {
                Mask m;
                const int32_t mTop = int32_t(Endian::be32(p + epos));
                const int32_t mLeft = int32_t(Endian::be32(p + epos + 4));
                const int32_t mBottom = int32_t(Endian::be32(p + epos + 8));
                const int32_t mRight = int32_t(Endian::be32(p + epos + 12));
                m.bounds = wxRect(mLeft, mTop, safeExtent(mLeft, mRight), safeExtent(mTop, mBottom));
                m.defaultColor = p[epos + 16];
                const uint8_t mFlags = p[epos + 17];
                m.disabled = (mFlags & 0x02) != 0;
                m.invert = (mFlags & 0x04) != 0;
                m.fromOtherData = (mFlags & 0x08) != 0;
                m.hasRealMask = hasRealMaskChannel;

                uint64_t paramPos = 18;
                if (hasRealMaskChannel && maskSize >= 36) paramPos = 36;
                if ((mFlags & 0x10) && paramPos < maskSize) {
                    const uint8_t pflags = p[epos + paramPos++];
                    if ((pflags & 0x01) && paramPos + 1 <= maskSize) m.density = p[epos + paramPos++];
                    if ((pflags & 0x02) && paramPos + 8 <= maskSize) {
                        if (beDouble(p + epos + paramPos) > 0.0) m.hasFeather = true;
                        paramPos += 8;
                    }
                    if ((pflags & 0x04) && paramPos + 1 <= maskSize) ++paramPos; // vector mask density
                    if ((pflags & 0x08) && paramPos + 8 <= maskSize) {
                        if (beDouble(p + epos + paramPos) > 0.0) m.hasFeather = true;
                        paramPos += 8;
                    }
                }
                rec.layer.mask = m;
            }
            epos += maskSize;

            // 2. Layer blending ranges (Blend If).
            if (extraEnd - epos < 4) return false;
            const uint64_t rangesSize = Endian::be32(p + epos);
            epos += 4;
            if (rangesSize > extraEnd - epos) return false;
            for (uint64_t r = 0; r + 4 <= rangesSize; r += 4) {
                if (Endian::be32(p + epos + r) != 0x0000FFFFu) {
                    rec.layer.blendIf = true;
                    break;
                }
            }
            epos += rangesSize;

            // 3. Layer name (Pascal string padded to multiple of 4).
            if (epos >= extraEnd) return false;
            const uint8_t nameLen = p[epos];
            const uint64_t paddedName = ((1 + uint64_t(nameLen)) + 3) / 4 * 4;
            if (paddedName > extraEnd - epos) return false;
            rec.layer.name = Text::decodeLegacyName(std::string(reinterpret_cast<const char *>(p + epos + 1), nameLen));
            epos += paddedName;

            // 4. Additional Layer Information tagged blocks.
            while (epos + 12 <= extraEnd && isTagSignature(p, epos, extraEnd)) {
                const uint32_t key = Endian::be32(p + epos + 4);
                const uint64_t blockLenSize = (psb && isPsbLongKey(key)) ? 8 : 4;
                if (extraEnd - epos < 8 + blockLenSize) break;
                const uint64_t size = blockLenSize == 8 ? Endian::be64(p + epos + 8) : Endian::be32(p + epos + 8);
                const uint64_t body = epos + 8 + blockLenSize;
                if (size > extraEnd - body) break;

                if (key == fourCC("luni") && size >= 4) {
                    const uint32_t units = Endian::be32(p + body);
                    if (uint64_t(units) * 2 <= size - 4) rec.layer.name = decodeUtf16Be(p + body + 4, units);
                } else if ((key == fourCC("lsct") || key == fourCC("lsdk")) && size >= 4) {
                    rec.sectionType = int(Endian::be32(p + body));
                    if (size >= 12 && std::memcmp(p + body + 4, "8BIM", 4) == 0) rec.layer.blend = Endian::be32(p + body + 8);
                } else if (key == fourCC("iOpa") && size >= 1) {
                    rec.layer.fill = p[body];
                } else if (key == fourCC("knko") && size >= 1) {
                    rec.layer.knockout = p[body] != 0;
                } else if (key == fourCC("clbl") && size >= 1) {
                    rec.layer.blendClippedAsGroup = p[body] != 0;
                } else if (key == fourCC("lfx2") || key == fourCC("lmfx")) {
                    rec.hasLfx2 = true;
                    rec.layer.effects = rec.layer.effects || parseObjectEffectsEnabled(p, body, size);
                } else if (key == fourCC("lrFX")) {
                    rec.legacyFx = rec.legacyFx || parseLegacyEffectsEnabled(p, body, size);
                } else if ((key == fourCC("vmsk") || key == fourCC("vsms")) && size >= 8) {
                    const uint32_t vFlags = Endian::be32(p + body + 4);
                    if ((vFlags & 0x04) == 0) rec.vectorMaskEnabled = true;
                } else if (key == fourCC("SoCo")) {
                    rec.layer.kind = Layer::Kind::fill;
                    rec.layer.detail = K("단색 칠");
                    rec.layer.solidFill = parseSolidColor(p, body, size);
                } else if (key == fourCC("GdFl")) {
                    rec.layer.kind = Layer::Kind::fill;
                    rec.layer.detail = K("그라데이션 칠");
                } else if (key == fourCC("PtFl")) {
                    rec.layer.kind = Layer::Kind::fill;
                    rec.layer.detail = K("패턴 칠");
                } else if (const char *adj = adjustmentLabel(key)) {
                    rec.layer.kind = Layer::Kind::adjustment;
                    rec.layer.detail = K(adj);
                }
                epos = nextBlockPos(p, body, size, extraEnd, false);
            }
        }

        if (!rec.hasLfx2 && rec.legacyFx) rec.layer.effects = true;
        if (rec.vectorMaskEnabled) {
            // Photoshop renders the vector mask into channel -2 when `fromOtherData` or `hasRealMask` is set.
            const bool rasterized = hasUserMaskChannel && rec.layer.mask && (rec.layer.mask->fromOtherData || rec.layer.mask->hasRealMask);
            if (!rasterized) rec.layer.unrenderedVectorMask = true;
        }
        pos = extraEnd;
        out.push_back(std::move(rec));
    }

    // Channel image data follows all layer records in the exact same order.
    for (RawLayerRecord &rec : out) {
        for (ChannelSlice &ch : rec.layer.channels) {
            if (pos > end || ch.length > end - pos) return false;
            ch.offset = pos;
            pos += ch.length;
        }
    }
    return true;
}

} // namespace

wxString blendModeName(uint32_t blend) {
    switch (blend) {
    case Blend::passThrough: return K("통과");
    case Blend::normal: return K("표준");
    case Blend::dissolve: return K("디졸브");
    case Blend::darken: return K("어둡게 하기");
    case Blend::multiply: return K("곱하기");
    case Blend::colorBurn: return K("색상 번");
    case Blend::linearBurn: return K("선형 번");
    case Blend::darkerColor: return K("어두운 색상");
    case Blend::lighten: return K("밝게 하기");
    case Blend::screen: return K("스크린");
    case Blend::colorDodge: return K("색상 닷지");
    case Blend::linearDodge: return K("선형 닷지");
    case Blend::lighterColor: return K("밝은 색상");
    case Blend::overlay: return K("오버레이");
    case Blend::softLight: return K("소프트 라이트");
    case Blend::hardLight: return K("하드 라이트");
    case Blend::vividLight: return K("비비드 라이트");
    case Blend::linearLight: return K("리니어 라이트");
    case Blend::pinLight: return K("핀 라이트");
    case Blend::hardMix: return K("하드 혼합");
    case Blend::difference: return K("차이");
    case Blend::exclusion: return K("제외");
    case Blend::subtract: return K("빼기");
    case Blend::divide: return K("나누기");
    case Blend::hue: return K("색조");
    case Blend::saturation: return K("채도");
    case Blend::color: return K("색상");
    case Blend::luminosity: return K("광도");
    default: return {};
    }
}

bool Layer::hasUnsupported(int docMode, int docDepth) const {
    if (kind == Kind::adjustment) return true;
    if (kind == Kind::fill && !solidFill) return true;
    if (blendIf || knockout || unrenderedVectorMask) return true;
    if (mask && !mask->disabled && mask->hasFeather) return true;
    if (blend == Blend::dissolve) return true;
    const bool nonNormalBlend = (kind == Kind::group) ? (blend != Blend::passThrough && blend != Blend::normal) : (blend != Blend::normal);
    if (nonNormalBlend && (docMode == Cmyk || docDepth == 32)) return true;
    return false;
}

wxString Layer::unsupportedReason(int docMode, int docDepth) const {
    wxString out;
    auto add = [&](const wxString &s) {
        if (!out.empty()) out += ", ";
        out += s;
    };
    if (kind == Kind::adjustment) add(detail.empty() ? K("조정 레이어") : detail + K(" 조정 레이어"));
    if (kind == Kind::fill && !solidFill) add(detail.empty() ? K("칠 레이어") : detail);
    if (effects) add(K("레이어 효과"));
    if (unrenderedVectorMask) add(K("벡터 마스크"));
    if (mask && !mask->disabled && mask->hasFeather) add(K("마스크 페더"));
    if (blendIf) add(K("혼합 조건"));
    if (knockout) add(K("녹아웃"));
    if (blend == Blend::dissolve) add(K("디졸브 블렌드(근사)"));
    const bool nonNormalBlend = (kind == Kind::group) ? (blend != Blend::passThrough && blend != Blend::normal) : (blend != Blend::normal);
    if (nonNormalBlend && docMode == Cmyk) add(K("CMYK 블렌드 모드"));
    if (nonNormalBlend && docDepth == 32) add(K("32비트 블렌드 모드"));
    return out;
}

bool hasLayers(const Bytes &bytes) {
    const auto info = probe(bytes);
    if (!info || info->mode == Lab) return false;
    const auto layout = sections(bytes);
    if (!layout) return false;
    return locateLayerInfo(bytes, *layout).has_value();
}

std::optional<Document> parse(const Bytes &bytes) {
    const auto info = probe(bytes);
    if (!info || info->mode == Lab) return std::nullopt;
    if (info->depth != 1 && info->depth != 8 && info->depth != 16 && info->depth != 32) return std::nullopt;
    const auto layout = sections(bytes);
    if (!layout) return std::nullopt;

    Document doc;
    doc.info = *info;
    doc.hasRealMergedData = hasRealMergedData(bytes);
    const Bytes icc = iccProfile(bytes);
    doc.icc.assign(icc.data(), icc.data() + icc.size());
    if (info->mode == Indexed && layout->colorModeSize >= 768 && layout->colorMode + 768 <= bytes.size()) {
        doc.palette.assign(bytes.data() + layout->colorMode, bytes.data() + layout->colorMode + 768);
    }

    const auto slice = locateLayerInfo(bytes, *layout);
    if (!slice) return doc; // Valid PSD with 0 layers.

    std::vector<RawLayerRecord> records;
    if (!parseRecords(bytes, *slice, layout->psb, records)) return std::nullopt;

    // PSD stores layers bottom-to-top; build UI order (top-to-bottom) and parent links.
    std::vector<int> groupStack;
    for (int i = int(records.size()) - 1; i >= 0; --i) {
        RawLayerRecord &rec = records[size_t(i)];
        if (rec.sectionType == 1 || rec.sectionType == 2) {
            rec.layer.kind = Layer::Kind::group;
            rec.layer.initiallyOpen = rec.sectionType == 1;
            rec.layer.parent = groupStack.empty() ? -1 : groupStack.back();
            rec.layer.depth = int(groupStack.size());
            const int idx = int(doc.layers.size());
            doc.layers.push_back(std::move(rec.layer));
            groupStack.push_back(idx);
        } else if (rec.sectionType == 3) {
            if (!groupStack.empty()) groupStack.pop_back();
        } else {
            rec.layer.parent = groupStack.empty() ? -1 : groupStack.back();
            rec.layer.depth = int(groupStack.size());
            doc.layers.push_back(std::move(rec.layer));
        }
    }
    return doc;
}

std::vector<bool> Document::defaultVisibility() const {
    std::vector<bool> out(layers.size(), true);
    for (size_t i = 0; i < layers.size(); ++i) out[i] = !layers[i].hidden;
    return out;
}

std::vector<bool> Document::effectiveVisibility(const std::vector<bool> &visible) const {
    const size_t n = layers.size();
    std::vector<bool> eff(n, false);
    for (size_t i = 0; i < n; ++i) {
        if (i >= visible.size() || !visible[i]) continue;
        const int p = layers[i].parent;
        eff[i] = (p < 0) ? true : (p < int(i) && eff[size_t(p)]);
    }
    return eff;
}

std::vector<wxString> Document::pathKeys() const {
    const size_t n = layers.size();
    std::vector<wxString> keys(n);
    std::map<wxString, int> seen;
    for (size_t i = 0; i < n; ++i) {
        const int p = layers[i].parent;
        const wxString base = (p >= 0 && p < int(i)) ? (keys[size_t(p)] + "/" + layers[i].name) : layers[i].name;
        const int count = ++seen[base];
        keys[i] = count == 1 ? base : wxString::Format("%s#%d", base, count);
    }
    return keys;
}

} // namespace Psd
