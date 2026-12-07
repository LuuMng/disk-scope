// snapshot.cpp - the SZEX binary tree format used by snapshots and the GUI.
#include "snapshot.h"

#include "lang.h"

#include <algorithm>
#include <cstdio>
#include <unordered_map>

namespace ss {
namespace {

bool read_bytes(FILE* f, void* out, size_t n) {
    return std::fread(out, 1, n, f) == n;
}

bool read_u8(FILE* f, u8& value) {
    return read_bytes(f, &value, sizeof(value));
}

bool read_u16(FILE* f, u16& value) {
    return read_bytes(f, &value, sizeof(value));
}

bool read_u32(FILE* f, u32& value) {
    return read_bytes(f, &value, sizeof(value));
}

bool read_u64(FILE* f, u64& value) {
    return read_bytes(f, &value, sizeof(value));
}

std::string relative_path(const Tree& t, u32 node, u32 root) {
    if (node == root) return {};
    std::vector<u32> chain;
    u32 cur = node;
    for (size_t depth = 0; depth < 512 && cur != root && cur < t.count(); ++depth) {
        chain.push_back(cur);
        const u32 parent = t.parent(cur);
        if (parent == cur) break;
        cur = parent;
    }
    if (cur != root) return t.path_of(node);

    std::string out;
    for (size_t i = chain.size(); i-- > 0;) {
        if (!out.empty()) out.push_back('\\');
        out += t.name(chain[i]);
    }
    return out;
}

std::string ascii_lower(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

struct FileEntry {
    std::string display;
    u64 bytes = 0;
};

std::unordered_map<std::string, FileEntry> collect_files(const Tree& t, u32 root,
                                                         bool show_meta) {
    std::unordered_map<std::string, FileEntry> files;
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
            if (!show_meta && (t.flags(c) & NF_META)) continue;
            const std::string rel = relative_path(t, c, root);
            if (rel.empty()) continue;
            files[ascii_lower(rel)] = FileEntry{rel, t.size(c)};
        }
    }
    return files;
}

}  // namespace

bool save_snapshot(const Tree& t, u32 root, const std::string& path, std::string& err) {
    FILE* f = nullptr;
    fopen_s(&f, path.c_str(), "wb");
    if (!f) {
        err = std::string(tr("cannot write ", "无法写入 ")) + path;
        return false;
    }

    // Renumber the subtree in breadth-first order: the format requires
    // parent < child, and only the reporting root's subtree is stored.
    constexpr u32 kUnset = 0xFFFFFFFFu;
    const u32 total = t.count();
    if (root >= total) {
        std::fclose(f);
        err = tr("invalid snapshot root", "快照根节点无效");
        return false;
    }
    std::vector<u32> remap(total, kUnset);
    std::vector<u32> order;
    order.reserve(1024);
    remap[root] = 0;
    order.push_back(root);
    for (size_t i = 0; i < order.size(); ++i) {
        const u32 node = order[i];
        for (const u32* p = t.children_begin(node); p != t.children_end(node); ++p) {
            if (remap[*p] != kUnset) continue;  // cycle guard
            remap[*p] = static_cast<u32>(order.size());
            order.push_back(*p);
        }
    }

    const u32 count = static_cast<u32>(order.size());
    if (order.size() > 200000000u) {
        std::fclose(f);
        err = tr("snapshot would exceed the 200 million node limit", "快照超过 2 亿节点上限");
        return false;
    }
    const u32 snapshot_root = 0;
    const u32 version = 1;
    bool ok = std::fwrite("SZEX", 1, 4, f) == 4 &&
              std::fwrite(&version, 1, sizeof(version), f) == sizeof(version) &&
              std::fwrite(&count, 1, sizeof(count), f) == sizeof(count) &&
              std::fwrite(&snapshot_root, 1, sizeof(snapshot_root), f) ==
                  sizeof(snapshot_root);

    for (size_t i = 0; ok && i < order.size(); ++i) {
        const u32 node = order[i];
        const u32 parent = i == 0 ? 0 : remap[t.parent(node)];
        const u64 size = t.size(node);
        const u8 flags = t.flags(node);
        const u16 nlen = t.name_len(node);
        ok = std::fwrite(&parent, 1, sizeof(parent), f) == sizeof(parent) &&
             std::fwrite(&size, 1, sizeof(size), f) == sizeof(size) &&
             std::fwrite(&flags, 1, sizeof(flags), f) == sizeof(flags) &&
             std::fwrite(&nlen, 1, sizeof(nlen), f) == sizeof(nlen) &&
             std::fwrite(t.name_ptr(node), 1, nlen, f) == nlen;
    }

    std::fclose(f);
    if (!ok) err = std::string(tr("failed while writing ", "写入失败 ")) + path;
    return ok;
}

bool load_snapshot(const std::string& path, Tree& tree, u32& root, std::string& err) {
    FILE* f = nullptr;
    fopen_s(&f, path.c_str(), "rb");
    if (!f) {
        err = std::string(tr("cannot open ", "无法打开 ")) + path;
        return false;
    }

    char magic[4] = {};
    u32 version = 0;
    u32 count = 0;
    bool ok = read_bytes(f, magic, sizeof(magic)) &&
              std::memcmp(magic, "SZEX", 4) == 0 &&
              read_u32(f, version) && version == 1 &&
              read_u32(f, count) && count > 0 && count <= 200000000u &&
              read_u32(f, root) && root < count;

    if (!ok) {
        std::fclose(f);
        err = std::string(tr("invalid snapshot header: ", "快照文件头无效：")) + path;
        return false;
    }

    tree = Tree{};
    for (u32 i = 0; i < count && ok; ++i) {
        u32 parent = 0;
        u64 size = 0;
        u8 flags = 0;
        u16 nlen = 0;
        ok = read_u32(f, parent) && read_u64(f, size) && read_u8(f, flags) &&
             read_u16(f, nlen);
        if (!ok) break;

        std::vector<char> name(nlen);
        if (nlen > 0 && !read_bytes(f, name.data(), nlen)) {
            ok = false;
            break;
        }
        const char* name_ptr = nlen > 0 ? name.data() : "";

        if (i == 0) {
            tree.init_root(std::string(name_ptr, nlen));
            tree.set_flags(0, flags);
            tree.set_size(0, size);
        } else {
            if (parent >= i) {
                ok = false;
                break;
            }
            const u32 added = tree.add_utf8(parent, name_ptr, nlen, flags, size);
            if (added != i) {
                ok = false;
                break;
            }
        }
    }

    std::fclose(f);
    if (!ok) {
        err = std::string(tr("invalid snapshot record: ", "快照记录无效：")) + path;
        return false;
    }
    tree.build_index();
    return true;
}

CompareResult compare_snapshots(const Tree& current, u32 current_root,
                                const Tree& baseline, u32 baseline_root,
                                const std::string& baseline_label, bool show_meta) {
    CompareResult result;
    result.baseline = baseline_label;

    const auto current_files = collect_files(current, current_root, show_meta);
    const auto baseline_files = collect_files(baseline, baseline_root, show_meta);
    result.compared_files = current_files.size();

    auto by_size = [](const CompareEntry& a, const CompareEntry& b) {
        const u64 ad = a.after >= a.before ? a.after - a.before : a.before - a.after;
        const u64 bd = b.after >= b.before ? b.after - b.before : b.before - b.after;
        return ad > bd;
    };

    for (const auto& entry : current_files) {
        const auto baseline_it = baseline_files.find(entry.first);
        if (baseline_it == baseline_files.end()) {
            result.added.push_back({entry.second.display, 0, entry.second.bytes});
            result.added_bytes += entry.second.bytes;
            continue;
        }

        const u64 before = baseline_it->second.bytes;
        const u64 after = entry.second.bytes;
        if (after > before) {
            result.grown.push_back({entry.second.display, before, after});
            result.grown_bytes += after - before;
        } else if (after < before) {
            result.shrank.push_back({entry.second.display, before, after});
            result.shrank_bytes += before - after;
        }
    }

    for (const auto& entry : baseline_files) {
        if (current_files.find(entry.first) != current_files.end()) continue;
        result.removed.push_back({entry.second.display, entry.second.bytes, 0});
        result.removed_bytes += entry.second.bytes;
    }

    std::sort(result.added.begin(), result.added.end(), by_size);
    std::sort(result.removed.begin(), result.removed.end(), by_size);
    std::sort(result.grown.begin(), result.grown.end(), by_size);
    std::sort(result.shrank.begin(), result.shrank.end(), by_size);
    return result;
}

}  // namespace ss
