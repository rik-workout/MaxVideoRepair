// AAC frame boundaries. In MP4/MOV frames are stored without headers, and the only way
// to learn the length of a frame is to walk through all its syntax (including the Huffman codes).
#pragma once
#include "common.h"

namespace mr {

struct AacConfig {
    int objectType = 2;  // 2 = AAC-LC
    int srIndex = 4;     // sample rate index of the base layer (4 = 44100, 3 = 48000)
    int sampleRate = 44100;
    int channels = 2;    // 0 = defined inside the stream
    int frameSamples = 1024;  // 960 when the settings say so (frameLengthFlag)
};

// Parses the AudioSpecificConfig from esds.
bool parseAudioSpecificConfig(const u8* p, size_t n, AacConfig& out);

// Returns the frame length in bytes, or 0 if this is not an AAC frame with these settings.
size_t aacFrameLength(const u8* p, size_t avail, const AacConfig& cfg);

} // namespace mr
