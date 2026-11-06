#include "mux.h"

#include <cmath>
#include <numeric>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace mr {

namespace {

class Writer {
public:
    Bytes b;
    void u8v(u8 v) { b.push_back(v); }
    void u16v(u32 v) { b.push_back(u8(v >> 8)); b.push_back(u8(v)); }
    void u32v(u32 v) {
        b.push_back(u8(v >> 24));
        b.push_back(u8(v >> 16));
        b.push_back(u8(v >> 8));
        b.push_back(u8(v));
    }
    void u64v(u64 v) {
        u32v(u32(v >> 32));
        u32v(u32(v));
    }
    void raw(const void* p, size_t n) {
        const u8* c = static_cast<const u8*>(p);
        b.insert(b.end(), c, c + n);
    }
    void zeros(size_t n) { b.insert(b.end(), n, u8(0)); }
    size_t begin(const char* type) {
        size_t at = b.size();
        u32v(0);
        raw(type, 4);
        return at;
    }
    void end(size_t at) {
        u32 s = u32(b.size() - at);
        b[at] = u8(s >> 24);
        b[at + 1] = u8(s >> 16);
        b[at + 2] = u8(s >> 8);
        b[at + 3] = u8(s);
    }
    void fullBox(u8 version, u32 flags) {
        u8v(version);
        u8v(u8(flags >> 16));
        u8v(u8(flags >> 8));
        u8v(u8(flags));
    }
};

const u8 kIdentity[36] = {0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x40, 0, 0, 0};

// Display order: rebuilds the full POC counter and finds which position each frame is shown at.
std::vector<i64> computePoc(const ScanResult& scan, const VideoConfig& cfg) {
    const auto& v = scan.video;
    std::vector<i64> poc(v.size(), 0);
    if (!cfg.parsed || cfg.pocType != 0) {
        std::iota(poc.begin(), poc.end(), i64(0));
        return poc;
    }
    const i64 maxLsb = i64(1) << cfg.log2MaxPocLsb;
    i64 prevMsb = 0, prevLsb = 0;
    // The counter restarts at every keyframe that resets it. Frames that follow such a keyframe may still be shown before it
    // (a negative counter: GoPro writes three of them after each keyframe), but always after all frames of the previous period.
    // So each period is shifted so that its earliest frame comes right after the latest frame of the previous one.
    std::vector<size_t> periodStart;
    for (size_t i = 0; i < v.size(); ++i) {
        if (v[i].idr || i == 0) {
            prevMsb = 0;
            prevLsb = 0;
            periodStart.push_back(i);
        }
        i64 lsb = v[i].pocLsb;
        i64 msb = prevMsb;
        if (!v[i].idr) {
            if (lsb < prevLsb && prevLsb - lsb >= maxLsb / 2) msb = prevMsb + maxLsb;
            else if (lsb > prevLsb && lsb - prevLsb > maxLsb / 2) msb = prevMsb - maxLsb;
        }
        poc[i] = msb + lsb;
        bool tracksPrev = cfg.codec == VideoCodec::H264 ? v[i].refPic : (v[i].temporalId == 0 && v[i].refPic);
        if (tracksPrev) {
            prevMsb = msb;
            prevLsb = lsb;
        }
    }
    i64 previousMax = -1;
    for (size_t p = 0; p < periodStart.size(); ++p) {
        const size_t from = periodStart[p], to = p + 1 < periodStart.size() ? periodStart[p + 1] : v.size();
        const i64 low = *std::min_element(poc.begin() + std::ptrdiff_t(from), poc.begin() + std::ptrdiff_t(to));
        const i64 shift = p == 0 ? 0 : previousMax + 1 - low;
        for (size_t i = from; i < to; ++i) {
            poc[i] += shift;
            previousMax = std::max(previousMax, poc[i]);
        }
    }
    return poc;
}

// Display rank: the frame's number in display order and the largest shift from the order of writing.
void computeDisplayRank(const std::vector<i64>& poc, std::vector<u32>& rank, int& maxDelay) {
    const size_t n = poc.size();
    std::vector<u32> order(n);
    std::iota(order.begin(), order.end(), u32(0));
    std::stable_sort(order.begin(), order.end(), [&](u32 a, u32 b) { return poc[a] < poc[b]; });
    rank.resize(n);
    for (size_t r = 0; r < n; ++r) rank[order[r]] = u32(r);
    maxDelay = 0;
    for (size_t i = 0; i < n; ++i) {
        int d = int(i) - int(rank[i]);
        if (d > maxDelay) maxDelay = d;
    }
}

template <class T>
void writeRle(Writer& w, const std::vector<std::pair<u32, T>>& rle) {
    w.u32v(u32(rle.size()));
    for (const auto& e : rle) {
        w.u32v(e.first);
        w.u32v(u32(e.second));
    }
}

bool writeAll(HANDLE h, const void* data, size_t n) {
    const u8* p = static_cast<const u8*>(data);
    while (n > 0) {
        DWORD chunk = DWORD(std::min<size_t>(n, 64 * 1024 * 1024));
        DWORD done = 0;
        if (!WriteFile(h, p, chunk, &done, nullptr) || done == 0) return false;
        p += done;
        n -= done;
    }
    return true;
}

struct TrackTables {
    u32 trackId = 0;
    bool isVideo = false;
    const TrackInfo* ref = nullptr;
    u32 timescale = 0;
    u64 mediaDuration = 0;
    i64 editStart = 0;  // how many ticks to skip at the start so that frame 0 shows at time 0
    std::vector<std::pair<u32, u32>> stts;
    std::vector<std::pair<u32, i32>> ctts;
    std::vector<u32> stss;
    std::vector<u32> sizes;
    std::vector<u64> chunkOffsets;
    std::vector<std::pair<u32, u32>> stscRuns;  // (first chunk, samples in chunk)
    int width = 0, height = 0;
};

// Chunks: consecutive samples of one track form one chunk.
template <class Sample>
void buildChunks(const std::vector<Sample>& samples, u64 baseOut, u64 baseIn, TrackTables& t) {
    t.sizes.reserve(samples.size());
    u32 inChunk = 0;
    u32 lastRun = 0;
    u32 chunkIdx = 0;
    u64 expectNext = ~u64(0);
    auto flush = [&]() {
        if (!inChunk) return;
        if (inChunk != lastRun) {
            t.stscRuns.emplace_back(chunkIdx, inChunk);
            lastRun = inChunk;
        }
        inChunk = 0;
    };
    for (const auto& s : samples) {
        t.sizes.push_back(s.size);
        if (s.offset != expectNext) {
            flush();
            ++chunkIdx;
            t.chunkOffsets.push_back(baseOut + (s.offset - baseIn));
        }
        ++inChunk;
        expectNext = s.offset + s.size;
    }
    flush();
}

void writeTrak(Writer& w, const TrackTables& t, u32 movieTimescale, u64 movieDuration) {
    size_t trak = w.begin("trak");
    {
        size_t a = w.begin("tkhd");
        w.fullBox(1, 3);
        w.u64v(0);
        w.u64v(0);
        w.u32v(t.trackId);
        w.u32v(0);
        w.u64v(movieDuration);
        w.zeros(8);
        w.u16v(0);
        w.u16v(0);
        w.u16v(t.isVideo ? 0 : 0x0100);
        w.u16v(0);
        const bool hasMatrix = t.ref && (t.ref->matrix[0] | t.ref->matrix[1] | t.ref->matrix[16] | t.ref->matrix[17] | t.ref->matrix[3] | t.ref->matrix[32]) != 0;
        w.raw(hasMatrix ? t.ref->matrix : kIdentity, 36);
        w.u32v(t.isVideo ? (t.ref && t.ref->tkhdWidth ? t.ref->tkhdWidth : u32(t.width) << 16) : 0);
        w.u32v(t.isVideo ? (t.ref && t.ref->tkhdHeight ? t.ref->tkhdHeight : u32(t.height) << 16) : 0);
        w.end(a);
    }
    if (t.editStart > 0) {
        size_t edts = w.begin("edts");
        size_t el = w.begin("elst");
        w.fullBox(1, 0);
        w.u32v(1);
        w.u64v(movieDuration);
        w.u64v(u64(t.editStart));
        w.u16v(1);
        w.u16v(0);
        w.end(el);
        w.end(edts);
    }
    size_t mdia = w.begin("mdia");
    {
        size_t a = w.begin("mdhd");
        w.fullBox(1, 0);
        w.u64v(0);
        w.u64v(0);
        w.u32v(t.timescale);
        w.u64v(t.mediaDuration);
        w.u16v(t.ref ? t.ref->language : 0x55C4);
        w.u16v(0);
        w.end(a);

        a = w.begin("hdlr");
        w.fullBox(0, 0);
        w.u32v(0);
        w.raw(t.isVideo ? "vide" : "soun", 4);
        w.zeros(12);
        const char* name = t.isVideo ? "VideoHandler" : "SoundHandler";
        w.raw(name, strlen(name) + 1);
        w.end(a);
    }
    size_t minf = w.begin("minf");
    if (t.isVideo) {
        size_t a = w.begin("vmhd");
        w.fullBox(0, 1);
        w.zeros(8);
        w.end(a);
    } else {
        size_t a = w.begin("smhd");
        w.fullBox(0, 0);
        w.zeros(4);
        w.end(a);
    }
    {
        size_t d = w.begin("dinf");
        size_t r = w.begin("dref");
        w.fullBox(0, 0);
        w.u32v(1);
        size_t u = w.begin("url ");
        w.fullBox(0, 1);
        w.end(u);
        w.end(r);
        w.end(d);
    }
    size_t stbl = w.begin("stbl");
    {
        size_t a = w.begin("stsd");
        if (t.ref) w.raw(t.ref->stsd.data(), t.ref->stsd.size());
        w.end(a);

        a = w.begin("stts");
        w.fullBox(0, 0);
        writeRle(w, t.stts);
        w.end(a);

        if (!t.ctts.empty()) {
            a = w.begin("ctts");
            w.fullBox(1, 0);
            writeRle(w, t.ctts);
            w.end(a);
        }
        if (t.isVideo && !t.stss.empty() && t.stss.size() != t.sizes.size()) {
            a = w.begin("stss");
            w.fullBox(0, 0);
            w.u32v(u32(t.stss.size()));
            for (u32 s : t.stss) w.u32v(s);
            w.end(a);
        }
        a = w.begin("stsc");
        w.fullBox(0, 0);
        w.u32v(u32(t.stscRuns.size()));
        for (const auto& r : t.stscRuns) {
            w.u32v(r.first);
            w.u32v(r.second);
            w.u32v(1);
        }
        w.end(a);

        a = w.begin("stsz");
        w.fullBox(0, 0);
        w.u32v(0);
        w.u32v(u32(t.sizes.size()));
        for (u32 s : t.sizes) w.u32v(s);
        w.end(a);

        bool big = !t.chunkOffsets.empty() && t.chunkOffsets.back() > 0xFFFFFFFFull;
        a = w.begin(big ? "co64" : "stco");
        w.fullBox(0, 0);
        w.u32v(u32(t.chunkOffsets.size()));
        for (u64 o : t.chunkOffsets) {
            if (big) w.u64v(o);
            else w.u32v(u32(o));
        }
        w.end(a);
    }
    w.end(stbl);
    w.end(minf);
    w.end(mdia);
    w.end(trak);
}

} // namespace

TimelineResult computeTimeline(const ScanResult& scan, const TrackInfo& rv, const TrackInfo* ra) {
    TimelineResult tl;
    const size_t n = scan.video.size();
    u32 ts = rv.timescale ? rv.timescale : 90000;
    tl.timescale = ts;
    tl.dts.assign(n + 1, 0);
    if (n == 0) return tl;

    const double refFps = rv.mainDelta && rv.timescale ? double(rv.timescale) / rv.mainDelta : 30.0;
    const double refMeanFps = rv.seconds() > 0 && rv.sampleCount ? rv.sampleCount / rv.seconds() : refFps;
    // A few dropped frames in the sample are fine, but over a long recording an even step would drift away from the sound.
    const double expectedDrift = std::fabs(refMeanFps - refFps) / refFps * (double(n) / refFps);
    const bool steadySample = rv.evenRate() && expectedDrift < 0.2;

    // The clock: only formats where every audio frame lasts the same.
    const bool clockFormat = ra && (ra->audioKind == AudioKind::Aac || ra->audioKind == AudioKind::Ac3 || ra->audioKind == AudioKind::Eac3 ||
                                    ra->audioKind == AudioKind::Opus || ra->audioKind == AudioKind::Alac || ra->audioKind == AudioKind::Flac);
    const bool hasClock = clockFormat && !scan.audio.empty() && ra->timescale && ra->audioStep();
    double audioTotal = 0;
    if (hasClock) audioTotal = double(scan.audio.size()) * ra->audioStep() / ra->timescale;

    const double audioDur = hasClock ? double(ra->audioStep()) / ra->timescale : 0.0;

    // The true frame rate: a median over stretches of about 5 seconds of audio.
    // The median ignores both audio gaps and the constant offset at which audio sits in the file relative to frames.
    double localFps = 0, measuredFps = 0;
    if (hasClock) {
        std::vector<u32> before;
        before.reserve(n);
        for (const auto& v : scan.video) before.push_back(v.audioBefore);
        measuredFps = interleaveRate(before, audioDur);
        localFps = measuredFps > 0 ? measuredFps : audioTotal > 0 ? double(n) / audioTotal : 0;
    }
    if (localFps <= 0) localFps = refMeanFps;

    // Constant rate: if the sample has an even rate and the audio confirms it, an even step is used.
    bool useCfr = !hasClock;
    if (hasClock && steadySample) {
        useCfr = std::fabs(localFps - refFps) / refFps < 0.01;
        if (!useCfr) {
            // Over a short recording the windows above are too rough: audio comes in portions, so the rate is known only to about two portions.
            // The whole recording is compared with that accuracy, but never so loosely that 30 frames per second could pass for 25.
            // Writers often keep audio ahead of the frames by a constant lead: frames and audio between the first and the last frame give the true
            // rate while the lead lasts, as in a cut recording, and the totals give it once the lead is used up at a normal end. The truth lies between them.
            size_t first = 0;
            while (first < n && scan.video[first].audioBefore == 0) ++first;
            u32 portions = 0;
            for (size_t i = first + 1; i < n; ++i) portions += scan.video[i].audioBefore != scan.video[i - 1].audioBefore ? 1 : 0;
            const u32 audioFrames = first + 1 < n ? scan.video[n - 1].audioBefore - scan.video[first].audioBefore : 0;
            if (portions && audioFrames) {
                const double between = double(n - 1 - first) / (audioFrames * audioDur);
                const double totals = double(n) / audioTotal;
                const double tolerance = std::min(0.15, std::max(0.01, 2.0 / portions));
                useCfr = refFps >= std::min(between, totals) * (1.0 - tolerance) && refFps <= std::max(between, totals) * (1.0 + tolerance);
            }
        }
        // An even sample does not make this recording even: with fewer frames than the rate promises, an even step would drift away from the sound.
        // The middle of the recording is measured from one portion border to another, where neither the lead nor a cut gets in the way.
        if (useCfr && n >= 100) {
            size_t from = n / 10, to = n - n / 10;
            while (from < to && scan.video[from].audioBefore == scan.video[from - 1].audioBefore) ++from;
            while (to > from && scan.video[to].audioBefore == scan.video[to - 1].audioBefore) --to;
            const u32 middleAudio = to > from ? scan.video[to].audioBefore - scan.video[from].audioBefore : 0;
            if (middleAudio) {
                const double middleFps = double(to - from) / (middleAudio * audioDur);
                if ((refFps - middleFps) / refFps * (double(n) / refFps) > 0.3) useCfr = false;
            }
        }
    }

    // A sample whose intervals jitter while every second holds the same number of frames (phones stamp frames by the clock).
    // If this recording interleaves sound and frames like the sample, it runs at the sample's rate. Some devices write sound
    // further and further ahead of the frames, in the sample too: following the sound would then move the picture away from it.
    // A recording with fewer frames than the sample shows it in the sound, and the drift that a constant step would give is limited.
    // Only for a recording without damage in the middle: frames lost in a hole would move every later frame of an even step,
    // while the sound places them right.
    bool likeSample = false;
    if (hasClock && !useCfr && !steadySample && rv.steadyFps > 0 && rv.interleaveFps > 0 && measuredFps > 0 && scan.skippedBytes == 0 &&
        scan.damagedAudioGaps == 0) {
        // Sound comes in portions of about a second, so over a short recording the measure is rough: a few hundredths either way.
        const double apart = std::fabs(measuredFps - rv.interleaveFps) / rv.interleaveFps;
        likeSample = apart < 0.05 && apart * (double(n) / rv.steadyFps) < 0.5;
        useCfr = likeSample;
    }

    if (useCfr) {
        double frameTicks = likeSample ? double(ts) / rv.steadyFps : steadySample ? double(rv.mainDelta) : double(ts) / refMeanFps;
        for (size_t i = 0; i <= n; ++i) tl.dts[i] = u64(std::llround(double(i) * frameTicks));
        if (likeSample && !rv.startDeltas.empty() && n > rv.startDeltas.size() * 2) {
            // The camera starts at its own rate, as in the sample; the even step follows.
            const size_t s = rv.startDeltas.size();
            u64 t = 0;
            for (size_t i = 0; i < s; ++i) {
                tl.dts[i] = t;
                t += rv.startDeltas[i];
            }
            for (size_t i = s; i <= n; ++i) tl.dts[i] = t + u64(std::llround(double(i - s) * frameTicks));
        }
        tl.constantRate = true;
        tl.fps = double(ts) / frameTicks;

        // Audio gaps: frames kept coming evenly, but no audio was written at that moment. If they are not preserved,
        // the audio gets further ahead of the picture after every gap.
        if (hasClock) {
            // Gaps are measured by the sound: where the sound runs apart from the frames even in the sample, by the sample's measure.
            const double frameSec = likeSample ? 1.0 / rv.interleaveFps : frameTicks / ts;
            // The usual length of a run of frames between audio chunks. The longest cannot be used: an audio gap is exactly the longest run.
            std::vector<u32> runs;
            u32 run = 1;
            for (size_t i = 1; i < n; ++i) {
                if (scan.video[i].audioBefore == scan.video[i - 1].audioBefore) {
                    ++run;
                } else {
                    runs.push_back(run);
                    run = 1;
                }
            }
            runs.push_back(run);
            std::nth_element(runs.begin(), runs.begin() + std::ptrdiff_t(runs.size() * 95 / 100), runs.end());
            const size_t typicalRun = runs[runs.size() * 95 / 100];
            const size_t window = std::max<size_t>(typicalRun * 2, size_t(1.0 / frameSec) + 1);
            const double threshold = std::max(0.3, double(typicalRun) * frameSec * 1.5);
            size_t first = 0;
            while (first < n && scan.video[first].audioBefore == 0) ++first;
            std::vector<double> d;
            auto windowMedian = [&](size_t from) {
                d.clear();
                for (size_t i = from; i < std::min(n, from + window); ++i) d.push_back(double(i) * frameSec - scan.video[i].audioBefore * audioDur);
                std::nth_element(d.begin(), d.begin() + std::ptrdiff_t(d.size() / 2), d.end());
                return d[d.size() / 2];
            };
            if (first + window * 3 < n) {
                const double base = windowMedian(first + window);  // the constant offset at which the program puts audio into the file
                double accumulated = 0;
                for (size_t w = first + window * 2; w + window <= n; w += window) {
                    const double extra = windowMedian(w) - base - accumulated;
                    if (extra > threshold) {
                        tl.audioGaps.emplace_back(scan.video[w].audioBefore, u32(std::llround(extra * ra->timescale)));
                        accumulated += extra;
                    }
                }
            }
        }
    } else {
        // Variable rate. Frames and audio are mixed in the file in recording order,
        // so the amount of audio before a frame is the frame's time, up to a constant offset.
        const double frameSec = 1.0 / localFps;
        double shift = 0;
        {
            // The offset is estimated from the start of the recording: the accumulated difference of the rates is still small there.
            std::vector<double> d;
            const size_t limit = std::max<size_t>(n / 10, std::min<size_t>(n, 500));
            for (size_t i = 0; i < limit; ++i) {
                if (scan.video[i].audioBefore > 0) d.push_back(double(i) * frameSec - scan.video[i].audioBefore * audioDur);
            }
            if (!d.empty()) {
                std::nth_element(d.begin(), d.begin() + std::ptrdiff_t(d.size() / 2), d.end());
                if (std::fabs(d[d.size() / 2]) > 0.5) shift = d[d.size() / 2];
            }
        }
        const double minAnchorGap = 0.25;  // anchors no more often than this: audio chunks are large, and it would jitter
        std::vector<std::pair<size_t, double>> anchors;
        anchors.emplace_back(0, 0.0);
        double lastT = 0.0;
        for (size_t i = 1; i < n; ++i) {
            if (scan.video[i].audioBefore == scan.video[i - 1].audioBefore) continue;  // the middle of a run of frames
            double t = shift + scan.video[i].audioBefore * audioDur;
            if (t - lastT >= minAnchorGap) {
                anchors.emplace_back(i, t);
                lastT = t;
            }
        }
        // Frames after the last anchor go with the usual step.
        const double endT = lastT + double(n - anchors.back().first) * frameSec;
        anchors.emplace_back(n, endT);
        for (size_t a = 0; a + 1 < anchors.size(); ++a) {
            size_t f0 = anchors[a].first, f1 = anchors[a + 1].first;
            double t0 = anchors[a].second, t1 = anchors[a + 1].second;
            for (size_t i = f0; i < f1; ++i) {
                double t = t0 + (t1 - t0) * double(i - f0) / double(f1 - f0);
                tl.dts[i] = u64(std::llround(t * ts));
            }
        }
        tl.dts[n] = u64(std::llround(endT * ts));
        for (size_t i = 1; i <= n; ++i) {
            if (tl.dts[i] <= tl.dts[i - 1]) tl.dts[i] = tl.dts[i - 1] + 1;
        }
        tl.fps = endT > 0 ? double(n) / endT : refMeanFps;
    }

    // Display order (B-frames)
    std::vector<i64> poc = computePoc(scan, rv.video);
    std::vector<u32> rank;
    int maxDelay = 0;
    computeDisplayRank(poc, rank, maxDelay);
    tl.hasReorder = false;
    tl.cttsOffset.assign(n, 0);
    for (size_t i = 0; i < n; ++i) {
        if (rank[i] != i) tl.hasReorder = true;
    }
    if (tl.hasReorder) {
        // Frame i shows at time dts[rank + delay]; the delay is the same for all and is compensated by the edit list.
        const size_t D = size_t(maxDelay);
        for (size_t i = 0; i < n; ++i) {
            size_t idx = size_t(rank[i]) + D;
            u64 pts;
            if (idx <= n) {
                pts = tl.dts[idx];
            } else {
                u64 step = n ? tl.dts[n] / n : 1;
                pts = tl.dts[n] + u64(idx - n) * step;
            }
            tl.cttsOffset[i] = i32(i64(pts) - i64(tl.dts[i]));
        }
    }
    return tl;
}

BuildResult buildMovie(const BuildParams& p, const TaskControl* ctl) {
    BuildResult res;
    const ScanResult& scan = *p.scan;
    if (scan.video.empty()) {
        res.error = tr(S::ErrNoFrames);
        return res;
    }
    if (!p.reference || !p.refVideo) {
        res.error = tr(S::ErrNoTrackSettings);
        return res;
    }

    TimelineResult tl = computeTimeline(scan, *p.refVideo, p.refAudio);
    const size_t n = scan.video.size();

    TrackTables vt;
    vt.trackId = 1;
    vt.isVideo = true;
    vt.ref = p.refVideo;
    vt.timescale = tl.timescale;
    vt.mediaDuration = tl.dts[n];
    vt.width = p.refVideo->video.width;
    vt.height = p.refVideo->video.height;
    {
        auto& s = vt.stts;
        for (size_t i = 0; i < n; ++i) {
            u32 d = u32(tl.dts[i + 1] - tl.dts[i]);
            if (!s.empty() && s.back().second == d) ++s.back().first;
            else s.emplace_back(1u, d);
        }
    }
    if (tl.hasReorder) {
        i32 firstPts = i32(i64(tl.dts[0]) + tl.cttsOffset[0]);
        i32 minPts = firstPts;
        for (size_t i = 0; i < n; ++i) minPts = std::min(minPts, i32(i64(tl.dts[i]) + tl.cttsOffset[i]));
        vt.editStart = minPts;
        for (size_t i = 0; i < n; ++i) {
            i32 c = tl.cttsOffset[i];
            if (!vt.ctts.empty() && vt.ctts.back().second == c) ++vt.ctts.back().first;
            else vt.ctts.emplace_back(1u, c);
        }
    }
    for (size_t i = 0; i < n; ++i) {
        if (scan.video[i].key) vt.stss.push_back(u32(i + 1));
    }
    if (vt.stss.empty()) vt.stss.push_back(1);

    const bool hasAudio = p.refAudio && !scan.audio.empty();

    // ftyp comes from the sample: it is the same recording program.
    Bytes ftyp = p.reference->ftyp;
    if (ftyp.empty()) {
        static const u8 kDefault[] = {0, 0, 0, 24, 'f', 't', 'y', 'p', 'i', 's', 'o', 'm', 0, 0, 2, 0, 'i', 's', 'o', 'm', 'm', 'p', '4', '1'};
        ftyp.assign(kDefault, kDefault + sizeof kDefault);
    }

    const u64 mdatHeader = 16;
    const u64 dataBase = ftyp.size() + mdatHeader;
    u64 firstData = scan.video.front().offset;
    if (hasAudio) firstData = std::min(firstData, scan.audio.front().offset);
    const u64 from = p.copyTo > p.copyFrom ? p.copyFrom : firstData;
    const u64 to = p.copyTo > p.copyFrom ? p.copyTo : scan.lastEnd;

    buildChunks(scan.video, dataBase, from, vt);

    TrackTables at;
    if (hasAudio) {
        at.trackId = 2;
        at.isVideo = false;
        at.ref = p.refAudio;
        at.timescale = p.refAudio->timescale ? p.refAudio->timescale : 48000;
        u32 delta = p.refAudio->audioStep() ? p.refAudio->audioStep() : 1024;
        if (p.refAudio->audioKind == AudioKind::Pcm) {
            // For uncompressed audio the duration of a block depends on its size.
            u32 unit = p.refAudio->pcmBytesPerFrame ? p.refAudio->pcmBytesPerFrame : 4;
            for (const auto& s : scan.audio) {
                u32 d = s.size / unit;
                if (!at.stts.empty() && at.stts.back().second == d) ++at.stts.back().first;
                else at.stts.emplace_back(1u, d);
                at.mediaDuration += d;
            }
        } else {
            // An audio gap is written as a longer previous frame: recording programs do the same.
            // A phone that starts the sound a little after the picture writes its first frame longer (0.17 s, 0.37 s instead of 0.02):
            // the same device starts the same way, so the repaired sound gets the sample's delay. Only that one frame, never the step.
            std::vector<std::pair<u32, u32>> gaps = tl.audioGaps;
            const u32 first = p.refAudio->firstDelta;
            if (first > delta + delta / 8 && first < delta * 64 && (gaps.empty() || gaps.front().first > 1)) gaps.insert(gaps.begin(), {1u, first - delta});
            u32 from_idx = 0;
            const u32 total = u32(scan.audio.size());
            for (const auto& gap : gaps) {
                if (gap.first == 0 || gap.first >= total || gap.first <= from_idx) continue;
                if (gap.first - 1 > from_idx) at.stts.emplace_back(gap.first - 1 - from_idx, delta);
                at.stts.emplace_back(1u, delta + gap.second);
                from_idx = gap.first;
                at.mediaDuration += gap.second;
            }
            if (total > from_idx) at.stts.emplace_back(total - from_idx, delta);
            at.mediaDuration += u64(delta) * total;
        }
        buildChunks(scan.audio, dataBase, from, at);
    }

    u32 movieTs = 1000;
    double videoSec = double(vt.mediaDuration) / vt.timescale;
    double audioSec = hasAudio ? double(at.mediaDuration) / at.timescale : 0.0;
    u64 movieDur = u64(std::max(videoSec, audioSec) * movieTs);

    Writer w;
    {
        size_t moov = w.begin("moov");
        size_t a = w.begin("mvhd");
        w.fullBox(1, 0);
        w.u64v(0);
        w.u64v(0);
        w.u32v(movieTs);
        w.u64v(movieDur);
        w.u32v(0x00010000);
        w.u16v(0x0100);
        w.zeros(10);
        w.raw(kIdentity, 36);
        w.zeros(24);
        w.u32v(hasAudio ? 3 : 2);
        w.end(a);
        writeTrak(w, vt, movieTs, u64(videoSec * movieTs));
        if (hasAudio) writeTrak(w, at, movieTs, u64(audioSec * movieTs));
        w.end(moov);
    }

    // Better to say it at once than after hours of writing.
    ULARGE_INTEGER freeBytes{};
    if (GetDiskFreeSpaceExW(p.output.parent_path().c_str(), &freeBytes, nullptr, nullptr)) {
        const u64 needed = (to - from) + w.b.size() + ftyp.size() + 64;
        if (u64(freeBytes.QuadPart) < needed) {
            res.error = trf(S::ErrDiskSpace, humanSize(needed).c_str(), humanSize(u64(freeBytes.QuadPart)).c_str());
            return res;
        }
    }

    // Writing
    fs::path tmp = p.output;
    tmp += L".part";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        res.error = tr(S::ErrCreateOutput);
        return res;
    }
    auto fail = [&](const char* msg) {
        CloseHandle(h);
        std::error_code ec;
        fs::remove(tmp, ec);
        res.error = msg;
        return res;
    };

    if (!writeAll(h, ftyp.data(), ftyp.size())) return fail(tr(S::ErrWriteOutput));
    const u64 mediaLen = to - from;
    Writer mh;
    mh.u32v(1);
    mh.raw("mdat", 4);
    mh.u64v(mediaLen + mdatHeader);
    if (!writeAll(h, mh.b.data(), mh.b.size())) return fail(tr(S::ErrWriteOutput));

    FileView src;
    if (!src.open(p.source)) return fail(tr(S::ErrReopenSource));
    u64 pos = from;
    while (pos < to) {
        if (ctl) {
            if (ctl->cancelled()) return fail(tr(S::Cancelled));
            ctl->report(double(pos - from) / double(std::max<u64>(1, mediaLen)), tr(S::StageWriting));
        }
        size_t chunk = size_t(std::min<u64>(to - pos, 8 * 1024 * 1024));
        size_t got = 0;
        const u8* d = src.at(pos, chunk, &got);
        if (!d || got == 0) return fail(tr(S::ErrReadSource));
        if (!writeAll(h, d, got)) return fail(tr(S::ErrWriteOutput));
        pos += got;
    }
    if (!writeAll(h, w.b.data(), w.b.size())) return fail(tr(S::ErrWriteOutput));
    // Flushed to disk before renaming: if the computer suddenly turns off, the final name will not hold an unfinished file.
    if (!FlushFileBuffers(h)) return fail(tr(S::ErrFlush));
    CloseHandle(h);

    std::error_code ec;
    fs::remove(p.output, ec);
    fs::rename(tmp, p.output, ec);
    if (ec) {
        res.error = trf(S::ErrRename, ec.message().c_str());
        return res;
    }

    res.ok = true;
    res.outputSize = fs::file_size(p.output, ec);
    res.timing.seconds = videoSec;
    res.timing.fps = tl.fps;
    res.timing.constantRate = tl.constantRate;
    res.timing.hasReorder = tl.hasReorder;
    res.timing.frames = u32(n);
    res.timing.audioFrames = u32(scan.audio.size());
    res.timing.audioGaps = u32(tl.audioGaps.size());
    if (hasAudio) {
        for (const auto& g : tl.audioGaps) res.timing.audioGapSeconds += double(g.second) / at.timescale;
    }
    return res;
}

} // namespace mr
