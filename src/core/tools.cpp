#include "tools.h"

#include <mutex>
#include <sstream>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace mr {

namespace {

std::wstring quoted(const fs::path& p) {
    return L"\"" + p.wstring() + L"\"";
}

// Child processes die with the program, even if it crashes: no ffmpeg stays behind holding files.
HANDLE childJob() {
    static HANDLE job = [] {
        HANDLE j = CreateJobObjectW(nullptr, nullptr);
        if (j) {
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
            info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            SetInformationJobObject(j, JobObjectExtendedLimitInformation, &info, sizeof info);
        }
        return j;
    }();
    return job;
}

} // namespace

fs::path exeDirectory() {
    wchar_t buf[MAX_PATH * 4];
    DWORD n = GetModuleFileNameW(nullptr, buf, DWORD(sizeof(buf) / sizeof(buf[0])));
    return fs::path(std::wstring(buf, n)).parent_path();
}

fs::path findFfmpeg() {
    std::error_code ec;
    fs::path dir = exeDirectory();
    for (const auto& c : {dir / L"ffmpeg.exe", dir / L"ffmpeg" / L"ffmpeg.exe"}) {
        if (fs::exists(c, ec)) return c;
    }
    // When run from a build folder, walk up to the project.
    fs::path up = dir;
    for (int i = 0; i < 5 && up.has_parent_path(); ++i) {
        fs::path c = up / L".tools" / L"ffmpeg" / L"ffmpeg.exe";
        if (fs::exists(c, ec) && fs::exists(up / L"CMakeLists.txt", ec)) return c;
        fs::path next = up.parent_path();
        if (next == up) break;
        up = next;
    }
    // Only the folders of PATH: with no path given, Windows would also look in the current folder,
    // and a video opened from a downloads folder could make the program run a file planted next to it.
    std::wstring searchPath(32768, L'\0');
    const DWORD pathLen = GetEnvironmentVariableW(L"PATH", searchPath.data(), DWORD(searchPath.size()));
    if (pathLen == 0 || pathLen >= searchPath.size()) return {};
    searchPath.resize(pathLen);
    wchar_t found[MAX_PATH * 2];
    DWORD n = SearchPathW(searchPath.c_str(), L"ffmpeg.exe", nullptr, DWORD(sizeof(found) / sizeof(found[0])), found, nullptr);
    if (n > 0) return fs::path(std::wstring(found, n));
    return {};
}

bool ProcessResult::blockedByWindows() const {
    if (started) return false;
    // ERROR_VIRUS_INFECTED, ERROR_VIRUS_DELETED, ERROR_ACCESS_DISABLED_BY_POLICY, ERROR_ACCESS_DISABLED_NO_SAFER_UI_BY_POLICY
    if (startError == 225 || startError == 226 || startError == 1260 || startError == 786) return true;
    // ERROR_SYSTEM_INTEGRITY_* from Smart App Control and App Control for Business, including its reputation verdicts
    return startError >= 4550 && startError <= 4559;
}

ProcessResult runProcess(const std::wstring& commandLine, const TaskControl* ctl, size_t maxOutput, const wchar_t* workDir) {
    ProcessResult r;
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof sa;
    sa.bInheritHandle = TRUE;
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 1024 * 1024)) return r;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = wr;
    si.hStdError = wr;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION pi{};
    std::wstring cmd = commandLine;
    BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS,
                             nullptr, workDir, &si, &pi);
    r.startError = ok ? 0 : GetLastError();
    CloseHandle(wr);
    if (!ok) {
        CloseHandle(rd);
        return r;
    }
    r.started = true;
    if (HANDLE job = childJob()) AssignProcessToJobObject(job, pi.hProcess);

    char buf[65536];
    bool running = true;
    while (running) {
        DWORD avail = 0;
        if (PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            DWORD n = 0;
            DWORD want = std::min<DWORD>(avail, DWORD(sizeof buf));
            if (ReadFile(rd, buf, want, &n, nullptr) && n > 0) {
                if (r.output.size() < maxOutput) r.output.append(buf, n);
            }
            continue;
        }
        if (ctl && ctl->cancelled()) {
            TerminateProcess(pi.hProcess, 1);
            r.cancelled = true;
        }
        DWORD w = WaitForSingleObject(pi.hProcess, 30);
        if (w == WAIT_OBJECT_0) {
            // Read what is left
            while (PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
                DWORD n = 0;
                if (!ReadFile(rd, buf, std::min<DWORD>(avail, DWORD(sizeof buf)), &n, nullptr) || n == 0) break;
                if (r.output.size() < maxOutput) r.output.append(buf, n);
            }
            running = false;
        }
    }
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    r.exitCode = int(code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(rd);
    return r;
}

DecodeReport decodeCheck(const fs::path& ffmpeg, const fs::path& file, double startSec, u32 maxFrames, const TaskControl* ctl) {
    DecodeReport rep;
    if (ffmpeg.empty()) return rep;
    std::wostringstream c;
    c << quoted(ffmpeg) << L" -hide_banner -nostdin -v error -progress pipe:1 -threads 0";
    if (startSec >= 0) c << L" -ss " << startSec;
    c << L" -i " << quoted(file) << L" -map 0:v:0 -map 0:a? ";
    if (maxFrames) c << L"-frames:v " << maxFrames << L' ';
    c << L"-fps_mode passthrough -f null -";
    ProcessResult pr = runProcess(c.str(), ctl);
    rep.blocked = pr.blockedByWindows();
    if (!pr.started || pr.cancelled) return rep;
    // ffmpeg itself crashed or could not load: that says nothing about the file, so it counts as "not checked".
    // Windows reports this with codes 0xC0000000 and up. ffmpeg's own errors are negative too (-22 reads as 0xFFFFFFEA), but those do describe the file.
    const u32 exitCode = u32(pr.exitCode);
    if (exitCode >= 0xC0000000u && exitCode < 0xD0000000u) return rep;
    rep.ran = true;

    std::istringstream in(pr.output);
    std::string line;
    int lastKind = 0;  // 0: the message did not count, 1: video error, 2: audio error
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        // ffmpeg folds identical messages: a repeat refers to the previous line.
        size_t rep_at = line.find("Last message repeated ");
        if (rep_at != std::string::npos) {
            u32 times = u32(strtoul(line.c_str() + rep_at + 22, nullptr, 10));
            if (lastKind == 1) rep.videoErrors += times;
            else if (lastKind == 2) rep.audioErrors += times;
            continue;
        }
        if (line.rfind("frame=", 0) == 0) {
            rep.frames = u32(strtoul(line.c_str() + 6, nullptr, 10));
            continue;
        }
        // Errors always carry a component tag ("[h264 @ ...] ...") or the word Error;
        // everything else is progress output ("speed= 252x", "bitrate= 80kbits/s").
        if (line[0] != '[' && line.find("rror") == std::string::npos) continue;
        // Timing messages from the output side (null, vost) are not data errors: only decoders and stream parsing count.
        if (line.find("[null") != std::string::npos || line.find("[vost") != std::string::npos ||
            line.find("[aost") != std::string::npos || line.find("[out#") != std::string::npos ||
            line.find("[vf#") != std::string::npos || line.find("[af#") != std::string::npos) {
            lastKind = 0;
            continue;
        }
        // [aist is the input audio track: that is how ffmpeg labels a decoder refusing a packet.
        static const char* const kAudioTags[] = {"[aist", "[aac", "[mp4a", "[ac3", "[eac3", "[opus", "[libopus", "[alac", "[flac", "[pcm", "[mp3", "[mp2", "[dca", "[truehd", "[vorbis"};
        bool audio = false;
        for (const char* tag : kAudioTags) audio = audio || line.find(tag) != std::string::npos;
        if (audio) ++rep.audioErrors;
        else ++rep.videoErrors;
        lastKind = audio ? 2 : 1;
        if (rep.firstError.empty()) rep.firstError = line;
    }
    return rep;
}

bool remuxCopy(const fs::path& ffmpeg, const fs::path& in, const fs::path& out, const char* format, const TaskControl* ctl, std::string& error,
               const char* pcmAudio) {
    if (ffmpeg.empty()) {
        error = tr(S::ErrFfmpegMissing);
        return false;
    }
    const std::string fmt(format);
    std::wostringstream c;
    c << quoted(ffmpeg) << L" -hide_banner -nostdin -v error -y -err_detect ignore_err -fflags +genpts+discardcorrupt -i "
      << quoted(in) << L" -map 0:v? -map 0:a? ";
    if (pcmAudio) {
        const std::string codec(pcmAudio);
        c << L"-c:v copy -c:a " << std::wstring(codec.begin(), codec.end()) << L' ';
    } else {
        c << L"-c copy ";
    }
    if (fmt == "mp4") c << L"-movflags +faststart ";
    c << L"-f " << std::wstring(fmt.begin(), fmt.end()) << L' ' << quoted(out);
    ProcessResult pr = runProcess(c.str(), ctl);
    if (!pr.started) {
        error = tr(pr.blockedByWindows() ? S::ErrFfmpegBlocked : S::ErrFfmpegStart);
        return false;
    }
    if (pr.cancelled) {
        error = tr(S::Cancelled);
        return false;
    }
    std::error_code ec;
    if (pr.exitCode != 0 || !fs::exists(out, ec) || fs::file_size(out, ec) < 1024) {
        error = trf(S::ErrFfmpegRead, pr.output.substr(0, 300).c_str());
        return false;
    }
    return true;
}

const char* plainPcmFor(const fs::path& ffmpeg, const fs::path& in, const TaskControl* ctl) {
    if (ffmpeg.empty()) return nullptr;
    // Without an output ffmpeg only describes the streams, one line each: "Audio: pcm_bluray, 48000 Hz, stereo, s32 (24 bit), ...".
    std::wostringstream c;
    c << quoted(ffmpeg) << L" -hide_banner -nostdin -i " << quoted(in);
    ProcessResult pr = runProcess(c.str(), ctl, 256 * 1024);
    if (!pr.started) return nullptr;
    size_t at = pr.output.find("Audio: pcm_bluray");
    if (at == std::string::npos) at = pr.output.find("Audio: pcm_dvd");
    if (at == std::string::npos) return nullptr;
    const std::string line = pr.output.substr(at, pr.output.find('\n', at) - at);
    return line.find(", s16") != std::string::npos ? "pcm_s16le" : "pcm_s24le";
}

bool grabThumbnail(const fs::path& ffmpeg, const fs::path& file, double atSec, int width, int height, Bytes& rgba) {
    if (ffmpeg.empty()) return false;
    std::wostringstream c;
    c << quoted(ffmpeg) << L" -hide_banner -nostdin -v quiet -ss " << atSec << L" -i " << quoted(file)
      << L" -frames:v 1 -vf scale=" << width << L':' << height
      << L":force_original_aspect_ratio=decrease,pad=" << width << L':' << height
      << L":(ow-iw)/2:(oh-ih)/2:color=0x101218 -pix_fmt rgba -f rawvideo -";
    size_t expect = size_t(width) * size_t(height) * 4;
    ProcessResult pr = runProcess(c.str(), nullptr, expect + 1024);
    if (!pr.started || pr.output.size() < expect) return false;
    rgba.assign(pr.output.begin(), pr.output.begin() + std::ptrdiff_t(expect));
    return true;
}

namespace {

fs::path tempRoot() {
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetTempPathW(DWORD(sizeof(buf) / sizeof(buf[0])), buf);
    return fs::path(std::wstring(buf, n));
}

constexpr const wchar_t* kTempPrefix = L"MaxVideoRepair_";

// Folders of programs that crashed or lost power stay behind. A folder is removed only if its owner is no longer running.
void removeAbandonedTempFolders() {
    std::error_code ec;
    for (fs::directory_iterator it(tempRoot(), fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
        const std::wstring name = it->path().filename().wstring();
        if (name.rfind(kTempPrefix, 0) != 0) continue;
        const DWORD pid = DWORD(wcstoul(name.c_str() + wcslen(kTempPrefix), nullptr, 10));
        if (pid == 0) continue;
        if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
            CloseHandle(p);
            continue;
        }
        if (GetLastError() == ERROR_ACCESS_DENIED) continue;  // the process exists, it just belongs to someone else
        std::error_code e2;
        fs::remove_all(it->path(), e2);
    }
}

} // namespace

fs::path tempDirectory() {
    static fs::path dir = [] {
        removeAbandonedTempFolders();
        fs::path d = tempRoot() / (kTempPrefix + std::to_wstring(GetCurrentProcessId()));
        std::error_code ec;
        fs::create_directories(d, ec);
        return d;
    }();
    return dir;
}

void cleanupTempDirectory() {
    std::error_code ec;
    fs::remove_all(tempDirectory(), ec);
}

} // namespace mr
