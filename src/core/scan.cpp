#include "scan.h"

#include <cmath>

namespace mr {

namespace {

constexpr u64 kMaxNal = 96 * 1024 * 1024;

// The duration of an Opus frame by mode number, in quarters of a millisecond: another mode with the same duration is the same stream.
int opusFrameQuarters(u8 toc) {
    const int config = toc >> 3;
    if (config < 12) {
        static const int k[4] = {40, 80, 160, 240};
        return k[config & 3];
    }
    if (config < 16) return (config & 1) ? 80 : 40;
    static const int k[4] = {10, 20, 40, 80};
    return k[config & 3];
}

class Scanner {
public:
    Scanner(FileView& f, const ScanParams& p, const TaskControl* ctl) : f_(f), p_(p), ctl_(ctl), v_(p.video->video) {
        audioKind_ = p.audio ? p.audio->audioKind : AudioKind::None;
        pcmUnit_ = p.audio && p.audio->pcmBytesPerFrame ? p.audio->pcmBytesPerFrame : 4;
        lenSize_ = v_.nalLengthSize;
        nal_ = isNalCodec(v_.codec);
        framedAudio_ = audioKind_ == AudioKind::Aac || audioKind_ == AudioKind::Ac3 || audioKind_ == AudioKind::Eac3 ||
                       audioKind_ == AudioKind::Alac || audioKind_ == AudioKind::Flac;
        vp9_.width = v_.width;
        vp9_.height = v_.height;
        if (v_.codec == VideoCodec::Av1 && !v_.av1ConfigObus.empty()) parseAv1Seq(v_.av1ConfigObus.data(), v_.av1ConfigObus.size(), av1Seq_);
        if (audioKind_ == AudioKind::Aac && p.audio->aac.channels == 2) aacFirstMask_ = true;
        // Quiet uncompressed audio can read like metadata items, so there they are looked for only when the sample has such a track.
        metadataItems_ = p.sampleHasMetadata || (audioKind_ != AudioKind::Pcm && audioKind_ != AudioKind::Opaque);
    }

    ScanResult run();

private:
    // Can a NAL be at this position; len is the length including the length field.
    bool nalAt(u64 pos, u64& len, NalInfo& ni) {
        if (!nal_) return unitAt(pos, len, ni);
        size_t got = 0;
        const u8* d = f_.at(pos, size_t(lenSize_) + 4, &got);
        if (!d || got < size_t(lenSize_) + 2) return false;
        u64 l = 0;
        for (int i = 0; i < lenSize_; ++i) l = (l << 8) | d[i];
        if (l < 2 || l > kMaxNal || pos + lenSize_ + l > p_.end) return false;
        if (!classifyNal(v_.codec, d + lenSize_, got - size_t(lenSize_), ni)) return false;
        // Service blocks are small. Without this, random bytes inside a frame pass as a "settings block" of megabytes.
        if (!ni.isVcl && l > (ni.isParamOrPrefix ? u64(2 * 1024 * 1024) : u64(16 * 1024 * 1024))) return false;
        if ((ni.type == 7 || ni.type == 8) && v_.codec == VideoCodec::H264 && l > 64 * 1024) return false;
        if (ni.type == 9 && v_.codec == VideoCodec::H264 && l > 16) return false;
        len = u64(lenSize_) + l;
        return true;
    }

    // A codec block without NAL lengths. A cache of one position: checking the next block and parsing it come one after the other,
    // and finding the end of a frame is expensive for JPEG and VP9.
    bool unitAt(u64 pos, u64& len, NalInfo& ni) {
        if (pos != unitPos_) {
            unitPos_ = pos;
            unitOk_ = computeUnit(pos, unitLen_, unitInfo_);
        }
        if (!unitOk_) return false;
        len = unitLen_;
        ni = unitInfo_;
        return true;
    }

    bool computeUnit(u64 pos, u64& len, NalInfo& ni) {
        ni = NalInfo{};
        size_t got = 0;
        const u8* d = f_.at(pos, 256, &got);
        if (!d || got < 8) return false;
        switch (v_.codec) {
            case VideoCodec::ProRes: {
                const u64 l = proresFrameLength(d, got, v_.width, v_.height);
                if (!l || pos + l > p_.end) return false;
                len = l;
                markWholeFrame(ni);
                return true;
            }
            case VideoCodec::DnxHd: {
                if (!v_.fixedFrameSize || !dnxHeaderValid(d, got, v_.width, v_.height)) return false;
                if (pos + v_.fixedFrameSize > p_.end) return false;
                len = v_.fixedFrameSize;
                markWholeFrame(ni);
                return true;
            }
            case VideoCodec::Mjpeg: {
                if (d[0] != 0xFF || d[1] != 0xD8) return false;
                u64 l = jpegFrameLength(f_, pos, p_.end, v_.width, v_.height);
                if (!l) return false;
                // Some cameras pad a frame with zeros. Uncompressed audio cannot be treated so: zeros may be silence.
                if (audioKind_ != AudioKind::Pcm) l += jpegPadding(pos + l);
                len = l;
                markWholeFrame(ni);
                return true;
            }
            case VideoCodec::Av1: {
                ObuInfo o;
                if (!parseObu(d, got, o) || pos + o.total > p_.end) return false;
                len = o.total;
                ni.type = o.type;
                ni.isVcl = o.isFrame || o.type == 4;
                ni.isKeyNal = o.key;
                ni.shown = o.shown;
                ni.frameStart = o.isFrame || o.type == 1 || o.type == 2 || o.type == 5;
                ni.isParamOrPrefix = o.type == 1 || o.type == 2 || o.type == 5;
                ni.strict = o.plain;
                return true;
            }
            case VideoCodec::Vp9:
                return vp9UnitAt(pos, len, ni);
            default:
                return false;
        }
    }

    static void markWholeFrame(NalInfo& ni) {
        ni.isVcl = true;
        ni.isKeyNal = true;
        ni.wholeFrame = true;
        ni.frameStart = true;
        ni.strict = true;
    }

    u64 jpegPadding(u64 pos) {
        u64 n = 0;
        while (n < 256 * 1024 && pos + n < p_.end) {
            size_t got = 0;
            const u8* d = f_.at(pos + n, 4096, &got);
            if (!d || !got) break;
            size_t i = 0;
            while (i < got && d[i] == 0) ++i;
            n += i;
            if (i < got) break;
        }
        return n;
    }

    // A VP9 frame. It has no length: a frame ends where the next one starts.
    bool vp9UnitAt(u64 pos, u64& len, NalInfo& ni) {
        size_t got = 0;
        const u8* d = f_.at(pos, 72 * 1024, &got);
        if (!d) return false;
        Vp9Header h;
        if (!parseVp9Header(d, got, vp9_, h)) return false;
        if (!vp9_.known) {
            if (!h.key) return false;  // the constant settings of the stream are learned only from a real keyframe
            vp9_.known = true;
            vp9_.profile = (d[0] >> 5 & 1) | ((d[0] >> 4 & 1) << 1);
            vp9_.tileColsLog2 = h.tileColsLog2;
            vp9_.tileRowsLog2 = h.tileRowsLog2;
            vp9_.sharpness = h.sharpness;
            vp9_.errorResilient = h.errorResilient;
            vp9_.parallelMode = h.parallelMode;
            vp9_.modeRefDeltas = h.modeRefDeltas;
            vp9_.allowDeltaQ = h.anyDeltaQ;
        }
        const u64 minNext = pos + h.headerBytes + h.compressedBytes;
        if (minNext >= p_.end) return false;
        const u64 next = vp9FindNext(minNext);
        u64 frameEnd = next;
        if (framedAudio_ && next < p_.end) frameEnd = vp9AudioStart(minNext, next);
        len = frameEnd - pos;
        ni.isVcl = true;
        ni.isKeyNal = h.key;
        ni.shown = h.shown;
        ni.frameStart = true;
        ni.strict = true;
        return true;
    }

    u64 vp9FindNext(u64 from) {
        u64 p = from;
        while (p < p_.end) {
            const size_t want = size_t(std::min<u64>(1024 * 1024, p_.end - p));
            size_t got = 0;
            const u8* d = f_.at(p, want, &got);
            if (!d || !got) return p_.end;
            const bool last = p + got >= p_.end;
            // The margin keeps the whole compressed header of the checked frame inside what was read.
            const size_t usable = last ? got : (got > 72 * 1024 ? got - 72 * 1024 : 0);
            if (!usable) return p_.end;
            Vp9Header h;
            for (size_t i = 0; i < usable; ++i) {
                if ((d[i] & 0xC0) == 0x80) {
                    if (parseVp9Header(d + i, got - i, vp9_, h)) return p + i;
                } else if (d[i] == 0 && got - i >= 8 && d[i + 1] == 0 && isBoxName(d + i + 4)) {
                    return p + i;
                }
            }
            p += usable;
        }
        return p_.end;
    }

    static bool isBoxName(const u8* t) {
        return memcmp(t, "moof", 4) == 0 || memcmp(t, "mdat", 4) == 0 || memcmp(t, "moov", 4) == 0 || memcmp(t, "free", 4) == 0;
    }

    // Audio frames may lie before the next frame. Searches backwards for a chain of frames ending exactly on it.
    // AAC parsing from random bytes quickly locks onto the real stream and arrives at the same end,
    // so for each end the start that makes the frame closest to the average size is chosen.
    u64 vp9AudioStart(u64 minNext, u64 next) {
        const size_t window = size_t(std::min<u64>(vp9AudioWindow_, next - minNext));
        if (!window) return next;
        const u64 base = next - window;
        size_t got = 0;
        f_.at(base, window + 64 * 1024, &got);  // in one read: otherwise moving backwards would re-read the disk at every byte
        const TrackInfo& a = *p_.audio;
        const double mean = a.sampleCount ? double(a.totalBytes) / a.sampleCount : 0.0;
        std::vector<u32> bestStart(window + 1, u32(-1));
        std::vector<char> reachable(window + 1, 0);
        reachable[window] = 1;
        for (size_t i = window; i-- > 0;) {
            if (aacFirstMask_) {
                const u8* d = f_.at(base + i, 1, &got);
                if (!d || (d[0] & 0xFE) != 0x20) continue;  // a stereo AAC frame starts with channel pair number 0
            }
            const size_t l = audioAt(base + i);
            if (!l || i + l > window || !reachable[i + l]) continue;
            const size_t e = i + l;
            if (bestStart[e] == u32(-1) || std::fabs(double(l) - mean) < std::fabs(double(e - bestStart[e]) - mean)) bestStart[e] = u32(i);
            reachable[i] = 1;
        }
        size_t e = window;
        while (bestStart[e] != u32(-1)) e = bestStart[e];
        return base + e;
    }

    // A container box in the middle of data. Only the mdat header is stepped over: there are frames inside it again.
    // iPhones and iPads leave a spare index in the data while recording: hoov describes the tracks, the moof boxes after it list the frames.
    bool structuralBoxAt(u64 pos, u64& skip) {
        size_t got = 0;
        const u8* d = f_.at(pos, 16, &got);
        if (!d || got < 8) return false;
        const u32 type = rd32(d + 4);
        constexpr u32 kMoof = 0x6D6F6F66, kMdat = 0x6D646174, kFree = 0x66726565, kSkip = 0x736B6970, kWide = 0x77696465,
                      kMoov = 0x6D6F6F76, kSidx = 0x73696478, kStyp = 0x73747970, kMfra = 0x6D667261, kHoov = 0x686F6F76;
        if (type != kMoof && type != kMdat && type != kFree && type != kSkip && type != kWide && type != kMoov &&
            type != kSidx && type != kStyp && type != kMfra && type != kHoov) {
            return false;
        }
        u64 size = rd32(d);
        u64 header = 8;
        if (size == 1) {
            if (got < 16) return false;
            size = rd64(d + 8);
            header = 16;
        } else if (size == 0) {
            if (type != kMdat) return false;
            size = 8;  // mdat with an unfilled length: data follows the header directly
        }
        if (size < header) return false;
        if (type == kMdat) {
            skip = header;
            return true;
        }
        if (pos + size > p_.end || size > (u64(1) << 31)) return false;
        skip = size;
        return true;
    }

    // Timed metadata: iPhones and iPads write it between the portions of frames. It is a row of items, each a size and a key number.
    // Compressed video never contains this: inside a slice three zero bytes in a row are forbidden, and a block starting with zeros is not a valid unit.
    // Returns how many bytes the row takes.
    u64 metadataAt(u64 pos) {
        if (!metadataItems_) return 0;
        constexpr u32 kMaxItem = 1024 * 1024, kMaxKey = 4096;
        constexpr u64 kMaxRow = 64 * 1024 * 1024;
        u64 p = pos;
        while (p + 8 <= p_.end && p - pos < kMaxRow) {
            size_t got = 0;
            const u8* d = f_.at(p, 8, &got);
            if (!d || got < 8) break;
            const u32 size = rd32(d), key = rd32(d + 4);
            if (size < 8 || size > kMaxItem || key > kMaxKey || (key == 0 && size != 8) || p + size > p_.end) break;
            p += size;
        }
        return p - pos;
    }

    // GoPro writes a 16-byte header before every frame, audio frame and time code: "GP", the kind, a sub-kind,
    // the length of what follows, its duration and four zero bytes. These headers make the camera's metadata track.
    u64 goproHeaderAt(u64 pos) {
        if (!p_.goproHeaders || pos + 16 > p_.end) return 0;
        size_t got = 0;
        const u8* d = f_.at(pos, 16, &got);
        if (!d || got < 16 || d[0] != 'G' || d[1] != 'P' || d[2] > 15 || d[3] > 15 || rd32(d + 12) != 0) return 0;
        const u32 size = rd32(d + 4);
        if (!size || size > 64 * 1024 * 1024) return 0;
        // Kind 5 is the time code: its 4 bytes belong to no frame and go with the header.
        return d[2] == 5 && size == 4 && pos + 20 <= p_.end ? 20 : 16;
    }

    // A run of equal metadata blocks that start like the sample's (Sony writes twelve 1024-byte blocks before each portion of frames).
    // Returns how many bytes the run takes.
    u64 metaBlocksAt(u64 pos) {
        if (!p_.metaBlockSize || !p_.metaPrefix || p_.metaPrefix->empty()) return 0;
        const Bytes& pre = *p_.metaPrefix;
        u64 p = pos;
        while (p + p_.metaBlockSize <= p_.end) {
            size_t got = 0;
            const u8* d = f_.at(p, pre.size(), &got);
            if (!d || got < pre.size() || memcmp(d, pre.data(), pre.size()) != 0) break;
            p += p_.metaBlockSize;
        }
        return p - pos;
    }

    // DJI writes flight data and debug records as protocol buffers before each frame: a row of fields, each a tag of the
    // "length follows" kind and a length. A frame length starts with a zero byte, while a tag never does. The row must end where
    // something real starts: a frame, an audio frame or the end of the data. Returns how many bytes the row takes.
    u64 protobufRunAt(u64 pos) {
        if (!p_.protobufMeta) return 0;
        u64 p = pos;
        int fields = 0;
        while (p + 2 <= p_.end && fields < 4096) {
            size_t got = 0;
            const u8* d = f_.at(p, 6, &got);
            if (!d || got < 2) break;
            const u8 tag = d[0];
            if ((tag & 7) != 2 || (tag >> 3) == 0 || (tag & 0x80)) break;
            u64 len = 0;
            size_t i = 1;
            bool whole = false;
            for (int shift = 0; i < got && shift < 35; shift += 7) {
                const u8 b = d[i++];
                len |= u64(b & 0x7F) << shift;
                if (!(b & 0x80)) {
                    whole = true;
                    break;
                }
            }
            if (!whole || len > 16 * 1024 * 1024 || p + i + len > p_.end) break;
            p += i + len;
            ++fields;
        }
        if (!fields) return 0;
        u64 l = 0;
        NalInfo ni;
        if (p + 16 >= p_.end || nalAt(p, l, ni) || audioAt(p) || cameraBlockAt(p)) return p - pos;
        return 0;
    }

    // How many zero bytes start at pos (forward) or end at pos (back), at most max.
    u64 zeroRun(u64 pos, u64 max, bool back) {
        if (!max || (back && pos < max)) return 0;
        size_t got = 0;
        const u8* d = f_.at(back ? pos - max : pos, size_t(max), &got);
        if (!d || got < max) return 0;
        u64 n = 0;
        if (back) {
            while (n < max && d[max - 1 - n] == 0) ++n;
        } else {
            while (n < max && d[n] == 0) ++n;
        }
        return n;
    }

    // Recorders writing in 4 KB blocks fill the space up to the next border with zeros: after a frame up to the audio, and after
    // the audio up to the next frame. The filler is not silence: as audio it would add a pause after every frame.
    void trimAlignFiller(u64& from, u64& len, u64 end) {
        const u64 a = p_.chunkAlign;
        const u64 border = (from + a - 1) / a * a;
        if (border > from && border < from + len && zeroRun(from, border - from, false) == border - from) {
            len -= border - from;
            from = border;
        }
        // When the sample keeps every portion of audio the same length, that length is exact: quiet samples at the end of a portion are zeros too.
        if (p_.pcmChunkBytes && from % a == 0 && len >= p_.pcmChunkBytes && len - p_.pcmChunkBytes < a &&
            zeroRun(from + p_.pcmChunkBytes, len - p_.pcmChunkBytes, false) == len - p_.pcmChunkBytes) {
            len = p_.pcmChunkBytes;
            return;
        }
        if (end % a == 0) len -= zeroRun(end, std::min<u64>(len, a), true);
    }

    // Big-endian 4-byte counters, each one more than the one before, ending right at end. At least four in a row are needed:
    // audio does not count like this. Returns their length in bytes.
    u64 counterRunBefore(u64 from, u64 end) {
        constexpr u64 kMaxRun = 64 * 1024;
        if (end < from + 16) return 0;
        const u64 start = end - std::min(end - from, kMaxRun) / 4 * 4;
        size_t got = 0;
        const u8* d = f_.at(start, size_t(end - start), &got);
        if (!d || got < end - start) return 0;
        const size_t n = size_t(end - start) / 4;
        size_t k = 1;
        const u32 last = rd32(d + (n - 1) * 4);
        while (k < n && last >= k && rd32(d + (n - 1 - k) * 4) == last - u32(k)) ++k;
        return k >= 4 ? u64(k) * 4 : 0;
    }

    // Canon camcorders put a "repi" block before each portion of frames or audio: the sizes of the frames that follow,
    // to help a repair. "repi", 0x83 and a 3-byte length of the whole block.
    u64 canonRepiAt(u64 pos) {
        if (pos + 16 > p_.end) return 0;
        size_t got = 0;
        const u8* d = f_.at(pos, 8, &got);
        if (!d || got < 8 || memcmp(d, "repi", 4) != 0 || d[4] != 0x83) return 0;
        const u32 len = rd24(d + 5);
        return len >= 16 && len <= 1024 * 1024 && pos + len <= p_.end ? len : 0;
    }

    // Service blocks of cameras that lie between frames and say how long they are.
    u64 cameraBlockAt(u64 pos) {
        if (const u64 g = goproHeaderAt(pos)) return g;
        return canonRepiAt(pos);
    }

    // An audio frame at this position; a cache of one position saves repeated parsing.
    size_t audioAt(u64 pos) {
        if (!framedAudio_) return 0;
        if (pos == audioCachePos_) return audioCacheLen_;
        size_t l = computeAudio(pos);
        if (pos + l > p_.end) l = 0;
        audioCachePos_ = pos;
        audioCacheLen_ = l;
        return l;
    }

    size_t computeAudio(u64 pos) {
        size_t got = 0;
        switch (audioKind_) {
            case AudioKind::Aac: {
                const u8* d = f_.at(pos, 8192, &got);
                return d ? aacFrameLength(d, got, p_.audio->aac) : 0;
            }
            case AudioKind::Ac3: {
                const u8* d = f_.at(pos, 8192, &got);
                return d ? ac3FrameLength(d, got) : 0;
            }
            case AudioKind::Eac3: {
                const u8* d = f_.at(pos, 64 * 1024, &got);
                return d ? eac3SampleLength(d, got) : 0;
            }
            case AudioKind::Alac: {
                const AlacConfig& c = p_.audio->alac;
                size_t want = c.maxFrameBytes ? size_t(c.maxFrameBytes) + 64 : size_t(c.frameLength) * size_t(c.channels) * 4 + 1024;
                const u8* d = f_.at(pos, std::min<size_t>(want, 8 * 1024 * 1024), &got);
                return d ? alacFrameLength(d, got, c) : 0;
            }
            case AudioKind::Flac:
                return flacAt(pos);
            default:
                return 0;
        }
    }

    // A FLAC frame ends where its checksum matches and something recognizable follows.
    size_t flacAt(u64 pos) {
        const size_t want = p_.audio->maxAudioFrame ? std::min<size_t>(size_t(p_.audio->maxAudioFrame) + 32, 8 * 1024 * 1024) : 1024 * 1024;
        size_t got = 0;
        const u8* d = f_.at(pos, want, &got);
        if (!d) return 0;
        const size_t header = flacHeaderLength(d, got);
        if (!header) return 0;
        u32 crc = 0;
        size_t from = 0;
        while (true) {
            d = f_.at(pos, want, &got);
            const size_t e = flacNextCrcEnd(d, got, from, crc);
            if (!e) return 0;
            from = e;
            if (e < header + 2) continue;
            const u64 next = pos + e;
            if (next + 16 >= p_.end) return e;
            if (e + 8 <= got && flacHeaderLength(d + e, got - e)) return e;
            u64 box = 0;
            if (structuralBoxAt(next, box)) return e;
            u64 l;
            NalInfo ni;
            if (nalAt(next, l, ni)) return e;
        }
    }

    bool opusTocOk(u64 pos) {
        if (audioKind_ != AudioKind::Opus || !p_.audio->haveFirstByte) return audioKind_ == AudioKind::Opus;
        size_t got = 0;
        const u8* d = f_.at(pos, 1, &got);
        return d && got && opusTocMatch(d[0]);
    }

    bool opusTocMatch(u8 toc) const {
        const u8 ref = p_.audio->firstSampleByte;
        return (toc & 7) == (ref & 7) && opusFrameQuarters(toc) == opusFrameQuarters(ref);
    }

    // The first byte occurred in the sample's packets. Much stricter, but fits only where a mistake does not cost a frame.
    bool opusTocKnown(u8 toc) const {
        const TrackInfo& a = *p_.audio;
        return a.opusTocSamples >= 8 ? a.opusTocSeen[toc] : opusTocMatch(toc);
    }

    // What may follow a video block if it is not the next video block.
    bool audioFollows(u64 next) {
        if (framedAudio_) return audioAt(next) != 0;
        if (audioKind_ == AudioKind::Opus) return opusTocOk(next);
        return audioKind_ == AudioKind::Pcm || audioKind_ == AudioKind::Opaque;
    }

    // A chain: a NAL candidate must be followed by another NAL, an audio frame or the end of the file.
    bool chainAfterNal(u64 next) {
        if (next + 16 >= p_.end) return true;
        u64 l;
        NalInfo ni;
        if (nalAt(next, l, ni)) return true;
        u64 box = 0;
        if (structuralBoxAt(next, box)) return true;
        if (metadataAt(next)) return true;
        if (cameraBlockAt(next) || metaBlocksAt(next) || protobufRunAt(next)) return true;
        return audioFollows(next);
    }

    // A slice that starts a frame and continues the numbering of the previous ones. Needed when the only NAL of a frame is followed by
    // uncompressed audio or Opus: the next block cannot verify it.
    bool sliceContinues(u64 pos, const NalInfo& a) {
        if (!a.isVcl) return false;
        size_t got = 0;
        const u8* d = f_.at(pos + lenSize_, 96, &got);
        if (!d) return false;
        SliceHeader sh;
        parseSliceHeader(v_, d, got, a, sh);
        if (!sh.valid || !sh.firstInPicture) return false;
        if (a.isKeyNal) return true;
        if (v_.codec == VideoCodec::H264) {
            if (!haveFrameNum_ || !v_.parsed) return false;
            const int maxN = 1 << v_.log2MaxFrameNum;
            return (sh.frameNum - lastFrameNum_ + maxN) % maxN <= 1;
        }
        if (!havePoc_) return false;
        const int maxLsb = 1 << v_.log2MaxPocLsb;
        const int diff = (sh.pocLsb - lastPoc_ + maxLsb) % maxLsb;
        return diff <= 32 || maxLsb - diff <= 32;
    }

    // Compressed data looks like random bytes, while the high bytes of adjacent uncompressed audio samples are close.
    // This way chance matches inside audio are not taken for a frame. Very loud noise passes the check, but it does not
    // produce more chance matches than without it.
    bool looksLikePcm(u64 pos) {
        if (audioKind_ != AudioKind::Pcm || !p_.audio->audioChannels) return false;
        const u32 sampleBytes = pcmUnit_ / u32(p_.audio->audioChannels);
        if (!sampleBytes || sampleBytes > 8 || pcmUnit_ > 64) return false;
        size_t got = 0;
        const u8* d = f_.at(pos + 8, 512, &got);
        if (!d || got < 512) return false;
        const u32 count = (512 - sampleBytes) / pcmUnit_ - 1;
        if (count < 16) return false;
        u32 best = ~u32(0);
        for (u32 col = 0; col < sampleBytes; ++col) {
            u32 sum = 0;
            for (u32 i = 0; i < count; ++i) {
                const int diff = std::abs(int(d[i * pcmUnit_ + col]) - int(d[(i + 1) * pcmUnit_ + col]));
                sum += u32(std::min(diff, 256 - diff));
            }
            best = std::min(best, sum / count);
        }
        return best < 32;
    }

    // If data in the middle of a file is wiped, lost frames land in the gap and count as audio. They do not look like audio.
    bool pcmGapDamaged(u64 from, u64 gap) {
        if (!p_.audio->audioChannels) return false;
        const u64 step = std::max<u64>(16 * 1024, gap / 32);
        u32 checked = 0, foreign = 0;
        for (u64 off = 0; off + 1024 < gap; off += step) {
            ++checked;
            if (!looksLikePcm(from + off)) ++foreign;
        }
        return foreign >= 2 && foreign * 10 >= checked;
    }

    // Compressed audio, even of an unknown kind, has no long runs of zeros: such a run is wiped data.
    bool zeroRunIn(u64 from, u64 len, u64 minRun) {
        u64 run = 0;
        for (u64 off = 0; off < len;) {
            size_t got = 0;
            const u8* d = f_.at(from + off, size_t(std::min<u64>(len - off, 1 << 20)), &got);
            if (!d || !got) return false;
            for (size_t i = 0; i < got; ++i) {
                run = d[i] ? 0 : run + 1;
                if (run >= minRun) return true;
            }
            off += got;
        }
        return false;
    }

    // A false NAL from audio bytes often starts right before a real frame and swallows it.
    // A real frame starts with a service block and a slice: such a pair does not appear inside another frame by itself.
    bool hasFrameStartInside(u64 pos, u64 len) {
        const size_t scan = size_t(std::min<u64>(len, 8 * 1024));
        size_t got = 0;
        const u8* d = f_.at(pos + lenSize_ + 2, scan, &got);
        if (!d) return false;
        Bytes copy(d, d + got);  // the checks below move the read window
        for (size_t i = 0; i + size_t(lenSize_) + 2 < copy.size(); ++i) {
            if (lenSize_ >= 3 && (copy[i] != 0 || copy[i + 1] != 0)) continue;
            u64 l1, l2;
            NalInfo a, b;
            const u64 at = pos + lenSize_ + 2 + i;
            if (!nalAt(at, l1, a) || a.isVcl || !a.isParamOrPrefix) continue;
            if (nalAt(at + l1, l2, b) && (b.isVcl || b.isParamOrPrefix)) return true;
        }
        return false;
    }

    // A NAL followed by uncompressed audio or Opus: the next NAL cannot verify it, so the slice itself is examined.
    bool unframedNalOk(u64 pos, u64 len, const NalInfo& ni) {
        if (audioKind_ != AudioKind::Pcm && audioKind_ != AudioKind::Opus) return true;
        const u64 next = pos + len;
        if (next + 16 >= p_.end) return true;
        if (v_.codec == VideoCodec::Av1) return av1BeforeUnframed(pos, len, ni);
        if (!nal_) return true;
        if (len >= 768 && (looksLikePcm(pos) || hasFrameStartInside(pos, len))) return false;
        u64 l;
        NalInfo b;
        // A length from random bytes often comes out huge: a real frame is never much larger than those already found.
        if (!r_.video.empty() && len > maxFrameSeen_ * 4 + 64 * 1024) return false;
        // Before the first frame (a trial in the middle of a file, a search after damage) the sample's frames tell the same.
        if (r_.video.empty() && p_.video->maxSampleSize && len > u64(p_.video->maxSampleSize) * 8 + 64 * 1024) return false;
        if (nalAt(next, l, b)) return true;
        if (!ni.isVcl) return false;
        size_t got = 0;
        const u8* d = f_.at(pos + lenSize_, 96, &got);
        if (!d) return false;
        SliceHeader sh;
        parseSliceHeader(v_, d, got, ni, sh);
        if (!sh.valid) return false;
        if (!sh.firstInPicture) {
            // The next slice of the same frame: the same type, and it continues the started frame.
            if (!curHasVcl_ || cur_.offset + cur_.size != pos || int(cur_.nalType) != ni.type) return false;
            return v_.codec != VideoCodec::H264 || sh.frameNum == lastFrameNum_;
        }
        // A service block of this frame lies right before the slice: those are two matching boundaries in a row. The frame number cannot
        // be compared with the last one here: it jumps after damage, and otherwise no frame would be found until the next keyframe.
        if (cur_.size != 0 && !curHasVcl_ && cur_.offset + cur_.size == pos) return true;
        return sliceContinues(pos, ni);
    }

    // An AV1 block after damage: compared with the stream's settings. One byte of type and a length are too little for that.
    bool av1Plausible(u64 pos, const NalInfo& a) {
        size_t got = 0;
        const u8* d = f_.at(pos, 512, &got);
        if (!d) return false;
        ObuInfo o;
        if (!parseObu(d, got, o)) return false;
        if (a.type == 1) {
            // Settings in the stream may differ from those in the sample in small ways, so the meaning is compared,
            // and a keyframe must follow them.
            Av1Seq s;
            if (o.total >= got || !parseAv1Seq(d, got, s) || !s.valid) return false;
            if (av1Seq_.valid && s.orderHintBits != av1Seq_.orderHintBits) return false;
            ObuInfo fr;
            if (!parseObu(d + o.total, got - size_t(o.total), fr) || !fr.isFrame) return false;
            return (d[size_t(o.total) + fr.payloadAt] & 0xE0) == 0;  // a keyframe, not a display of a ready frame
        }
        if (!av1Seq_.valid || !av1Seq_.checkable || !o.isFrame) return true;
        if (d[o.payloadAt] & 0x80) return o.total <= 8;  // showing a ready frame takes a couple of bytes
        Av1FrameBits bits;
        if (!readAv1FrameBits(d + o.payloadAt, got - o.payloadAt, av1Seq_, bits)) return false;
        if (bits.sizeOverride) return false;
        if (av1Known_ && bits.disableCdf != av1DisableCdf_) return false;
        if (av1HintCount_ && bits.orderHint >= 0 && av1Seq_.orderHintBits) {
            // The frame number is close to one of the recent ones. Compared with several at once: a false frame must not derail the checks of the others.
            const int mod = 1 << av1Seq_.orderHintBits;
            bool near = false;
            for (int i = 0; i < std::min(av1HintCount_, 8); ++i) {
                const int diff = (bits.orderHint - av1Hints_[i] + mod) % mod;
                near = near || diff <= 32 || mod - diff <= 32;
            }
            if (!near) return false;
        }
        return true;
    }

    // An AV1 block that may be followed by audio without lengths. Random audio bytes easily pass the next-block check,
    // and a length made from them can be anything and swallow real frames, so the block itself is examined.
    bool av1BeforeUnframed(u64 pos, u64 len, const NalInfo& ni) {
        // A keyframe or settings come first: nothing can be trusted before them.
        if (r_.video.empty() && !curHasVcl_ && !ni.isKeyNal && ni.type != 1 && ni.type != 2 && ni.type != 5) return false;
        if (!r_.video.empty() && len > maxFrameSeen_ * 4 + 64 * 1024) return false;
        // A keyframe is the largest in the stream: a tiny one is not real, even if the rest matched.
        if (ni.isKeyNal && len < 4096 && len < maxFrameSeen_ / 32) return false;
        u64 l;
        NalInfo b;
        bool obuNext = nalAt(pos + len, l, b);
        // By one header byte, an AV1 block looks like random data about one time in seven, so the next
        // block must look real as well. Service blocks are checked by what follows them.
        if (obuNext && b.type != 4 && b.type != 2) {
            if (b.strict) {
                obuNext = av1Plausible(pos + len, b);
            } else {
                u64 l2;
                NalInfo c;
                obuNext = nalAt(pos + len + l, l2, c) && c.strict;
            }
        }
        if (!obuNext && audioKind_ == AudioKind::Opus && p_.audio->haveFirstByte) {
            size_t got = 0;
            const u8* d = f_.at(pos + len, 1, &got);
            if (!d || !got || !opusTocKnown(d[0])) return false;
        }
        if (ni.type == 4) return curHasVcl_ && cur_.offset + cur_.size == pos;  // tile parts continue their frame header
        if (!ni.strict) return obuNext;                                         // service blocks do not live on their own
        if (!av1Plausible(pos, ni)) return false;
        if (ni.type == 3) {
            // A frame header needs data right after it. The exception is showing a ready frame: it has no data.
            size_t got = 0;
            const u8* d = f_.at(pos, 16, &got);
            ObuInfo o;
            if (!d || !parseObu(d, got, o) || o.payloadAt >= got) return false;
            if (!(d[o.payloadAt] & 0x80)) return obuNext && b.type == 4;
        }
        return true;
    }

    void noteAv1Frame(u64 pos) {
        if (!av1Seq_.valid || !av1Seq_.checkable) return;
        size_t got = 0;
        const u8* d = f_.at(pos, 64, &got);
        ObuInfo o;
        if (!d || !parseObu(d, got, o) || !o.isFrame || (d[o.payloadAt] & 0x80)) return;
        Av1FrameBits bits;
        if (!readAv1FrameBits(d + o.payloadAt, got - o.payloadAt, av1Seq_, bits)) return;
        if (!av1Known_) {
            av1Known_ = true;
            av1DisableCdf_ = bits.disableCdf;
        }
        if (bits.orderHint >= 0) av1Hints_[av1HintCount_++ % 8] = bits.orderHint;
    }

    // The start of a frame missing its end. Needed only where the gap between frames counts as audio.
    bool cutFrameAt(u64 pos) {
        if (audioKind_ != AudioKind::Pcm && audioKind_ != AudioKind::Opus) return false;
        // Only at the very end and only if the rest is shorter than a usual frame: similar bytes occur all the time in audio.
        if (r_.video.empty()) return false;
        u64 biggest = 0;
        const size_t look = std::min<size_t>(r_.video.size(), 64);
        for (size_t i = r_.video.size() - look; i < r_.video.size(); ++i) biggest = std::max<u64>(biggest, r_.video[i].size);
        if (p_.end - pos > biggest * 2 + 4096) return false;
        size_t got = 0;
        const u8* d = f_.at(pos, 64, &got);
        if (!d || got < 44) return false;
        switch (v_.codec) {
            case VideoCodec::ProRes: {
                const u64 l = proresFrameLength(d, got, v_.width, v_.height);
                return l && pos + l > p_.end;
            }
            case VideoCodec::DnxHd:
                return v_.fixedFrameSize && pos + v_.fixedFrameSize > p_.end && dnxHeaderValid(d, got, v_.width, v_.height);
            case VideoCodec::Mjpeg:
                if (d[0] != 0xFF || d[1] != 0xD8 || d[2] != 0xFF) return false;
                return (d[3] & 0xF0) == 0xE0 || d[3] == 0xDB || d[3] == 0xFE || d[3] == 0xC0;
            case VideoCodec::H264:
            case VideoCodec::H265: {
                u64 l = 0;
                for (int i = 0; i < lenSize_; ++i) l = (l << 8) | d[i];
                if (l < 16 || l > biggest * 4 + 4096 || pos + lenSize_ + l <= p_.end) return false;
                // In a short recording "near the end" is half the file: audio there can read like a cut keyframe.
                if (looksLikePcm(pos)) return false;
                NalInfo ni;
                if (!classifyNal(v_.codec, d + lenSize_, got - size_t(lenSize_), ni) || !ni.isVcl) return false;
                return sliceContinues(pos, ni);
            }
            default:
                return false;
        }
    }

    // The strict check for searching after damage: two units in a row and a clear slice.
    bool strongVideoAt(u64 pos) {
        u64 l1, l2;
        NalInfo a, b;
        if (!nalAt(pos, l1, a)) return false;
        u64 next = pos + l1;
        if (!nal_) {
            if (!a.strict) return false;
            if (a.wholeFrame || v_.codec == VideoCodec::Vp9) return true;
            if (next + 16 >= p_.end) return false;
            if (!av1Plausible(pos, a)) return false;
            if ((audioKind_ == AudioKind::Opus || audioKind_ == AudioKind::Pcm) && !av1BeforeUnframed(pos, l1, a)) return false;
            if (nalAt(next, l2, b)) return b.isVcl || b.isParamOrPrefix;
            if (framedAudio_ || audioKind_ == AudioKind::Opus) return audioFollows(next);
            return audioKind_ == AudioKind::Pcm;
        }
        if (next + 16 >= p_.end) return false;
        // Audio takes a whole number of samples, so a frame after it starts only on their boundary. The exception is damage:
        // a wiped range throws the count off, and without this no more frames would be found until the end of the file. Such a frame does
        // not look like audio, and another video block must follow it right away.
        const bool offGrid = audioKind_ == AudioKind::Pcm && (pos - gapFrom_) % pcmUnit_ != 0;
        if (offGrid && (looksLikePcm(pos) || (l1 < 768 && !nalAt(next, l2, b)))) return false;
        if (!nalAt(next, l2, b)) {
            if (metadataAt(next)) {
                // The last frame of a portion: nothing but its own header can confirm it.
                if (!a.isVcl) return false;
                size_t got = 0;
                const u8* d = f_.at(pos + lenSize_, 96, &got);
                SliceHeader sh;
                if (d) parseSliceHeader(v_, d, got, a, sh);
                return sh.valid;
            }
            if (framedAudio_) {
                size_t al = audioAt(next);
                if (!al) return false;
                u64 l3;
                NalInfo c;
                return audioAt(next + al) != 0 || nalAt(next + al, l3, c);
            }
            if (audioKind_ == AudioKind::Opus) return opusTocOk(next) && sliceContinues(pos, a);
            if (audioKind_ == AudioKind::Pcm) return l1 >= 768 && !looksLikePcm(pos) && sliceContinues(pos, a);
            return false;
        }
        if (a.isVcl) {
            size_t got = 0;
            const u8* d = f_.at(pos + lenSize_, 96, &got);
            SliceHeader sh;
            if (d) parseSliceHeader(v_, d, got, a, sh);
            if (!sh.valid) return false;
        }
        return true;
    }

    // A long block must be followed by a solid structure: video, a container service block, or two audio frames.
    bool strongNextAt(u64 next) {
        u64 box = 0;
        if (structuralBoxAt(next, box)) return true;
        if (metadataAt(next)) return true;
        if (cameraBlockAt(next) || metaBlocksAt(next) || protobufRunAt(next)) return true;
        if (strongVideoAt(next)) return true;
        if (framedAudio_) {
            size_t al = audioAt(next);
            if (!al) return false;
            u64 l;
            NalInfo ni;
            return audioAt(next + al) != 0 || nalAt(next + al, l, ni);
        }
        return audioKind_ != AudioKind::None;
    }

    // Audio that cannot be separated may remain after a VP9 frame. It does not bother the decoder unless the last byte looks like
    // a superframe marker: then the decoder looks for an index that is not there and loses the frame. By the standard, a real frame
    // does not end this way, and a real superframe has the same marker at the start of the index too.
    void trimVp9Tail() {
        for (int i = 0; i < 64 && cur_.size > 16; ++i) {
            size_t got = 0;
            const u8* d = f_.at(cur_.offset + cur_.size - 1, 1, &got);
            if (!d || !got) return;
            const u8 mark = d[0];
            if ((mark & 0xE0) != 0xC0) return;
            const u32 index = 2 + (((mark >> 3) & 3) + 1) * ((mark & 7) + 1);
            if (cur_.size > index) {
                const u8* h = f_.at(cur_.offset + cur_.size - index, 1, &got);
                if (h && got && h[0] == mark) return;
            }
            --cur_.size;
        }
    }

    void closeFrame() {
        curShown_ = false;
        curFields_ = 0;
        if (cur_.size == 0) return;
        if (curHasVcl_) {
            if (v_.codec == VideoCodec::Vp9) trimVp9Tail();
            r_.video.push_back(cur_);
            maxFrameSeen_ = std::max<u64>(maxFrameSeen_, cur_.size);
        } else {
            r_.skippedBytes += cur_.size;  // SEI/AUD without the frame itself
            r_.recognizedBytes -= cur_.size;
        }
        cur_ = VideoSample{};
        curHasVcl_ = false;
    }

    // Blocks of codecs without NAL: a frame ends where the shown frame (AV1, VP9) or the block itself (ProRes, JPEG, DNx) ended.
    void consumeUnit(u64 pos, u64 len, const NalInfo& ni) {
        bool startNew = false;
        if (ni.wholeFrame) startNew = curHasVcl_ && curFields_ >= v_.fieldsPerSample;
        else startNew = curShown_ && ni.frameStart;
        if (startNew) closeFrame();
        if (cur_.size != 0 && cur_.offset + cur_.size != pos) closeFrame();
        if (cur_.size == 0) {
            cur_.offset = pos;
            cur_.audioBefore = u32(r_.audio.size());
        }
        cur_.size += u32(len);
        r_.recognizedBytes += len;
        if (ni.isVcl) {
            if (!curHasVcl_) curHasVcl_ = true;
            if (ni.isKeyNal) cur_.key = true;
            ++r_.goodSlices;
        }
        if (ni.wholeFrame) ++curFields_;
        if (ni.frameStart && ni.isVcl && ni.shown) curShown_ = true;
        if (v_.codec == VideoCodec::Av1 && ni.isVcl && ni.frameStart) noteAv1Frame(pos);
        r_.lastEnd = pos + len;
    }

    void consumeNal(u64 pos, u64 len, const NalInfo& ni) {
        if (!nal_) {
            consumeUnit(pos, len, ni);
            return;
        }
        bool startNew = false;
        SliceHeader sh;
        if (ni.isVcl) {
            size_t got = 0;
            const u8* d = f_.at(pos + lenSize_, 96, &got);
            if (d) parseSliceHeader(v_, d, got, ni, sh);
            if (sh.valid) ++r_.goodSlices; else ++r_.badSlices;
            startNew = curHasVcl_ && sh.firstInPicture;
        } else if (ni.isParamOrPrefix) {
            startNew = curHasVcl_;
        }
        if (startNew) closeFrame();
        if (cur_.size == 0) {
            cur_.offset = pos;
            cur_.audioBefore = u32(r_.audio.size());
        } else if (cur_.offset + cur_.size != pos) {
            // There is a hole between NALs of one frame: a new frame starts so that the sample size does not lie.
            closeFrame();
            cur_.offset = pos;
            cur_.audioBefore = u32(r_.audio.size());
        }
        cur_.size += u32(len);
        r_.recognizedBytes += len;
        if (ni.isVcl && !curHasVcl_) {
            curHasVcl_ = true;
            cur_.key = ni.isKeyNal;
            cur_.nalType = u8(ni.type);
            cur_.temporalId = u8(ni.temporalId);
            cur_.pocLsb = sh.pocLsb;
            cur_.refPic = v_.codec == VideoCodec::H264 ? ni.refIdc != 0 : (ni.type > 9 || (ni.type & 1) != 0);
            cur_.idr = v_.codec == VideoCodec::H264 ? ni.type == 5 : (ni.type == 19 || ni.type == 20);
            noteFrameNum(sh);
            if (v_.codec == VideoCodec::H265 && sh.valid) {
                lastPoc_ = sh.pocLsb;
                havePoc_ = true;
            }
        } else if (ni.isVcl && ni.isKeyNal) {
            cur_.key = true;
        }
        r_.lastEnd = pos + len;
    }

    // Frame numbers must go in a row. With foreign settings the wrong bits are read, and the numbers jump.
    void noteFrameNum(const SliceHeader& sh) {
        if (v_.codec != VideoCodec::H264 || !v_.parsed || sh.frameNum < 0) return;
        if (haveFrameNum_) {
            int maxN = 1 << v_.log2MaxFrameNum;
            int diff = (sh.frameNum - lastFrameNum_ + maxN) % maxN;
            if (cur_.idr || diff <= 1) ++r_.frameNumOk;
            else ++r_.frameNumBreaks;
        }
        lastFrameNum_ = sh.frameNum;
        haveFrameNum_ = true;
    }

    struct OpusGap {
        u64 from = 0;
        u64 size = 0;
        size_t framesBefore = 0;
    };

    // Opus packets have no length. All the gaps between frames are remembered and split into packets at the end,
    // when the whole file is visible: packets have an almost identical first byte and similar sizes, and time sets their count.
    void splitOpusGaps() {
        if (opusGaps_.empty()) return;
        const TrackInfo& a = *p_.audio;
        const TrackInfo& vt = *p_.video;
        const double mean = a.sampleCount ? double(a.totalBytes) / a.sampleCount : 0.0;
        std::vector<size_t> counts(opusGaps_.size(), 1);
        if (!a.fixedSampleSize && mean >= 1) {
            for (size_t i = 0; i < counts.size(); ++i) counts[i] = std::max<size_t>(1, size_t(double(opusGaps_[i].size) / mean + 0.5));
            if (vt.evenRate() && vt.timescale && a.audioStep() && a.timescale) {
                // Recordings with an even rate: the packet count grows evenly, only the total offset is unknown. It is what gets fitted.
                const double perFrame = (double(vt.mainDelta) / vt.timescale) / (double(a.audioStep()) / a.timescale);
                double bestCost = 1e300, bestPhase = 0;
                for (double phase = -8; phase <= 8; phase += 0.05) {
                    double cost = 0;
                    long long total = 0;
                    for (const auto& g : opusGaps_) {
                        const long long upto = std::llround(double(g.framesBefore) * perFrame + phase);
                        const long long k = std::max<long long>(1, upto - total);
                        total += k;
                        const double e = double(g.size) - double(k) * mean;
                        cost += e * e;
                    }
                    if (cost < bestCost) {
                        bestCost = cost;
                        bestPhase = phase;
                    }
                }
                long long total = 0;
                for (size_t i = 0; i < counts.size(); ++i) {
                    const long long upto = std::llround(double(opusGaps_[i].framesBefore) * perFrame + bestPhase);
                    const long long k = std::max<long long>(1, upto - total);
                    total += k;
                    // If time and size differ a lot, the recording program stores audio in larger pieces: size is trusted.
                    if (std::llabs(k - (long long)counts[i]) <= 1) counts[i] = size_t(k);
                }
            }
        }
        std::vector<AudioSample> out;
        for (size_t i = 0; i < opusGaps_.size(); ++i) splitOpusGap(opusGaps_[i].from, opusGaps_[i].size, counts[i], out);
        r_.audio = std::move(out);
        // Now it is possible to tell for each video frame how much audio lies before it.
        size_t ai = 0;
        for (auto& v : r_.video) {
            while (ai < r_.audio.size() && r_.audio[ai].offset < v.offset) ++ai;
            v.audioBefore = u32(ai);
        }
    }

    void splitOpusGap(u64 from, u64 gap, size_t k, std::vector<AudioSample>& out) {
        const TrackInfo& a = *p_.audio;
        if (a.fixedSampleSize) {
            const u32 s = a.fixedSampleSize;
            for (u64 off = from; off + s <= from + gap; off += s) out.push_back(AudioSample{off, s});
            return;
        }
        const double mean = a.sampleCount ? double(a.totalBytes) / a.sampleCount : 0.0;
        if (k <= 1 || mean < 1 || gap > 16 * 1024 * 1024) {
            out.push_back(AudioSample{from, u32(gap)});
            return;
        }
        size_t got = 0;
        const u8* d = f_.at(from, size_t(gap), &got);
        if (!d || got < gap) return;
        std::vector<u32> cand;
        cand.push_back(0);
        for (u32 i = 1; i < gap; ++i) {
            if (opusTocKnown(d[i])) cand.push_back(i);
        }
        if (cand.size() < k) {
            // At this point of the recording the mode differs from the sample: related first bytes fit too.
            cand.resize(1);
            for (u32 i = 1; i < gap; ++i) {
                if (opusTocMatch(d[i])) cand.push_back(i);
            }
        }
        const size_t parts = std::min(k, cand.size());
        if (parts <= 1) {
            out.push_back(AudioSample{from, u32(gap)});
            return;
        }
        const size_t n = cand.size();
        // The exact search below takes about parts * n * n / 2 steps. Normal recordings stay far below these limits, but a
        // wiped range can look like megabytes of audio, and there the search would take hours and a lot of memory.
        // Such audio is damaged anyway, so evenly spaced cuts are enough for it.
        constexpr double kStepsPerGap = 3e8;
        constexpr double kStepsPerFile = 1e11;
        const double steps = double(parts) * double(n) * double(n) * 0.5;
        if (steps > kStepsPerGap || opusSteps_ + steps > kStepsPerFile) {
            size_t next = 1;
            u32 last = 0;
            for (size_t part = 1; part < parts; ++part) {
                const double target = double(gap) * double(part) / double(parts);
                while (next + 1 < n && double(cand[next]) < target) ++next;
                size_t pick = next;
                if (pick > 1 && cand[pick - 1] > last && target - double(cand[pick - 1]) < double(cand[pick]) - target) --pick;
                if (cand[pick] <= last) continue;
                out.push_back(AudioSample{from + last, cand[pick] - last});
                last = cand[pick];
            }
            out.push_back(AudioSample{from + last, u32(gap) - last});
            return;
        }
        opusSteps_ += steps;
        // The smallest sum of squared deviations: dp[parts][boundary].
        const double inf = 1e30;
        std::vector<double> prev(n + 1, inf), now(n + 1, inf);
        std::vector<std::vector<u32>> back(parts + 1, std::vector<u32>(n + 1, 0));
        prev[0] = 0;
        auto at = [&](size_t idx) { return idx == n ? u32(gap) : cand[idx]; };
        for (size_t part = 1; part <= parts; ++part) {
            std::fill(now.begin(), now.end(), inf);
            for (size_t end = part; end <= n; ++end) {
                if (part == parts && end != n) continue;
                for (size_t start = part - 1; start < end; ++start) {
                    if (prev[start] >= inf) continue;
                    const double size = double(at(end)) - double(at(start));
                    const double cost = prev[start] + (size - mean) * (size - mean);
                    if (cost < now[end]) {
                        now[end] = cost;
                        back[part][end] = u32(start);
                    }
                }
            }
            prev.swap(now);
        }
        if (prev[n] >= inf) {
            out.push_back(AudioSample{from, u32(gap)});
            return;
        }
        std::vector<u32> cuts;
        size_t e = n;
        for (size_t part = parts; part > 0; --part) {
            cuts.push_back(at(e));
            e = back[part][e];
        }
        cuts.push_back(0);
        std::reverse(cuts.begin(), cuts.end());
        for (size_t i = 0; i + 1 < cuts.size(); ++i) out.push_back(AudioSample{from + cuts[i], cuts[i + 1] - cuts[i]});
    }

    FileView& f_;
    const ScanParams& p_;
    const TaskControl* ctl_;
    const VideoConfig& v_;
    AudioKind audioKind_ = AudioKind::None;
    u32 pcmUnit_ = 4;
    int lenSize_ = 4;
    bool nal_ = true;
    bool framedAudio_ = false;
    u64 audioCachePos_ = ~u64(0);
    size_t audioCacheLen_ = 0;
    u64 unitPos_ = ~u64(0);
    u64 unitLen_ = 0;
    bool unitOk_ = false;
    NalInfo unitInfo_;
    Vp9Params vp9_;
    Av1Seq av1Seq_;
    bool av1Known_ = false;
    bool av1DisableCdf_ = false;
    int av1Hints_[8] = {};
    int av1HintCount_ = 0;
    bool aacFirstMask_ = false;
    bool metadataItems_ = true;
    u64 maxFrameSeen_ = 0;
    u64 vp9AudioWindow_ = 32 * 1024;
    VideoSample cur_;
    bool curHasVcl_ = false;
    bool curShown_ = false;
    int curFields_ = 0;
    bool haveFrameNum_ = false;
    int lastFrameNum_ = 0;
    bool havePoc_ = false;
    int lastPoc_ = 0;
    u64 gapFrom_ = 0;
    u64 pcmGapEnd_ = ~u64(0);
    u64 pcmCarry_ = 0;
    u64 cutFrameFrom_ = ~u64(0);
    bool finishing_ = false;
    std::vector<OpusGap> opusGaps_;
    double opusSteps_ = 0;
    ScanResult r_;
};

ScanResult Scanner::run() {
    u64 pos = p_.start;
    const u64 span = p_.end > p_.start ? p_.end - p_.start : 1;
    u64 nextReport = pos;
    r_.lastEnd = p_.start;

    // With 4 KB blocks the pass starts on a border: the data before it is filler, and a trial in the middle of a file would otherwise
    // start inside a frame and take its bytes for lengths.
    if (p_.chunkAlign && pos % p_.chunkAlign) {
        const u64 border = (pos + p_.chunkAlign - 1) / p_.chunkAlign * p_.chunkAlign;
        if (border < p_.end && (p_.maxFrames || zeroRun(pos, border - pos, false) == border - pos)) {
            r_.leadBytes += border - pos;
            pos = border;
        }
    }

    // A GoPro starts the data with its firmware record ("GPRO", then the camera's name and settings). Its bytes can read as a frame,
    // so everything up to the first "GP" header is taken as the lead.
    if (p_.goproHeaders) {
        size_t got = 0;
        const u8* d = f_.at(pos, 4, &got);
        if (d && got == 4 && memcmp(d, "GPRO", 4) == 0) {
            for (u64 q = pos + 4; q < std::min(p_.end, pos + 4096); ++q) {
                if (goproHeaderAt(q)) {
                    r_.leadBytes += q - pos;
                    pos = q;
                    break;
                }
            }
        }
    }

    while (pos + 2 < p_.end) {
        if (p_.maxFrames && r_.video.size() >= p_.maxFrames) break;
        if (pos >= nextReport) {
            nextReport = pos + 32 * 1024 * 1024;
            if (ctl_) {
                if (ctl_->cancelled()) {
                    r_.cancelled = true;
                    break;
                }
                ctl_->report(double(pos - p_.start) / double(span), tr(S::StageFindingFrames));
            }
        }

        // Service blocks between frames: OBS Hybrid MP4 writes moof+mdat right in the middle of the data.
        u64 boxLen = 0;
        if (structuralBoxAt(pos, boxLen)) {
            closeFrame();
            r_.recognizedBytes += boxLen;
            pos += boxLen;
            continue;
        }
        if (const u64 metadata = metadataAt(pos)) {
            closeFrame();
            r_.recognizedBytes += metadata;
            pos += metadata;
            continue;
        }
        if (const u64 header = cameraBlockAt(pos)) {
            closeFrame();
            r_.recognizedBytes += header;
            pos += header;
            continue;
        }
        if (const u64 blocks = metaBlocksAt(pos)) {
            closeFrame();
            r_.recognizedBytes += blocks;
            pos += blocks;
            continue;
        }

        u64 len = 0;
        NalInfo ni;
        // For a long block one check of the next header is too little: a mistake would cost megabytes of data at once.
        // A ProRes, JPEG or VP9 block is checked more strictly, and long frames are common for them.
        if (nalAt(pos, len, ni) && (len > 1024 * 1024 ? (pos + len + 16 >= p_.end || strongNextAt(pos + len)) : chainAfterNal(pos + len))) {
            // A huge "NAL" where an audio frame also reads is almost certainly false: the start of an audio frame looks like a length.
            // In uncompressed audio and Opus, bytes resembling NALs occur often, and a chain cannot verify them.
            if (!(len > 4 * 1024 * 1024 && audioAt(pos)) && unframedNalOk(pos, len, ni)) {
                consumeNal(pos, len, ni);
                pos += len;
                continue;
            }
        }
        if (framedAudio_) {
            size_t al = audioAt(pos);
            if (al) {
                closeFrame();
                r_.audio.push_back(AudioSample{pos, u32(al)});
                r_.recognizedBytes += al;
                r_.lastEnd = pos + al;
                ++r_.aacFrames;
                pos += al;
                continue;
            }
        }
        if (const u64 records = protobufRunAt(pos)) {
            closeFrame();
            r_.recognizedBytes += records;
            pos += records;
            continue;
        }
        closeFrame();

        // The structure was lost, or this is uncompressed audio: goes to the next solid frame.
        const u64 from = pos;
        // If the search stopped on a false frame and went on, this is still the same audio range.
        if (from != pcmGapEnd_) {
            gapFrom_ = from;
            pcmCarry_ = 0;
        }
        ++pos;
        u64 lastCheck = pos;
        while (pos + 16 < p_.end) {
            u64 anyBox = 0;
            if (structuralBoxAt(pos, anyBox)) break;
            if (cameraBlockAt(pos)) break;
            if (metaBlocksAt(pos)) break;
            // A recorder that gives every frame its own 4 KB block starts frames only on the borders.
            if ((!p_.alignedFrames || pos % p_.chunkAlign == 0) && strongVideoAt(pos)) break;
            if (protobufRunAt(pos)) break;
            if (framedAudio_) {
                size_t al = audioAt(pos);
                if (al && audioAt(pos + al)) break;
            }
            if (cutFrameAt(pos)) {
                // The start of a frame cut off by the end of the file: no audio beyond it, and frame data cannot be taken for audio.
                pos = cutFrameFrom_ = pos;
                break;
            }
            ++pos;
            if (ctl_ && pos - lastCheck > (u64(1) << 24)) {
                lastCheck = pos;
                if (ctl_->cancelled()) {
                    r_.cancelled = true;
                    return r_;
                }
                ctl_->report(double(pos - p_.start) / double(span), tr(S::StageFindingAfterDamage));
            }
        }
        if (pos + 16 >= p_.end) pos = p_.end;
        u64 gap = pos - from;
        if (pos == cutFrameFrom_ && pos < p_.end) {
            // A frame fragment at the very end is not parsed: the rest counts as the tail.
            r_.tailBytes += p_.end - pos;
            finishing_ = true;
        }
        if (audioKind_ == AudioKind::Pcm && pos < p_.end && p_.timecodeCounters) {
            // Canon ends each portion of audio with the time codes of the coming frames: 4-byte counters that grow by one.
            // As audio they would be noise, and every later sample would shift.
            const u64 counters = counterRunBefore(from, pos);
            gap -= counters;
            r_.recognizedBytes += counters;
        }
        if (audioKind_ == AudioKind::Pcm) {
            u64 audioFrom = from, audioLen = gap;
            if (p_.chunkAlign && pos < p_.end) trimAlignFiller(audioFrom, audioLen, pos);
            if (audioFrom != from) pcmCarry_ = 0;  // the filler breaks the run of samples
            if (audioLen >= 64 * 1024 && pcmGapDamaged(audioFrom, audioLen)) ++r_.damagedAudioGaps;
            // Uncompressed audio: the whole gap between frames is audio. It is cut into blocks of a whole number of samples.
            const u64 total = audioLen + pcmCarry_;
            u64 usable = total - total % pcmUnit_;
            u64 off = audioFrom - pcmCarry_;
            pcmCarry_ = total % pcmUnit_;
            pcmGapEnd_ = pos;
            while (usable > 0) {
                u32 piece = u32(std::min<u64>(usable, u64(pcmUnit_) * 4096));
                r_.audio.push_back(AudioSample{off, piece});
                off += piece;
                usable -= piece;
            }
            r_.recognizedBytes += gap;
            r_.lastEnd = from + gap;
        } else if (audioKind_ == AudioKind::Opus) {
            if (pos >= p_.end) {
                r_.tailBytes += gap;  // the packet was cut off together with the recording
            } else {
                opusGaps_.push_back(OpusGap{from, gap, r_.video.size()});
                r_.recognizedBytes += gap;
                r_.lastEnd = from + gap;
            }
        } else if (audioKind_ == AudioKind::Opaque) {
            // Audio that cannot be read: the gap between frames is taken for it, unless the gap holds wiped data.
            // Then a frame was lost there, and the frames after it up to a keyframe may refer to it.
            if (pos < p_.end && gap >= 16 * 1024 && zeroRunIn(from, gap, 16 * 1024)) {
                r_.skippedBytes += gap;
                ++r_.resyncs;
                if (r_.gaps.size() < 16) r_.gaps.emplace_back(from, gap);
            } else {
                r_.recognizedBytes += gap;
            }
        } else if (pos >= p_.end) {
            r_.tailBytes += gap;  // no more frames: this is an unfinished end, not damage in the middle
        } else if (r_.video.empty() && r_.audio.empty() && gap < 4096) {
            r_.leadBytes += gap;  // a placeholder before the first frame: not damage either
        } else {
            r_.skippedBytes += gap;
            ++r_.resyncs;
            if (r_.gaps.size() < 16) r_.gaps.emplace_back(from, gap);
        }
        if (finishing_) break;
    }
    closeFrame();
    if (audioKind_ == AudioKind::Opus) splitOpusGaps();
    return r_;
}

} // namespace

ScanResult scanMedia(FileView& f, const ScanParams& p, const TaskControl* ctl) {
    Scanner s(f, p, ctl);
    return s.run();
}

} // namespace mr
