// Frame boundaries in codecs that do not use the H.264/H.265 lengths.
// Without an index, frames have to be found by their own structure, so for each format
// this checks the signature and everything that can be checked without full decoding.
#pragma once
#include "common.h"

namespace mr {

// --- Video ---

// ProRes: the frame length and the icpf signature. Returns the frame length or 0.
u64 proresFrameLength(const u8* p, size_t avail, int width, int height);

// DNxHD/DNxHR: the header and sizes. The frame length is constant and comes from the sample.
bool dnxHeaderValid(const u8* p, size_t avail, int width, int height);

// JPEG: walks the header and compressed data to the end marker. Returns the length or 0.
u64 jpegFrameLength(FileView& f, u64 pos, u64 end, int width, int height);

struct ObuInfo {
    int type = 0;
    u64 total = 0;        // length including the header
    bool isFrame = false; // a frame header or a whole frame
    bool shown = false;   // the frame will be shown: one sample ends on it
    bool key = false;
    bool plain = false;   // no header extension and a clear type: for searching after damage
    size_t payloadAt = 0; // where the block's contents start
};

// One AV1 block (OBU). In MP4 each block has its size.
bool parseObu(const u8* p, size_t avail, ObuInfo& out);

// AV1 sequence settings: the start of a frame header cannot be read without them.
struct Av1Seq {
    bool valid = false;
    bool checkable = false;     // the frame header can be checked (no special modes)
    int forceScreenContent = 2; // 2 = set in each frame
    int forceIntegerMv = 2;
    int frameIdBits = 0;
    int orderHintBits = 0;
    Bytes raw;                  // the whole block, for comparison
};

bool parseAv1Seq(const u8* obu, size_t n, Av1Seq& out);

struct Av1FrameBits {
    bool sizeOverride = false;
    bool disableCdf = false;
    int orderHint = -1;
};

// The start of an AV1 frame header. payload is right after the block header.
bool readAv1FrameBits(const u8* payload, size_t n, const Av1Seq& seq, Av1FrameBits& out);

// Constant settings of a VP9 stream: filled from the first keyframe.
struct Vp9Params {
    bool known = false;
    int profile = 0;
    int tileColsLog2 = 0;
    int tileRowsLog2 = 0;
    int sharpness = 0;
    bool errorResilient = false;
    bool parallelMode = false;
    bool modeRefDeltas = false;
    bool allowDeltaQ = false;
    int width = 0;   // from the sample
    int height = 0;
};

struct Vp9Header {
    bool key = false;
    bool shown = false;
    bool intraOnly = false;
    size_t headerBytes = 0;     // the uncompressed header
    u32 compressedBytes = 0;    // the compressed header
    int tileColsLog2 = 0;
    int tileRowsLog2 = 0;
    int sharpness = 0;
    bool errorResilient = false;
    bool parallelMode = false;
    bool modeRefDeltas = false;
    bool segmentation = false;
    bool anyDeltaQ = false;
    int baseQ = 0;
};

// The uncompressed header of a VP9 frame with all checks. A VP9 frame has no length, so its end
// is the start of the next frame, and the check has to be very strict.
bool parseVp9Header(const u8* p, size_t avail, const Vp9Params& params, Vp9Header& out);

// --- Audio ---

// One AC-3 sample. The length and the checksum are written in the frame itself.
size_t ac3FrameLength(const u8* p, size_t avail);

// One E-AC-3 sample: the frames that together give 6 blocks, and the dependent streams after them.
size_t eac3SampleLength(const u8* p, size_t avail);

// A FLAC frame header with its CRC-8 check. Returns its length or 0.
size_t flacHeaderLength(const u8* p, size_t avail);

// Finds the next position where the CRC-16 of a FLAC frame matches. from is where to continue; 0 if none was found.
// crc is the accumulated value, passed from call to call.
size_t flacNextCrcEnd(const u8* p, size_t avail, size_t from, u32& crc);

struct AlacConfig {
    bool valid = false;
    u32 frameLength = 4096;
    int bitDepth = 16;
    int historyMult = 40;
    int initialHistory = 10;
    int riceLimit = 14;
    int channels = 2;
    u32 maxFrameBytes = 0;
};

// Reads the settings from the alac box (24 bytes after the version and flags).
bool parseAlacConfig(const u8* p, size_t n, AlacConfig& out);

// Walks an ALAC frame to the end marker: the frame length is written nowhere. Returns the length or 0.
size_t alacFrameLength(const u8* p, size_t avail, const AlacConfig& cfg);

} // namespace mr
