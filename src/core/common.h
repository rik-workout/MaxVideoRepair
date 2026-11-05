// Small shared parts of the core: reading large files through windows, bit reading, text encodings.
#pragma once
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "i18n.h"

namespace mr {

using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;
using i32 = int32_t;
using i64 = int64_t;
namespace fs = std::filesystem;
using Bytes = std::vector<u8>;

inline u32 rd16(const u8* p) { return (u32(p[0]) << 8) | p[1]; }
inline u32 rd24(const u8* p) { return (u32(p[0]) << 16) | (u32(p[1]) << 8) | p[2]; }
inline u32 rd32(const u8* p) { return (u32(p[0]) << 24) | (u32(p[1]) << 16) | (u32(p[2]) << 8) | p[3]; }
inline u64 rd64(const u8* p) { return (u64(rd32(p)) << 32) | rd32(p + 4); }

std::string toUtf8(const std::wstring& w);
std::wstring fromUtf8(const std::string& s);
inline std::string pathUtf8(const fs::path& p) { return toUtf8(p.wstring()); }

// Reads a file through a sliding window, so that files of tens of gigabytes are not a problem.
// If the disk returns a read error, that range counts as zeros: a bad sector does not
// stop the repair, and the damage shows in the readErrors counter.
class FileView {
public:
    FileView() = default;
    ~FileView();
    FileView(const FileView&) = delete;
    FileView& operator=(const FileView&) = delete;

    bool open(const fs::path& path);
    void close();
    bool isOpen() const { return handle_ != nullptr; }
    u64 size() const { return size_; }

    // Pointer to the data at position pos; got is how much is really available (may be less than want near the end of the file).
    const u8* at(u64 pos, size_t want, size_t* got);

    u64 readErrors = 0;

private:
    void* handle_ = nullptr;
    u64 size_ = 0;
    Bytes buf_;
    u64 bufPos_ = 0;
    size_t bufLen_ = 0;
};

// Bit reading protected from overruns: an overrun sets fail and returns zeros.
class BitReader {
public:
    BitReader(const u8* data, size_t bytes) : p_(data), bits_(bytes * 8) {}

    inline u32 bit() {
        if (pos_ >= bits_) { fail = true; return 0; }
        u32 v = (p_[pos_ >> 3] >> (7 - (pos_ & 7))) & 1;
        ++pos_;
        return v;
    }
    inline u32 read(int n) {
        if (pos_ + size_t(n) > bits_) { fail = true; pos_ = bits_; return 0; }
        u32 v = 0;
        int left = n;
        while (left > 0) {
            int off = int(pos_ & 7);
            int take = std::min(8 - off, left);
            u32 byte = p_[pos_ >> 3];
            v = (v << take) | ((byte >> (8 - off - take)) & ((1u << take) - 1));
            pos_ += take;
            left -= take;
        }
        return v;
    }
    inline void skip(size_t n) {
        if (pos_ + n > bits_) { fail = true; pos_ = bits_; } else pos_ += n;
    }
    u32 ue() {
        int zeros = 0;
        while (!fail && bit() == 0) {
            if (++zeros > 31) { fail = true; return 0; }
        }
        if (zeros == 0) return 0;
        return (1u << zeros) - 1 + read(zeros);
    }
    i32 se() {
        u32 k = ue();
        return (k & 1) ? i32((k + 1) / 2) : -i32(k / 2);
    }
    void unread(size_t n) { pos_ = n > pos_ ? 0 : pos_ - n; }
    void align() { pos_ = (pos_ + 7) & ~size_t(7); }
    size_t pos() const { return pos_; }
    size_t bytePos() const { return (pos_ + 7) >> 3; }
    size_t bitsLeft() const { return bits_ - pos_; }

    bool fail = false;

private:
    const u8* p_;
    size_t bits_;
    size_t pos_ = 0;
};

// Progress and cancellation of one operation. Each task holds its own instance, so tasks do not affect each other.
struct TaskControl {
    std::atomic<bool>* cancel = nullptr;
    std::function<void(double fraction, const std::string& stage)> onProgress;

    bool cancelled() const { return cancel && cancel->load(std::memory_order_relaxed); }
    void report(double f, const std::string& stage) const { if (onProgress) onProgress(f, stage); }
};

std::string humanSize(u64 bytes);
std::string humanTime(double seconds);

} // namespace mr
