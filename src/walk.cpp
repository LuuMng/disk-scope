// walk.cpp - multi threaded directory walk.
//
// Uses NtQueryDirectoryFile with FileIdBothDirectoryInformation: one syscall
// returns a whole batch of entries together with sizes, attributes and the
// file id (needed for hard link de-duplication). FindFirstFile would need one
// or more calls per entry.
#include "walk.h"

#include <cstddef>
#include <cstdio>
#include <thread>

#pragma comment(lib, "ntdll.lib")

// NTSTATUS is LONG; NTAPI is __stdcall (ignored on x64). Declared with the
// plain Win32 types so this file does not depend on winternl.h.
extern "C" LONG __stdcall NtQueryDirectoryFile(HANDLE FileHandle, HANDLE Event,
                                               PVOID ApcRoutine, PVOID ApcContext,
                                               PVOID IoStatusBlock,
                                               PVOID FileInformation, ULONG Length,
                                               ULONG FileInformationClass,
                                               BOOLEAN ReturnSingleEntry,
                                               PVOID FileName, BOOLEAN RestartScan);

namespace ss {
namespace {

constexpr ULONG kFileIdBothDirectoryInformation = 37;
constexpr LONG kStatusBufferOverflow = static_cast<LONG>(0x80000005u);
constexpr LONG kStatusNoMoreFiles = static_cast<LONG>(0x80000006u);
constexpr LONG kStatusNoSuchFile = static_cast<LONG>(0xC000000Fu);
constexpr size_t kEnumBuffer = 256u << 10;
constexpr size_t kBatchSize = 512;

struct alignas(8) IoStatusBlock {
    PVOID status;
    ULONG_PTR information;
};

struct FidBothDirInfo {
    ULONG NextEntryOffset;
    ULONG FileIndex;
    LARGE_INTEGER CreationTime;
    LARGE_INTEGER LastAccessTime;
    LARGE_INTEGER LastWriteTime;
    LARGE_INTEGER ChangeTime;
    LARGE_INTEGER EndOfFile;
    LARGE_INTEGER AllocationSize;
    ULONG FileAttributes;
    ULONG FileNameLength;
    ULONG EaSize;
    CCHAR ShortNameLength;
    WCHAR ShortName[12];
    LARGE_INTEGER FileId;
    WCHAR FileName[1];
};

struct Pending {
    wchar_t name[256];
    u16 chars;
    u8 flags;
    u64 size;
    u64 id;
};

struct Shared {
    Tree* tree = nullptr;
    std::mutex mu;
    std::condition_variable cv;
    std::vector<u32> stack;
    size_t remaining = 0;
    std::atomic<u64> entries{0};
    std::atomic<u64> errors{0};
    std::vector<std::pair<u64, u32>> ids;  // (file id, node) for hard link dedupe
    std::vector<std::string> error_paths;
};

// Closes a handle on every exit path, including a std::bad_alloc thrown while
// a batch is being appended.
struct HandleGuard {
    HANDLE h = INVALID_HANDLE_VALUE;
    HandleGuard() = default;
    ~HandleGuard() {
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    }
    HandleGuard(const HandleGuard&) = delete;
    HandleGuard& operator=(const HandleGuard&) = delete;
};

void note_error(Shared& sh, const std::string& path) {
    std::lock_guard<std::mutex> lk(sh.mu);
    ++sh.errors;
    if (sh.error_paths.size() < 5) sh.error_paths.push_back(path);
}

void flush_batch(Shared& sh, u32 parent, std::vector<Pending>& batch) {
    if (batch.empty()) return;
    std::lock_guard<std::mutex> lk(sh.mu);
    for (const Pending& p : batch) {
        const u32 child = sh.tree->add(parent, p.name, p.chars, p.flags, p.size);
        if (p.flags & NF_DIR) {
            // child == 0 means the node table is exhausted; re-queueing id 0
            // would make the workers rescan the root forever.
            if (!(p.flags & NF_REPARSE) && child != 0) {
                sh.stack.push_back(child);
                ++sh.remaining;
            }
        } else if (p.id != 0) {
            sh.ids.push_back({p.id, child});
        }
    }
    batch.clear();
}

void worker(Shared& sh, const ScanOptions& opt) {
    std::vector<u8> buf(kEnumBuffer);
    std::vector<Pending> batch;
    batch.reserve(kBatchSize);
    u64 local_entries = 0;

    for (;;) {
        u32 node = 0;
        std::string path8;
        {
            std::unique_lock<std::mutex> lk(sh.mu);
            sh.cv.wait(lk, [&] { return !sh.stack.empty() || sh.remaining == 0; });
            if (sh.stack.empty()) return;
            node = sh.stack.back();
            sh.stack.pop_back();
            path8 = sh.tree->path_of(node);
        }

        // "\\?\" disables MAX_PATH handling; keep any trailing separator so a
        // bare volume root stays "\\?\F:\" instead of the relative "F:".
        std::wstring wpath = L"\\\\?\\" + to_wide(path8);

        HandleGuard dir;
        dir.h = CreateFileW(wpath.c_str(), FILE_LIST_DIRECTORY,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (dir.h == INVALID_HANDLE_VALUE) {
            note_error(sh, path8 + ": " + win_error(GetLastError()));
        } else {
            bool restart = true;
            for (;;) {
                IoStatusBlock iosb{};
                const LONG s =
                    NtQueryDirectoryFile(dir.h, nullptr, nullptr, nullptr, &iosb, buf.data(),
                                         static_cast<ULONG>(buf.size()),
                                         kFileIdBothDirectoryInformation, FALSE, nullptr,
                                         restart ? TRUE : FALSE);
                restart = false;
                if (s == kStatusNoMoreFiles || s == kStatusNoSuchFile) break;
                if (s != kStatusBufferOverflow && s < 0) {
                    char code[16];
                    std::snprintf(code, sizeof(code), "%08lX",
                                  static_cast<unsigned long>(static_cast<u32>(s)));
                    note_error(sh, path8 + ": NTSTATUS 0x" + code);
                    break;
                }

                const size_t valid = std::min<size_t>(
                    static_cast<size_t>(iosb.information), buf.size());
                size_t offset = 0;
                while (offset + offsetof(FidBothDirInfo, FileName) <= valid) {
                    const auto* e =
                        reinterpret_cast<const FidBothDirInfo*>(buf.data() + offset);
                    if (offset + offsetof(FidBothDirInfo, FileName) + e->FileNameLength >
                        valid)
                        break;

                    const WCHAR* name = e->FileName;
                    const u32 name_chars = e->FileNameLength / sizeof(WCHAR);
                    const bool dot = name_chars == 1 && name[0] == L'.';
                    const bool dotdot =
                        name_chars == 2 && name[0] == L'.' && name[1] == L'.';
                    if (!dot && !dotdot && name_chars > 0) {
                        const bool is_dir =
                            (e->FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
                        const bool reparse =
                            (e->FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
                        const u64 alloc = static_cast<u64>(e->AllocationSize.QuadPart);
                        const u64 logical = static_cast<u64>(e->EndOfFile.QuadPart);
                        u64 size = 0;
                        if (!is_dir) {
                            if (opt.logical) {
                                size = logical;
                            } else {
                                size = alloc;
                                // Directory indexes can report a stale/zero
                                // allocation; fall back to the logical length.
                                if (size == 0 && logical > 0) size = logical;
                            }
                        }

                        Pending p{};
                        p.chars = static_cast<u16>(std::min<u32>(name_chars, 255));
                        std::memcpy(p.name, name, static_cast<size_t>(p.chars) * 2);
                        p.flags = is_dir ? NF_DIR : 0;
                        if (reparse) p.flags |= NF_REPARSE;
                        p.size = size;
                        if (opt.dedupe_hardlinks && !is_dir && size != 0)
                            p.id = static_cast<u64>(e->FileId.QuadPart);
                        batch.push_back(p);
                        ++local_entries;
                        if (batch.size() >= kBatchSize) flush_batch(sh, node, batch);
                    }

                    if (e->NextEntryOffset == 0) break;
                    offset += e->NextEntryOffset;
                }
            }
        }

        flush_batch(sh, node, batch);
        sh.entries.fetch_add(local_entries, std::memory_order_relaxed);
        local_entries = 0;

        std::lock_guard<std::mutex> lk(sh.mu);
        --sh.remaining;
        if (sh.remaining == 0) sh.cv.notify_all();
    }
}

}  // namespace

bool scan_api(const std::string& root_label, const ScanOptions& opt, ScanResult& out,
              std::string& err, const ProgressFn& progress) {
    const auto t0 = std::chrono::steady_clock::now();

    Tree tree;
    tree.init_root(root_label.empty() ? "\\" : root_label.c_str());
    tree.reserve(1u << 20, 24u << 20);

    Shared sh;
    sh.tree = &tree;
    sh.stack.push_back(0);
    sh.remaining = 1;

    unsigned hw = std::thread::hardware_concurrency();
    if (hw == 0) hw = 4;
    int threads = opt.threads > 0 ? opt.threads : static_cast<int>(std::min(hw, 8u));
    if (threads < 1) threads = 1;

    std::atomic<bool> finished{false};
    std::thread progress_thread;
    if (progress) {
        progress_thread = std::thread([&] {
            while (!finished.load(std::memory_order_relaxed)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(120));
                if (finished.load(std::memory_order_relaxed)) break;
                progress(sh.entries.load(std::memory_order_relaxed), 0);
            }
        });
    }

    std::vector<std::thread> pool;
    pool.reserve(static_cast<size_t>(threads));
    for (int i = 0; i < threads; ++i)
        pool.emplace_back(worker, std::ref(sh), std::cref(opt));
    for (std::thread& t : pool) t.join();

    finished.store(true);
    if (progress_thread.joinable()) progress_thread.join();

    ScanStats st;
    st.method = "api";

    // Hard links: a payload reachable through several paths is counted once.
    // Sorting by file id finds the duplicates without a per-entry hash set.
    if (opt.dedupe_hardlinks && !sh.ids.empty()) {
        std::sort(sh.ids.begin(), sh.ids.end(),
                  [](const std::pair<u64, u32>& a, const std::pair<u64, u32>& b) {
                      return a.first < b.first;
                  });
        for (size_t i = 1; i < sh.ids.size(); ++i) {
            if (sh.ids[i].first != sh.ids[i - 1].first) continue;
            const u32 n = sh.ids[i].second;
            if (tree.size(n) != 0) {
                tree.set_size(n, 0);
                tree.or_flags(n, NF_ALIAS);
                ++st.hardlink_aliases;
            }
        }
    }

    tree.build_index();
    tree.totalize();

    st.files = tree.count_file();
    st.dirs = tree.count_dir();
    st.errors = sh.errors.load();
    st.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();

    out.tree = std::move(tree);
    out.stats = st;
    err.clear();
    return true;
}

}  // namespace ss
