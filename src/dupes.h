// dupes.h - content-level duplicate detection.
#pragma once

#include "common.h"
#include "tree.h"

namespace ss {

struct DuplicateGroup {
    u64 size = 0;
    std::vector<u32> nodes;
};

struct DuplicateResult {
    std::vector<DuplicateGroup> groups;
    u64 hashed_files = 0;
    u64 errors = 0;
    u64 wasted_bytes = 0;
    bool truncated = false;
};

struct DuplicateOptions {
    u64 min_size = 1024;
    bool show_meta = false;
    size_t max_groups = 1000;
};

using DupeProgressFn = std::function<void(size_t done, size_t total)>;

// Hashes files that share a size, then groups identical SHA-256 digests.
bool find_duplicates(const Tree& t, u32 root, const DuplicateOptions& opt,
                     DuplicateResult& result, std::string& err,
                     DupeProgressFn progress = nullptr);

}  // namespace ss
