#include "framing.h"

namespace mr {

namespace {

constexpr u64 kMaxJpeg = 128 * 1024 * 1024;
constexpr size_t kJpegChunk = 1024 * 1024;

// CRC-16 with polynomial 0x8005: in both AC-3 and FLAC, the sum including the sum field gives zero.
struct Crc16Table {
    u16 t[256];
    constexpr Crc16Table() : t() {
        for (u32 i = 0; i < 256; ++i) {
            u32 c = i << 8;
            for (int b = 0; b < 8; ++b) c = (c & 0x8000) ? (c << 1) ^ 0x8005 : c << 1;
            t[i] = u16(c);
        }
    }
};
constexpr Crc16Table kCrc16;

u32 crc16(const u8* p, size_t n, u32 crc = 0) {
    for (size_t i = 0; i < n; ++i) crc = ((crc << 8) ^ kCrc16.t[((crc >> 8) ^ p[i]) & 0xFF]) & 0xFFFF;
    return crc;
}

u32 crc8Flac(const u8* p, size_t n) {
    u32 crc = 0;
    for (size_t i = 0; i < n; ++i) {
        crc ^= p[i];
        for (int b = 0; b < 8; ++b) crc = (crc & 0x80) ? ((crc << 1) ^ 0x07) & 0xFF : (crc << 1) & 0xFF;
    }
    return crc;
}

int log2u(u32 v) {
    int n = 0;
    while (v >>= 1) ++n;
    return n;
}

} // namespace

// --- ProRes ---

u64 proresFrameLength(const u8* p, size_t avail, int width, int height) {
    if (avail < 20 || memcmp(p + 4, "icpf", 4) != 0) return 0;
    u64 len = rd32(p);
    if (len < 28) return 0;
    const int hdr = int(rd16(p + 8));
    if (hdr < 20 || hdr > 512 || u64(hdr) + 8 > len) return 0;
    const int w = int(rd16(p + 16));
    const int h = int(rd16(p + 18));
    if (width > 0 && w != width) return 0;
    if (height > 0 && h != height) return 0;
    return len;
}

// --- DNxHD / DNxHR ---

bool dnxHeaderValid(const u8* p, size_t avail, int width, int height) {
    if (avail < 0x2C || p[0] != 0 || p[1] != 0) return false;
    const u32 offset = rd16(p + 2);
    if (p[4] == 1 || p[4] == 2) {
        if (offset != 0x280) return false;
    } else if (p[4] == 3) {
        if (offset < 0x280 || offset > 0x2170 || (offset & 3) != 0) return false;
    } else {
        return false;
    }
    const int h = int(rd16(p + 0x18));
    const int w = int(rd16(p + 0x1A));
    if (width > 0 && w != width) return false;
    // In an interlaced recording the header gives the height of one field.
    if (height > 0 && h != height && h * 2 != height) return false;
    const u32 cid = rd32(p + 0x28);
    return cid >= 1200 && cid < 1400;
}

// --- JPEG ---

u64 jpegFrameLength(FileView& f, u64 pos, u64 end, int width, int height) {
    size_t got = 0;
    const u8* d = f.at(pos, 4, &got);
    if (!d || got < 4 || d[0] != 0xFF || d[1] != 0xD8 || d[2] != 0xFF) return 0;
    u64 p = pos + 2;
    bool sawFrameHeader = false;
    const u64 limit = std::min(end, pos + kMaxJpeg);
    while (p + 2 <= limit) {
        d = f.at(p, 16, &got);
        if (!d || got < 2 || d[0] != 0xFF) return 0;
        const u8 m = d[1];
        if (m == 0xFF) {  // filler before a marker
            ++p;
            continue;
        }
        if (m == 0xD9) return sawFrameHeader ? p + 2 - pos : 0;
        if (m == 0x01 || (m >= 0xD0 && m <= 0xD7)) {
            p += 2;
            continue;
        }
        if (m < 0xC0 || got < 4) return 0;
        const u32 segLen = rd16(d + 2);
        if (segLen < 2) return 0;
        if (m == 0xC0 || m == 0xC1 || m == 0xC2) {
            if (got < 9) return 0;
            const int h = int(rd16(d + 5));
            const int w = int(rd16(d + 7));
            if (width > 0 && w != width) return 0;
            if (height > 0 && h != height && h * 2 != height) return 0;
            sawFrameHeader = true;
        }
        p += 2 + u64(segLen);
        if (m != 0xDA) continue;
        if (!sawFrameHeader) return 0;

        // Compressed data: an FF byte in it is always escaped, so the first real marker ends the segment.
        while (true) {
            if (p + 2 > limit) return 0;
            const size_t want = size_t(std::min<u64>(kJpegChunk, limit - p));
            d = f.at(p, want, &got);
            if (!d || got < 2) return 0;
            const u8* ff = static_cast<const u8*>(memchr(d, 0xFF, got - 1));
            if (!ff) {
                p += got - 1;
                continue;
            }
            p += u64(ff - d);
            const u8 next = ff[1];
            if (next == 0 || (next >= 0xD0 && next <= 0xD7)) {
                p += 2;
                continue;
            }
            if (next == 0xFF) {
                ++p;
                continue;
            }
            break;  // a marker: the end of the frame or the next pass of a progressive JPEG
        }
    }
    return 0;
}

// --- AV1 ---

bool parseObu(const u8* p, size_t avail, ObuInfo& o) {
    o = ObuInfo{};
    if (avail < 2) return false;
    const u8 h = p[0];
    if (h & 0x81) return false;              // the forbidden and the reserved bits
    if (!(h & 0x02)) return false;           // in MP4 the blocks have a size
    const int type = (h >> 3) & 15;
    const bool ext = (h & 0x04) != 0;
    switch (type) {
        case 1: case 2: case 3: case 4: case 5: case 6: case 7: case 8: case 15: break;
        default: return false;
    }
    size_t q = ext ? 2 : 1;
    u64 size = 0;
    int shift = 0;
    for (int i = 0;; ++i) {
        if (i >= 8 || q >= avail) return false;
        const u8 b = p[q++];
        size |= u64(b & 0x7F) << shift;
        shift += 7;
        if (!(b & 0x80)) break;
    }
    if (size > u64(96) * 1024 * 1024) return false;
    if (type == 2 && size != 0) return false;                   // a delimiter is empty
    if (type == 1 && (size < 3 || size > 256)) return false;    // sequence settings are small
    if ((type == 3 || type == 6 || type == 4) && size == 0) return false;
    if ((type == 3 || type == 7) && size > 64 * 1024) return false;
    if (type == 5 && size > 1024 * 1024) return false;
    o.type = type;
    o.payloadAt = q;
    o.total = q + size;
    o.plain = !ext && (type == 1 || type == 3 || type == 6);
    if (type == 3 || type == 6) {
        if (q >= avail) return false;
        o.isFrame = true;
        const u8 f = p[q];
        if (f & 0x80) {
            if (type == 6) return false;  // a block with frame data cannot be a display of a ready frame
            o.shown = true;  // shows a frame that is already decoded
        } else {
            const int frameType = (f >> 5) & 3;
            o.shown = (f & 0x10) != 0;
            o.key = frameType == 0 && o.shown;
        }
    }
    return true;
}

bool parseAv1Seq(const u8* obu, size_t n, Av1Seq& s) {
    s = Av1Seq{};
    ObuInfo o;
    if (!parseObu(obu, n, o) || o.type != 1 || o.total > n) return false;
    s.raw.assign(obu, obu + o.total);
    BitReader br(obu + o.payloadAt, size_t(o.total - o.payloadAt));
    br.read(3);
    br.bit();
    if (br.bit()) return true;  // only one frame: such a stream will not come up here
    bool decoderModel = false;
    int delayBits = 0;
    if (br.bit()) {  // timing_info
        br.skip(64);
        if (br.bit()) {
            int zeros = 0;
            while (!br.fail && !br.bit() && zeros < 32) ++zeros;
            br.skip(size_t(zeros));
        }
        decoderModel = br.bit() != 0;
        if (decoderModel) {
            delayBits = int(br.read(5)) + 1;
            br.skip(32);
            br.skip(5 + 5);
        }
    }
    const bool displayDelay = br.bit() != 0;
    const int points = int(br.read(5)) + 1;
    for (int i = 0; i < points; ++i) {
        br.skip(12);
        const int level = int(br.read(5));
        if (level > 7) br.bit();
        if (decoderModel && br.bit()) br.skip(size_t(delayBits) * 2 + 1);
        if (displayDelay && br.bit()) br.skip(4);
    }
    const int wBits = int(br.read(4)) + 1;
    const int hBits = int(br.read(4)) + 1;
    br.skip(size_t(wBits + hBits));
    if (br.bit()) {
        const int delta = int(br.read(4)) + 2;
        const int extra = int(br.read(3)) + 1;
        s.frameIdBits = delta + extra;
    }
    br.skip(3);  // 128x128, filter_intra, intra_edge
    br.skip(4);  // interintra, masked, warped, dual_filter
    const bool orderHint = br.bit() != 0;
    if (orderHint) br.skip(2);
    s.forceScreenContent = br.bit() ? 2 : int(br.bit());
    if (s.forceScreenContent > 0) {
        s.forceIntegerMv = br.bit() ? 2 : int(br.bit());
    }
    if (orderHint) s.orderHintBits = int(br.read(3)) + 1;
    if (br.fail) return false;
    s.valid = true;
    s.checkable = !decoderModel;
    return true;
}

bool readAv1FrameBits(const u8* payload, size_t n, const Av1Seq& s, Av1FrameBits& o) {
    o = Av1FrameBits{};
    if (!s.checkable || n < 2) return false;
    BitReader br(payload, std::min<size_t>(n, 32));
    if (br.bit()) return false;  // shows a ready frame: nothing to read
    const int type = int(br.read(2));
    const bool show = br.bit() != 0;
    if (!show) br.bit();
    if (!(type == 3 || (type == 0 && show))) br.bit();
    o.disableCdf = br.bit() != 0;
    const int sct = s.forceScreenContent == 2 ? int(br.bit()) : s.forceScreenContent;
    if (sct && s.forceIntegerMv == 2) br.bit();
    br.skip(size_t(s.frameIdBits));
    o.sizeOverride = type == 3 ? true : br.bit() != 0;
    if (s.orderHintBits) o.orderHint = int(br.read(s.orderHintBits));
    return !br.fail;
}

// --- VP9 ---

namespace {

bool vp9ColorConfig(BitReader& br, int profile) {
    if (profile >= 2) br.bit();
    const u32 space = br.read(3);
    if (space != 7) {
        br.bit();
        if (profile == 1 || profile == 3) {
            br.read(2);
            if (br.bit()) return false;
        }
    } else {
        if (profile != 1 && profile != 3) return false;
        if (br.bit()) return false;
    }
    return !br.fail;
}

bool vp9FrameSize(BitReader& br, const Vp9Params& params) {
    const int w = int(br.read(16)) + 1;
    const int h = int(br.read(16)) + 1;
    if (params.width > 0 && w != params.width) return false;
    if (params.height > 0 && h != params.height) return false;
    return !br.fail;
}

void vp9RenderSize(BitReader& br) {
    if (br.bit()) br.skip(32);
}

bool vp9DeltaQ(BitReader& br, bool& any) {
    if (br.bit()) {
        any = true;
        br.skip(5);
    }
    return !br.fail;
}

// VP9 arithmetic decoder: the values do not matter, only how many bits it reads.
class Vp9Bool {
public:
    Vp9Bool(const u8* p, size_t n) : p_(p), bits_(n * 8) {
        value_ = n ? p[0] : 0;
        pos_ = 8;
    }
    int read(int prob) {
        const u32 split = 1 + (((range_ - 1) * u32(prob)) >> 8);
        int bit;
        if (value_ < split) {
            range_ = split;
            bit = 0;
        } else {
            range_ -= split;
            value_ -= split;
            bit = 1;
        }
        while (range_ < 128) {
            range_ <<= 1;
            value_ = (value_ << 1) | nextBit();
        }
        return bit;
    }
    int literal(int n) {
        int v = 0;
        for (int i = 0; i < n; ++i) v = (v << 1) | read(128);
        return v;
    }
    size_t consumedBits() const { return pos_; }
    bool overrun = false;

private:
    u32 nextBit() {
        if (pos_ >= bits_) {
            overrun = true;
            ++pos_;
            return 0;
        }
        const u32 b = (p_[pos_ >> 3] >> (7 - (pos_ & 7))) & 1;
        ++pos_;
        return b;
    }
    const u8* p_;
    size_t bits_;
    size_t pos_ = 0;
    u32 value_ = 0;
    u32 range_ = 255;
};

void vp9DiffUpdate(Vp9Bool& b) {
    if (!b.read(252)) return;
    if (!b.literal(1)) {
        b.literal(4);
    } else if (!b.literal(1)) {
        b.literal(4);
    } else if (!b.literal(1)) {
        b.literal(5);
    } else if (b.literal(7) >= 65) {
        b.literal(1);
    }
}

void vp9DiffUpdates(Vp9Bool& b, int n) {
    for (int i = 0; i < n; ++i) vp9DiffUpdate(b);
}

void vp9MvUpdates(Vp9Bool& b, int n) {
    for (int i = 0; i < n; ++i) {
        if (b.read(252)) b.literal(7);
    }
}

bool vp9CompressedHeaderFits(const u8* p, u32 size, bool lossless, bool intra, bool switchable, bool allowHp, int signBias) {
    Vp9Bool b(p, size);
    if (b.read(128)) return false;  // the marker at the start
    int txMode = 0;
    if (!lossless) {
        txMode = b.literal(2);
        if (txMode == 3) txMode += b.literal(1);
        if (txMode == 4) vp9DiffUpdates(b, 2 + 4 + 6);
    }
    static const int kMaxTx[5] = {0, 1, 2, 3, 3};
    for (int tx = 0; tx <= kMaxTx[txMode]; ++tx) {
        if (!b.literal(1)) continue;
        // For each size: 2 planes, 2 types, 6 bands; 3 contexts in the first band, 6 in the others; 3 values each.
        vp9DiffUpdates(b, 2 * 2 * (3 + 5 * 6) * 3);
    }
    vp9DiffUpdates(b, 3);  // skip
    if (!intra) {
        vp9DiffUpdates(b, 7 * 3);
        if (switchable) vp9DiffUpdates(b, 4 * 2);
        vp9DiffUpdates(b, 4);
        const bool compoundAllowed = (signBias & 2 ? 1 : 0) != (signBias & 1) || (signBias & 4 ? 1 : 0) != (signBias & 1);
        bool nonSingle = false, select = false;
        if (compoundAllowed) {
            nonSingle = b.literal(1) != 0;
            if (nonSingle) select = b.literal(1) != 0;
        }
        if (select) vp9DiffUpdates(b, 5);
        if (!nonSingle || select) vp9DiffUpdates(b, 5 * 2);
        if (nonSingle) vp9DiffUpdates(b, 5);
        vp9DiffUpdates(b, 4 * 9);
        vp9DiffUpdates(b, 16 * 3);
        vp9MvUpdates(b, 3);
        for (int i = 0; i < 2; ++i) vp9MvUpdates(b, 1 + 10 + 1 + 10);
        for (int i = 0; i < 2; ++i) vp9MvUpdates(b, 2 * 3 + 3);
        if (allowHp) {
            for (int i = 0; i < 2; ++i) vp9MvUpdates(b, 2);
        }
    }
    if (b.overrun) return false;
    // The encoder appends a tail of a few bytes after the data; everything beyond it is filled with zeros.
    const size_t used = (b.consumedBits() + 7) / 8;
    constexpr size_t kTail = 5;
    if (used > size) return false;
    for (size_t i = used + kTail; i < size; ++i) {
        if (p[i] != 0) return false;
    }
    return size <= used + kTail + 64;
}

} // namespace

bool parseVp9Header(const u8* p, size_t avail, const Vp9Params& params, Vp9Header& o) {
    o = Vp9Header{};
    if (avail < 8) return false;
    // A quick filter: frame marker 10, and not a display of a ready frame.
    if ((p[0] & 0xC0) != 0x80) return false;
    BitReader br(p, std::min<size_t>(avail, 256));
    br.read(2);
    int profile = int(br.bit());
    profile |= int(br.bit()) << 1;
    if (profile == 3 && br.bit()) return false;
    if (params.known && profile != params.profile) return false;
    if (br.bit()) return false;  // show_existing_frame: one byte long, nothing to rely on
    const bool key = br.bit() == 0;
    bool allowHp = false, switchable = false;
    int signBias = 0;
    o.key = key;
    o.shown = br.bit() != 0;
    o.errorResilient = br.bit() != 0;
    if (params.known && o.errorResilient != params.errorResilient) return false;
    if (key) {
        if (br.read(24) != 0x498342) return false;
        if (!vp9ColorConfig(br, profile)) return false;
        if (!vp9FrameSize(br, params)) return false;
        vp9RenderSize(br);
    } else {
        o.intraOnly = o.shown ? false : br.bit() != 0;
        const u32 reset = o.errorResilient ? 0 : br.read(2);
        if (o.intraOnly) {
            if (br.read(24) != 0x498342) return false;
            if (profile > 0 && !vp9ColorConfig(br, profile)) return false;
            br.read(8);
            if (!vp9FrameSize(br, params)) return false;
            vp9RenderSize(br);
        } else {
            if (reset != 0) return false;
            br.read(8);  // refresh_frame_flags
            for (int i = 0; i < 3; ++i) {
                br.read(3);
                signBias |= int(br.bit()) << i;
            }
            bool found = false;
            for (int i = 0; i < 3 && !found; ++i) found = br.bit() != 0;
            if (!found && !vp9FrameSize(br, params)) return false;
            vp9RenderSize(br);
            allowHp = br.bit() != 0;
            switchable = br.bit() != 0;
            if (!switchable) br.read(2);  // interpolation_filter
        }
    }
    if (!o.errorResilient) {
        br.bit();
        o.parallelMode = br.bit() != 0;
        if (params.known && o.parallelMode != params.parallelMode) return false;
    } else {
        o.parallelMode = true;
    }
    br.read(2);  // frame_context_idx

    // loop_filter_params
    br.read(6);
    o.sharpness = int(br.read(3));
    if (params.known && o.sharpness != params.sharpness) return false;
    o.modeRefDeltas = br.bit() != 0;
    if (params.known && o.modeRefDeltas != params.modeRefDeltas) return false;
    if (o.modeRefDeltas && br.bit()) {
        for (int i = 0; i < 6; ++i) {
            if (br.bit()) br.read(7);
        }
    }

    // quantization_params
    o.baseQ = int(br.read(8));
    if (!vp9DeltaQ(br, o.anyDeltaQ) || !vp9DeltaQ(br, o.anyDeltaQ) || !vp9DeltaQ(br, o.anyDeltaQ)) return false;
    if (params.known && o.anyDeltaQ && !params.allowDeltaQ) return false;

    // segmentation_params
    o.segmentation = br.bit() != 0;
    if (o.segmentation) {
        if (br.bit()) {
            for (int i = 0; i < 7; ++i) {
                if (br.bit()) br.read(8);
            }
            if (br.bit()) {
                for (int i = 0; i < 3; ++i) {
                    if (br.bit()) br.read(8);
                }
            }
        }
        if (br.bit()) {
            br.bit();
            static const int kFeatureBits[4] = {8, 6, 2, 0};
            static const bool kFeatureSigned[4] = {true, true, false, false};
            for (int s = 0; s < 8; ++s) {
                for (int f = 0; f < 4; ++f) {
                    if (br.bit()) {
                        br.read(kFeatureBits[f]);
                        if (kFeatureSigned[f]) br.bit();
                    }
                }
            }
        }
    }

    // tile_info: the recording's width limits the possible number of columns.
    int minLog2 = 0, maxLog2 = 1;
    if (params.width > 0) {
        const int sb64Cols = (params.width + 63) / 64;
        while ((64 << minLog2) < sb64Cols) ++minLog2;
        while ((sb64Cols >> maxLog2) >= 4) ++maxLog2;
        --maxLog2;
    } else {
        maxLog2 = 6;
    }
    int cols = minLog2;
    while (cols < maxLog2 && br.bit()) ++cols;
    o.tileColsLog2 = cols;
    int rows = int(br.bit());
    if (rows) rows += int(br.bit());
    o.tileRowsLog2 = rows;
    if (params.known && (cols != params.tileColsLog2 || rows != params.tileRowsLog2)) return false;

    o.compressedBytes = br.read(16);
    if (br.fail || o.compressedBytes == 0) return false;
    // The rest of the last byte is filled with zeros.
    while (br.pos() & 7) {
        if (br.bit()) return false;
    }
    o.headerBytes = br.bytePos();

    const size_t compressedAt = o.headerBytes;
    const size_t tilesAt = compressedAt + o.compressedBytes;
    // The compressed header and tile data start with a zero bit: the decoder will not accept a frame without it.
    if (compressedAt < avail && (p[compressedAt] & 0x80)) return false;
    // The main check: the length of the compressed header is written in advance, and the real one comes out of parsing it.
    // For random bytes these two lengths will not match.
    if (tilesAt <= avail) {
        const bool lossless = o.baseQ == 0 && !o.anyDeltaQ;
        const bool intra = key || o.intraOnly;
        if (!vp9CompressedHeaderFits(p + compressedAt, o.compressedBytes, lossless, intra, switchable, allowHp, signBias)) return false;
    }
    if (tilesAt + 4 < avail) {
        const bool manyTiles = cols > 0 || rows > 0;
        const size_t firstTile = tilesAt + (manyTiles ? 4 : 0);
        if (manyTiles && rd32(p + tilesAt) == 0) return false;
        if (firstTile < avail && (p[firstTile] & 0x80)) return false;
    }
    return true;
}

// --- AC-3 / E-AC-3 ---

size_t ac3FrameLength(const u8* p, size_t avail) {
    if (avail < 8 || p[0] != 0x0B || p[1] != 0x77) return 0;
    const int bsid = p[5] >> 3;
    if (bsid > 10) return 0;
    const int fscod = p[4] >> 6;
    const int frmsizecod = p[4] & 0x3F;
    if (fscod == 3 || frmsizecod > 37) return 0;
    static const u16 kRates[19] = {32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384, 448, 512, 576, 640};
    const int rate = kRates[frmsizecod >> 1];
    size_t words;
    if (fscod == 0) words = size_t(rate) * 2;
    else if (fscod == 1) words = size_t(rate) * 320 / 147 + (frmsizecod & 1);
    else words = size_t(rate) * 3;
    const size_t len = words * 2;
    if (len > avail || len < 8) return 0;
    if (crc16(p + 2, len - 2) != 0) return 0;
    return len;
}

namespace {

struct Eac3Frame {
    size_t len = 0;
    int streamType = 0;
    int blocks = 6;
};

bool eac3Frame(const u8* p, size_t avail, Eac3Frame& o) {
    if (avail < 8 || p[0] != 0x0B || p[1] != 0x77) return false;
    const int bsid = p[5] >> 3;
    if (bsid <= 10 || bsid > 16) return false;
    o.streamType = p[2] >> 6;
    if (o.streamType == 3) return false;
    o.len = ((size_t(p[2] & 7) << 8) | p[3]) * 2 + 2;
    if (o.len < 8 || o.len > avail) return false;
    const int fscod = p[4] >> 6;
    if (fscod == 3) {
        o.blocks = 6;
    } else {
        static const int kBlocks[4] = {1, 2, 3, 6};
        o.blocks = kBlocks[(p[4] >> 4) & 3];
    }
    return crc16(p + 2, o.len - 2) == 0;
}

} // namespace

size_t eac3SampleLength(const u8* p, size_t avail) {
    size_t pos = 0;
    int blocks = 0;
    Eac3Frame fr;
    while (blocks < 6) {
        if (!eac3Frame(p + pos, avail - pos, fr)) return 0;
        if (blocks == 0 && fr.streamType == 1) return 0;  // a sample starts with an independent stream
        if (fr.streamType != 1) blocks += fr.blocks;
        pos += fr.len;
    }
    // Dependent streams (7.1) are in the same sample.
    while (avail - pos >= 8 && eac3Frame(p + pos, avail - pos, fr) && fr.streamType == 1) pos += fr.len;
    return pos;
}

// --- FLAC ---

size_t flacHeaderLength(const u8* p, size_t avail) {
    if (avail < 6 || p[0] != 0xFF || (p[1] & 0xFE) != 0xF8) return 0;
    const int bsCode = p[2] >> 4;
    const int srCode = p[2] & 15;
    const int chCode = p[3] >> 4;
    const int ssCode = (p[3] >> 1) & 7;
    if (bsCode == 0 || srCode == 15 || chCode > 10 || ssCode == 3 || (p[3] & 1)) return 0;
    size_t q = 4;
    // Frame number in UTF-8 coding: 1 to 7 bytes.
    const u8 first = p[q++];
    int extra = 0;
    if (first < 0x80) extra = 0;
    else if ((first & 0xE0) == 0xC0) extra = 1;
    else if ((first & 0xF0) == 0xE0) extra = 2;
    else if ((first & 0xF8) == 0xF0) extra = 3;
    else if ((first & 0xFC) == 0xF8) extra = 4;
    else if ((first & 0xFE) == 0xFC) extra = 5;
    else if (first == 0xFE) extra = 6;
    else return 0;
    if (q + size_t(extra) >= avail) return 0;
    for (int i = 0; i < extra; ++i) {
        if ((p[q++] & 0xC0) != 0x80) return 0;
    }
    if (bsCode == 6) q += 1;
    else if (bsCode == 7) q += 2;
    if (srCode == 12) q += 1;
    else if (srCode == 13 || srCode == 14) q += 2;
    if (q >= avail) return 0;
    if (crc8Flac(p, q) != p[q]) return 0;
    return q + 1;
}

size_t flacNextCrcEnd(const u8* p, size_t avail, size_t from, u32& crc) {
    for (size_t i = from; i < avail; ++i) {
        crc = ((crc << 8) ^ kCrc16.t[((crc >> 8) ^ p[i]) & 0xFF]) & 0xFFFF;
        if (crc == 0) return i + 1;
    }
    return 0;
}

// --- ALAC ---

bool parseAlacConfig(const u8* p, size_t n, AlacConfig& c) {
    if (n < 24) return false;
    c.frameLength = rd32(p);
    c.bitDepth = p[5];
    c.historyMult = p[6];
    c.initialHistory = p[7];
    c.riceLimit = p[8];
    c.channels = p[9];
    c.maxFrameBytes = rd32(p + 12);
    c.valid = c.frameLength > 0 && c.frameLength <= 65536 && c.bitDepth >= 8 && c.bitDepth <= 32 && c.channels > 0 && c.channels <= 8;
    return c.valid;
}

namespace {

// A Rice code value: follows the parsing of the reference decoder, but only the length matters, not the values.
inline u32 alacScalar(BitReader& br, int k, int bps) {
    u32 x = 0;
    while (x < 9 && br.bit()) ++x;
    if (x > 8) return br.read(bps);
    if (k != 1) {
        // Looks at k bits: if the value is more than 1, reads them all, otherwise one fewer.
        u32 extra = k > 0 ? br.read(k) : 0;
        x = (x << k) - x;
        if (extra > 1) {
            x += extra - 1;
        } else if (k > 0) {
            br.unread(1);
        }
    }
    return x;
}

bool alacRice(BitReader& br, u32 samples, int historyMult, const AlacConfig& c, int bps) {
    u32 history = u32(c.initialHistory);
    int signModifier = 0;
    for (u32 i = 0; i < samples; ++i) {
        int k = log2u((history >> 9) + 3);
        if (k > c.riceLimit) k = c.riceLimit;
        u32 x = alacScalar(br, k, bps);
        if (br.fail) return false;
        x += u32(signModifier);
        signModifier = 0;
        if (x > 0xFFFF) history = 0xFFFF;
        else history += x * u32(historyMult) - ((history * u32(historyMult)) >> 9);
        if (history < 128 && i + 1 < samples) {
            k = 7 - log2u(history) + int((history + 16) >> 6);
            if (k > c.riceLimit) k = c.riceLimit;
            const u32 run = alacScalar(br, k, 16);
            if (br.fail) return false;
            if (run > 0) {
                if (run >= samples - i) return false;
                i += run;
            }
            if (run <= 0xFFFF) signModifier = 1;
            history = 0;
        }
    }
    return true;
}

} // namespace

size_t alacFrameLength(const u8* p, size_t avail, const AlacConfig& c) {
    if (avail < 4 || !c.valid) return 0;
    // The first element: type 0, 1 or 3, with zero number and reserved bits.
    if ((p[0] >> 5) != 0 && (p[0] >> 5) != 1 && (p[0] >> 5) != 3) return 0;
    if (c.maxFrameBytes) avail = std::min<size_t>(avail, size_t(c.maxFrameBytes) + 64);
    BitReader br(p, avail);
    int elements = 0;
    while (true) {
        if (br.bitsLeft() < 3) return 0;
        const u32 tag = br.read(3);
        if (tag == 7) break;
        if (tag != 0 && tag != 1 && tag != 3) return 0;
        if (++elements > 8) return 0;
        const int channels = tag == 1 ? 2 : 1;
        br.read(4);
        if (br.read(12) != 0) return 0;
        const bool hasSize = br.bit() != 0;
        const int extraBits = int(br.read(2)) * 8;
        const bool compressed = br.bit() == 0;
        u32 samples = c.frameLength;
        if (hasSize) {
            samples = br.read(32);
            if (samples == 0 || samples > c.frameLength) return 0;
        }
        if (compressed) {
            const int bps = c.bitDepth - extraBits + channels - 1;
            if (bps <= 0 || bps > 33) return 0;
            br.read(8);
            br.read(8);
            int historyMult[2] = {};
            for (int ch = 0; ch < channels; ++ch) {
                br.read(4);
                br.read(4);
                historyMult[ch] = int(br.read(3));
                const int order = int(br.read(5));
                if (order > 31) return 0;
                br.skip(size_t(order) * 16);
            }
            if (extraBits) br.skip(size_t(samples) * size_t(channels) * size_t(extraBits));
            for (int ch = 0; ch < channels; ++ch) {
                if (!alacRice(br, samples, historyMult[ch] * c.historyMult / 4, c, bps > 32 ? 32 : bps)) return 0;
            }
        } else {
            br.skip(size_t(samples) * size_t(channels) * size_t(c.bitDepth));
        }
        if (br.fail) return 0;
    }
    if (elements == 0 || br.fail) return 0;
    return br.bytePos();
}

} // namespace mr
