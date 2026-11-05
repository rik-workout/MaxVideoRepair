// Parsing the MP4/MOV container: what the file is, whether it is whole, which tracks it has.
#pragma once
#include "aac.h"
#include "common.h"
#include "framing.h"
#include "video_codec.h"

namespace mr {

enum class AudioKind { None, Aac, Pcm, Opaque, Ac3, Eac3, Opus, Alac, Flac };

struct TrackInfo {
    bool isVideo = false;
    std::string fourcc;
    u32 timescale = 0;
    u64 duration = 0;
    u32 sampleCount = 0;
    u32 fixedSampleSize = 0;
    u32 firstDelta = 0;
    u32 sttsEntries = 0;
    bool hasCtts = false;
    bool hasStss = false;
    u64 totalBytes = 0;
    u64 lastSampleEnd = 0;   // where the last sample ends: to check that the file is not cut
    u32 samplesPerChunkMax = 0;
    Bytes stsd;              // all the contents of stsd (without the box header)
    u8 matrix[36] = {};      // the rotation matrix from tkhd (matters for vertical iPhone videos)
    u32 tkhdWidth = 0, tkhdHeight = 0;  // 16.16
    u16 language = 0x55C4;

    VideoConfig video;       // for video
    AudioKind audioKind = AudioKind::None;
    AacConfig aac;
    int audioChannels = 0;
    int audioRate = 0;
    u32 pcmBytesPerFrame = 0;
    AlacConfig alac;
    u32 maxAudioFrame = 0;   // FLAC: the largest frame size from the settings
    u32 firstSampleSize = 0;
    u64 firstChunkOffset = 0;
    u8 firstSampleByte = 0;  // Opus: all packets of a stream almost always have the same first byte
    bool haveFirstByte = false;
    std::vector<u64> opusSampleSpots;  // Opus: where the sample's packets are, to collect their first bytes
    bool opusTocSeen[256] = {};        // which first bytes occurred in the sample
    u32 opusTocSamples = 0;            // how many packets were looked at for this
    u32 opusMaxPacket = 0;             // the largest packet of the sample

    double seconds() const { return timescale ? double(duration) / timescale : 0.0; }
    bool cfr() const { return sttsEntries == 1; }
};

// Encoder signatures in the data itself. They show which program recorded the file and with which settings,
// even when there is no index.
struct InbandInfo {
    std::string x264Version;  // "core 155 r2901 7d0ff22"
    std::string x264Options;
    std::string lavc;         // "Lavc58.91.100" from the first AAC frame
    int slicesPerFrame = 0;   // how many slices the first frames have
    bool usesAud = false;     // each frame starts with a delimiter (typical for Media Foundation)
    bool startsWithAudio = false;
    bool hasInbandSps = false;
    Bytes inbandSps, inbandPps;
};

struct MovieInfo {
    fs::path path;
    u64 fileSize = 0;
    std::string pattern;        // the name without digits: "Camo Studio Recording ####-##-## ##-##-##"
    i64 nameDay = -1;           // the date from the name in days; more reliable than the file date, which changes on copying
    bool readable = false;
    bool isMp4Family = false;   // has ftyp or at least mdat
    std::string otherContainer; // "mkv", "ts", "flv", "avi": such files are repaired by remuxing

    Bytes ftyp;                 // the whole ftyp box
    std::string brand;
    std::string topLayout;      // "ftyp.uuid.mdat.moov"
    u64 mediaStart = 0;         // the start of the data inside mdat
    u64 mediaEnd = 0;
    bool hasMoov = false;
    bool moovParsed = false;
    bool fragmented = false;    // has moof
    u32 movieTimescale = 1000;
    std::vector<TrackInfo> tracks;
    std::string writer;         // the program's signature from udta/meta (Lavf, OBS, Clipchamp...)

    bool healthy = false;
    std::string problem;        // a clear description of the damage

    InbandInfo inband;

    const TrackInfo* videoTrack() const;
    const TrackInfo* audioTrack() const;
};

// Names for the program window and the logs.
std::string videoCodecName(VideoCodec codec, const std::string& fourcc);
std::string audioCodecName(const TrackInfo& t);

// Reads the service part of a file. The frames are not read in full, so this is fast even on large files.
MovieInfo probeMovie(const fs::path& path);

// Finds where frame data starts inside mdat, allowing for the placeholders left by recording programs.
u64 detectMediaStart(FileView& f, u64 mdatAtom, u32 size32);

} // namespace mr
