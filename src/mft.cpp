// mft.cpp - NTFS $MFT direct scan.
//
// The whole directory structure and every file size of an NTFS volume live in
// $MFT. Reading it sequentially turns "one syscall per entry" into
// "one 4 MiB read per ~4000 entries", which is where the speed comes from.
#include "mft.h"

#include <winioctl.h>

#include <cstring>
#include <memory>

namespace ss {
namespace {

constexpr u32 kAttrFileName = 0x30;
constexpr u32 kAttrAttributeList = 0x20;
constexpr u32 kAttrData = 0x80;
constexpr u32 kAttrEnd = 0xFFFFFFFFu;
constexpr size_t kReadChunk = 4u << 20;  // one I/O per 4 MiB of $MFT
constexpr u64 kFrnMask = 0x0000FFFFFFFFFFFFull;
// A $MFT with more records than this does not fit any real volume, and taking
// the count at face value would reserve tens of gigabytes (CWE-789).
constexpr u64 kMaxRecords = 64000000ull;

// Multiplication that saturates instead of wrapping when a corrupt record
// claims an absurd cluster count.
u64 sat_mul(u64 a, u64 b) {
    if (a != 0 && b > UINT64_MAX / a) return UINT64_MAX;
    return a * b;
}

struct Run {
    u64 vcn;
    u64 lcn;
    u64 clusters;
};

// Applies the update sequence array: the last two bytes of every 512 byte
// sector are replaced by the saved values. Returns false on torn records.
bool fixup(u8* rec, u32 rec_size) {
    const u16 usa_off = rd16(rec + 4);
    const u16 usa_cnt = rd16(rec + 6);
    if (usa_cnt < 2) return false;
    const u32 max_cnt = rec_size / 512 + 1;
    if (usa_cnt > max_cnt) return false;
    if (static_cast<u32>(usa_off) + usa_cnt * 2u > rec_size) return false;
    const u16 usn = rd16(rec + usa_off);
    for (u32 i = 1; i < usa_cnt; ++i) {
        u8* p = rec + static_cast<size_t>(i) * 512 - 2;
        if (rd16(p) != usn) return false;
        wr16(p, rd16(rec + usa_off + i * 2));
    }
    return true;
}

class VolumeReader {
public:
    ~VolumeReader() { close(); }

    bool open(wchar_t drive, std::string& err);
    bool load_mft_runs(std::string& err);
    u8* record(u64 index);
    u64 record_count() const { return rec_size_ ? valid_len_ / rec_size_ : 0; }
    u32 record_size() const { return rec_size_; }
    u32 cluster_size() const { return cluster_; }
    u64 bytes_read() const { return bytes_read_; }

private:
    void close();
    bool read_at(u64 offset, void* dst, size_t len);
    bool fill(u64 logical);
    const Run* find_run(u64 vcn) const;

    HANDLE vol_ = INVALID_HANDLE_VALUE;
    u32 cluster_ = 0;
    u32 rec_size_ = 0;
    u64 mft_start_lcn_ = 0;
    u64 valid_len_ = 0;
    u64 bytes_read_ = 0;

    std::vector<Run> runs_;
    std::unique_ptr<AlignedBuf> buf_;
    u64 buf_off_ = 0;
    size_t buf_len_ = 0;
};

void VolumeReader::close() {
    if (vol_ != INVALID_HANDLE_VALUE) {
        CloseHandle(vol_);
        vol_ = INVALID_HANDLE_VALUE;
    }
}

bool VolumeReader::open(wchar_t drive, std::string& err) {
    const wchar_t path[8] = {L'\\', L'\\', L'.', L'\\', drive, L':', L'\0', L'\0'};
    vol_ = CreateFileW(path, GENERIC_READ,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       nullptr, OPEN_EXISTING, 0, nullptr);
    if (vol_ == INVALID_HANDLE_VALUE) {
        err = std::string("cannot open raw volume ") + to_utf8(path) + ": " +
              win_error(GetLastError()) + " - run elevated to use the $MFT path";
        return false;
    }

    NTFS_VOLUME_DATA_BUFFER vd{};
    DWORD returned = 0;
    if (!DeviceIoControl(vol_, FSCTL_GET_NTFS_VOLUME_DATA, nullptr, 0, &vd,
                         sizeof(vd), &returned, nullptr)) {
        err = "FSCTL_GET_NTFS_VOLUME_DATA failed: " + win_error(GetLastError());
        close();
        return false;
    }
    cluster_ = vd.BytesPerCluster;
    rec_size_ = vd.BytesPerFileRecordSegment;
    mft_start_lcn_ = static_cast<u64>(vd.MftStartLcn.QuadPart);
    valid_len_ = static_cast<u64>(vd.MftValidDataLength.QuadPart);
    if (cluster_ < 512 || rec_size_ < 512 || rec_size_ > (1u << 20)) {
        err = "unexpected NTFS geometry (cluster/record size)";
        close();
        return false;
    }
    buf_ = std::make_unique<AlignedBuf>(kReadChunk);
    return true;
}

bool VolumeReader::read_at(u64 offset, void* dst, size_t len) {
    LARGE_INTEGER li;
    li.QuadPart = static_cast<LONGLONG>(offset);
    if (!SetFilePointerEx(vol_, li, nullptr, FILE_BEGIN)) return false;
    size_t done = 0;
    u8* out = static_cast<u8*>(dst);
    while (done < len) {
        const DWORD chunk = static_cast<DWORD>(std::min<size_t>(len - done, 1u << 20));
        DWORD got = 0;
        if (!ReadFile(vol_, out + done, chunk, &got, nullptr)) return false;
        if (got == 0) return false;
        done += got;
        bytes_read_ += got;
    }
    return true;
}

const Run* VolumeReader::find_run(u64 vcn) const {
    auto it = std::upper_bound(runs_.begin(), runs_.end(), vcn,
                               [](u64 v, const Run& r) { return v < r.vcn; });
    if (it == runs_.begin()) return nullptr;
    --it;
    if (vcn >= it->vcn + it->clusters) return nullptr;
    return &*it;
}

bool VolumeReader::fill(u64 logical) {
    if (logical >= valid_len_) return false;
    size_t want = kReadChunk;
    if (logical + want > valid_len_) want = static_cast<size_t>(valid_len_ - logical);
    want = (want / rec_size_) * rec_size_;
    if (want == 0) return false;

    buf_len_ = 0;
    buf_off_ = logical;
    u64 pos = logical;
    while (buf_len_ < want) {
        const u64 vcn = pos / cluster_;
        const size_t intra = static_cast<size_t>(pos % cluster_);
        const Run* run = find_run(vcn);
        if (!run) return false;
        const u64 phys = (run->lcn + (vcn - run->vcn)) * cluster_ + intra;
        const u64 avail = (run->vcn + run->clusters - vcn) * cluster_ - intra;
        const size_t chunk = static_cast<size_t>(
            std::min<u64>(static_cast<u64>(want - buf_len_), avail));
        if (chunk == 0) return false;
        if (!read_at(phys, buf_->data() + buf_len_, chunk)) return false;
        buf_len_ += chunk;
        pos += chunk;
    }
    return true;
}

u8* VolumeReader::record(u64 index) {
    const u64 off = index * rec_size_;
    if (off + rec_size_ > valid_len_) return nullptr;
    if (off < buf_off_ || off + rec_size_ > buf_off_ + buf_len_) {
        if (!fill(off)) return nullptr;
    }
    u8* p = buf_->data() + static_cast<size_t>(off - buf_off_);
    if (std::memcmp(p, "FILE", 4) != 0) return nullptr;
    if (!fixup(p, rec_size_)) return nullptr;
    return p;
}

bool VolumeReader::load_mft_runs(std::string& err) {
    const u64 off = mft_start_lcn_ * cluster_;
    AlignedBuf tmp(rec_size_);
    if (!read_at(off, tmp.data(), rec_size_)) {
        err = "cannot read $MFT record 0: " + win_error(GetLastError());
        return false;
    }
    u8* rec = tmp.data();
    if (std::memcmp(rec, "FILE", 4) != 0) {
        err = "$MFT record 0 has no FILE signature";
        return false;
    }
    if (!fixup(rec, rec_size_)) {
        err = "$MFT record 0 failed the update sequence check";
        return false;
    }

    const u32 used = std::min<u32>(rd32(rec + 0x18), rec_size_);
    u32 off_attr = rd16(rec + 0x14);
    if (off_attr < 0x30 || off_attr >= used) {
        err = "$MFT record 0 has a bad attribute offset";
        return false;
    }

    while (off_attr + 16 <= used) {
        const u8* a = rec + off_attr;
        const u32 type = rd32(a);
        if (type == kAttrEnd) break;
        const u32 len = rd32(a + 4);
        if (len < 16 || off_attr + len > used) break;
        if (type == kAttrData && a[8] != 0 && a[9] == 0) {
            const u16 run_off = rd16(a + 0x20);
            size_t p = static_cast<size_t>(off_attr) + run_off;
            const size_t end = static_cast<size_t>(off_attr) + len;
            i64 lcn = 0;
            u64 vcn = 0;
            while (p < end) {
                const u8 head = rec[p++];
                if (head == 0) break;
                const u32 len_bytes = head & 0x0F;
                const u32 off_bytes = head >> 4;
                if (len_bytes == 0 || len_bytes > 8 || off_bytes > 8) break;
                if (p + len_bytes + off_bytes > end) break;
                u64 count = 0;
                for (u32 i = 0; i < len_bytes; ++i)
                    count |= static_cast<u64>(rec[p + i]) << (8 * i);
                p += len_bytes;
                i64 delta = 0;
                if (off_bytes) {
                    u64 raw = 0;
                    for (u32 i = 0; i < off_bytes; ++i)
                        raw |= static_cast<u64>(rec[p + i]) << (8 * i);
                    const int shift = 64 - static_cast<int>(off_bytes) * 8;
                    delta = static_cast<i64>(raw << shift) >> shift;
                    p += off_bytes;
                }
                lcn += delta;
                if (lcn < 0 || count == 0) break;
                runs_.push_back({vcn, static_cast<u64>(lcn), count});
                vcn += count;
            }
            if (!runs_.empty()) return true;
        }
        off_attr += len;
    }
    err = "$MFT has no usable $DATA run list";
    return false;
}

// ------------------------------------------------------------- record parser

struct Link {
    u64 parent = 0;
    u32 flags = 0;
    u8 ns = 0;
    u32 name_off = 0;  // offset inside the record
    u16 name_chars = 0;
};

struct Record {
    bool in_use = false;
    bool is_dir = false;
    bool has_data = false;
    bool has_attr_list = false;
    bool special = false;  // sparse or compressed stream
    u64 base_ref = 0;
    u64 alloc = 0;
    u64 logical = 0;
    u64 special_clusters = 0;  // clusters actually backed by disk
    u32 ads = 0;
    u32 link_total = 0;
    Link links[8];
};

// Counts the clusters a run list actually maps. A run with a zero length
// offset field is a sparse hole and consumes nothing.
u64 count_backed_clusters(const u8* attr, u32 attr_len, u32 run_off) {
    u64 clusters = 0;
    size_t p = run_off;
    while (p < attr_len) {
        const u8 head = attr[p++];
        if (head == 0) break;
        const u32 len_bytes = head & 0x0F;
        const u32 off_bytes = head >> 4;
        if (len_bytes == 0 || len_bytes > 8 || off_bytes > 8) break;
        if (p + len_bytes + off_bytes > attr_len) break;
        u64 count = 0;
        for (u32 i = 0; i < len_bytes; ++i)
            count |= static_cast<u64>(attr[p + i]) << (8 * i);
        p += len_bytes + off_bytes;
        if (off_bytes != 0) clusters += count;
    }
    return clusters;
}

bool parse_record(u8* rec, u32 rec_size, Record& r) {
    const u16 flags = rd16(rec + 0x16);
    r.in_use = (flags & 0x0001u) != 0;
    r.is_dir = (flags & 0x0002u) != 0;
    r.base_ref = rd64(rec + 0x20) & kFrnMask;

    u32 off = rd16(rec + 0x14);
    const u32 used = std::min<u32>(rd32(rec + 0x18), rec_size);
    if (off < 0x30 || off >= used) return false;

    while (off + 16 <= used) {
        const u8* a = rec + off;
        const u32 type = rd32(a);
        if (type == kAttrEnd) break;
        const u32 len = rd32(a + 4);
        if (len < 16 || off + len > used) break;
        const bool non_resident = a[8] != 0;
        const u8 attr_name_len = a[9];

        if (type == kAttrFileName && !non_resident) {
            // $FILE_NAME body: parent ref, 4 timestamps, sizes, flags, then a
            // length byte at 0x40, a namespace byte at 0x41 and the UTF-16 name.
            const u32 content_len = rd32(a + 0x10);
            const u32 content_off = rd16(a + 0x14);
            const u32 name_at = content_off + 0x42u;
            if (content_len >= 0x42u && name_at <= len) {
                const u32 name_chars = a[content_off + 0x40];
                const u32 name_bytes = name_chars * 2;
                if (name_chars > 0 && 0x42u + name_bytes <= content_len &&
                    name_at + name_bytes <= len) {
                    if (r.link_total < 8) {
                        Link& l = r.links[r.link_total];
                        l.parent = rd64(a + content_off) & kFrnMask;
                        l.flags = rd32(a + content_off + 0x38);
                        l.ns = a[content_off + 0x41];
                        l.name_off = off + name_at;  // absolute inside the record
                        l.name_chars = static_cast<u16>(name_chars);
                    }
                    ++r.link_total;
                }
            }
        } else if (type == kAttrData) {
            if (attr_name_len == 0) {
                // The attribute header is 16 bytes, but the fields read below
                // live at fixed offsets inside a longer body. A torn record must
                // never make the parser walk past the attribute it just checked.
                if (non_resident && len < 0x40) {
                    off += len;
                    continue;
                }
                if (!non_resident && len < 0x14) {
                    off += len;
                    continue;
                }
                if (non_resident) {
                    const u16 attr_flags = rd16(a + 0x0C);
                    if ((attr_flags & 0x8001u) != 0) {
                        // Sparse/compressed streams report the uncompressed
                        // allocation in AllocatedSize, so walk the run list and
                        // sum only the runs that map to real clusters.
                        r.special = true;
                        r.special_clusters +=
                            count_backed_clusters(a, len, rd16(a + 0x20));
                    } else {
                        // A stream can be split over several $DATA fragments;
                        // AllocatedSize is repeated in full in each one, so
                        // take the maximum instead of the sum.
                        r.alloc = std::max<u64>(r.alloc, rd64(a + 0x28));
                    }
                    r.logical += rd64(a + 0x30);
                } else {
                    const u32 content_len = rd32(a + 0x10);
                    r.alloc = std::max<u64>(r.alloc, content_len);
                    r.logical += content_len;
                }
                r.has_data = true;
            } else {
                ++r.ads;
            }
        } else if (type == kAttrAttributeList) {
            r.has_attr_list = true;
        }
        off += len;
    }
    return true;
}

struct ExtRecord {
    u64 base;
    u64 alloc;
    u64 logical;
};

struct NodeMeta {
    u64 frn;
    u64 parent_frn;
    u8 has_data;  // the base record carried a $DATA attribute
};

}  // namespace

u64 self_test_mft(unsigned iters, unsigned seed) {
    // Exactly sized so AddressSanitizer flags any read past the record.
    std::unique_ptr<u8[]> rec(new u8[4096]);
    u64 state = seed ? seed : 0x9E3779B97F4A7C15ull;
    auto next = [&state]() {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return state;
    };
    u64 links = 0;
    for (unsigned i = 0; i < iters; ++i) {
        u8* p = rec.get();
        const u32 rec_size = (i & 1) ? 1024u : 4096u;
        for (u32 k = 0; k + 8 <= rec_size; k += 8) {
            const u64 v = next();
            std::memcpy(p + k, &v, 8);
        }
        if ((i & 3) != 0) {
            // Valid looking header plus a chain of hostile attributes: lengths,
            // content offsets and run offsets are all random.
            std::memcpy(p, "FILE", 4);
            wr16(p + 4, 0x30);
            wr16(p + 6, static_cast<u16>(rec_size / 512 + 1));
            wr16(p + 0x12, 1);
            wr16(p + 0x14, 0x38);
            wr16(p + 0x16, 1);
            wr32(p + 0x18, static_cast<u32>(next() % (rec_size + 1)));
            wr32(p + 0x1C, rec_size);
            u32 off = 0x38;
            for (int k = 0; k < 6 && off + 0x18 <= rec_size; ++k) {
                wr32(p + off, (next() & 1) ? kAttrFileName : kAttrData);
                wr32(p + off + 4, static_cast<u32>(16 + (next() % 0x300)));
                p[off + 8] = static_cast<u8>(next() & 1);
                p[off + 9] = static_cast<u8>(next() & 0x07);
                wr16(p + off + 0x0C, static_cast<u16>(next()));
                wr32(p + off + 0x10, static_cast<u32>(next() % 0x500));
                wr16(p + off + 0x14, static_cast<u16>(next() % 0x140));
                wr16(p + off + 0x20, static_cast<u16>(next() % 0x180));
                off += 16 + (next() % 0x30);
            }
        }
        fixup(p, rec_size);
        Record r;
        parse_record(p, rec_size, r);
        links += r.link_total;
    }
    return links;
}

bool volume_is_ntfs(wchar_t drive) {
    wchar_t root[4] = {drive, L':', L'\\', L'\0'};
    wchar_t fs[32] = {0};
    if (!GetVolumeInformationW(root, nullptr, 0, nullptr, nullptr, nullptr, fs, 32))
        return false;
    return _wcsicmp(fs, L"NTFS") == 0;
}

bool scan_mft(wchar_t drive, const ScanOptions& opt, ScanResult& out,
              std::string& err, const ProgressFn& progress) {
    const auto t0 = std::chrono::steady_clock::now();

    VolumeReader reader;
    if (!reader.open(drive, err)) return false;
    if (!reader.load_mft_runs(err)) return false;

    const u32 rec_size = reader.record_size();
    const u64 cluster_size = reader.cluster_size();
    const u64 nrec = reader.record_count();
    if (nrec == 0) {
        err = "empty $MFT";
        return false;
    }
    if (nrec > kMaxRecords) {
        err = "implausible $MFT record count";
        return false;
    }

    std::string label;
    label.push_back(static_cast<char>(drive));
    label += ":\\";

    Tree tree;
    tree.init_root(label);
    // Reserve in bounded chunks: the tree grows on demand, so a large but
    // legitimate volume should not need one enormous up-front allocation.
    tree.reserve(std::min<u64>(nrec + 16, 8ull << 20),
                 std::min<u64>(nrec * 16 + 4096, 256ull << 20));

    std::vector<NodeMeta> nodes;
    nodes.reserve(static_cast<size_t>(std::min<u64>(nrec + 16, 8ull << 20)));
    nodes.push_back({5, 5, 0});  // node 0 is the volume root ($MFT record 5)

    std::vector<ExtRecord> exts;

    ScanStats st;
    st.method = "mft";

    u64 parsed = 0;
    u64 last_report = 0;
    auto t_last = t0;

    for (u64 i = 0; i < nrec; ++i) {
        u8* rec = reader.record(i);
        if (!rec) {
            ++st.bad_records;
            continue;
        }
        Record pr;
        if (!parse_record(rec, rec_size, pr)) {
            ++st.bad_records;
            continue;
        }
        if (!pr.in_use) continue;
        ++parsed;

        const u64 alloc_bytes =
            pr.special ? sat_mul(pr.special_clusters, cluster_size) : pr.alloc;

        if (pr.base_ref != 0) {
            if (pr.has_data) exts.push_back({pr.base_ref, alloc_bytes, pr.logical});
            continue;
        }
        if (pr.link_total == 0) continue;

        // Prefer a Win32/POSIX name over the synthetic 8.3 name.
        u32 chosen = 0;
        const u32 links = std::min<u32>(pr.link_total, 8u);
        for (u32 k = 0; k < links; ++k) {
            if (pr.links[k].ns != 2) {
                chosen = k;
                break;
            }
        }

        const bool is_meta = i < 16;
        u8 base_flags = 0;
        if (pr.is_dir) base_flags |= NF_DIR;
        if (is_meta) base_flags |= NF_META;

        // $FILE_NAME bodies are 2 byte aligned inside the record, so the UTF-16
        // name can be handed to the converter without an intermediate copy.
        auto name_of = [&](const Link& l) -> const wchar_t* {
            return reinterpret_cast<const wchar_t*>(rec + l.name_off);
        };
        auto name_len_of = [](const Link& l) -> int {
            return l.name_chars > 255 ? 255 : static_cast<int>(l.name_chars);
        };

        const u64 bytes = opt.logical ? pr.logical : alloc_bytes;

        if (i == 5) {
            // The root directory record maps onto the tree root itself.
            if (bytes) tree.add_size(0, bytes);
        } else {
            const Link& l = pr.links[chosen];
            u8 fl = base_flags;
            if (l.flags & 0x400u) fl |= NF_REPARSE;
            tree.add(0, name_of(l), name_len_of(l), fl, bytes);
            nodes.push_back({i, l.parent, static_cast<u8>(pr.has_data ? 1 : 0)});
            if (pr.is_dir) ++st.dirs; else ++st.files;
            if (fl & NF_REPARSE) ++st.reparse;
            if (is_meta) ++st.meta_records;
            st.ads_streams += pr.ads;
        }

        // Extra hard links become zero sized aliases so nothing is double counted.
        if (pr.link_total > 1 && opt.dedupe_hardlinks) {
            for (u32 k = 0; k < links; ++k) {
                if (k == chosen) continue;
                if (pr.links[k].ns == 2) continue;
                const Link& l = pr.links[k];
                u8 fl = static_cast<u8>(base_flags | NF_ALIAS);
                if (l.flags & 0x400u) fl |= NF_REPARSE;
                tree.add(0, name_of(l), name_len_of(l), fl, 0);
                nodes.push_back({i, l.parent, 0});
                ++st.hardlink_aliases;
            }
        }

        if (progress && (i - last_report) >= 65536) {
            last_report = i;
            const auto now = std::chrono::steady_clock::now();
            if (std::chrono::duration<double>(now - t_last).count() >= 0.08) {
                t_last = now;
                progress(i, nrec);
            }
        }
    }

    st.records = parsed;

    // ---------------------------------------------------------- link parents
    std::vector<std::pair<u64, u32>> by_frn;
    const u32 node_count = tree.count();
    by_frn.reserve(node_count);
    for (u32 n = 0; n < node_count; ++n) by_frn.push_back({nodes[n].frn, n});
    std::sort(by_frn.begin(), by_frn.end(),
              [](const std::pair<u64, u32>& a, const std::pair<u64, u32>& b) {
                  return a.first < b.first;
              });

    auto find_node = [&](u64 frn) -> u32 {
        auto it = std::lower_bound(
            by_frn.begin(), by_frn.end(), frn,
            [](const std::pair<u64, u32>& a, u64 b) { return a.first < b; });
        if (it != by_frn.end() && it->first == frn) return it->second;
        return UINT32_MAX;
    };

    for (u32 n = 1; n < node_count; ++n) {
        const u32 p = find_node(nodes[n].parent_frn);
        if (p == UINT32_MAX || p == n) {
            tree.set_parent(n, 0);
            tree.or_flags(n, NF_ORPHAN);
            ++st.orphans;
        } else {
            tree.set_parent(n, p);
        }
    }

    // $DATA fragments can also live in attribute list extension records; each
    // one contributes its own slice of the stream.
    for (const ExtRecord& e : exts) {
        const u32 n = find_node(e.base);
        if (n == UINT32_MAX || n == 0) continue;
        if (opt.logical) {
            tree.add_size(n, e.logical);
        } else if (e.alloc > tree.size(n)) {
            tree.set_size(n, e.alloc);
        }
        nodes[n].has_data = 1;
    }
    st.attr_list_records = exts.size();

    // ------------------------------------------------------------- finalize
    if (tree.sanitize()) ++st.orphans;
    tree.build_index();
    tree.totalize();

    st.files = tree.count_file();
    st.dirs = tree.count_dir();
    st.mft_bytes_read = reader.bytes_read();
    st.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();

    if (progress) progress(nrec, nrec);

    out.tree = std::move(tree);
    out.stats = st;
    return true;
}

}  // namespace ss
