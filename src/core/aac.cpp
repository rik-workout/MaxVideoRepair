#include "aac.h"

#include <array>
#include <mutex>

#include "aac_tables.h"

namespace mr {

namespace {

// Huffman tree: child[node][bit]; a value >= 0 is the next node, a value < 0 is a leaf with index ~value.
struct HuffTree {
    std::vector<std::array<int32_t, 2>> nodes;

    void build(int count, const std::function<u32(int)>& code, const std::function<int(int)>& bits) {
        nodes.clear();
        nodes.push_back({0, 0});
        for (int i = 0; i < count; ++i) {
            int len = bits(i);
            u32 c = code(i);
            if (len <= 0) continue;
            int n = 0;
            for (int b = len - 1; b >= 0; --b) {
                int bit = (c >> b) & 1;
                if (b == 0) {
                    nodes[size_t(n)][size_t(bit)] = ~i;
                } else {
                    if (nodes[size_t(n)][size_t(bit)] == 0) {
                        nodes.push_back({0, 0});
                        nodes[size_t(n)][size_t(bit)] = int32_t(nodes.size() - 1);
                    }
                    n = nodes[size_t(n)][size_t(bit)];
                }
            }
        }
    }

    // -1: no such code (so this is not an AAC frame)
    inline int decode(BitReader& br) const {
        int n = 0;
        for (int steps = 0; steps < 24; ++steps) {
            int v = nodes[size_t(n)][size_t(br.bit())];
            if (v < 0) return ~v;
            if (v == 0) return -1;
            n = v;
        }
        return -1;
    }
};

struct BookInfo {
    int dim;
    bool isSigned;  // values are stored signed, no separate sign bits are needed
    int base;       // the radix in which an index expands into values
    std::vector<u8> nonZero;  // how many non-zero values an index has (that many sign bits)
    std::vector<u8> esc;      // for book 11: how many values equal 16 (an escape code follows them)
};

HuffTree gScale;
HuffTree gBook[11];
BookInfo gInfo[11];
std::once_flag gOnce;

void initTables() {
    gScale.build(121, [](int i) { return aactab::kScaleCode[i]; }, [](int i) { return int(aactab::kScaleBits[i]); });
    static const int kDim[11] = {4, 4, 4, 4, 2, 2, 2, 2, 2, 2, 2};
    static const bool kSigned[11] = {true, true, false, false, true, true, false, false, false, false, false};
    static const int kBase[11] = {3, 3, 3, 3, 9, 9, 8, 8, 13, 13, 17};
    for (int b = 0; b < 11; ++b) {
        const u16* codes = aactab::kCodes[b];
        const u8* bits = aactab::kBits[b];
        gBook[b].build(aactab::kSizes[b], [&](int i) { return u32(codes[i]); }, [&](int i) { return int(bits[i]); });
        BookInfo& info = gInfo[b];
        info.dim = kDim[b];
        info.isSigned = kSigned[b];
        info.base = kBase[b];
        info.nonZero.resize(size_t(aactab::kSizes[b]));
        info.esc.resize(size_t(aactab::kSizes[b]));
        for (int i = 0; i < aactab::kSizes[b]; ++i) {
            int v = i, nz = 0, esc = 0;
            for (int d = 0; d < info.dim; ++d) {
                int digit = v % info.base;
                v /= info.base;
                if (digit != 0) ++nz;
                if (b == 10 && digit == 16) ++esc;
            }
            info.nonZero[size_t(i)] = u8(nz);
            info.esc[size_t(i)] = u8(esc);
        }
    }
}

struct IcsInfo {
    int windowSeq = 0;
    int maxSfb = 0;
    int numWindowGroups = 1;
    int groupLen[8] = {1, 0, 0, 0, 0, 0, 0, 0};
    bool shortWin() const { return windowSeq == 2; }
};

bool readIcsInfo(BitReader& br, IcsInfo& ics, const AacConfig& cfg, int objectType) {
    if (br.bit()) return false;  // ics_reserved_bit
    ics.windowSeq = int(br.read(2));
    br.bit();  // window_shape
    if (ics.windowSeq == 2) {
        ics.maxSfb = int(br.read(4));
        if (ics.maxSfb > aactab::kNumSwbShort[cfg.srIndex]) return false;
        u32 grouping = br.read(7);
        ics.numWindowGroups = 1;
        ics.groupLen[0] = 1;
        for (int i = 1; i < 8; ++i) ics.groupLen[i] = 0;
        for (int i = 0; i < 7; ++i) {
            if ((grouping >> (6 - i)) & 1) {
                ++ics.groupLen[ics.numWindowGroups - 1];
            } else {
                ++ics.numWindowGroups;
                ics.groupLen[ics.numWindowGroups - 1] = 1;
            }
        }
    } else {
        ics.maxSfb = int(br.read(6));
        if (ics.maxSfb > aactab::kNumSwbLong[cfg.srIndex]) return false;
        if (br.bit()) {  // predictor_data_present
            if (objectType != 4) return false;  // LC cannot have a predictor
            return false;                        // AAC LTP does not occur in camera recordings
        }
    }
    return !br.fail;
}

// One channel (individual_channel_stream)
bool readIcs(BitReader& br, IcsInfo& ics, bool commonWindow, const AacConfig& cfg, int objectType) {
    br.read(8);  // global_gain
    if (!commonWindow && !readIcsInfo(br, ics, cfg, objectType)) return false;

    // section_data
    u8 sectCb[8][64];
    const int sectBits = ics.shortWin() ? 3 : 5;
    const int sectEsc = (1 << sectBits) - 1;
    for (int g = 0; g < ics.numWindowGroups; ++g) {
        int k = 0;
        while (k < ics.maxSfb) {
            int cb = int(br.read(4));
            if (cb == 12) return false;
            int len = 0;
            int inc;
            do {
                inc = int(br.read(sectBits));
                len += inc;
                if (br.fail) return false;
            } while (inc == sectEsc);
            if (len == 0 || k + len > ics.maxSfb) return false;
            for (int i = 0; i < len; ++i) sectCb[g][k + i] = u8(cb);
            k += len;
        }
    }

    // scale_factor_data
    bool noiseFirst = true;
    for (int g = 0; g < ics.numWindowGroups; ++g) {
        for (int sfb = 0; sfb < ics.maxSfb; ++sfb) {
            int cb = sectCb[g][sfb];
            if (cb == 0) continue;
            if (cb == 13 && noiseFirst) {
                br.skip(9);
                noiseFirst = false;
            } else {
                if (gScale.decode(br) < 0) return false;
            }
        }
    }
    if (br.fail) return false;

    // pulse_data
    if (br.bit()) {
        if (ics.shortWin()) return false;
        int n = int(br.read(2));
        int startSfb = int(br.read(6));
        if (startSfb >= aactab::kNumSwbLong[cfg.srIndex]) return false;
        br.skip(size_t(n + 1) * 9);
    }

    // tns_data
    if (br.bit()) {
        const int windows = ics.shortWin() ? 8 : 1;
        for (int w = 0; w < windows; ++w) {
            int nFilt = int(br.read(ics.shortWin() ? 1 : 2));
            if (nFilt == 0) continue;
            int coefRes = int(br.bit());
            for (int f = 0; f < nFilt; ++f) {
                br.skip(ics.shortWin() ? 4 : 6);
                int order = int(br.read(ics.shortWin() ? 3 : 5));
                if (order > (ics.shortWin() ? 7 : 20)) return false;
                if (order) {
                    br.bit();  // direction
                    int compress = int(br.bit());
                    br.skip(size_t(order) * size_t(coefRes + 3 - compress));
                }
            }
        }
    }

    // gain_control: only in the SSR profile
    if (br.bit()) return false;
    if (br.fail) return false;

    // spectral_data
    const u16* swb = ics.shortWin() ? aactab::kSwbShort[cfg.srIndex] : aactab::kSwbLong[cfg.srIndex];
    for (int g = 0; g < ics.numWindowGroups; ++g) {
        int groupLen = ics.shortWin() ? ics.groupLen[g] : 1;
        for (int sfb = 0; sfb < ics.maxSfb; ++sfb) {
            int cb = sectCb[g][sfb];
            if (cb == 0 || cb > 11) continue;
            const int width = (int(swb[sfb + 1]) - int(swb[sfb])) * groupLen;
            const BookInfo& info = gInfo[cb - 1];
            const HuffTree& tree = gBook[cb - 1];
            for (int i = 0; i < width; i += info.dim) {
                int idx = tree.decode(br);
                if (idx < 0) return false;
                if (!info.isSigned) br.skip(info.nonZero[size_t(idx)]);
                for (int e = 0; e < info.esc[size_t(idx)]; ++e) {
                    int prefix = 0;
                    while (br.bit()) {
                        if (++prefix > 8 || br.fail) return false;
                    }
                    br.skip(size_t(prefix) + 4);
                }
                if (br.fail) return false;
            }
        }
    }
    return !br.fail;
}

bool skipPce(BitReader& br) {
    br.read(4);  // element_instance_tag
    br.read(2);  // object_type
    br.read(4);  // sampling_frequency_index
    int front = int(br.read(4)), side = int(br.read(4)), back = int(br.read(4));
    int lfe = int(br.read(2)), assoc = int(br.read(3)), cc = int(br.read(4));
    if (br.bit()) br.read(4);
    if (br.bit()) br.read(4);
    if (br.bit()) br.read(3);
    br.skip(size_t(front + side + back) * 5 + size_t(lfe + assoc) * 4 + size_t(cc) * 5);
    br.align();
    int comment = int(br.read(8));
    br.skip(size_t(comment) * 8);
    return !br.fail;
}

} // namespace

bool parseAudioSpecificConfig(const u8* p, size_t n, AacConfig& out) {
    static const int kRates[13] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350};
    if (n < 2) return false;
    BitReader br(p, n);
    int aot = int(br.read(5));
    if (aot == 31) aot = 32 + int(br.read(6));
    int sf = int(br.read(4));
    if (sf == 15) return false;
    int ch = int(br.read(4));
    if (sf >= 13) return false;
    // HE-AAC also has an LC base layer, while the config names the extension: the base layer is what matters here.
    if (aot == 5 || aot == 29) {
        int ext = int(br.read(4));
        (void)ext;
        int base = int(br.read(5));
        aot = base == 31 ? 2 : base;
    }
    out.objectType = aot;
    out.srIndex = sf;
    out.sampleRate = kRates[sf];
    out.channels = ch;
    // GASpecificConfig of Main, LC and LTP starts with frameLengthFlag: 960 samples per frame instead of 1024.
    // A config cut right after the channels is still valid, so a missing flag only means the usual length.
    const bool ok = !br.fail;
    out.frameSamples = 1024;
    if (ok && (aot == 1 || aot == 2 || aot == 4)) {
        const u32 flag = br.bit();
        if (!br.fail && flag) out.frameSamples = 960;
    }
    return ok;
}

size_t aacFrameLength(const u8* p, size_t avail, const AacConfig& cfg) {
    std::call_once(gOnce, initTables);
    if (avail < 2 || cfg.srIndex < 0 || cfg.srIndex >= 13) return 0;
    BitReader br(p, std::min<size_t>(avail, 8192));

    int sce = 0, cpe = 0, lfe = 0;
    for (int guard = 0; guard < 64; ++guard) {
        int id = int(br.read(3));
        if (br.fail) return 0;
        switch (id) {
            case 0:    // SCE
            case 3: {  // LFE
                br.read(4);
                IcsInfo ics;
                if (!readIcs(br, ics, false, cfg, cfg.objectType)) return 0;
                if (id == 0) ++sce; else ++lfe;
                break;
            }
            case 1: {  // CPE
                br.read(4);
                bool common = br.bit() != 0;
                IcsInfo a, b;
                if (common) {
                    if (!readIcsInfo(br, a, cfg, cfg.objectType)) return 0;
                    b = a;
                    int ms = int(br.read(2));
                    if (ms == 3) return 0;
                    if (ms == 1) br.skip(size_t(a.numWindowGroups) * size_t(a.maxSfb));
                }
                if (!readIcs(br, a, common, cfg, cfg.objectType)) return 0;
                if (!readIcs(br, b, common, cfg, cfg.objectType)) return 0;
                ++cpe;
                break;
            }
            case 2:  // CCE: does not occur in cameras or screen recording
                return 0;
            case 4: {  // DSE
                br.read(4);
                bool alignFlag = br.bit() != 0;
                int cnt = int(br.read(8));
                if (cnt == 255) cnt += int(br.read(8));
                if (alignFlag) br.align();
                br.skip(size_t(cnt) * 8);
                break;
            }
            case 5:
                if (!skipPce(br)) return 0;
                break;
            case 6: {  // FIL
                int cnt = int(br.read(4));
                if (cnt == 15) cnt += int(br.read(8)) - 1;
                br.skip(size_t(cnt) * 8);
                break;
            }
            case 7: {  // END
                if (br.fail) return 0;
                // A frame without audio elements must not be accepted: otherwise any 0xE0 byte would pass as a frame.
                if (sce + cpe + lfe == 0) return 0;
                if (cfg.channels == 1 && !(sce == 1 && cpe == 0)) return 0;
                if (cfg.channels == 2 && !(cpe == 1 && sce == 0)) return 0;
                // The alignment bits after END cannot be checked: Apple's encoder (the sound in Camo Studio)
                // does not fill them with zeros. False matches are rejected by checking the chain of frames during the walk.
                return br.bytePos();
            }
        }
        if (br.fail) return 0;
    }
    return 0;
}

} // namespace mr
