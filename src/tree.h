// tree.h - compact structure-of-arrays directory tree.
//
// Design notes (why this is small and fast):
//   * every node is 5 parallel arrays instead of a heap object:
//       parent 4B | name_off 4B | name_len 2B | flags 1B | size 8B  = 19B
//     plus the UTF-8 name bytes in one arena (~12-20B/entry), so ~40B per
//     entry total; std::filesystem style trees cost 200B+ per entry.
//   * child links are built once with a counting sort (CSR layout), giving
//     contiguous child ranges: perfect cache behaviour for aggregation and
//     rendering, zero per-node vectors.
//   * aggregation is an iterative reverse-preorder pass, no recursion.
#pragma once

#include "common.h"

namespace ss {

enum NodeFlags : u8 {
    NF_DIR = 1u << 0,
    NF_META = 1u << 1,      // NTFS metadata record ($MFT, $LogFile, ...)
    NF_REPARSE = 1u << 2,   // symlink / junction, never recursed into
    NF_ALIAS = 1u << 3,     // extra hard link path, payload counted elsewhere
    NF_ORPHAN = 1u << 4,    // parent record missing or cycle, reattached to root
};

class Tree {
public:
    Tree() = default;

    // Root name is the fully qualified prefix, e.g. "C:\" or "D:\data".
    u32 init_root(const std::string& utf8_name);

    u32 add(u32 parent, const wchar_t* name, int chars, u8 flags, u64 bytes);
    u32 add_utf8(u32 parent, const char* name, size_t len, u8 flags, u64 bytes);

    u32 count() const { return static_cast<u32>(parent_.size()); }
    u32 root() const { return 0; }

    bool is_dir(u32 n) const { return (flags_[n] & NF_DIR) != 0; }
    u8 flags(u32 n) const { return flags_[n]; }
    void set_flags(u32 n, u8 f) { flags_[n] = f; }
    void or_flags(u32 n, u8 f) { flags_[n] = static_cast<u8>(flags_[n] | f); }
    u32 parent(u32 n) const { return parent_[n]; }
    void set_parent(u32 n, u32 p) { parent_[n] = p; }
    u64 size(u32 n) const { return size_[n]; }
    void add_size(u32 n, u64 b) { size_[n] += b; }
    void set_size(u32 n, u64 b) { size_[n] = b; }

    const char* name_ptr(u32 n) const { return names_.data() + name_off_[n]; }
    u16 name_len(u32 n) const { return name_len_[n]; }
    std::string name(u32 n) const { return std::string(name_ptr(n), name_len(n)); }

    // Bulk capacity reservation; avoids repeated reallocation on big volumes.
    void reserve(u64 nodes, u64 name_bytes);

    void build_index();   // CSR child ranges, call after parents are final
    void totalize();      // children summed into parents (needs build_index)
    bool sanitize();      // detach parent cycles / unreachable nodes at root

    bool has_index() const { return !child_start_.empty(); }
    const u32* children_begin(u32 n) const { return children_.data() + child_start_[n]; }
    const u32* children_end(u32 n) const { return children_.data() + child_start_[n + 1]; }
    u32 child_count(u32 n) const { return child_start_[n + 1] - child_start_[n]; }

    std::string path_of(u32 n) const;
    u32 find_child(u32 parent, const char* name, size_t len) const;
    u32 resolve(const std::string& rel, bool* found) const;

    // Highest `n` nodes by size. dirs=false selects files only.
    std::vector<u32> top_nodes(size_t n, bool dirs) const;

    u64 count_dir() const;
    u64 count_file() const;

private:
    std::vector<u32> parent_;
    std::vector<u32> name_off_;
    std::vector<u16> name_len_;
    std::vector<u8> flags_;
    std::vector<u64> size_;
    std::vector<char> names_;

    std::vector<u32> child_start_;  // size n+1
    std::vector<u32> children_;
};

struct ScanResult {
    Tree tree;
    ScanStats stats;
};

}  // namespace ss
