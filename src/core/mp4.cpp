#include "mp4.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>
#include <regex>

namespace mr {

namespace {

constexpr u32 fcc(const char (&s)[5]) {
    return (u32(u8(s[0])) << 24) | (u32(u8(s[1])) << 16) | (u32(u8(s[2])) << 8) | u32(u8(s[3]));
}

struct Box {
    u32 type = 0;
    const u8* body = nullptr;
    size_t size = 0;
};

// Walks nested boxes inside memory that was already read.
struct BoxIter {
    const u8* p;
    const u8* end;
    bool next(Box& b) {
        if (end - p < 8) return false;
        u64 sz = rd32(p);
        size_t hs = 8;
        if (sz == 1) {
            if (end - p < 16) return false;
            sz = rd64(p + 8);
            hs = 16;
        } else if (sz == 0) {
            sz = u64(end - p);
        }
        if (sz < hs || sz > u64(end - p)) return false;
        b.type = rd32(p + 4);
        b.body = p + hs;
        b.size = size_t(sz - hs);
        p += sz;
        return true;
    }
};

bool findBox(const u8* p, size_t n, u32 type, Box& out) {
    BoxIter it{p, p + n};
    Box b;
    while (it.next(b)) {
        if (b.type == type) {
            out = b;
            return true;
        }
    }
    return false;
}

bool isPrintableFourcc(const u8* t) {
    for (int i = 0; i < 4; ++i) {
        if (!((t[i] >= 32 && t[i] < 127) || t[i] == 0xA9)) return false;
    }
    return true;
}

std::string fourccStr(const u8* t) {
    std::string s;
    for (int i = 0; i < 4; ++i) s.push_back(t[i] >= 32 && t[i] < 127 ? char(t[i]) : '?');
    return s;
}

// Finds a tag inside any range (needed for esds inside wave in MOV)
const u8* findTag(const u8* p, size_t n, const char* tag) {
    if (n < 4) return nullptr;
    for (size_t i = 0; i + 4 <= n; ++i) {
        if (memcmp(p + i, tag, 4) == 0) return p + i;
    }
    return nullptr;
}

// Reads the length of an MPEG-4 descriptor (up to 4 bytes of 7 bits)
bool readDescLen(const u8*& p, const u8* end, u32& len) {
    len = 0;
    for (int i = 0; i < 4; ++i) {
        if (p >= end) return false;
        u8 b = *p++;
        len = (len << 7) | (b & 0x7F);
        if (!(b & 0x80)) return true;
    }
    return true;
}

bool findAsc(const u8* esdsBody, size_t n, const u8*& asc, size_t& ascLen) {
    // Version/flags (4 bytes), then ES_Descriptor (tag 3) -> DecoderConfig (4) -> DecoderSpecificInfo (5)
    if (n < 4) return false;
    const u8* p = esdsBody + 4;
    const u8* end = esdsBody + n;
    while (p < end) {
        u8 tag = *p++;
        u32 len = 0;
        if (!readDescLen(p, end, len)) return false;
        if (tag == 3) {
            if (end - p < 3) return false;
            u8 flags = p[2];
            p += 3;
            if (flags & 0x80) p += 2;
            if (flags & 0x40) {
                if (p >= end) return false;
                p += size_t(*p) + 1;
            }
            if (flags & 0x20) p += 2;
            continue;
        }
        if (tag == 4) {
            if (end - p < 13) return false;
            p += 13;
            continue;
        }
        if (tag == 5) {
            if (u64(end - p) < len) return false;
            asc = p;
            ascLen = len;
            return true;
        }
        if (u64(end - p) < len) return false;
        p += len;
    }
    return false;
}

void parseAvcC(const u8* c, size_t n, VideoConfig& v) {
    if (n < 7) return;
    v.codec = VideoCodec::H264;
    v.nalLengthSize = (c[4] & 3) + 1;
    size_t p = 5;
    int spsCount = c[p++] & 31;
    for (int i = 0; i < spsCount && p + 2 <= n; ++i) {
        size_t l = rd16(c + p);
        p += 2;
        if (p + l > n) return;
        v.sps.emplace_back(c + p, c + p + l);
        p += l;
    }
    if (p >= n) return;
    int ppsCount = c[p++];
    for (int i = 0; i < ppsCount && p + 2 <= n; ++i) {
        size_t l = rd16(c + p);
        p += 2;
        if (p + l > n) return;
        v.pps.emplace_back(c + p, c + p + l);
        p += l;
    }
}

void parseHvcC(const u8* c, size_t n, VideoConfig& v) {
    if (n < 23) return;
    v.codec = VideoCodec::H265;
    v.nalLengthSize = (c[21] & 3) + 1;
    int arrays = c[22];
    size_t p = 23;
    for (int a = 0; a < arrays && p + 3 <= n; ++a) {
        int type = c[p] & 0x3F;
        int count = int(rd16(c + p + 1));
        p += 3;
        for (int i = 0; i < count && p + 2 <= n; ++i) {
            size_t l = rd16(c + p);
            p += 2;
            if (p + l > n) return;
            if (type == 32) v.vps.emplace_back(c + p, c + p + l);
            else if (type == 33) v.sps.emplace_back(c + p, c + p + l);
            else if (type == 34) v.pps.emplace_back(c + p, c + p + l);
            p += l;
        }
    }
}

void parseStsdEntry(const Box& stsd, TrackInfo& t) {
    t.stsd.assign(stsd.body, stsd.body + stsd.size);
    if (stsd.size < 16) return;
    const u8* e = stsd.body + 8;
    u32 eSize = rd32(e);
    if (eSize < 16 || eSize > stsd.size - 8) eSize = u32(stsd.size - 8);
    t.fourcc = fourccStr(e + 4);
    if (t.isVideo) {
        const std::string& f = t.fourcc;
        if (eSize >= 36) {
            t.video.width = int(rd16(e + 32));
            t.video.height = int(rd16(e + 34));
        }
        if (f == "apch" || f == "apcn" || f == "apcs" || f == "apco" || f == "ap4h" || f == "ap4x") {
            t.video.codec = VideoCodec::ProRes;
            return;
        }
        if (f == "jpeg" || f == "mjpa" || f == "MJPG" || f == "mjpg" || f == "AVDJ" || f == "dmb1") {
            t.video.codec = VideoCodec::Mjpeg;
            if (const u8* fl = findTag(e + 8, eSize - 8, "fiel")) {
                if (size_t(e + eSize - fl) > 5 && fl[4] == 2) t.video.fieldsPerSample = 2;
            }
            return;
        }
        if (f == "AVdn" || f == "AVdh") {
            t.video.codec = VideoCodec::DnxHd;
            return;
        }
        if (f == "av01") {
            t.video.codec = VideoCodec::Av1;
            if (const u8* c = findTag(e + 8, eSize - 8, "av1C")) {
                const size_t left = size_t(e + eSize - (c + 4));
                const u32 boxLen = rd32(c - 4);
                const size_t body = std::min<size_t>(boxLen >= 8 ? boxLen - 8 : left, left);
                if (body > 4) t.video.av1ConfigObus.assign(c + 4 + 4, c + 4 + body);
            }
            return;
        }
        if (f == "vp09") {
            t.video.codec = VideoCodec::Vp9;
            if (const u8* c = findTag(e + 8, eSize - 8, "vpcC")) {
                if (size_t(e + eSize - c) > 8) t.video.vp9Profile = c[8];
            }
            return;
        }
        if (const u8* a = findTag(e, eSize, "avcC")) {
            u32 boxLen = rd32(a - 4);
            size_t left = size_t(e + eSize - (a + 4));
            parseAvcC(a + 4, std::min<size_t>(boxLen >= 8 ? boxLen - 8 : left, left), t.video);
        } else if (const u8* h = findTag(e, eSize, "hvcC")) {
            u32 boxLen = rd32(h - 4);
            size_t left = size_t(e + eSize - (h + 4));
            parseHvcC(h + 4, std::min<size_t>(boxLen >= 8 ? boxLen - 8 : left, left), t.video);
        }
        parseParameterSets(t.video);
        return;
    }
    // Audio
    if (eSize >= 36) {
        int version = int(rd16(e + 16));
        t.audioChannels = int(rd16(e + 24));
        int bits = int(rd16(e + 26));
        t.audioRate = int(rd32(e + 32) >> 16);
        const std::string& f = t.fourcc;
        if (f == "mp4a") {
            if (const u8* es = findTag(e, eSize, "esds")) {
                u32 boxLen = rd32(es - 4);
                size_t left = size_t(e + eSize - (es + 4));
                size_t body = std::min<size_t>(boxLen >= 8 ? boxLen - 8 : left, left);
                const u8* asc = nullptr;
                size_t ascLen = 0;
                // Only Main, LC and LTP frames (HE-AAC has an LC base) are read. Low-delay kinds (AAC-LD, AAC-ELD of some phones)
                // and USAC have another syntax: read as LC, they turn into false frames and lost data.
                if (findAsc(es + 4, body, asc, ascLen) && parseAudioSpecificConfig(asc, ascLen, t.aac) &&
                    (t.aac.objectType == 1 || t.aac.objectType == 2 || t.aac.objectType == 4)) {
                    t.audioKind = AudioKind::Aac;
                    if (t.aac.sampleRate > 0) t.audioRate = t.aac.sampleRate;
                    if (t.aac.channels > 0) t.audioChannels = t.aac.channels;
                }
            }
            if (t.audioKind == AudioKind::None) t.audioKind = AudioKind::Opaque;
        } else if (f == "sowt" || f == "twos" || f == "in24" || f == "in32" || f == "fl32" || f == "fl64" ||
                   f == "lpcm" || f == "ipcm" || f == "raw ") {
            t.audioKind = AudioKind::Pcm;
            if (f == "in24") bits = 24;
            if (f == "in32" || f == "fl32") bits = 32;
            if (f == "fl64") bits = 64;
            if (version == 2 && eSize >= 72) {
                t.audioChannels = int(rd32(e + 48));
                t.pcmBytesPerFrame = rd32(e + 64);
            } else {
                t.pcmBytesPerFrame = u32(std::max(1, t.audioChannels) * std::max(8, bits) / 8);
            }
        } else if (f == "ac-3") {
            t.audioKind = AudioKind::Ac3;
        } else if (f == "ec-3") {
            t.audioKind = AudioKind::Eac3;
        } else if (f == "Opus" || f == "opus") {
            t.audioKind = AudioKind::Opus;
        } else if (f == "alac") {
            // The settings are in a nested alac box: right after the name, version and flags.
            // In MOV the name appears once earlier, in the frma box: the real box is told apart by its length.
            t.audioKind = AudioKind::Opaque;
            const u8* from = e + 8;
            const u8* const entryEnd = e + eSize;
            while (from < entryEnd) {
                const u8* c = findTag(from, size_t(entryEnd - from), "alac");
                if (!c) break;
                if (rd32(c - 4) >= 32 && entryEnd - c > 8 && parseAlacConfig(c + 8, size_t(entryEnd - (c + 8)), t.alac)) {
                    t.audioKind = AudioKind::Alac;
                    break;
                }
                from = c + 4;
            }
        } else if (f == "fLaC") {
            t.audioKind = AudioKind::Flac;
            if (const u8* c = findTag(e + 8, eSize - 8, "dfLa")) {
                // Version and flags, the box header, then STREAMINFO with the largest frame size at offset 7.
                if (size_t(e + eSize - c) > 4 + 4 + 4 + 10) t.maxAudioFrame = rd24(c + 4 + 4 + 4 + 7);
            }
        } else {
            t.audioKind = AudioKind::Opaque;
        }
    } else {
        t.audioKind = AudioKind::Opaque;
    }
}

bool parseTrak(const Box& trak, TrackInfo& t) {
    Box mdia, hdlr, mdhd, minf, stbl, tkhd;
    if (!findBox(trak.body, trak.size, fcc("mdia"), mdia)) return false;
    if (!findBox(mdia.body, mdia.size, fcc("hdlr"), hdlr) || hdlr.size < 12) return false;
    u32 handler = rd32(hdlr.body + 8);
    if (handler != fcc("vide") && handler != fcc("soun")) return false;
    t.isVideo = handler == fcc("vide");

    if (findBox(trak.body, trak.size, fcc("tkhd"), tkhd) && tkhd.size >= 84) {
        size_t off = tkhd.body[0] == 1 ? 12 : 0;
        if (tkhd.size >= 84 + off) {
            memcpy(t.matrix, tkhd.body + 40 + off, 36);
            t.tkhdWidth = rd32(tkhd.body + 76 + off);
            t.tkhdHeight = rd32(tkhd.body + 80 + off);
        }
    }
    if (findBox(mdia.body, mdia.size, fcc("mdhd"), mdhd) && mdhd.size >= 24) {
        if (mdhd.body[0] == 1 && mdhd.size >= 36) {
            t.timescale = rd32(mdhd.body + 20);
            t.duration = rd64(mdhd.body + 24);
            t.language = u16(rd16(mdhd.body + 32));
        } else {
            t.timescale = rd32(mdhd.body + 12);
            t.duration = rd32(mdhd.body + 16);
            t.language = u16(rd16(mdhd.body + 20));
        }
    }
    if (!findBox(mdia.body, mdia.size, fcc("minf"), minf)) return false;
    if (!findBox(minf.body, minf.size, fcc("stbl"), stbl)) return false;

    Box stsd;
    if (!findBox(stbl.body, stbl.size, fcc("stsd"), stsd)) return false;
    parseStsdEntry(stsd, t);

    Box stts;
    if (findBox(stbl.body, stbl.size, fcc("stts"), stts) && stts.size >= 8) {
        t.sttsEntries = rd32(stts.body + 4);
        if (t.sttsEntries >= 1 && stts.size >= 16) t.firstDelta = rd32(stts.body + 12);
        std::map<u32, u64> byDelta;
        u64 total = 0;
        double ticks = 0;
        const u64 entries = std::min<u64>(t.sttsEntries, (stts.size - 8) / 8);
        for (u64 i = 0; i < entries; ++i) {
            const u32 count = rd32(stts.body + 8 + i * 8);
            const u32 delta = rd32(stts.body + 12 + i * 8);
            byDelta[delta] += count;
            total += count;
            ticks += double(count) * delta;
        }
        u64 most = 0;
        for (const auto& d : byDelta) {
            if (d.second > most) {
                most = d.second;
                t.mainDelta = d.first;
            }
        }
        if (total) {
            t.mainDeltaShare = double(most) / double(total);
            t.meanDelta = ticks / double(total);
        }
        // The rate second by second. Nearly every second must agree with the median one: a phone that slows down in the dark
        // changes its rate by a fifth or more, while the jitter of clock stamps stays within a few hundredths.
        if (t.isVideo && t.timescale && t.meanDelta > 0 && total <= 4u * 1024 * 1024) {
            std::vector<u32> durs;
            durs.reserve(size_t(total));
            for (u64 i = 0; i < entries; ++i) durs.insert(durs.end(), rd32(stts.body + 8 + i * 8), rd32(stts.body + 12 + i * 8));
            const size_t per = std::max<size_t>(1, size_t(std::llround(double(t.timescale) / t.meanDelta)));
            std::vector<std::pair<double, u64>> windows;  // rate and ticks of each second
            for (size_t i = 0; i + per <= durs.size(); i += per) {
                u64 sum = 0;
                for (size_t k = i; k < i + per; ++k) sum += durs[k];
                if (sum) windows.emplace_back(double(per) * t.timescale / double(sum), sum);
            }
            // The first second is left out: phones often start faster (an iPhone 4 gives 30 frames, then 24 per second).
            // When it differs, its intervals are kept: the same camera starts the same way.
            if (windows.size() >= 6) {
                std::vector<double> rates;
                for (size_t w = 1; w < windows.size(); ++w) rates.push_back(windows[w].first);
                std::nth_element(rates.begin(), rates.begin() + std::ptrdiff_t(rates.size() / 2), rates.end());
                const double median = rates[rates.size() / 2];
                size_t agree = 0;
                u64 ticksIn = 0;
                for (size_t w = 1; w < windows.size(); ++w) {
                    if (std::fabs(windows[w].first - median) / median <= 0.03) {
                        ++agree;
                        ticksIn += windows[w].second;
                    }
                }
                if (agree * 10 >= (windows.size() - 1) * 9 && ticksIn) {
                    t.steadyFps = double(agree * per) * t.timescale / double(ticksIn);
                    if (std::fabs(windows[0].first - t.steadyFps) / t.steadyFps > 0.03) t.startDeltas.assign(durs.begin(), durs.begin() + std::ptrdiff_t(per));
                }
            }
        }
    }
    // AAC (Main, LC, LTP) and AC-3 frames hold a fixed number of samples. The table must agree with it on average,
    // otherwise the track counts time in some other way and its own intervals are kept.
    if (!t.isVideo && t.timescale && t.meanDelta > 0) {
        u64 samples = 0, rate = 0;
        if (t.audioKind == AudioKind::Aac && (t.aac.objectType == 1 || t.aac.objectType == 2 || t.aac.objectType == 4)) {
            samples = u64(t.aac.frameSamples);
            rate = u64(t.aac.sampleRate);
        } else if (t.audioKind == AudioKind::Ac3 && t.audioRate > 0) {
            samples = 1536;
            rate = u64(t.audioRate);
        }
        if (samples && rate && samples * t.timescale % rate == 0) {
            const double d = double(samples * t.timescale / rate);  // with SBR the track may count at twice the base rate: 2048
            if (std::fabs(t.meanDelta - d) / d < 0.06) t.codecDelta = u32(d);
        }
    }
    Box tmp;
    t.hasCtts = findBox(stbl.body, stbl.size, fcc("ctts"), tmp);
    t.hasStss = findBox(stbl.body, stbl.size, fcc("stss"), tmp);

    // stsz + stco/co64 + stsc: needed to check that the samples really lie inside the file.
    Box stsz;
    if (findBox(stbl.body, stbl.size, fcc("stsz"), stsz) && stsz.size >= 12) {
        t.fixedSampleSize = rd32(stsz.body + 4);
        t.sampleCount = rd32(stsz.body + 8);
        if (t.fixedSampleSize) {
            t.totalBytes = u64(t.fixedSampleSize) * t.sampleCount;
            t.firstSampleSize = t.fixedSampleSize;
            t.maxSampleSize = t.fixedSampleSize;
        } else if (stsz.size >= 12 + u64(t.sampleCount) * 4) {
            for (u32 i = 0; i < t.sampleCount; ++i) {
                const u32 s = rd32(stsz.body + 12 + size_t(i) * 4);
                t.totalBytes += s;
                t.maxSampleSize = std::max(t.maxSampleSize, s);
            }
            if (t.sampleCount) t.firstSampleSize = rd32(stsz.body + 12);
        }
        if (t.video.codec == VideoCodec::DnxHd) t.video.fixedFrameSize = t.firstSampleSize;
    }
    Box stsc;
    u32 maxPerChunk = 0;
    if (findBox(stbl.body, stbl.size, fcc("stsc"), stsc) && stsc.size >= 8) {
        u32 n = rd32(stsc.body + 4);
        for (u32 i = 0; i < n && 8 + size_t(i + 1) * 12 <= stsc.size; ++i) {
            maxPerChunk = std::max(maxPerChunk, rd32(stsc.body + 8 + size_t(i) * 12 + 4));
        }
    }
    t.samplesPerChunkMax = maxPerChunk;

    Box co;
    u64 lastChunk = 0;
    bool haveChunk = false;
    if (findBox(stbl.body, stbl.size, fcc("co64"), co) && co.size >= 8) {
        u32 n = rd32(co.body + 4);
        if (n && co.size >= 8 + u64(n) * 8) {
            lastChunk = rd64(co.body + 8 + size_t(n - 1) * 8);
            t.firstChunkOffset = rd64(co.body + 8);
            haveChunk = true;
        }
    } else if (findBox(stbl.body, stbl.size, fcc("stco"), co) && co.size >= 8) {
        u32 n = rd32(co.body + 4);
        if (n && co.size >= 8 + u64(n) * 4) {
            lastChunk = rd32(co.body + 8 + size_t(n - 1) * 4);
            t.firstChunkOffset = rd32(co.body + 8);
            haveChunk = true;
        }
    }
    if (haveChunk) {
        // Recorders that write in 4 KB blocks (Blackmagic HyperDeck) start every chunk on such a border and fill the rest with zeros.
        const bool wide = fcc("co64") == co.type;
        const u32 chunks = rd32(co.body + 4);
        bool aligned = chunks >= 8;
        for (u32 c = 0; c < chunks && aligned; ++c) aligned = (wide ? rd64(co.body + 8 + size_t(c) * 8) : rd32(co.body + 8 + size_t(c) * 4)) % 4096 == 0;
        t.chunksAligned4k = aligned;
        // One entry for all chunks, or a second one only for the last chunk.
        const u32 entries = stsc.size >= 8 ? rd32(stsc.body + 4) : 0;
        if (entries == 1 && stsc.size >= 20) t.evenChunkSamples = rd32(stsc.body + 12);
        if (entries == 2 && stsc.size >= 32 && rd32(stsc.body + 20) == chunks) t.evenChunkSamples = rd32(stsc.body + 12);
    }
    // Where every sample lies: to measure the rate of frames by the sound in the sample's own layout.
    // Uncompressed audio counts single samples and gives no such clock, so it is skipped.
    if (haveChunk && t.audioKind != AudioKind::Pcm && stsz.size >= 12 && stsc.size >= 8 && t.sampleCount <= 8u * 1024 * 1024 &&
        (t.fixedSampleSize || stsz.size >= 12 + u64(t.sampleCount) * 4)) {
        const bool wide = fcc("co64") == co.type;
        const u32 chunks = rd32(co.body + 4);
        const u32 entries = rd32(stsc.body + 4);
        t.sampleOffsets.reserve(t.sampleCount);
        u32 sample = 0, entry = 0;
        for (u32 c = 0; c < chunks && sample < t.sampleCount; ++c) {
            while (entry + 1 < entries && 8 + size_t(entry + 2) * 12 <= stsc.size && rd32(stsc.body + 8 + size_t(entry + 1) * 12) <= c + 1) ++entry;
            if (8 + size_t(entry + 1) * 12 > stsc.size) break;
            const u32 count = rd32(stsc.body + 8 + size_t(entry) * 12 + 4);
            u64 off = wide ? rd64(co.body + 8 + size_t(c) * 8) : rd32(co.body + 8 + size_t(c) * 4);
            for (u32 i = 0; i < count && sample < t.sampleCount; ++i, ++sample) {
                t.sampleOffsets.push_back(off);
                off += t.fixedSampleSize ? t.fixedSampleSize : rd32(stsz.body + 12 + size_t(sample) * 4);
            }
        }
    }
    if (haveChunk && t.sampleCount && stsz.size >= 12) {
        // No need to compute the exact end: the end of the first sample of the last chunk is enough.
        u32 lastSize = t.fixedSampleSize;
        if (!lastSize && stsz.size >= 12 + u64(t.sampleCount) * 4) lastSize = rd32(stsz.body + 12 + size_t(t.sampleCount - 1) * 4);
        t.lastSampleEnd = lastChunk + lastSize;
    }
    if (t.audioKind == AudioKind::Opus && !t.fixedSampleSize && haveChunk && stsc.size >= 8 && stsz.size >= 12 + u64(t.sampleCount) * 4) {
        // Walks the packets through the sample's index, evenly across the recording: the coding mode may change over time.
        const bool wide = fcc("co64") == co.type;
        const u32 chunks = rd32(co.body + 4);
        const u32 entries = rd32(stsc.body + 4);
        const u32 step = std::max<u32>(1, t.sampleCount / 4096);
        u32 sample = 0, entry = 0;
        for (u32 c = 0; c < chunks && sample < t.sampleCount; ++c) {
            while (entry + 1 < entries && 8 + size_t(entry + 2) * 12 <= stsc.size && rd32(stsc.body + 8 + size_t(entry + 1) * 12) <= c + 1) ++entry;
            if (8 + size_t(entry + 1) * 12 > stsc.size) break;
            const u32 count = rd32(stsc.body + 8 + size_t(entry) * 12 + 4);
            u64 off = wide ? rd64(co.body + 8 + size_t(c) * 8) : rd32(co.body + 8 + size_t(c) * 4);
            for (u32 i = 0; i < count && sample < t.sampleCount; ++i, ++sample) {
                const u32 s = rd32(stsz.body + 12 + size_t(sample) * 4);
                t.opusMaxPacket = std::max(t.opusMaxPacket, s);
                if (sample % step == 0) t.opusSampleSpots.push_back(off);
                off += s;
            }
        }
    }
    return true;
}

// Looks for the program's signature in udta, without parsing all the metadata variants.
std::string findWriter(const u8* p, size_t n) {
    static const char* const kNeedles[] = {"Lavf", "OBS Studio", "clipchamp", "iVCam", "Camo", "SplitCam", "Apple", "HandBrake"};
    for (const char* needle : kNeedles) {
        size_t l = strlen(needle);
        for (size_t i = 0; i + l <= n; ++i) {
            if (memcmp(p + i, needle, l) == 0) {
                size_t e = i;
                while (e < n && e - i < 40 && p[e] >= 32 && p[e] < 127) ++e;
                return std::string(reinterpret_cast<const char*>(p + i), e - i);
            }
        }
    }
    return {};
}

void parseMoov(const Bytes& moov, MovieInfo& m) {
    BoxIter it{moov.data(), moov.data() + moov.size()};
    Box b;
    while (it.next(b)) {
        if (b.type == fcc("mvhd") && b.size >= 20) {
            m.movieTimescale = rd32(b.body + (b.body[0] == 1 ? 20 : 12));
            if (!m.movieTimescale) m.movieTimescale = 1000;
        } else if (b.type == fcc("trak")) {
            TrackInfo t;
            if (parseTrak(b, t)) m.tracks.push_back(std::move(t));
            Box mdia, hdlr;
            if (findBox(b.body, b.size, fcc("mdia"), mdia) && findBox(mdia.body, mdia.size, fcc("hdlr"), hdlr) && hdlr.size >= 12 &&
                rd32(hdlr.body + 8) == fcc("tmcd")) {
                Box minf, stbl, stsz;
                if (findBox(mdia.body, mdia.size, fcc("minf"), minf) && findBox(minf.body, minf.size, fcc("stbl"), stbl) &&
                    findBox(stbl.body, stbl.size, fcc("stsz"), stsz) && stsz.size >= 12 && rd32(stsz.body + 4) == 4) {
                    m.timecodeTrack = true;
                }
            }
            if (findBox(b.body, b.size, fcc("mdia"), mdia) && findBox(mdia.body, mdia.size, fcc("hdlr"), hdlr) && hdlr.size >= 12 &&
                rd32(hdlr.body + 8) == fcc("meta")) {
                m.hasTimedMetadata = true;
                Box minf, stbl, stsd, stsz, stsc, co;
                if (findBox(mdia.body, mdia.size, fcc("minf"), minf) && findBox(minf.body, minf.size, fcc("stbl"), stbl)) {
                    if (findBox(stbl.body, stbl.size, fcc("stsd"), stsd) && stsd.size >= 16) {
                        const u32 format = rd32(stsd.body + 12);
                        if (format == fcc("fdsc")) m.goproHeaders = true;
                        if (format == fcc("djmd") || format == fcc("dbgi")) m.protobufMeta = true;
                    }
                    // Equal blocks: their size, how many the first chunk holds and where the first chunks are, to read their starts later.
                    if (!m.metaBlockSize && findBox(stbl.body, stbl.size, fcc("stsz"), stsz) && stsz.size >= 12 && findBox(stbl.body, stbl.size, fcc("stsc"), stsc) &&
                        stsc.size >= 20 && rd32(stsc.body + 4) >= 1) {
                        const u32 fixed = rd32(stsz.body + 4);
                        const bool co64 = findBox(stbl.body, stbl.size, fcc("co64"), co);
                        if ((co64 || findBox(stbl.body, stbl.size, fcc("stco"), co)) && co.size >= 8 && fixed >= 64 && fixed <= 64 * 1024) {
                            const u32 n = std::min<u32>(rd32(co.body + 4), 4);
                            for (u32 i = 0; i < n && 8 + u64(i + 1) * (co64 ? 8 : 4) <= co.size; ++i) {
                                m.metaChunkOffsets.push_back(co64 ? rd64(co.body + 8 + size_t(i) * 8) : rd32(co.body + 8 + size_t(i) * 4));
                            }
                            m.metaBlockSize = fixed;
                            m.metaFirstChunkSamples = rd32(stsc.body + 12);
                        }
                    }
                }
            }
        } else if (b.type == fcc("udta") || b.type == fcc("meta")) {
            if (m.writer.empty()) m.writer = findWriter(b.body, b.size);
        }
    }
    // The rate of frames by the sound in the sample's own layout, the same measure a broken file gets.
    TrackInfo* v = nullptr;
    TrackInfo* a = nullptr;
    for (auto& t : m.tracks) {
        if (t.isVideo && !v) v = &t;
        if (!t.isVideo && !a) a = &t;
    }
    const bool clock = a && (a->audioKind == AudioKind::Aac || a->audioKind == AudioKind::Ac3 || a->audioKind == AudioKind::Eac3 ||
                             a->audioKind == AudioKind::Opus || a->audioKind == AudioKind::Alac || a->audioKind == AudioKind::Flac);
    if (v && clock && a->timescale && a->audioStep() && !v->sampleOffsets.empty() && !a->sampleOffsets.empty()) {
        std::vector<u64> audio = a->sampleOffsets;
        std::sort(audio.begin(), audio.end());
        std::vector<u32> before;
        before.reserve(v->sampleOffsets.size());
        for (u64 off : v->sampleOffsets) before.push_back(u32(std::lower_bound(audio.begin(), audio.end(), off) - audio.begin()));
        v->interleaveFps = interleaveRate(before, double(a->audioStep()) / a->timescale);
    }
    for (auto& t : m.tracks) {
        t.sampleOffsets.clear();
        t.sampleOffsets.shrink_to_fit();
    }
    m.moovParsed = true;
}

// Signatures at the start of the data: x264 writes all its settings as plain text, FFmpeg's AAC encoder writes its version.
void scanInband(FileView& f, MovieInfo& m) {
    if (m.mediaStart >= m.fileSize) return;
    size_t got = 0;
    const u8* p = f.at(m.mediaStart, 4 * 1024 * 1024, &got);
    if (!p || got < 16) return;
    std::string_view data(reinterpret_cast<const char*>(p), got);
    auto copyPrintable = [&](size_t from, size_t limit) {
        size_t e = from;
        while (e < got && e - from < limit && p[e] >= 32 && p[e] < 127) ++e;
        return std::string(data.substr(from, e - from));
    };
    size_t x = data.find("x264 - core ");
    if (x != std::string_view::npos) {
        std::string s = copyPrintable(x, 1200);
        std::smatch mt;
        static const std::regex re("x264 - core ([0-9]+ r[0-9]+ [0-9a-f]+)");
        if (std::regex_search(s, mt, re)) m.inband.x264Version = mt[1].str();
        size_t o = s.find("options: ");
        if (o != std::string::npos) m.inband.x264Options = s.substr(o + 9);
    }
    size_t l = data.substr(0, 64 * 1024).find("Lavc");
    if (l != std::string_view::npos) m.inband.lavc = copyPrintable(l, 24);
}

// Estimates the frame structure from NAL lengths: how many slices per frame, and whether there are delimiters.
void scanStructure(FileView& f, MovieInfo& m) {
    const TrackInfo* vt = m.videoTrack();
    VideoCodec codec = vt && vt->video.codec != VideoCodec::None ? vt->video.codec : VideoCodec::H264;
    if (!isNalCodec(codec)) return;
    size_t got = 0;
    const u8* p = f.at(m.mediaStart, 2 * 1024 * 1024, &got);
    if (!p || got < 64) return;
    size_t pos = 0;
    int frames = 0, slices = 0, slicesInFrame = 0, aud = 0;
    bool seenVideo = false;
    int gapBytes = 0;
    for (int guard = 0; guard < 4000 && pos + 8 < got && frames < 40;) {
        u32 len = rd32(p + pos);
        NalInfo ni;
        if (len >= 2 && len < 32 * 1024 * 1024 && pos + 4 + len < got && classifyNal(codec, p + pos + 4, got - pos - 4, ni)) {
            // Makes sure the next NAL reads too: chance matches are rare, but they do happen.
            size_t nextPos = pos + 4 + len;
            u32 nl = nextPos + 8 < got ? rd32(p + nextPos) : 0;
            NalInfo nx;
            bool nextOk = nextPos + 8 >= got || (nl >= 2 && nl < 32 * 1024 * 1024 && classifyNal(codec, p + nextPos + 4, got - nextPos - 4, nx));
            if (nextOk || seenVideo) {
                if (!seenVideo && gapBytes > 0) m.inband.startsWithAudio = true;
                seenVideo = true;
                ++guard;
                if (ni.isVcl) {
                    SliceHeader sh;
                    VideoConfig tmp;
                    tmp.codec = codec;
                    parseSliceHeader(tmp, p + pos + 4, got - pos - 4, ni, sh);
                    if (sh.firstInPicture) {
                        if (frames > 0) slices = std::max(slices, slicesInFrame);
                        ++frames;
                        slicesInFrame = 0;
                    }
                    ++slicesInFrame;
                } else if ((codec == VideoCodec::H264 && ni.type == 9) || (codec == VideoCodec::H265 && ni.type == 35)) {
                    ++aud;
                } else if ((codec == VideoCodec::H264 && ni.type == 7) || (codec == VideoCodec::H265 && ni.type == 33)) {
                    m.inband.hasInbandSps = true;
                    if (m.inband.inbandSps.empty()) m.inband.inbandSps.assign(p + pos + 4, p + pos + 4 + len);
                } else if ((codec == VideoCodec::H264 && ni.type == 8) || (codec == VideoCodec::H265 && ni.type == 34)) {
                    if (m.inband.inbandPps.empty()) m.inband.inbandPps.assign(p + pos + 4, p + pos + 4 + len);
                }
                pos = nextPos;
                continue;
            }
        }
        ++pos;
        if (!seenVideo) ++gapBytes;
        // Audio between frames is skipped byte by byte: the next chain of NALs is usually only a few kilobytes away.
        if (gapBytes > 1024 * 1024) break;
    }
    m.inband.slicesPerFrame = slices > 0 ? slices : slicesInFrame;
    m.inband.usesAud = aud > 0 && frames > 0 && aud >= frames - 1;
}

// Transport stream: the 0x47 mark repeats every 188 bytes. M2TS and MTS have 4 more bytes of time before each
// packet, so the step is 192 and the first mark is at offset 4.
bool looksLikeTransportStream(FileView& f) {
    size_t got = 0;
    const u8* d = f.at(0, 192 * 8, &got);
    if (!d) return false;
    for (const auto& layout : {std::pair<size_t, size_t>{0, 188}, std::pair<size_t, size_t>{4, 192}}) {
        int hits = 0;
        for (size_t p = layout.first; p < got && hits < 6; p += layout.second) {
            if (d[p] != 0x47) {
                hits = -1;
                break;
            }
            ++hits;
        }
        if (hits >= 3) return true;
    }
    return false;
}

// Days since the epoch in the Gregorian calendar.
i64 daysFromCivil(int y, int m, int d) {
    y -= m <= 2;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = unsigned(y - era * 400);
    const unsigned doy = (153u * unsigned(m + (m > 2 ? -3 : 9)) + 2) / 5 + unsigned(d) - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return i64(era) * 146097 + i64(doe) - 719468;
}

// Looks for a date such as 2026-10-03, 2026_10_03 or 20261003 in the file name.
i64 dayFromName(const std::string& n) {
    auto digit = [&](size_t i) { return i < n.size() && n[i] >= '0' && n[i] <= '9'; };
    auto num2 = [&](size_t i) { return (n[i] - '0') * 10 + (n[i + 1] - '0'); };
    auto isSep = [&](size_t i) { return i < n.size() && (n[i] == '-' || n[i] == '_' || n[i] == '.' || n[i] == ' '); };
    for (size_t i = 0; i + 8 <= n.size(); ++i) {
        if (n[i] != '2' || n[i + 1] != '0' || !digit(i + 2) || !digit(i + 3)) continue;
        if (i > 0 && digit(i - 1)) continue;
        size_t p = i + 4;
        const bool sep = isSep(p);
        if (sep) ++p;
        if (!digit(p) || !digit(p + 1)) continue;
        const int month = num2(p);
        p += 2;
        if (sep && isSep(p)) ++p;
        if (!digit(p) || !digit(p + 1)) continue;
        const int day = num2(p);
        if (month < 1 || month > 12 || day < 1 || day > 31) continue;
        return daysFromCivil(2000 + num2(i + 2), month, day);
    }
    return -1;
}

} // namespace

std::string videoCodecName(VideoCodec codec, const std::string& fourcc) {
    switch (codec) {
        case VideoCodec::H264: return "H.264";
        case VideoCodec::H265: return "H.265";
        case VideoCodec::ProRes: return "ProRes";
        case VideoCodec::Mjpeg: return "Motion JPEG";
        case VideoCodec::DnxHd: return "DNx";
        case VideoCodec::Av1: return "AV1";
        case VideoCodec::Vp9: return "VP9";
        default: return fourcc;
    }
}

std::string audioCodecName(const TrackInfo& t) {
    switch (t.audioKind) {
        case AudioKind::Aac: return "AAC";
        case AudioKind::Pcm: return "PCM";
        case AudioKind::Ac3: return "AC-3";
        case AudioKind::Eac3: return "E-AC-3";
        case AudioKind::Opus: return "Opus";
        case AudioKind::Alac: return "ALAC";
        case AudioKind::Flac: return "FLAC";
        default: return t.fourcc;
    }
}

const TrackInfo* MovieInfo::videoTrack() const {
    for (const auto& t : tracks) {
        if (t.isVideo) return &t;
    }
    return nullptr;
}
const TrackInfo* MovieInfo::audioTrack() const {
    for (const auto& t : tracks) {
        if (!t.isVideo) return &t;
    }
    return nullptr;
}

u64 detectMediaStart(FileView& f, u64 mdatAtom, u32 size32) {
    size_t got = 0;
    const u8* p = f.at(mdatAtom, 16, &got);
    if (!p || got < 8) return mdatAtom + 8;
    if (size32 == 1) return mdatAtom + 16;
    if (size32 == 0 && got >= 16) {
        // Media Foundation and some other writers keep a placeholder for a 64-bit length at the start of mdat:
        // 00000000 'mdat' 0000000000000010
        u64 maybe = rd64(p + 8);
        if (maybe > 0 && maybe <= 16) return mdatAtom + 16;
    }
    return mdatAtom + 8;
}

double interleaveRate(const std::vector<u32>& audioBefore, double audioDur) {
    const size_t n = audioBefore.size();
    if (!n || audioDur <= 0) return 0;
    std::vector<double> rates;
    const u32 window = std::max<u32>(1, u32(5.0 / audioDur));
    size_t start = 0;
    while (start < n && audioBefore[start] == 0) ++start;
    for (size_t i = start + 1; i < n; ++i) {
        const u32 da = audioBefore[i] - audioBefore[start];
        if (da >= window) {
            rates.push_back(double(i - start) / (da * audioDur));
            start = i;
        }
    }
    if (rates.empty()) return 0;
    std::nth_element(rates.begin(), rates.begin() + std::ptrdiff_t(rates.size() / 2), rates.end());
    return rates[rates.size() / 2];
}

MovieInfo probeMovie(const fs::path& path) {
    MovieInfo m;
    m.path = path;
    {
        std::string stem = pathUtf8(path.stem());
        m.nameDay = dayFromName(stem);
        for (char& c : stem) {
            if (c >= '0' && c <= '9') c = '#';
        }
        m.pattern = std::move(stem);
    }
    FileView f;
    if (!f.open(path)) {
        m.problem = tr(S::ProbeCannotOpen);
        return m;
    }
    m.readable = true;
    m.fileSize = f.size();
    size_t got = 0;
    const u8* head = f.at(0, 32, &got);
    if (!head || got < 12) {
        m.problem = tr(got == 0 ? S::ProbeEmpty : S::ProbeTooSmall);
        return m;
    }

    // Other containers: a cut is not a disaster for them, and a simple remux repairs them.
    if (rd32(head) == 0x1A45DFA3) m.otherContainer = "mkv";
    else if (memcmp(head, "FLV", 3) == 0) m.otherContainer = "flv";
    else if (memcmp(head, "RIFF", 4) == 0) m.otherContainer = "avi";
    else if (looksLikeTransportStream(f)) m.otherContainer = "ts";
    head = f.at(0, 32, &got);
    if (!m.otherContainer.empty()) {
        m.problem = trf(S::ProbeOtherContainer, m.otherContainer.c_str());
        return m;
    }

    // Walks the top-level boxes
    u64 pos = 0;
    u64 moovPos = 0, moovSize = 0;
    u64 mdatPos = 0;
    u32 mdatSize32 = 0;
    bool haveMdat = false;
    bool brokenAtom = false;
    for (int guard = 0; guard < 4096 && pos + 8 <= m.fileSize; ++guard) {
        const u8* h = f.at(pos, 32, &got);
        if (!h || got < 8) break;
        u32 s32 = rd32(h);
        if (!isPrintableFourcc(h + 4)) {
            brokenAtom = true;
            break;
        }
        u64 sz = s32;
        u32 type = rd32(h + 4);
        if (s32 == 1) {
            if (got < 16) break;
            sz = rd64(h + 8);
            if (sz < 16) {
                brokenAtom = true;
                break;
            }
        } else if (s32 == 0) {
            sz = m.fileSize - pos;
        } else if (s32 < 8) {
            brokenAtom = true;
            break;
        }
        if (!m.topLayout.empty()) m.topLayout += '.';
        m.topLayout += fourccStr(h + 4);

        if (type == fcc("ftyp")) {
            size_t want = size_t(std::min<u64>(sz, 256));
            const u8* t = f.at(pos, want, &got);
            if (t && got == want) {
                m.ftyp.assign(t, t + want);
                if (want >= 12) m.brand = fourccStr(t + 8);
            }
            m.isMp4Family = true;
        } else if (type == fcc("mdat") && !haveMdat) {
            haveMdat = true;
            mdatPos = pos;
            mdatSize32 = s32;
            m.isMp4Family = true;
        } else if (type == fcc("moov")) {
            moovPos = pos;
            moovSize = sz;
            m.hasMoov = true;
            m.isMp4Family = true;
        } else if (type == fcc("moof")) {
            m.fragmented = true;
        }
        if (pos + sz > m.fileSize) {
            if (type != fcc("mdat")) brokenAtom = true;
            pos = m.fileSize;
            break;
        }
        pos += sz;
    }

    if (haveMdat) {
        m.mediaStart = detectMediaStart(f, mdatPos, mdatSize32);
        // The mdat length is trusted only if an index really follows it, otherwise the data runs to the end of the file.
        m.mediaEnd = m.fileSize;
        if (m.hasMoov && moovPos > mdatPos) m.mediaEnd = moovPos;
    } else {
        m.mediaStart = 0;
        m.mediaEnd = m.fileSize;
    }

    if (m.hasMoov && moovSize >= 16 && moovSize < (u64(1) << 31) && moovPos + moovSize <= m.fileSize) {
        Bytes moov;
        moov.resize(size_t(moovSize - 8));
        size_t done = 0;
        while (done < moov.size()) {
            size_t chunk = std::min<size_t>(moov.size() - done, 4 * 1024 * 1024);
            const u8* d = f.at(moovPos + 8 + done, chunk, &got);
            if (!d || got == 0) break;
            memcpy(moov.data() + done, d, got);
            done += got;
        }
        if (done == moov.size()) parseMoov(moov, m);
    }

    // The first byte of an Opus packet describes the coding mode: it tells a packet start from random data.
    for (auto& t : m.tracks) {
        if (t.isVideo || t.audioKind != AudioKind::Opus || !t.firstChunkOffset) continue;
        const u8* d = f.at(t.firstChunkOffset, 1, &got);
        if (d && got >= 1) {
            t.firstSampleByte = d[0];
            t.haveFirstByte = true;
        }
        for (u64 spot : t.opusSampleSpots) {
            const u8* b = f.at(spot, 1, &got);
            if (b && got >= 1) {
                t.opusTocSeen[b[0]] = true;
                ++t.opusTocSamples;
            }
        }
        t.opusSampleSpots.clear();
    }

    // The common start of the metadata blocks. It must hold enough non-zero bytes: quiet audio is zeros, and it must not pass for metadata.
    if (m.metaBlockSize && !m.metaChunkOffsets.empty()) {
        std::vector<u64> spots;
        for (u64 c : m.metaChunkOffsets) {
            for (u32 k = 0; k < std::min<u32>(std::max<u32>(m.metaFirstChunkSamples, 1), 8); ++k) spots.push_back(c + u64(k) * m.metaBlockSize);
        }
        Bytes prefix;
        bool first = true;
        for (u64 spot : spots) {
            const u8* d = f.at(spot, 32, &got);
            if (!d || got < 32) {
                prefix.clear();
                break;
            }
            if (first) {
                prefix.assign(d, d + 32);
                first = false;
            } else {
                size_t same = 0;
                while (same < prefix.size() && prefix[same] == d[same]) ++same;
                prefix.resize(same);
            }
        }
        size_t nonZero = 0;
        for (u8 b : prefix) nonZero += b != 0;
        if (spots.size() >= 2 && prefix.size() >= 8 && nonZero >= 4) m.metaPrefix = std::move(prefix);
        else m.metaBlockSize = 0;
    }

    // The verdict
    bool hasVideo = false;
    bool withinFile = true;
    bool hasSamples = false;
    for (const auto& t : m.tracks) {
        if (t.isVideo) hasVideo = true;
        if (t.sampleCount) hasSamples = true;
        if (t.lastSampleEnd > m.fileSize) withinFile = false;
    }
    if (m.moovParsed && hasVideo && (hasSamples || m.fragmented) && withinFile) {
        m.healthy = true;
    } else if (m.moovParsed && !withinFile) {
        m.problem = tr(S::ProbeTruncated);
    } else if (m.moovParsed && !hasSamples) {
        m.problem = tr(S::ProbeIndexEmpty);
    } else if (m.hasMoov) {
        m.problem = tr(S::ProbeIndexDamaged);
    } else if (haveMdat) {
        m.problem = tr(S::ProbeNoIndex);
    } else if (brokenAtom) {
        m.problem = tr(S::ProbeStructureDamaged);
    } else {
        m.problem = tr(S::ProbeNoVideoData);
    }

    scanInband(f, m);
    if (haveMdat) scanStructure(f, m);
    return m;
}

} // namespace mr
