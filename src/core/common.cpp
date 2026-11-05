#include "common.h"

#include <algorithm>
#include <cstdio>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace mr {

std::string toUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring fromUtf8(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return w;
}

FileView::~FileView() { close(); }

void FileView::close() {
    if (handle_) CloseHandle(handle_);
    handle_ = nullptr;
    size_ = 0;
    bufLen_ = 0;
}

bool FileView::open(const fs::path& path) {
    close();
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(h, &sz)) {
        CloseHandle(h);
        return false;
    }
    handle_ = h;
    size_ = u64(sz.QuadPart);
    if (buf_.empty()) buf_.resize(8 * 1024 * 1024);
    bufLen_ = 0;
    return true;
}

const u8* FileView::at(u64 pos, size_t want, size_t* got) {
    if (!handle_ || pos >= size_) {
        if (got) *got = 0;
        return nullptr;
    }
    size_t avail = size_t(std::min<u64>(want, size_ - pos));
    if (pos >= bufPos_ && pos + avail <= bufPos_ + bufLen_) {
        if (got) *got = avail;
        return buf_.data() + (pos - bufPos_);
    }
    if (buf_.size() < avail) buf_.resize(avail);

    // Reads are aligned: ReadFile works without that too, but this way there are fewer small disk accesses.
    u64 start = pos & ~u64(4095);
    if (pos - start + avail > buf_.size()) start = pos;
    size_t toRead = size_t(std::min<u64>(buf_.size(), size_ - start));

    LARGE_INTEGER li{};
    li.QuadPart = LONGLONG(start);
    size_t done = 0;
    bool ok = SetFilePointerEx(handle_, li, nullptr, FILE_BEGIN) != 0;
    while (ok && done < toRead) {
        DWORD chunk = DWORD(std::min<size_t>(toRead - done, 64 * 1024 * 1024));
        DWORD rd = 0;
        if (!ReadFile(handle_, buf_.data() + done, chunk, &rd, nullptr) || rd == 0) {
            ok = false;
            break;
        }
        done += rd;
    }
    if (!ok && done < toRead) {
        // The disk did not return this range: keep reading piece by piece, unreadable parts stay zero.
        ++readErrors;
        std::fill(buf_.begin() + std::ptrdiff_t(done), buf_.begin() + std::ptrdiff_t(toRead), u8(0));
    }
    bufPos_ = start;
    bufLen_ = toRead;
    if (got) *got = avail;
    return buf_.data() + (pos - bufPos_);
}

std::string humanSize(u64 b) {
    double v = double(b);
    if (v >= 1e9) return trf(S::SizeGB, v / 1e9);
    if (v >= 1e6) return trf(S::SizeMB, v / 1e6);
    if (v >= 1e3) return trf(S::SizeKB, v / 1e3);
    return trf(S::SizeB, static_cast<unsigned long long>(b));
}

std::string humanTime(double s) {
    if (s < 0) s = 0;
    int t = int(s + 0.5);
    char out[64];
    if (t >= 3600) snprintf(out, sizeof out, "%d:%02d:%02d", t / 3600, (t / 60) % 60, t % 60);
    else snprintf(out, sizeof out, "%d:%02d", t / 60, t % 60);
    return out;
}

} // namespace mr
