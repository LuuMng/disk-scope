// dupes.cpp - group same-sized files by SHA-256 content.
#include "dupes.h"

#include <algorithm>
#include <bcrypt.h>
#include <unordered_map>

#pragma comment(lib, "bcrypt.lib")

namespace ss {
namespace {

struct AlgHandle {
    BCRYPT_ALG_HANDLE value = nullptr;
    ~AlgHandle() {
        if (value) BCryptCloseAlgorithmProvider(value, 0);
    }
};

struct HashHandle {
    BCRYPT_HASH_HANDLE value = nullptr;
    ~HashHandle() {
        if (value) BCryptDestroyHash(value);
    }
};

std::string hex_digest(const std::vector<u8>& digest) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(digest.size() * 2);
    for (u8 byte : digest) {
        out.push_back(kHex[byte >> 4]);
        out.push_back(kHex[byte & 0x0F]);
    }
    return out;
}

std::string bcrypt_error(NTSTATUS status) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "BCrypt error 0x%08lX",
                  static_cast<unsigned long>(status));
    return buf;
}

bool sha256_file(const std::string& utf8_path, std::string& digest_hex, std::string& err) {
    const std::wstring wide = to_wide(utf8_path);
    HANDLE file = CreateFileW(wide.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        err = win_error(GetLastError());
        return false;
    }

    AlgHandle alg;
    NTSTATUS status = BCryptOpenAlgorithmProvider(&alg.value, BCRYPT_SHA256_ALGORITHM,
                                                  nullptr, 0);
    if (!BCRYPT_SUCCESS(status)) {
        CloseHandle(file);
        err = bcrypt_error(status);
        return false;
    }

    DWORD object_length = 0;
    DWORD hash_length = 0;
    status = BCryptGetProperty(alg.value, BCRYPT_OBJECT_LENGTH,
                               reinterpret_cast<PUCHAR>(&object_length),
                               sizeof(object_length), &hash_length, 0);
    if (!BCRYPT_SUCCESS(status)) {
        CloseHandle(file);
        err = bcrypt_error(status);
        return false;
    }

    DWORD digest_length = 0;
    status = BCryptGetProperty(alg.value, BCRYPT_HASH_LENGTH,
                               reinterpret_cast<PUCHAR>(&digest_length),
                               sizeof(digest_length), &hash_length, 0);
    if (!BCRYPT_SUCCESS(status) || digest_length == 0) {
        CloseHandle(file);
        err = bcrypt_error(status);
        return false;
    }

    std::vector<u8> object(object_length);
    std::vector<u8> digest(digest_length);
    HashHandle hash;
    status = BCryptCreateHash(alg.value, &hash.value,
                              object.empty() ? nullptr : object.data(), object_length,
                              nullptr, 0, 0);
    if (!BCRYPT_SUCCESS(status)) {
        CloseHandle(file);
        err = bcrypt_error(status);
        return false;
    }

    std::vector<u8> buffer(1u << 20);
    for (;;) {
        DWORD read = 0;
        if (!ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr)) {
            err = win_error(GetLastError());
            CloseHandle(file);
            return false;
        }
        if (read == 0) break;
        status = BCryptHashData(hash.value, buffer.data(), read, 0);
        if (!BCRYPT_SUCCESS(status)) {
            err = bcrypt_error(status);
            CloseHandle(file);
            return false;
        }
    }

    status = BCryptFinishHash(hash.value, digest.data(), digest_length, 0);
    CloseHandle(file);
    if (!BCRYPT_SUCCESS(status)) {
        err = bcrypt_error(status);
        return false;
    }

    digest_hex = hex_digest(digest);
    return true;
}

}  // namespace

bool find_duplicates(const Tree& t, u32 root, const DuplicateOptions& opt,
                     DuplicateResult& result, std::string& err,
                     DupeProgressFn progress) {
    result = DuplicateResult{};
    err.clear();

    std::unordered_map<u64, std::vector<u32>> by_size;
    std::vector<u32> stack;
    stack.push_back(root);
    while (!stack.empty()) {
        const u32 x = stack.back();
        stack.pop_back();
        for (const u32* p = t.children_begin(x); p != t.children_end(x); ++p) {
            const u32 c = *p;
            if (t.is_dir(c)) {
                stack.push_back(c);
                continue;
            }
            const u8 flags = t.flags(c);
            if ((!opt.show_meta && (flags & NF_META)) || (flags & (NF_ALIAS | NF_REPARSE)))
                continue;
            if (t.size(c) < opt.min_size) continue;
            by_size[t.size(c)].push_back(c);
        }
    }

    std::vector<std::pair<u64, std::vector<u32>>> candidates;
    for (auto& entry : by_size) {
        if (entry.second.size() >= 2) candidates.push_back(std::move(entry));
    }
    std::sort(candidates.begin(), candidates.end(),
              [](const auto& a, const auto& b) { return a.first > b.first; });

    size_t total = 0;
    for (const auto& entry : candidates) total += entry.second.size();
    size_t done = 0;

    for (const auto& entry : candidates) {
        std::unordered_map<std::string, std::vector<u32>> by_hash;
        for (u32 node : entry.second) {
            std::string digest;
            std::string hash_err;
            ++done;
            if (!sha256_file(t.path_of(node), digest, hash_err)) {
                ++result.errors;
            } else {
                ++result.hashed_files;
                by_hash[digest].push_back(node);
            }
            if (progress) progress(done, total);
        }

        for (auto& hashed : by_hash) {
            if (hashed.second.size() < 2) continue;
            DuplicateGroup group;
            group.size = entry.first;
            group.nodes = std::move(hashed.second);
            result.groups.push_back(std::move(group));
        }
    }

    std::sort(result.groups.begin(), result.groups.end(), [](const auto& a, const auto& b) {
        const u64 aw = a.size * (a.nodes.size() - 1);
        const u64 bw = b.size * (b.nodes.size() - 1);
        return aw > bw;
    });

    for (const auto& group : result.groups) {
        result.wasted_bytes += group.size * (group.nodes.size() - 1);
    }
    if (result.groups.size() > opt.max_groups) {
        result.groups.resize(opt.max_groups);
        result.truncated = true;
        result.wasted_bytes = 0;
        for (const auto& group : result.groups) {
            result.wasted_bytes += group.size * (group.nodes.size() - 1);
        }
    }
    return true;
}

}  // namespace ss
