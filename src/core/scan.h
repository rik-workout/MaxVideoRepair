// A pass through the data of a broken file: finds each video frame and each audio frame
// using the settings taken from the sample.
#pragma once
#include "common.h"
#include "mp4.h"

namespace mr {

struct VideoSample {
    u64 offset = 0;
    u32 size = 0;
    i32 pocLsb = 0;
    u32 audioBefore = 0;   // how many audio frames lie in the file before this frame: this is our clock
    bool key = false;
    bool idr = false;      // resets the display order count
    bool refPic = false;
    u8 temporalId = 0;
    u8 nalType = 0;
};

struct AudioSample {
    u64 offset = 0;
    u32 size = 0;
};

struct ScanParams {
    const TrackInfo* video = nullptr;  // settings from the sample; required
    const TrackInfo* audio = nullptr;
    u64 start = 0;
    u64 end = 0;
    u32 maxFrames = 0;                 // 0 = no limit (for a trial pass)
    bool sampleHasMetadata = false;    // the sample has a timed metadata track, so such data may lie between the frames
    bool goproHeaders = false;         // the sample is a GoPro with "GP" headers before each frame
    u32 metaBlockSize = 0;             // equal metadata blocks with a known start (Sony rtmd), see MovieInfo
    const Bytes* metaPrefix = nullptr;
    bool timecodeCounters = false;     // the sample has a track of 4-byte time code counters
    bool protobufMeta = false;         // DJI: protocol buffer records may lie between the frames
    u32 chunkAlign = 0;                // 4096 when the sample starts every chunk on a 4 KB border and pads with zeros
    bool alignedFrames = false;        // and each frame is a chunk of its own, so every frame starts on such a border
    u64 pcmChunkBytes = 0;             // with such blocks: the exact length of each portion of uncompressed audio, if the sample keeps it even
};

// What the sample tells about the service data between its frames. The sample must outlive the scan.
inline void setSampleTraits(ScanParams& sp, const MovieInfo& ref) {
    sp.sampleHasMetadata = ref.hasTimedMetadata;
    sp.goproHeaders = ref.goproHeaders;
    sp.metaBlockSize = ref.metaBlockSize;
    sp.metaPrefix = &ref.metaPrefix;
    sp.timecodeCounters = ref.timecodeTrack;
    sp.protobufMeta = ref.protobufMeta;
    const TrackInfo* v = ref.videoTrack();
    const TrackInfo* a = ref.audioTrack();
    sp.chunkAlign = v && v->chunksAligned4k && (!a || a->chunksAligned4k) ? 4096 : 0;
    sp.alignedFrames = sp.chunkAlign && v->samplesPerChunkMax == 1;
    if (sp.chunkAlign && a && a->audioKind == AudioKind::Pcm && a->evenChunkSamples && a->pcmBytesPerFrame) {
        sp.pcmChunkBytes = u64(a->evenChunkSamples) * a->pcmBytesPerFrame;
    }
}

struct ScanResult {
    std::vector<VideoSample> video;
    std::vector<AudioSample> audio;
    u64 recognizedBytes = 0;   // bytes recognized as frames
    u64 skippedBytes = 0;      // unclear ranges
    u64 lastEnd = 0;           // the end of the last recognized frame
    u32 resyncs = 0;           // how many times the structure was lost and found again
    u32 damagedAudioGaps = 0;  // uncompressed audio ranges containing data that does not look like audio
    u64 tailBytes = 0;         // an unfinished tail at the very end: normal when a recording was cut
    u64 leadBytes = 0;         // service bytes before the first frame
    std::vector<std::pair<u64, u64>> gaps;  // the first skipped ranges (start, length): for the log and diagnostics
    u32 badSlices = 0;         // a slice header did not fit the sample's settings
    u32 goodSlices = 0;
    u32 frameNumBreaks = 0;    // the frame number jumps: the settings do not fit
    u32 frameNumOk = 0;
    u32 aacFrames = 0;
    bool cancelled = false;

    double coverage(u64 span) const { return span ? double(recognizedBytes) / double(span) : 0.0; }
};

ScanResult scanMedia(FileView& f, const ScanParams& p, const TaskControl* ctl);

} // namespace mr
