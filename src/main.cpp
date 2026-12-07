// main.cpp - CLI entry point.
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <io.h>
#include <string>
#include <vector>

#include "common.h"
#include "mft.h"
#include "report.h"
#include "tree.h"
#include "walk.h"

namespace {

constexpr const char* kVersion = "1.0.1";

void print_help() {
    std::printf(
        "size %s - fast disk usage scanner\n"
        "\n"
        "usage: size [options] [path]\n"
        "\n"
        "  path defaults to C:\\ (the whole volume when possible).\n"
        "\n"
        "options\n"
        "  -t, --top <n>          rows per section (default 15, 0 disables)\n"
        "  -d, --depth <n>        rendered tree depth (default 3, 0 disables)\n"
        "  -p, --per-level <n>    children rendered per level (default 8)\n"
        "  -n, --min-size <size>  hide entries below <size> (e.g. 100M)\n"
        "  -a, --all              show NTFS metadata records ($MFT, $LogFile, ...)\n"
        "  -l, --logical          report logical size instead of on-disk allocation\n"
        "  -m, --method <m>       auto | mft | api   (default auto)\n"
        "  -T, --threads <n>      walker threads (default min(cores, 8))\n"
        "  -j, --json             machine readable output\n"
        "  -o, --output <file>    write the report to <file> (default stdout)\n"
        "      --format <fmt>     text | json | csv | html (default: by extension)\n"
        "      --no-progress      never draw the live progress line\n"
        "      --no-dedupe        count every hard link path instead of the payload once\n"
        "      --cross-check      rescan with the API and print the difference\n"
        "      --dump <file>      write \"<bytes>\\t<path>\" for every file to <file>\n"
        "      --export <file>    write the whole tree as a binary blob (used by the GUI)\n"
        "      --progress         force the progress line even when stderr is a pipe\n"
        "      --self-test        feed corrupted records to the $MFT parser\n"
        "  -h, --help             this text\n"
        "  -V, --version          version\n"
        "\n"
        "how it works\n"
        "  On NTFS volumes the tool reads $MFT directly (needs elevation): every\n"
        "  file record carries its name, parent and allocation size, so the whole\n"
        "  volume is read as a few sequential 4 MiB I/O requests instead of one\n"
        "  syscall per directory entry. Anything else falls back to a multi\n"
        "  threaded NtQueryDirectoryFile walk.\n",
        kVersion);
}

struct Args {
    std::string path;
    std::string method = "auto";
    ss::u32 top = 15;
    int depth = 3;
    ss::u32 per_level = 8;
    ss::u64 min_size = 0;
    int threads = 0;
    bool all = false;
    bool logical = false;
    bool json = false;
    bool progress = true;
    bool dedupe = true;
    bool cross_check = false;
    bool help = false;
    bool version = false;
    bool self_test = false;
    bool force_progress = false;
    unsigned self_iters = 200000;
    std::string dump;
    std::string export_bin;
    std::string output;
    std::string format;
};

bool parse_size(const std::string& s, ss::u64& out) {
    if (s.empty()) return false;
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    if (end == s.c_str() || v < 0) return false;
    while (*end == ' ') ++end;
    ss::u64 mul = 1;
    if (*end) {
        switch (toupper(static_cast<unsigned char>(*end))) {
            case 'K': mul = 1ull << 10; break;
            case 'M': mul = 1ull << 20; break;
            case 'G': mul = 1ull << 30; break;
            case 'T': mul = 1ull << 40; break;
            case 'B': mul = 1; break;
            default: return false;
        }
        ++end;
        if (*end && toupper(static_cast<unsigned char>(*end)) == 'B') ++end;
        if (*end) return false;
    }
    out = static_cast<ss::u64>(v * static_cast<double>(mul) + 0.5);
    return true;
}

bool parse_args(int argc, wchar_t** argv, Args& a, std::string& err) {
    std::vector<std::string> args;
    args.reserve(static_cast<size_t>(argc));
    for (int i = 1; i < argc; ++i) args.push_back(ss::to_utf8(argv[i],
                                                             static_cast<int>(std::wcslen(argv[i]))));

    for (size_t i = 0; i < args.size(); ++i) {
        std::string key = args[i];
        std::string inline_val;
        bool has_inline = false;
        if (key.rfind("--", 0) == 0) {
            const size_t eq = key.find('=');
            if (eq != std::string::npos) {
                inline_val = key.substr(eq + 1);
                key = key.substr(0, eq);
                has_inline = true;
            }
        }

        auto value = [&](const char* name) -> std::string {
            if (has_inline) return inline_val;
            if (i + 1 >= args.size()) {
                err = std::string("missing value for ") + name;
                return std::string();
            }
            return args[++i];
        };
        auto number = [&](const char* name, long long lo, long long hi,
                          long long& out) -> bool {
            const std::string v = value(name);
            if (v.empty() && err.size()) return false;
            char* end = nullptr;
            const long long n = std::strtoll(v.c_str(), &end, 10);
            if (end == v.c_str() || *end) {
                err = std::string("bad numeric value for ") + name + ": " + v;
                return false;
            }
            if (n < lo || n > hi) {
                err = std::string("value out of range for ") + name;
                return false;
            }
            out = n;
            return true;
        };

        long long n = 0;
        if (key == "-h" || key == "--help") {
            a.help = true;
        } else if (key == "-V" || key == "--version") {
            a.version = true;
        } else if (key == "-t" || key == "--top") {
            if (!number(key.c_str(), 0, 100000, n)) return false;
            a.top = static_cast<ss::u32>(n);
        } else if (key == "-d" || key == "--depth") {
            if (!number(key.c_str(), 0, 64, n)) return false;
            a.depth = static_cast<int>(n);
        } else if (key == "-p" || key == "--per-level") {
            if (!number(key.c_str(), 1, 1000, n)) return false;
            a.per_level = static_cast<ss::u32>(n);
        } else if (key == "-T" || key == "--threads") {
            if (!number(key.c_str(), 1, 128, n)) return false;
            a.threads = static_cast<int>(n);
        } else if (key == "-n" || key == "--min-size") {
            const std::string v = value(key.c_str());
            if (!parse_size(v, a.min_size)) {
                err = "bad size value for " + key + ": " + v;
                return false;
            }
        } else if (key == "-a" || key == "--all") {
            a.all = true;
        } else if (key == "-l" || key == "--logical") {
            a.logical = true;
        } else if (key == "-j" || key == "--json") {
            a.json = true;
        } else if (key == "-o" || key == "--output") {
            a.output = value(key.c_str());
            if (a.output.empty()) {
                err = "missing file name for " + key;
                return false;
            }
        } else if (key == "--format") {
            const std::string v = value(key.c_str());
            if (v != "text" && v != "json" && v != "csv" && v != "html") {
                err = "unknown format: " + v + " (text|json|csv|html)";
                return false;
            }
            a.format = v;
        } else if (key == "-m" || key == "--method") {
            const std::string v = value(key.c_str());
            if (v != "auto" && v != "mft" && v != "api") {
                err = "unknown method: " + v + " (auto|mft|api)";
                return false;
            }
            a.method = v;
        } else if (key == "--progress") {
            a.force_progress = true;  // keep the progress line even when piped
        } else if (key == "--export") {
            a.export_bin = value(key.c_str());
            if (a.export_bin.empty()) {
                err = "missing file name for --export";
                return false;
            }
        } else if (key == "--no-progress") {
            a.progress = false;
        } else if (key == "--no-dedupe") {
            a.dedupe = false;
        } else if (key == "--cross-check") {
            a.cross_check = true;
        } else if (key == "--self-test") {
            a.self_test = true;
            if (has_inline) {
                char* end = nullptr;
                const long count = std::strtol(inline_val.c_str(), &end, 10);
                if (end == inline_val.c_str() || *end || count <= 0) {
                    err = "bad record count for --self-test";
                    return false;
                }
                a.self_iters = static_cast<unsigned>(std::min(50000000L, count));
            }
        } else if (key == "--dump") {
            a.dump = value(key.c_str());
            if (a.dump.empty()) {
                err = "missing file name for --dump";
                return false;
            }
        } else if (!key.empty() && key[0] == '-') {
            err = "unknown option: " + key;
            return false;
        } else if (a.path.empty()) {
            a.path = args[i];
        } else {
            err = "unexpected argument: " + args[i];
            return false;
        }
        if (!err.empty()) return false;
    }
    return true;
}

bool write_line(const std::string& line, const std::string& path) {
    if (path.empty()) {
        std::fwrite(line.data(), 1, line.size(), stdout);
        return true;
    }
    FILE* f = nullptr;
    fopen_s(&f, path.c_str(), "wb");
    if (!f) {
        std::fprintf(stderr, "size: cannot write %s\n", path.c_str());
        return false;
    }
    std::fwrite(line.data(), 1, line.size(), f);
    std::fclose(f);
    return true;
}

// Tab separated "<bytes>\t<full path>" for every file under `root`.
void dump_files(const ss::Tree& t, ss::u32 root, const std::string& out_path) {
    FILE* f = nullptr;
    fopen_s(&f, out_path.c_str(), "wb");
    if (!f) {
        std::fprintf(stderr, "size: cannot write %s\n", out_path.c_str());
        return;
    }
    std::vector<ss::u32> stack;
    stack.push_back(root);
    std::string line;
    while (!stack.empty()) {
        const ss::u32 x = stack.back();
        stack.pop_back();
        for (const ss::u32* p = t.children_begin(x); p != t.children_end(x); ++p) {
            const ss::u32 c = *p;
            if (t.is_dir(c)) {
                stack.push_back(c);
                continue;
            }
            line.assign(std::to_string(t.size(c)));
            line.push_back('\t');
            line += t.path_of(c);
            line.push_back('\n');
            std::fwrite(line.data(), 1, line.size(), f);
        }
    }
    std::fclose(f);
}

// Binary tree export consumed by the WPF front end (gui/SizeGui):
//   "SZEX" | u32 version | u32 node_count | u32 root
//   node_count x { u32 parent, u64 size, u8 flags, u16 name_len, name bytes }
// Node order is the tree index, so the reader can rebuild children with a
// single counting sort. Everything stays little endian, matching x64 Windows.
void export_tree(const ss::Tree& t, ss::u32 root, const std::string& out_path) {
    FILE* f = nullptr;
    fopen_s(&f, out_path.c_str(), "wb");
    if (!f) {
        std::fprintf(stderr, "size: cannot write %s\n", out_path.c_str());
        return;
    }
    const ss::u32 count = t.count();
    std::vector<char> buf;
    buf.reserve(static_cast<size_t>(count) * 32 + 16);
    auto put = [&buf](const void* p, size_t n) {
        buf.insert(buf.end(), static_cast<const char*>(p),
                   static_cast<const char*>(p) + n);
    };
    put("SZEX", 4);
    const ss::u32 version = 1;
    put(&version, 4);
    put(&count, 4);
    put(&root, 4);
    for (ss::u32 i = 0; i < count; ++i) {
        const ss::u32 parent = t.parent(i);
        const ss::u64 size = t.size(i);
        const ss::u8 flags = t.flags(i);
        const ss::u16 nlen = t.name_len(i);
        put(&parent, 4);
        put(&size, 8);
        put(&flags, 1);
        put(&nlen, 2);
        put(t.name_ptr(i), nlen);
    }
    std::fwrite(buf.data(), 1, buf.size(), f);
    std::fclose(f);
}

std::wstring normalize_path(const std::wstring& in) {
    std::wstring p = in;
    if (p.rfind(L"\\\\?\\", 0) == 0) p = p.substr(4);
    if (p.empty()) p = L".";
    wchar_t buf[32768];
    const DWORD n = GetFullPathNameW(p.c_str(), 32768, buf, nullptr);
    if (n == 0 || n >= 32768) return p;
    std::wstring out(buf, n);
    while (out.size() > 3 && (out.back() == L'\\' || out.back() == L'/')) out.pop_back();
    return out;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);

    Args a;
    std::string err;
    if (!parse_args(argc, argv, a, err)) {
        std::fprintf(stderr, "size: %s\n\n", err.c_str());
        print_help();
        return 2;
    }
    if (a.self_test) {
        const ss::u64 links = ss::self_test_mft(a.self_iters, 1);
        std::printf("self-test ok: %u corrupted records parsed, %s name links recovered\n",
                    a.self_iters, ss::fmt_int(links).c_str());
        return 0;
    }
    if (a.help) {
        print_help();
        return 0;
    }
    if (a.version) {
        std::printf("size %s\n", kVersion);
        return 0;
    }

    const std::wstring input = a.path.empty() ? std::wstring(L"C:\\") : ss::to_wide(a.path);
    const std::wstring full = normalize_path(input);
    if (full.size() < 2 || full[1] != L':') {
        std::fprintf(stderr, "size: '%s' is not on a local drive; only drive letters are supported\n",
                     ss::to_utf8(full).c_str());
        return 1;
    }

    const wchar_t letter = static_cast<wchar_t>(towupper(full[0]));
    const std::string rel = ss::to_utf8(full.substr(3));  // "C:\" is three chars
    const std::string label = ss::to_utf8(full);
    const bool ntfs = ss::volume_is_ntfs(letter);

    ss::ScanOptions opt;
    opt.logical = a.logical;
    opt.dedupe_hardlinks = a.dedupe;
    opt.threads = a.threads;
    // A live progress line only makes sense on a terminal.
    opt.progress = a.progress && (_isatty(_fileno(stderr)) != 0 || a.force_progress);

    bool progress_drawn = false;
    auto progress = [&](ss::u64 done, ss::u64 total) {
        if (!opt.progress || a.json) return;
        if (total > 0) {
            const double pct = 100.0 * static_cast<double>(done) / static_cast<double>(total);
            std::fprintf(stderr, "\r  reading $MFT  %5.1f%%  %s / %s records          ", pct,
                         ss::fmt_int(done).c_str(), ss::fmt_int(total).c_str());
        } else {
            std::fprintf(stderr, "\r  walking       %s entries          ",
                         ss::fmt_int(done).c_str());
        }
        progress_drawn = true;
    };
    auto clear_progress = [&]() {
        if (progress_drawn) {
            std::fputs("\r                                                              \r",
                       stderr);
            progress_drawn = false;
        }
    };

    bool use_mft = (a.method == "mft") || (a.method == "auto" && ntfs);

    ss::ScanResult result;
    bool ok = false;
    std::string scan_err;

    if (use_mft) {
        ok = ss::scan_mft(letter, opt, result, scan_err, progress);
        clear_progress();
        if (!ok) {
            std::fprintf(stderr, "mft: %s\n", scan_err.c_str());
            if (a.method == "mft") return 1;
            std::fprintf(stderr, "falling back to the directory walk\n");
        }
    }
    if (!ok) {
        use_mft = false;
        ok = ss::scan_api(label, opt, result, scan_err, progress);
        clear_progress();
        if (!ok) {
            std::fprintf(stderr, "size: scan failed: %s\n", scan_err.c_str());
            return 1;
        }
    }

    // Locate the reporting root inside the scanned tree.
    ss::u32 root = 0;
    if (use_mft && !rel.empty()) {
        bool found = false;
        root = result.tree.resolve(rel, &found);
        if (!found) {
            std::fprintf(stderr, "size: '%s' was not found in $MFT\n", label.c_str());
            return 1;
        }
    }

    std::string format = a.format;
    if (format.empty()) {
        std::string ext;
        const size_t dot = a.output.find_last_of('.');
        if (dot != std::string::npos) ext = a.output.substr(dot + 1);
        for (char& c : ext) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        }
        if (ext == "json") format = "json";
        else if (ext == "csv") format = "csv";
        else if (ext == "html" || ext == "htm") format = "html";
        else if (a.json) format = "json";
        else format = "text";
    }

    ss::ReportOptions ro;
    ro.top = a.top;
    ro.depth = a.depth;
    ro.per_level = a.per_level;
    ro.min_size = a.min_size;
    ro.format = ss::ReportFormat::Text;
    if (format == "json") ro.format = ss::ReportFormat::Json;
    else if (format == "csv") ro.format = ss::ReportFormat::Csv;
    else if (format == "html") ro.format = ss::ReportFormat::Html;
    ro.output = a.output;
    ro.show_tree = true;
    ro.show_meta = a.all;

    if (!result.tree.is_dir(root)) {
        std::string line = ss::fmt_bytes(result.tree.size(root));
        line.push_back('\t');
        line += label;
        line.push_back('\n');
        return write_line(line, a.output) ? 0 : 1;
    }

    if (!a.dump.empty()) dump_files(result.tree, root, a.dump);
    if (!a.export_bin.empty()) export_tree(result.tree, root, a.export_bin);

    if (!ss::print_report(result, root, ro, label, opt)) return 1;

    if (a.cross_check) {
        std::fprintf(stderr, "cross-check: walking '%s' through the API...\n", label.c_str());
        ss::ScanOptions api_opt = opt;
        api_opt.progress = false;
        ss::ScanResult api_res;
        std::string api_err;
        if (!ss::scan_api(label, api_opt, api_res, api_err, nullptr)) {
            std::fprintf(stderr, "cross-check failed: %s\n", api_err.c_str());
            return 1;
        }
        const ss::u64 a_bytes = result.tree.size(root);
        const ss::u64 b_bytes = api_res.tree.size(0);
        const double delta = a_bytes
                                 ? 100.0 * static_cast<double>(b_bytes) /
                                           static_cast<double>(a_bytes) -
                                       100.0
                                 : 0.0;
        std::printf("\ncross-check\n  mft  %16s\n  api  %16s\n  delta %+.4f%%\n",
                    ss::fmt_bytes(a_bytes).c_str(), ss::fmt_bytes(b_bytes).c_str(), delta);
    }
    return 0;
}
