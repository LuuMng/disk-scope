// tree.cpp
#include "tree.h"

#include <string.h>

namespace ss {

static constexpr u32 kMaxNameOffset = 0xFFFFFF00u;

u32 Tree::init_root(const std::string& name) {
    parent_.clear();
    name_off_.clear();
    name_len_.clear();
    flags_.clear();
    size_.clear();
    names_.clear();
    child_start_.clear();
    children_.clear();

    std::string root_name = name;
    if (root_name.empty()) root_name = "\\";
    if (root_name.back() != '\\') root_name.push_back('\\');
    const u32 idx = add_utf8(0, root_name.data(), root_name.size(), NF_DIR, 0);
    parent_[0] = 0;
    return idx;
}

u32 Tree::add(u32 parent, const wchar_t* name, int chars, u8 flags, u64 bytes) {
    if (!name || chars <= 0) return add_utf8(parent, "", 0, flags, bytes);
    char tmp[1024];
    int n = WideCharToMultiByte(CP_UTF8, 0, name, chars, tmp,
                                static_cast<int>(sizeof(tmp)), nullptr, nullptr);
    if (n <= 0) return add_utf8(parent, "?", 1, flags, bytes);
    return add_utf8(parent, tmp, static_cast<size_t>(n), flags, bytes);
}

u32 Tree::add_utf8(u32 parent, const char* name, size_t len, u8 flags, u64 bytes) {
    // Node ids are u32 everywhere; refuse to wrap instead of corrupting links.
    if (parent_.size() >= 0xFFFFFFF0ull) return 0;
    const u32 idx = static_cast<u32>(parent_.size());
    if (len > 0xFFFF) len = 0xFFFF;  // name_len_ is u16
    if (names_.size() + len > kMaxNameOffset) {
        len = 0;  // name arena exhausted (2^32-256 bytes) - keep the node, drop name
    }
    parent_.push_back(parent);
    name_off_.push_back(static_cast<u32>(names_.size()));
    name_len_.push_back(static_cast<u16>(len));
    flags_.push_back(flags);
    size_.push_back(bytes);
    names_.insert(names_.end(), name, name + len);
    return idx;
}

void Tree::reserve(u64 nodes, u64 name_bytes) {
    const u64 cap = 0xFFFFFFF0ull;
    if (nodes > cap) nodes = cap;
    if (name_bytes > kMaxNameOffset) name_bytes = kMaxNameOffset;
    parent_.reserve(static_cast<size_t>(nodes));
    name_off_.reserve(static_cast<size_t>(nodes));
    name_len_.reserve(static_cast<size_t>(nodes));
    flags_.reserve(static_cast<size_t>(nodes));
    size_.reserve(static_cast<size_t>(nodes));
    names_.reserve(static_cast<size_t>(name_bytes));
}

void Tree::build_index() {
    const u32 n = count();
    child_start_.assign(static_cast<size_t>(n) + 1, 0);
    for (u32 i = 1; i < n; ++i) {
        const u32 p = parent_[i];
        if (p < n) ++child_start_[p + 1];
    }
    for (u32 i = 0; i < n; ++i) child_start_[i + 1] += child_start_[i];

    children_.resize(child_start_[n]);
    std::vector<u32> fill(child_start_.begin(), child_start_.end() - 1);
    for (u32 i = 1; i < n; ++i) {
        const u32 p = parent_[i];
        if (p < n) children_[fill[p]++] = i;
    }
}

void Tree::totalize() {
    const u32 n = count();
    std::vector<u32> order;
    order.reserve(n);
    std::vector<u32> stack;
    stack.reserve(256);
    stack.push_back(0);
    while (!stack.empty()) {
        const u32 x = stack.back();
        stack.pop_back();
        order.push_back(x);
        const u32* b = children_begin(x);
        const u32* e = children_end(x);
        for (const u32* p = b; p != e; ++p) stack.push_back(*p);
    }
    // Reverse preorder == children strictly before parents.
    for (size_t i = order.size(); i-- > 0;) {
        const u32 x = order[i];
        if (x != 0) size_[parent_[x]] += size_[x];
    }
}

bool Tree::sanitize() {
    const u32 n = count();
    if (n == 0) return false;
    std::vector<u8> state(n, 0);  // 0 unvisited, 1 on chain, 2 done
    bool fixed = false;
    std::vector<u32> chain;
    chain.reserve(64);
    for (u32 i = 1; i < n; ++i) {
        if (state[i] == 2) continue;
        chain.clear();
        u32 cur = i;
        for (;;) {
            if (cur == 0 || cur >= n) break;
            if (state[cur] == 2) break;
            if (state[cur] == 1) {
                parent_[cur] = 0;  // cut the cycle
                or_flags(cur, NF_ORPHAN);
                fixed = true;
                break;
            }
            state[cur] = 1;
            chain.push_back(cur);
            cur = parent_[cur];
        }
        for (u32 x : chain) state[x] = 2;
    }
    return fixed;
}

std::string Tree::path_of(u32 n) const {
    if (n == 0) return std::string(name_ptr(0), name_len(0));
    u32 chain[512];
    size_t depth = 0;
    u32 cur = n;
    while (cur != 0 && depth < 512) {
        if (cur >= count()) break;  // defensive against a corrupt parent link
        chain[depth++] = cur;
        cur = parent_[cur];
    }
    std::string out(name_ptr(0), name_len(0));
    for (size_t i = depth; i-- > 0;) {
        out.append(name_ptr(chain[i]), name_len(chain[i]));
        if (i > 0) out.push_back('\\');
    }
    return out;
}

u32 Tree::find_child(u32 parent, const char* name, size_t len) const {
    if (!has_index()) return UINT32_MAX;
    const u32* b = children_begin(parent);
    const u32* e = children_end(parent);
    for (const u32* p = b; p != e; ++p) {
        const u32 c = *p;
        if (name_len_[c] == len && _memicmp(names_.data() + name_off_[c], name, len) == 0)
            return c;
    }
    return UINT32_MAX;
}

u32 Tree::resolve(const std::string& rel, bool* found) const {
    u32 cur = 0;
    if (found) *found = true;
    size_t i = 0;
    while (i < rel.size()) {
        while (i < rel.size() && (rel[i] == '\\' || rel[i] == '/')) ++i;
        if (i >= rel.size()) break;
        size_t j = i;
        while (j < rel.size() && rel[j] != '\\' && rel[j] != '/') ++j;
        const u32 c = find_child(cur, rel.data() + i, j - i);
        if (c == UINT32_MAX) {
            if (found) *found = false;
            return 0;
        }
        cur = c;
        i = j;
    }
    return cur;
}

std::vector<u32> Tree::top_nodes(size_t n, bool dirs) const {
    struct Hit {
        u64 s;
        u32 n;
    };
    auto worse = [](const Hit& a, const Hit& b) { return a.s > b.s; };  // min-heap on size
    std::vector<Hit> heap;
    heap.reserve(n + 1);
    const u32 total = count();
    for (u32 i = 1; i < total; ++i) {
        const bool d = (flags_[i] & NF_DIR) != 0;
        if (d != dirs) continue;
        if (heap.size() < n) {
            heap.push_back({size_[i], i});
            std::push_heap(heap.begin(), heap.end(), worse);
        } else if (!heap.empty() && size_[i] > heap.front().s) {
            std::pop_heap(heap.begin(), heap.end(), worse);
            heap.back() = {size_[i], i};
            std::push_heap(heap.begin(), heap.end(), worse);
        }
    }
    std::sort_heap(heap.begin(), heap.end(), worse);
    std::vector<u32> out;
    out.reserve(heap.size());
    for (const Hit& h : heap) out.push_back(h.n);
    return out;
}

u64 Tree::count_dir() const {
    u64 n = 0;
    for (u8 f : flags_)
        if (f & NF_DIR) ++n;
    return n;
}

u64 Tree::count_file() const {
    u64 n = 0;
    for (u8 f : flags_)
        if (!(f & NF_DIR)) ++n;
    return n;
}

}  // namespace ss
