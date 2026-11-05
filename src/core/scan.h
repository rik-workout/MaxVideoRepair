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
};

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
