// Building a new file: computing frame times and writing a new index.
#pragma once
#include "common.h"
#include "mp4.h"
#include "scan.h"

namespace mr {

struct BuildParams {
    const MovieInfo* reference = nullptr;  // where the track settings and ftyp come from
    const TrackInfo* refVideo = nullptr;
    const TrackInfo* refAudio = nullptr;
    const ScanResult* scan = nullptr;
    fs::path source;
    fs::path output;
    u64 copyFrom = 0;                      // which range of the source to copy
    u64 copyTo = 0;
};

struct TimingReport {
    double seconds = 0;      // final video duration
    double fps = 0;
    bool constantRate = false;
    bool hasReorder = false; // the stream has B-frames
    u32 frames = 0;
    u32 audioFrames = 0;
    u32 audioGaps = 0;       // how many audio gaps were found and preserved
    double audioGapSeconds = 0;
};

struct BuildResult {
    bool ok = false;
    std::string error;
    TimingReport timing;
    u64 outputSize = 0;
};

BuildResult buildMovie(const BuildParams& p, const TaskControl* ctl);

// Frame start times in video track ticks (for self-checks on healthy files).
struct TimelineResult {
    std::vector<u64> dts;       // one more than the frames: the last element is the end
    std::vector<i32> cttsOffset;
    bool hasReorder = false;
    bool constantRate = false;
    double fps = 0;
    u32 timescale = 0;
    std::vector<std::pair<u32, u32>> audioGaps;  // audio gaps: before which audio frame, and how many ticks of pause
};
TimelineResult computeTimeline(const ScanResult& scan, const TrackInfo& refVideo, const TrackInfo* refAudio);

} // namespace mr
