// common.cpp
#include "common.h"

#include <cctype>

namespace ss {

static int utf8_len_from_wide(const wchar_t* s, int chars) {
    return WideCharToMultiByte(CP_UTF8, 0, s, chars, nullptr, 0, nullptr, nullptr);
}

std::string to_utf8(const wchar_t* s, int chars) {
    if (!s || chars <= 0) return std::string();
    int need = utf8_len_from_wide(s, chars);
    if (need <= 0) return std::string();
    std::string out(static_cast<size_t>(need), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s, chars, out.data(), need, nullptr, nullptr);
    return out;
}

std::string to_utf8(const std::wstring& s) {
    return to_utf8(s.data(), static_cast<int>(s.size()));
}

std::wstring to_wide(const char* s, int bytes) {
    if (!s || bytes <= 0) return std::wstring();
    int need = MultiByteToWideChar(CP_UTF8, 0, s, bytes, nullptr, 0);
    if (need <= 0) return std::wstring();
    std::wstring out(static_cast<size_t>(need), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s, bytes, out.data(), need);
    return out;
}

std::wstring to_wide(const std::string& s) {
    return to_wide(s.data(), static_cast<int>(s.size()));
}

std::string fmt_bytes(u64 bytes) {
    static const char* kUnits[] = {"B", "KB", "MB", "GB", "TB", "PB"};
    char buf[64];
    if (bytes < 1024ull) {
        std::snprintf(buf, sizeof(buf), "%llu B",
                      static_cast<unsigned long long>(bytes));
        return buf;
    }
    double v = static_cast<double>(bytes);
    int unit = 0;
    while (v >= 1024.0 && unit < 5) {
        v /= 1024.0;
        ++unit;
    }
    std::snprintf(buf, sizeof(buf), "%.2f %s", v, kUnits[unit]);
    return buf;
}

std::string fmt_int(u64 value) {
    char raw[32];
    std::snprintf(raw, sizeof(raw), "%llu", static_cast<unsigned long long>(value));
    std::string digits(raw);
    std::string out;
    out.reserve(digits.size() + digits.size() / 3);
    const size_t n = digits.size();
    for (size_t i = 0; i < n; ++i) {
        if (i > 0 && (n - i) % 3 == 0) out.push_back(',');
        out.push_back(digits[i]);
    }
    return out;
}

std::string fmt_duration(double sec) {
    char buf[64];
    if (sec < 1.0) {
        std::snprintf(buf, sizeof(buf), "%.0f ms", sec * 1000.0);
    } else if (sec < 60.0) {
        std::snprintf(buf, sizeof(buf), "%.2f s", sec);
    } else {
        const int total = static_cast<int>(sec + 0.5);
        std::snprintf(buf, sizeof(buf), "%d m %02d s", total / 60, total % 60);
    }
    return buf;
}

std::string fmt_rate(double per_sec) {
    return fmt_int(static_cast<u64>(per_sec + 0.5));
}

bool parse_size(const std::string& text, u64& out) {
    if (text.empty()) return false;
    char* end = nullptr;
    const double v = std::strtod(text.c_str(), &end);
    if (end == text.c_str() || v < 0) return false;
    while (*end == ' ') ++end;
    u64 mul = 1;
    if (*end) {
        switch (std::toupper(static_cast<unsigned char>(*end))) {
            case 'K': mul = 1ull << 10; break;
            case 'M': mul = 1ull << 20; break;
            case 'G': mul = 1ull << 30; break;
            case 'T': mul = 1ull << 40; break;
            case 'B': mul = 1; break;
            default: return false;
        }
        ++end;
        if (*end && std::toupper(static_cast<unsigned char>(*end)) == 'B') ++end;
        if (*end) return false;
    }
    // Leave headroom below 2^64: converting anything larger is undefined.
    const double scaled = v * static_cast<double>(mul);
    if (scaled >= 9.0e18) return false;
    out = static_cast<u64>(scaled + 0.5);
    return true;
}

std::string escape_control(const std::string& text) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(text.size());
    for (const unsigned char c : text) {
        if (c < 0x20 || c == 0x7F) {
            out += "\\x";
            out.push_back(kHex[c >> 4]);
            out.push_back(kHex[c & 0x0F]);
        } else {
            out.push_back(static_cast<char>(c));
        }
    }
    return out;
}

std::FILE* open_file_utf8(const std::string& utf8_path, const wchar_t* mode) {
    return _wfopen(to_wide(utf8_path).c_str(), mode);
}

std::string win_error(DWORD code) {
    wchar_t* msg = nullptr;
    const DWORD n = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
            FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, code, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<wchar_t*>(&msg), 0, nullptr);
    std::string text;
    if (n && msg) {
        std::string all = to_utf8(msg, static_cast<int>(n));
        while (!all.empty() && (all.back() == '\n' || all.back() == '\r' || all.back() == ' '))
            all.pop_back();
        text = all;
    } else {
        text = "unknown error";
    }
    if (msg) LocalFree(msg);
    char buf[64];
    std::snprintf(buf, sizeof(buf), " (%lu)", static_cast<unsigned long>(code));
    return text + buf;
}

}  // namespace ss
