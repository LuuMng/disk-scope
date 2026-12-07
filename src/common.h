// common.h - shared primitives: Win32 includes, integer aliases, UTF conversion,
// formatting helpers, scan options/stats.
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace ss {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using i64 = std::int64_t;

// Progress callback: done entries out of total (total == 0 when unknown).
using ProgressFn = std::function<void(u64 done, u64 total)>;

// ---------------------------------------------------------------- UTF helpers

std::string to_utf8(const wchar_t* s, int chars);
std::string to_utf8(const std::wstring& s);
std::wstring to_wide(const char* s, int bytes);
std::wstring to_wide(const std::string& s);

// ---------------------------------------------------------------- formatting

std::string fmt_bytes(u64 bytes);       // 1.24 GB
std::string fmt_int(u64 value);         // 1,234,567
std::string fmt_duration(double sec);   // 1.24 s
std::string fmt_rate(double per_sec);   // 812,345
std::string win_error(DWORD code);      // "系统找不到指定的文件。 (2)"

// "1024", "100M", "1.5 GiB" style sizes; false when the text is malformed
// or does not fit in 64 bits.
bool parse_size(const std::string& text, u64& out);

// Renders C0/DEL bytes as \xNN so a hostile file name cannot inject terminal
// escape sequences or break TSV/CSV framing (CWE-150).
std::string escape_control(const std::string& text);

// fopen for UTF-8 paths: the CRT would read the bytes in the ANSI code page and
// silently create a differently named file for non-ASCII targets.
std::FILE* open_file_utf8(const std::string& utf8_path, const wchar_t* mode);

// --------------------------------------------------------------- little endian

inline u16 rd16(const void* p) { u16 v; std::memcpy(&v, p, 2); return v; }
inline u32 rd32(const void* p) { u32 v; std::memcpy(&v, p, 4); return v; }
inline u64 rd64(const void* p) { u64 v; std::memcpy(&v, p, 8); return v; }
inline void wr16(void* p, u16 v) { std::memcpy(p, &v, 2); }
inline void wr32(void* p, u32 v) { std::memcpy(p, &v, 4); }

// ------------------------------------------------------------------ AlignedBuf
// Sector aligned scratch buffer. Raw volume reads are safest when the buffer
// address and the offsets are sector aligned, so we over-allocate and offset.
class AlignedBuf {
public:
    explicit AlignedBuf(size_t cap) : mem_(cap + 4096) {
        const uintptr_t base = reinterpret_cast<uintptr_t>(mem_.data());
        pad_ = static_cast<size_t>((4096 - (base & 4095u)) & 4095u);
        ptr_ = mem_.data() + pad_;
    }
    u8* data() { return ptr_; }
    const u8* data() const { return ptr_; }
    size_t capacity() const { return mem_.size() - pad_; }

    AlignedBuf(const AlignedBuf&) = delete;
    AlignedBuf& operator=(const AlignedBuf&) = delete;

private:
    std::vector<u8> mem_;
    size_t pad_ = 0;
    u8* ptr_ = nullptr;
};

// ------------------------------------------------------------------- options

struct ScanOptions {
    bool logical = false;          // report logical (EOF) size instead of allocation
    bool include_meta = false;     // include NTFS metadata records in totals
    bool dedupe_hardlinks = true;  // count a hard linked payload only once
    int threads = 0;               // 0 = auto
    bool progress = true;
};

struct ScanStats {
    const char* method = "api";
    u64 files = 0;
    u64 dirs = 0;
    u64 errors = 0;
    u64 reparse = 0;
    u64 hardlink_aliases = 0;
    u64 orphans = 0;
    u64 meta_records = 0;
    u64 ads_streams = 0;
    u64 attr_list_records = 0;
    u64 bad_records = 0;
    u64 records = 0;
    u64 mft_bytes_read = 0;
    double seconds = 0.0;
};

}  // namespace ss
