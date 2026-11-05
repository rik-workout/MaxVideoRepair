#include "video_codec.h"

namespace mr {

namespace {

// Removes the emulation prevention bytes 00 00 03 from a NAL.
void unescape(const u8* p, size_t n, Bytes& out) {
    out.clear();
    out.reserve(n);
    int zeros = 0;
    for (size_t i = 0; i < n; ++i) {
        u8 b = p[i];
        if (zeros >= 2 && b == 3) {
            zeros = 0;
            continue;
        }
        out.push_back(b);
        zeros = b == 0 ? zeros + 1 : 0;
    }
}

void skipScalingList(BitReader& br, int size) {
    int last = 8, next = 8;
    for (int i = 0; i < size; ++i) {
        if (next != 0) {
            int delta = br.se();
            next = (last + delta + 256) % 256;
        }
        last = next == 0 ? last : next;
    }
}

bool parseH264Sps(const Bytes& nal, VideoConfig& cfg) {
    if (nal.size() < 4) return false;
    Bytes rb;
    unescape(nal.data() + 1, nal.size() - 1, rb);
    BitReader br(rb.data(), rb.size());
    int profile = int(br.read(8));
    br.read(16);  // constraints and level
    br.ue();      // sps_id
    int chroma = 1;
    cfg.separateColourPlane = false;
    switch (profile) {
        case 100: case 110: case 122: case 244: case 44: case 83: case 86:
        case 118: case 128: case 138: case 139: case 134: case 135: {
            chroma = int(br.ue());
            if (chroma == 3) cfg.separateColourPlane = br.bit() != 0;
            br.ue();
            br.ue();
            br.bit();
            if (br.bit()) {
                int lists = chroma != 3 ? 8 : 12;
                for (int i = 0; i < lists; ++i) {
                    if (br.bit()) skipScalingList(br, i < 6 ? 16 : 64);
                }
            }
            break;
        }
        default: break;
    }
    cfg.log2MaxFrameNum = int(br.ue()) + 4;
    cfg.pocType = int(br.ue());
    if (cfg.pocType == 0) {
        cfg.log2MaxPocLsb = int(br.ue()) + 4;
    } else if (cfg.pocType == 1) {
        br.bit();
        br.se();
        br.se();
        u32 n = br.ue();
        if (n > 255) return false;
        for (u32 i = 0; i < n; ++i) br.se();
    }
    br.ue();  // max_num_ref_frames
    br.bit();
    int mbW = int(br.ue()) + 1;
    int mapH = int(br.ue()) + 1;
    cfg.frameMbsOnly = br.bit() != 0;
    if (!cfg.frameMbsOnly) br.bit();
    br.bit();
    int cl = 0, cr = 0, ct = 0, cb = 0;
    if (br.bit()) {
        cl = int(br.ue());
        cr = int(br.ue());
        ct = int(br.ue());
        cb = int(br.ue());
    }
    if (br.fail || cfg.log2MaxFrameNum > 16 || cfg.log2MaxPocLsb > 16) return false;
    int mbH = (cfg.frameMbsOnly ? 1 : 2) * mapH;
    int subW = (chroma == 1 || chroma == 2) ? 2 : 1;
    int subH = chroma == 1 ? 2 : 1;
    int unitX = chroma == 0 ? 1 : subW;
    int unitY = (chroma == 0 ? 1 : subH) * (cfg.frameMbsOnly ? 1 : 2);
    cfg.profile = profile;
    cfg.mbWidth = mbW;
    cfg.picSizeMbs = mbW * mbH;
    cfg.width = mbW * 16 - unitX * (cl + cr);
    cfg.height = mbH * 16 - unitY * (ct + cb);
    return cfg.width > 0 && cfg.height > 0;
}

bool parseH265Sps(const Bytes& nal, VideoConfig& cfg) {
    if (nal.size() < 16) return false;
    Bytes rb;
    unescape(nal.data() + 2, nal.size() - 2, rb);
    BitReader br(rb.data(), rb.size());
    br.read(4);
    int maxSub = int(br.read(3));
    br.bit();
    // profile_tier_level
    br.skip(88);
    br.skip(8);
    bool subProfile[8] = {};
    bool subLevel[8] = {};
    for (int i = 0; i < maxSub; ++i) {
        subProfile[i] = br.bit() != 0;
        subLevel[i] = br.bit() != 0;
    }
    if (maxSub > 0) {
        for (int i = maxSub; i < 8; ++i) br.read(2);
    }
    for (int i = 0; i < maxSub; ++i) {
        if (subProfile[i]) br.skip(88);
        if (subLevel[i]) br.skip(8);
    }
    br.ue();  // sps_id
    int chroma = int(br.ue());
    cfg.separateColourPlane = false;
    if (chroma == 3) cfg.separateColourPlane = br.bit() != 0;
    int w = int(br.ue());
    int h = int(br.ue());
    int cl = 0, cr = 0, ct = 0, cb = 0;
    if (br.bit()) {
        cl = int(br.ue());
        cr = int(br.ue());
        ct = int(br.ue());
        cb = int(br.ue());
    }
    br.ue();
    br.ue();
    cfg.log2MaxPocLsb = int(br.ue()) + 4;
    if (br.fail || cfg.log2MaxPocLsb > 16) return false;
    int subW = (chroma == 1 || chroma == 2) ? 2 : 1;
    int subH = chroma == 1 ? 2 : 1;
    cfg.width = w - subW * (cl + cr);
    cfg.height = h - subH * (ct + cb);
    cfg.pocType = 0;
    return cfg.width > 0 && cfg.height > 0;
}

void parseH265Pps(const Bytes& nal, VideoConfig& cfg) {
    if (nal.size() < 4) return;
    Bytes rb;
    unescape(nal.data() + 2, nal.size() - 2, rb);
    BitReader br(rb.data(), rb.size());
    br.ue();
    br.ue();
    cfg.dependentSlices = br.bit() != 0;
    cfg.outputFlagPresent = br.bit() != 0;
    cfg.numExtraSliceBits = int(br.read(3));
}

} // namespace

void parseParameterSets(VideoConfig& cfg) {
    cfg.parsed = false;
    if (cfg.sps.empty()) return;
    if (cfg.codec == VideoCodec::H264) {
        cfg.parsed = parseH264Sps(cfg.sps[0], cfg);
    } else if (cfg.codec == VideoCodec::H265) {
        cfg.parsed = parseH265Sps(cfg.sps[0], cfg);
        if (!cfg.pps.empty()) parseH265Pps(cfg.pps[0], cfg);
    }
}

bool classifyNal(VideoCodec codec, const u8* nal, size_t avail, NalInfo& o) {
    o = NalInfo{};
    if (avail < 2) return false;
    u8 b0 = nal[0];
    if (b0 & 0x80) return false;  // forbidden_zero_bit
    if (codec == VideoCodec::H264) {
        int t = b0 & 31;
        int ref = (b0 >> 5) & 3;
        o.type = t;
        o.refIdc = ref;
        switch (t) {
            case 1: o.isVcl = true; return true;
            case 5:
                if (ref == 0) return false;
                o.isVcl = true;
                o.isKeyNal = true;
                return true;
            case 6:
            case 9:
                if (ref != 0) return false;
                o.isParamOrPrefix = true;
                return true;
            case 7:
            case 8:
                if (ref == 0) return false;
                o.isParamOrPrefix = true;
                return true;
            case 10:
            case 11:
            case 12:
                return ref == 0;
            default:
                return false;
        }
    }
    if (codec == VideoCodec::H265) {
        int t = (b0 >> 1) & 0x3F;
        int layer = ((b0 & 1) << 5) | (nal[1] >> 3);
        int tid = (nal[1] & 7);
        if (layer != 0 || tid == 0) return false;
        o.type = t;
        o.temporalId = tid - 1;
        if (t <= 9) {
            o.isVcl = true;
            return true;
        }
        if (t >= 16 && t <= 21) {
            o.isVcl = true;
            o.isKeyNal = true;
            return true;
        }
        switch (t) {
            case 32: case 33: case 34: case 35: case 39:
                o.isParamOrPrefix = true;
                return true;
            case 36: case 37: case 38: case 40:
                return true;
            default:
                return false;
        }
    }
    return false;
}

void parseSliceHeader(const VideoConfig& cfg, const u8* nal, size_t avail, const NalInfo& info, SliceHeader& h) {
    h = SliceHeader{};
    Bytes rb;
    const size_t hdr = cfg.codec == VideoCodec::H264 ? 1 : 2;
    if (avail <= hdr) return;
    unescape(nal + hdr, std::min<size_t>(avail - hdr, 96), rb);
    BitReader br(rb.data(), rb.size());
    if (cfg.codec == VideoCodec::H264) {
        h.firstMb = int(br.ue());
        h.firstInPicture = h.firstMb == 0;
        h.sliceType = int(br.ue());
        u32 ppsId = br.ue();
        if (!cfg.parsed) {
            h.valid = !br.fail && h.sliceType <= 9 && ppsId < 256;
            return;
        }
        if (cfg.separateColourPlane) br.read(2);
        h.frameNum = int(br.read(cfg.log2MaxFrameNum));
        if (!cfg.frameMbsOnly) {
            h.fieldPic = br.bit() != 0;
            if (h.fieldPic) h.bottomField = br.bit() != 0;
        }
        if (info.type == 5) br.ue();
        if (cfg.pocType == 0) h.pocLsb = int(br.read(cfg.log2MaxPocLsb));
        h.valid = !br.fail && h.sliceType <= 9 && ppsId < 256 && h.firstMb < cfg.picSizeMbs;
        return;
    }
    // H.265
    h.firstInPicture = br.bit() != 0;
    if (info.type >= 16 && info.type <= 23) br.bit();
    u32 ppsId = br.ue();
    if (!h.firstInPicture || !cfg.parsed) {
        // For the following slices of a frame the display order is already known from the first one.
        h.valid = !br.fail && ppsId < 64;
        return;
    }
    br.skip(size_t(cfg.numExtraSliceBits));
    h.sliceType = int(br.ue());
    if (cfg.outputFlagPresent) br.bit();
    if (cfg.separateColourPlane) br.read(2);
    if (info.type != 19 && info.type != 20) h.pocLsb = int(br.read(cfg.log2MaxPocLsb));
    h.valid = !br.fail && ppsId < 64 && h.sliceType <= 2;
}

} // namespace mr
