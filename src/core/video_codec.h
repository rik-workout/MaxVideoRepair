// Video stream parameters (SPS/PPS) and slice headers of H.264 / H.265.
// The headers show where a frame ends, which frame it is, and in which order to show it.
#pragma once
#include "common.h"

namespace mr {

enum class VideoCodec { None, H264, H265, ProRes, Mjpeg, DnxHd, Av1, Vp9 };

inline bool isNalCodec(VideoCodec c) { return c == VideoCodec::H264 || c == VideoCodec::H265; }

struct VideoConfig {
    VideoCodec codec = VideoCodec::None;
    int nalLengthSize = 4;
    std::vector<Bytes> vps, sps, pps;
    u32 fixedFrameSize = 0;   // DNxHD/DNxHR: the frame size is constant and comes from the sample
    int fieldsPerSample = 1;  // Motion JPEG: an interlaced recording stores two JPEGs in a sample
    int vp9Profile = 0;
    Bytes av1ConfigObus;      // AV1 settings blocks from the sample

    // From the SPS
    bool parsed = false;
    int width = 0, height = 0;
    int profile = 0;
    int mbWidth = 0, picSizeMbs = 0;
    int log2MaxFrameNum = 4;
    int pocType = 0;
    int log2MaxPocLsb = 4;
    bool frameMbsOnly = true;
    bool separateColourPlane = false;
    // H.265, from the PPS
    bool dependentSlices = false;
    bool outputFlagPresent = false;
    int numExtraSliceBits = 0;
};

// Parses all parameter sets in cfg and fills the fields above.
void parseParameterSets(VideoConfig& cfg);

struct NalInfo {
    int type = -1;
    bool isVcl = false;
    bool isParamOrPrefix = false;  // SPS/PPS/AUD/prefix SEI: starts a new frame if the current one already has a slice
    bool isKeyNal = false;
    int refIdc = 0;
    int temporalId = 0;
    bool shown = true;      // AV1/VP9: a hidden frame is in the same sample as the next one
    bool wholeFrame = false;  // the block is a whole frame by itself (ProRes, JPEG, DNx)
    bool frameStart = false;  // AV1: the start of a new frame
    bool strict = false;      // the block can be trusted when searching after damage
};

// A quick check of a NAL header: can this be a NAL of this codec.
bool classifyNal(VideoCodec codec, const u8* nal, size_t avail, NalInfo& out);

struct SliceHeader {
    bool valid = false;        // the header reads without errors and fits the limits of the SPS
    bool firstInPicture = false;
    int firstMb = 0;
    int sliceType = -1;
    int frameNum = -1;
    int pocLsb = 0;
    bool fieldPic = false;
    bool bottomField = false;
};

// nal points to the start of the NAL (right after the length field).
void parseSliceHeader(const VideoConfig& cfg, const u8* nal, size_t avail, const NalInfo& info, SliceHeader& out);

} // namespace mr
