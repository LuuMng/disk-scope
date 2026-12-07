// snapshot.h - save/load the binary tree format and compare two snapshots.
#pragma once

#include "common.h"
#include "tree.h"

namespace ss {

struct CompareEntry {
    std::string path;
    u64 before = 0;
    u64 after = 0;
};

struct CompareResult {
    std::string baseline;
    std::vector<CompareEntry> added;
    std::vector<CompareEntry> removed;
    std::vector<CompareEntry> grown;
    std::vector<CompareEntry> shrank;
    u64 added_bytes = 0;
    u64 removed_bytes = 0;
    u64 grown_bytes = 0;
    u64 shrank_bytes = 0;
    u64 compared_files = 0;
};

bool save_snapshot(const Tree& t, u32 root, const std::string& path, std::string& err);

bool load_snapshot(const std::string& path, Tree& tree, u32& root, std::string& err);

CompareResult compare_snapshots(const Tree& current, u32 current_root,
                                const Tree& baseline, u32 baseline_root,
                                const std::string& baseline_label, bool show_meta);

}  // namespace ss
