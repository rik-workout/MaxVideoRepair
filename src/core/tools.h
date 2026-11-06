// Running ffmpeg: checking by decoding, remuxing, a frame for the preview.
#pragma once
#include "common.h"

namespace mr {

fs::path exeDirectory();

// Looks for ffmpeg next to the program, then in the project's tools folder, then in PATH.
fs::path findFfmpeg();

struct ProcessResult {
    bool started = false;
    bool cancelled = false;
    int exitCode = -1;
    unsigned long startError = 0;  // the Windows error when started is false
    std::string output;
    // Smart App Control, App Control policies or an antivirus refused to run the program.
    bool blockedByWindows() const;
};

// Runs a process without a window and collects its output. The output limit protects from giant logs.
ProcessResult runProcess(const std::wstring& commandLine, const TaskControl* ctl, size_t maxOutput = 4 * 1024 * 1024, const wchar_t* workDir = nullptr);

struct DecodeReport {
    bool ran = false;
    bool blocked = false;  // did not run because Windows refused to start ffmpeg
    u32 frames = 0;
    u32 videoErrors = 0;
    u32 audioErrors = 0;
    std::string firstError;
    double errorRate() const { return frames ? double(videoErrors) / frames : 1.0; }
};

// Decodes a video and counts errors. startSec < 0: from the start; maxFrames = 0: no limit.
DecodeReport decodeCheck(const fs::path& ffmpeg, const fs::path& file, double startSec, u32 maxFrames, const TaskControl* ctl);

// Remuxing without re-encoding (for MKV/TS/FLV, whose data is self-contained).
// format is the ffmpeg format name ("mp4", "matroska"). The result is written straight to out.
// pcmAudio, when given, is the plain PCM the audio is written as: Blu-ray and DVD PCM fits no container but its own.
bool remuxCopy(const fs::path& ffmpeg, const fs::path& in, const fs::path& out, const char* format, const TaskControl* ctl, std::string& error,
               const char* pcmAudio = nullptr);

// The plain PCM of the same depth for Blu-ray or DVD PCM audio in a file ("pcm_s16le", "pcm_s24le"), or nullptr if it has no such audio.
const char* plainPcmFor(const fs::path& ffmpeg, const fs::path& in, const TaskControl* ctl);

// A frame for the preview, as RGBA.
bool grabThumbnail(const fs::path& ffmpeg, const fs::path& file, double atSec, int width, int height, Bytes& rgba);

// A separate temporary folder of this process; cleaned up on exit.
fs::path tempDirectory();
void cleanupTempDirectory();

} // namespace mr
