// report.cpp
#include "report.h"

#include "dupes.h"
#include "lang.h"
#include "snapshot.h"

#include <cstdio>

namespace ss {
namespace {

struct Hit {
    u64 s;
    u32 n;
};

std::vector<u32> top_in_subtree(const Tree& t, u32 root, bool want_dirs, size_t n) {
    auto worse = [](const Hit& a, const Hit& b) { return a.s > b.s; };
    std::vector<Hit> heap;
    heap.reserve(n + 1);
    std::vector<u32> stack;
    stack.reserve(256);
    stack.push_back(root);
    while (!stack.empty()) {
        const u32 x = stack.back();
        stack.pop_back();
        for (const u32* p = t.children_begin(x); p != t.children_end(x); ++p) {
            const u32 c = *p;
            stack.push_back(c);
            if (t.is_dir(c) != want_dirs) continue;
            if (heap.size() < n) {
                heap.push_back({t.size(c), c});
                std::push_heap(heap.begin(), heap.end(), worse);
            } else if (!heap.empty() && t.size(c) > heap.front().s) {
                std::pop_heap(heap.begin(), heap.end(), worse);
                heap.back() = {t.size(c), c};
                std::push_heap(heap.begin(), heap.end(), worse);
            }
        }
    }
    std::sort_heap(heap.begin(), heap.end(), worse);
    std::vector<u32> out;
    out.reserve(heap.size());
    for (const Hit& h : heap) out.push_back(h.n);
    return out;
}

// Terminal columns, not bytes: CJK glyphs occupy two cells.
size_t disp_width(const char* s, size_t n) {
    size_t w = 0;
    for (size_t i = 0; i < n;) {
        const u8 c = static_cast<u8>(s[i]);
        if (c < 0x80) {
            i += 1;
            w += 1;
        } else if ((c >> 5) == 0x06) {
            i += 2;
            w += 1;
        } else if ((c >> 4) == 0x0E) {
            i += 3;
            w += 2;
        } else if ((c >> 3) == 0x1E) {
            i += 4;
            w += 2;
        } else {
            i += 1;
            w += 1;
        }
    }
    return w;
}

std::string pad_right(const std::string& s, size_t width) {
    const size_t w = disp_width(s.data(), s.size());
    if (w >= width) return s;
    return s + std::string(width - w, ' ');
}

std::string pad_left(const std::string& s, size_t width) {
    const size_t w = disp_width(s.data(), s.size());
    if (w >= width) return s;
    return std::string(width - w, ' ') + s;
}

// Keeps both the drive root and the file name readable.
std::string elide_middle(const std::string& s, size_t max_width) {
    const size_t w = disp_width(s.data(), s.size());
    if (w <= max_width) return s;
    const size_t keep_tail = max_width / 2;
    const size_t keep_head = max_width > keep_tail + 3 ? max_width - keep_tail - 3 : 0;

    std::string head;
    size_t i = 0, hw = 0;
    while (i < s.size() && hw < keep_head) {
        size_t step = 1;
        const u8 c = static_cast<u8>(s[i]);
        if ((c >> 5) == 0x06) step = 2;
        else if ((c >> 4) == 0x0E) step = 3;
        else if ((c >> 3) == 0x1E) step = 4;
        head.append(s, i, step);
        i += step;
        hw += step >= 3 ? 2 : 1;
    }

    std::string tail;
    size_t j = s.size(), tw = 0;
    while (j > 0 && tw < keep_tail) {
        size_t step = 1;
        while (j - step > 0 && (static_cast<u8>(s[j - step]) & 0xC0) == 0x80) ++step;
        tail.insert(0, s, j - step, step);
        tw += step >= 3 ? 2 : 1;
        j -= step;
    }
    return head + "..." + tail;
}

void json_escape(std::string& out, const char* s, size_t n) {
    out.push_back('"');
    for (size_t i = 0; i < n; ++i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char tmp[8];
                    std::snprintf(tmp, sizeof(tmp), "\\u%04x", c);
                    out += tmp;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    out.push_back('"');
}

void json_encode_tree(const Tree& t, u32 n, int depth, int max_depth, bool show_meta,
                      std::string& out) {
    out += "{\"name\":";
    if (n == 0) {
        std::string label = t.path_of(0);
        if (!label.empty() && label.back() == '\\') label.pop_back();
        json_escape(out, label.data(), label.size());
    } else {
        json_escape(out, t.name_ptr(n), t.name_len(n));
    }
    out += ",\"bytes\":";
    out += std::to_string(t.size(n));
    if (t.is_dir(n) && depth < max_depth) {
        std::vector<u32> kids;
        for (const u32* p = t.children_begin(n); p != t.children_end(n); ++p) {
            if (!show_meta && (t.flags(*p) & NF_META)) continue;
            kids.push_back(*p);
        }
        std::sort(kids.begin(), kids.end(),
                  [&t](u32 a, u32 b) { return t.size(a) > t.size(b); });
        const size_t limit = std::min<size_t>(kids.size(), 512);
        out += ",\"children\":[";
        for (size_t i = 0; i < limit; ++i) {
            if (i) out.push_back(',');
            json_encode_tree(t, kids[i], depth + 1, max_depth, show_meta, out);
        }
        out.push_back(']');
    }
    out.push_back('}');
}

std::string html_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char ch : s) {
        switch (ch) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&#39;"; break;
            default: out.push_back(ch); break;
        }
    }
    return out;
}

std::string csv_field(const std::string& raw) {
    // A leading =, +, - or @ turns the cell into a formula in Excel and
    // LibreOffice; a leading quote keeps a hostile file name as text (CWE-1236).
    std::string s = raw;
    if (!s.empty()) {
        const char head = s[0];
        if (head == '=' || head == '+' || head == '-' || head == '@' || head == '\t' ||
            head == '\r' || head == '\n')
            s.insert(s.begin(), '\'');
    }
    if (s.find_first_of(",\"\r\n") == std::string::npos) return s;
    std::string out = "\"";
    for (char ch : s) {
        if (ch == '"') out += "\"\"";
        else out.push_back(ch);
    }
    out.push_back('"');
    return out;
}

std::string percent_text(u64 value, u64 total) {
    char buf[32];
    const double pct =
        total ? 100.0 * static_cast<double>(value) / static_cast<double>(total) : 0.0;
    std::snprintf(buf, sizeof(buf), "%.4f", pct);
    return buf;
}

std::string build_csv(const Tree& t, u32 root, const ReportOptions& ro,
                      const ScanStats& st, const std::string& target, u64 total,
                      u64 file_count, u64 dir_count) {
    std::string out = "\xEF\xBB\xBFkind,path,bytes,percent\n";
    out += "summary," + csv_field(target) + "," + std::to_string(total) + ",100.0000\n";
    out += "method," + csv_field(st.method) + ",,,\n";
    out += "counts,files," + std::to_string(file_count) + ",,\n";
    out += "counts,dirs," + std::to_string(dir_count) + ",,\n";
    out += "elapsed,seconds," + std::to_string(st.seconds) + ",,\n";

    if (ro.top > 0) {
        for (u32 n : top_in_subtree(t, root, true, ro.top)) {
            if (!ro.show_meta && (t.flags(n) & NF_META)) continue;
            out += "directory," + csv_field(t.path_of(n)) + "," + std::to_string(t.size(n)) +
                   "," + percent_text(t.size(n), total) + "\n";
        }
        for (u32 n : top_in_subtree(t, root, false, ro.top)) {
            if (!ro.show_meta && (t.flags(n) & NF_META)) continue;
            out += "file," + csv_field(t.path_of(n)) + "," + std::to_string(t.size(n)) + "," +
                   percent_text(t.size(n), total) + "\n";
        }
    }

    if (ro.duplicates) {
        out += "duplicate-summary," + std::to_string(ro.duplicates->groups.size()) +
               " groups," + std::to_string(ro.duplicates->wasted_bytes) + "," +
               percent_text(ro.duplicates->wasted_bytes, total) + "\n";
        for (const DuplicateGroup& group : ro.duplicates->groups) {
            for (u32 n : group.nodes) {
                out += "duplicate," + csv_field(t.path_of(n)) + "," +
                       std::to_string(group.size) + "," +
                       percent_text(group.size, total) + "\n";
            }
        }
    }

    if (ro.compare) {
        out += "compare-summary,added," + std::to_string(ro.compare->added_bytes) + "," +
               percent_text(ro.compare->added_bytes, total) + "\n";
        out += "compare-summary,removed," + std::to_string(ro.compare->removed_bytes) + "," +
               percent_text(ro.compare->removed_bytes, total) + "\n";
        out += "compare-summary,grown," + std::to_string(ro.compare->grown_bytes) + "," +
               percent_text(ro.compare->grown_bytes, total) + "\n";
        out += "compare-summary,shrank," + std::to_string(ro.compare->shrank_bytes) + "," +
               percent_text(ro.compare->shrank_bytes, total) + "\n";

        auto append_entries = [&](const char* kind, const std::vector<CompareEntry>& entries,
                                  const std::function<u64(const CompareEntry&)>& bytes_of) {
            for (const CompareEntry& e : entries) {
                out += kind + std::string(",") + csv_field(e.path) + "," +
                       std::to_string(bytes_of(e)) + ",\n";
            }
        };
        append_entries("compare-added", ro.compare->added,
                       [](const CompareEntry& e) { return e.after; });
        append_entries("compare-removed", ro.compare->removed,
                       [](const CompareEntry& e) { return e.before; });
        append_entries("compare-grown", ro.compare->grown,
                       [](const CompareEntry& e) { return e.after - e.before; });
        append_entries("compare-shrank", ro.compare->shrank,
                       [](const CompareEntry& e) { return e.before - e.after; });
    }
    return out;
}

std::string build_html(const Tree& t, u32 root, const ReportOptions& ro,
                       const ScanStats& st, const std::string& target, u64 total,
                       u64 file_count, u64 dir_count) {
    std::string out;
    out += "<!doctype html>\n<html lang=\"en\">\n<head>\n<meta charset=\"utf-8\">\n";
    out += "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">\n";
    out += "<title>DiskScope report</title>\n<style>\n";
    out += "body{font:14px/1.5 system-ui,Segoe UI,sans-serif;margin:32px;color:#1f2937;background:#f8fafc}\n";
    out += "h1{font-size:22px;margin:0 0 18px}h2{font-size:16px;margin:28px 0 10px}\n";
    out += "table{border-collapse:collapse;width:100%;background:#fff;box-shadow:0 1px 3px #0001}\n";
    out += "th,td{padding:8px 10px;border-bottom:1px solid #e5e7eb;text-align:left}\n";
    out += "th{background:#f1f5f9;font-weight:600}td.num{text-align:right;white-space:nowrap}\n";
    out += "code{font:12px ui-monospace,Consolas,monospace;word-break:break-all}\n";
    out += "</style>\n</head>\n<body>\n<h1>DiskScope report</h1>\n";
    out += "<table><tbody>\n";
    out += "<tr><th>Target</th><td><code>" + html_escape(target) + "</code></td></tr>\n";
    out += "<tr><th>Method</th><td>" + html_escape(st.method) + "</td></tr>\n";
    out += "<tr><th>Files</th><td class=\"num\">" + fmt_int(file_count) + "</td></tr>\n";
    out += "<tr><th>Directories</th><td class=\"num\">" + fmt_int(dir_count) + "</td></tr>\n";
    out += "<tr><th>Size</th><td class=\"num\">" + fmt_bytes(total) + "</td></tr>\n";
    out += "<tr><th>Elapsed</th><td class=\"num\">" + fmt_duration(st.seconds) + "</td></tr>\n";
    out += "</tbody></table>\n";

    auto append_table = [&](const char* title, bool want_dirs) {
        if (ro.top == 0) return;
        out += std::string("<h2>") + title + "</h2>\n<table><thead><tr><th>Path</th>";
        out += "<th class=\"num\">Size</th><th class=\"num\">Percent</th></tr></thead><tbody>\n";
        for (u32 n : top_in_subtree(t, root, want_dirs, ro.top)) {
            if (!ro.show_meta && (t.flags(n) & NF_META)) continue;
            out += "<tr><td><code>" + html_escape(t.path_of(n)) + "</code></td>";
            out += "<td class=\"num\">" + fmt_bytes(t.size(n)) + "</td>";
            out += "<td class=\"num\">" + percent_text(t.size(n), total) + "%</td></tr>\n";
        }
        out += "</tbody></table>\n";
    };
    append_table("Largest directories", true);
    append_table("Largest files", false);

    if (ro.duplicates && !ro.duplicates->groups.empty()) {
        out += "<h2>Duplicate files</h2>\n";
        out += "<p>" + fmt_int(ro.duplicates->groups.size()) + " groups, " +
               fmt_bytes(ro.duplicates->wasted_bytes) + " reclaimable</p>\n";
        out += "<table><thead><tr><th>Path</th><th class=\"num\">Size</th>";
        out += "<th class=\"num\">Group</th><th class=\"num\">Waste</th></tr></thead><tbody>\n";
        const size_t groups = std::min<size_t>(ro.duplicates->groups.size(),
                                               ro.top > 0 ? ro.top : 15);
        for (size_t i = 0; i < groups; ++i) {
            const DuplicateGroup& group = ro.duplicates->groups[i];
            const u64 waste = group.size * (group.nodes.size() - 1);
            const size_t paths = std::min<size_t>(group.nodes.size(), 20);
            for (size_t j = 0; j < paths; ++j) {
                out += "<tr><td><code>" + html_escape(t.path_of(group.nodes[j])) +
                       "</code></td>";
                out += "<td class=\"num\">" + fmt_bytes(group.size) + "</td>";
                out += "<td class=\"num\">" + std::to_string(group.nodes.size()) + "</td>";
                out += "<td class=\"num\">" + fmt_bytes(waste) + "</td></tr>\n";
            }
        }
        out += "</tbody></table>\n";
    }

    if (ro.compare) {
        out += "<h2>Snapshot compare</h2>\n";
        out += "<p>Baseline: <code>" + html_escape(ro.compare->baseline) + "</code></p>\n";
        out += "<table><tbody>\n";
        out += "<tr><th>Added</th><td class=\"num\">" + fmt_int(ro.compare->added.size()) +
               " files, +" + fmt_bytes(ro.compare->added_bytes) + "</td></tr>\n";
        out += "<tr><th>Removed</th><td class=\"num\">" + fmt_int(ro.compare->removed.size()) +
               " files, -" + fmt_bytes(ro.compare->removed_bytes) + "</td></tr>\n";
        out += "<tr><th>Grown</th><td class=\"num\">" + fmt_int(ro.compare->grown.size()) +
               " files, +" + fmt_bytes(ro.compare->grown_bytes) + "</td></tr>\n";
        out += "<tr><th>Shrank</th><td class=\"num\">" + fmt_int(ro.compare->shrank.size()) +
               " files, -" + fmt_bytes(ro.compare->shrank_bytes) + "</td></tr>\n";
        out += "</tbody></table>\n";

        auto append_compare_table = [&](const char* title,
                                        const std::vector<CompareEntry>& entries) {
            if (entries.empty()) return;
            out += std::string("<h3>") + title + "</h3>\n";
            out += "<table><thead><tr><th>Path</th><th class=\"num\">Before</th>";
            out += "<th class=\"num\">After</th></tr></thead><tbody>\n";
            const size_t limit = std::min<size_t>(entries.size(),
                                                  ro.top > 0 ? ro.top : 15);
            for (size_t i = 0; i < limit; ++i) {
                const CompareEntry& e = entries[i];
                out += "<tr><td><code>" + html_escape(e.path) + "</code></td>";
                out += "<td class=\"num\">" +
                       (e.before ? fmt_bytes(e.before) : std::string("-")) + "</td>";
                out += "<td class=\"num\">" +
                       (e.after ? fmt_bytes(e.after) : std::string("-")) + "</td></tr>\n";
            }
            out += "</tbody></table>\n";
        };
        append_compare_table("Added files", ro.compare->added);
        append_compare_table("Removed files", ro.compare->removed);
        append_compare_table("Grown files", ro.compare->grown);
        append_compare_table("Shrank files", ro.compare->shrank);
    }

    out += "</body>\n</html>\n";
    return out;
}

void append_duplicates_text(std::string& out, const Tree& t, const DuplicateResult& d) {
    out += tr("\nduplicate files\n", "\n重复文件\n");
    if (d.groups.empty()) {
        out += tr("  none\n", "  没有\n");
        return;
    }

    out += "  " + fmt_int(static_cast<u64>(d.groups.size())) + tr(" groups, ", " 组，可回收 ") +
           fmt_bytes(d.wasted_bytes) + "\n";
    const size_t limit = std::min<size_t>(d.groups.size(), 100);
    for (size_t i = 0; i < limit; ++i) {
        const DuplicateGroup& group = d.groups[i];
        const u64 waste = group.size * (group.nodes.size() - 1);
        out += "  " + fmt_bytes(group.size) + " x" + std::to_string(group.nodes.size()) +
               tr("  waste ", "  浪费 ") + fmt_bytes(waste) + "\n";
        const size_t paths = std::min<size_t>(group.nodes.size(), 20);
        for (size_t j = 0; j < paths; ++j) {
            out += "    " + elide_middle(escape_control(t.path_of(group.nodes[j])), 110) +
                   "\n";
        }
        if (group.nodes.size() > paths) {
            out += tr("    ... ", "    … 还有 ") + fmt_int(group.nodes.size() - paths) +
                   tr(" more\n", " 项\n");
        }
    }
    if (d.groups.size() > limit || d.truncated) out += tr("  ... truncated\n", "  … 已截断\n");
}

void append_duplicates_json(std::string& out, const Tree& t, const DuplicateResult& d) {
    out += ",\"duplicate_waste\":" + std::to_string(d.wasted_bytes);
    out += ",\"duplicate_groups\":[";
    for (size_t i = 0; i < d.groups.size(); ++i) {
        const DuplicateGroup& group = d.groups[i];
        if (i) out.push_back(',');
        out += "{\"bytes\":" + std::to_string(group.size);
        out += ",\"waste\":" + std::to_string(group.size * (group.nodes.size() - 1));
        out += ",\"paths\":[";
        for (size_t j = 0; j < group.nodes.size(); ++j) {
            if (j) out.push_back(',');
            const std::string path = t.path_of(group.nodes[j]);
            json_escape(out, path.data(), path.size());
        }
        out += "]}";
    }
    out += "]";
}

void append_compare_text(std::string& out, const CompareResult& c) {
    out += tr("\nsnapshot compare\n", "\n快照对比\n");
    out += std::string(tr("  baseline ", "  基线 ")) + escape_control(c.baseline) + "\n";
    out += std::string(tr("  added    ", "  新增     ")) +
           fmt_int(static_cast<u64>(c.added.size())) + tr(" files  +", " 个文件  +") +
           fmt_bytes(c.added_bytes) + "\n";
    out += std::string(tr("  removed  ", "  删除     ")) +
           fmt_int(static_cast<u64>(c.removed.size())) + tr(" files  -", " 个文件  -") +
           fmt_bytes(c.removed_bytes) + "\n";
    out += std::string(tr("  grown    ", "  增大     ")) +
           fmt_int(static_cast<u64>(c.grown.size())) + tr(" files  +", " 个文件  +") +
           fmt_bytes(c.grown_bytes) + "\n";
    out += std::string(tr("  shrank   ", "  缩小     ")) +
           fmt_int(static_cast<u64>(c.shrank.size())) + tr(" files  -", " 个文件  -") +
           fmt_bytes(c.shrank_bytes) + "\n";

    auto append_entries = [&](const char* title, const std::vector<CompareEntry>& entries) {
        if (entries.empty()) return;
        out += std::string("  ") + title + "\n";
        const size_t limit = std::min<size_t>(entries.size(), 15);
        for (size_t i = 0; i < limit; ++i) {
            const CompareEntry& e = entries[i];
            const std::string safe_path = elide_middle(escape_control(e.path), 100);
            char line[800];
            if (e.before == 0) {
                std::snprintf(line, sizeof(line), "    +%12s  %s\n",
                              fmt_bytes(e.after).c_str(), safe_path.c_str());
            } else if (e.after == 0) {
                std::snprintf(line, sizeof(line), "    -%12s  %s\n",
                              fmt_bytes(e.before).c_str(), safe_path.c_str());
            } else {
                std::snprintf(line, sizeof(line), "    %12s -> %12s  %s\n",
                              fmt_bytes(e.before).c_str(), fmt_bytes(e.after).c_str(),
                              safe_path.c_str());
            }
            out += line;
        }
        if (entries.size() > limit) {
            out += tr("    ... ", "    … 还有 ") + fmt_int(entries.size() - limit) +
                   tr(" more\n", " 项\n");
        }
    };
    append_entries(tr("added", "新增"), c.added);
    append_entries(tr("removed", "删除"), c.removed);
    append_entries(tr("grown", "增大"), c.grown);
    append_entries(tr("shrank", "缩小"), c.shrank);
}

void append_compare_json(std::string& out, const CompareResult& c) {
    out += ",\"compare\":{\"baseline\":";
    json_escape(out, c.baseline.data(), c.baseline.size());
    out += ",\"added_bytes\":" + std::to_string(c.added_bytes);
    out += ",\"removed_bytes\":" + std::to_string(c.removed_bytes);
    out += ",\"grown_bytes\":" + std::to_string(c.grown_bytes);
    out += ",\"shrank_bytes\":" + std::to_string(c.shrank_bytes);
    out += ",\"compared_files\":" + std::to_string(c.compared_files);

    auto append_entries = [&](const char* key, const std::vector<CompareEntry>& entries) {
        out += ",\"" + std::string(key) + "\":[";
        for (size_t i = 0; i < entries.size(); ++i) {
            if (i) out.push_back(',');
            out += "{\"path\":";
            json_escape(out, entries[i].path.data(), entries[i].path.size());
            out += ",\"before\":" + std::to_string(entries[i].before);
            out += ",\"after\":" + std::to_string(entries[i].after) + "}";
        }
        out += "]";
    };
    append_entries("added", c.added);
    append_entries("removed", c.removed);
    append_entries("grown", c.grown);
    append_entries("shrank", c.shrank);
    out += "}";
}

bool write_output(const std::string& out, const std::string& path) {
    if (path.empty()) {
        std::fwrite(out.data(), 1, out.size(), stdout);
        std::fflush(stdout);
        return true;
    }
    FILE* f = open_file_utf8(path, L"wb");
    if (!f) {
        std::fprintf(stderr, tr("size: cannot write %s\n", "size: 无法写入 %s\n"),
                     path.c_str());
        return false;
    }
    std::fwrite(out.data(), 1, out.size(), f);
    std::fclose(f);
    return true;
}

}  // namespace

bool print_report(const ScanResult& res, u32 root, const ReportOptions& ro,
                  const std::string& target, const ScanOptions& so) {
    const Tree& t = res.tree;
    const ScanStats& st = res.stats;
    const u64 total = t.size(root);
    std::string out;
    char line[768];

    // Counts scoped to the reporting root: scanning "C:\Windows" must not
    // report the whole volume's file count.
    u64 file_count = 0;
    u64 dir_count = t.is_dir(root) ? 1 : 0;
    {
        std::vector<u32> stack;
        stack.push_back(root);
        while (!stack.empty()) {
            const u32 x = stack.back();
            stack.pop_back();
            for (const u32* p = t.children_begin(x); p != t.children_end(x); ++p) {
                const u32 c = *p;
                if (t.is_dir(c)) {
                    ++dir_count;
                    stack.push_back(c);
                } else {
                    ++file_count;
                }
            }
        }
    }

    if (ro.format == ReportFormat::Json) {
        out += "{\"target\":";
        json_escape(out, target.data(), target.size());
        out += ",\"method\":";
        json_escape(out, st.method, std::strlen(st.method));
        out += ",\"files\":" + std::to_string(file_count);
        out += ",\"dirs\":" + std::to_string(dir_count);
        out += ",\"bytes\":" + std::to_string(total);
        out += ",\"elapsed\":" + std::to_string(st.seconds);
        out += ",\"errors\":" + std::to_string(st.errors);
        out += ",\"hardlink_aliases\":" + std::to_string(st.hardlink_aliases);
        out += ",\"tree\":";
        json_encode_tree(t, root, 0, ro.depth, ro.show_meta, out);
        out += ",\"top_files\":[";
        const std::vector<u32> files = top_in_subtree(t, root, false, ro.top);
        for (size_t i = 0; i < files.size(); ++i) {
            const std::string p = t.path_of(files[i]);
            if (i) out.push_back(',');
            out += "{\"path\":";
            json_escape(out, p.data(), p.size());
            out += ",\"bytes\":" + std::to_string(t.size(files[i])) + "}";
        }
        out += "],\"top_dirs\":[";
        const std::vector<u32> dirs = top_in_subtree(t, root, true, ro.top);
        for (size_t i = 0; i < dirs.size(); ++i) {
            const std::string p = t.path_of(dirs[i]);
            if (i) out.push_back(',');
            out += "{\"path\":";
            json_escape(out, p.data(), p.size());
            out += ",\"bytes\":" + std::to_string(t.size(dirs[i])) + "}";
        }
        out += "]";
        if (ro.duplicates) append_duplicates_json(out, t, *ro.duplicates);
        if (ro.compare) append_compare_json(out, *ro.compare);
        out += "}\n";
        return write_output(out, ro.output);
    }

    if (ro.format == ReportFormat::Csv) {
        out = build_csv(t, root, ro, st, target, total, file_count, dir_count);
        return write_output(out, ro.output);
    }

    if (ro.format == ReportFormat::Html) {
        out = build_html(t, root, ro, st, target, total, file_count, dir_count);
        return write_output(out, ro.output);
    }

    const std::string safe_target = escape_control(target);
    std::snprintf(line, sizeof(line), ss::tr("target   %s\n", "目标     %s\n"),
                  safe_target.c_str());
    out += line;
    std::snprintf(line, sizeof(line), ss::tr("method   %s\n", "方法     %s\n"),
                  st.method[0] == 'm'
                      ? tr("MFT direct read ($MFT, no directory walk)",
                           "直接读取 $MFT（不遍历目录）")
                      : tr("directory walk (NtQueryDirectoryFile)",
                           "目录遍历（NtQueryDirectoryFile）"));
    out += line;
    std::snprintf(line, sizeof(line),
                  ss::tr("files    %s    dirs %s\n", "文件     %s    目录 %s\n"),
                  fmt_int(file_count).c_str(), fmt_int(dir_count).c_str());
    out += line;
    std::snprintf(line, sizeof(line), ss::tr("size     %s%s\n", "大小     %s%s\n"),
                  fmt_bytes(total).c_str(),
                  so.logical ? tr(" (logical)", "（逻辑）") : tr(" (allocated)", "（占用）"));
    out += line;

    const double rate =
        st.seconds > 0 ? static_cast<double>(file_count + dir_count) / st.seconds : 0.0;
    std::snprintf(line, sizeof(line), ss::tr("time     %s    %s entries/s\n",
                                             "耗时     %s    %s 条目/秒\n"),
                  fmt_duration(st.seconds).c_str(), fmt_rate(rate).c_str());
    out += line;

    if (st.method[0] == 'm' && st.mft_bytes_read) {
        const double mb = static_cast<double>(st.mft_bytes_read) / (1024.0 * 1024.0);
        const double mbps = st.seconds > 0 ? mb / st.seconds : 0.0;
        std::snprintf(line, sizeof(line),
                      ss::tr("$MFT     %.1f MB read (%.1f MB/s)\n",
                             "$MFT     %.1f MB 读取（%.1f MB/s）\n"),
                      mb, mbps);
        out += line;
    }
    if (st.hardlink_aliases || st.reparse || st.orphans || st.errors || st.bad_records ||
        st.attr_list_records) {
        std::snprintf(
            line, sizeof(line),
            ss::tr("notes    %llu hard link aliases, %llu reparse points, %llu errors, "
                   "%llu orphans, %llu bad records, %llu extended records\n",
                   "注       %llu 条硬链接别名，%llu 个重解析点，%llu 个错误，"
                   "%llu 个孤立记录，%llu 条损坏记录，%llu 条扩展记录\n"),
            static_cast<unsigned long long>(st.hardlink_aliases),
            static_cast<unsigned long long>(st.reparse),
            static_cast<unsigned long long>(st.errors),
            static_cast<unsigned long long>(st.orphans),
            static_cast<unsigned long long>(st.bad_records),
            static_cast<unsigned long long>(st.attr_list_records));
        out += line;
    }

    if (ro.top > 0) {
        out += tr("\ndirectories\n", "\n目录\n");
        for (u32 n : top_in_subtree(t, root, true, ro.top)) {
            if (!ro.show_meta && (t.flags(n) & NF_META)) continue;
            const double pct =
                total ? 100.0 * static_cast<double>(t.size(n)) / static_cast<double>(total)
                      : 0.0;
            const std::string sz = fmt_bytes(t.size(n));
            const std::string path = escape_control(t.path_of(n));
            std::snprintf(line, sizeof(line), "  %5.1f%%  %12s  %s\n", pct, sz.c_str(),
                          elide_middle(path, 110).c_str());
            out += line;
        }

        out += tr("\nfiles\n", "\n文件\n");
        for (u32 n : top_in_subtree(t, root, false, ro.top)) {
            if (!ro.show_meta && (t.flags(n) & NF_META)) continue;
            const std::string sz = fmt_bytes(t.size(n));
            const std::string path = escape_control(t.path_of(n));
            std::snprintf(line, sizeof(line), "  %12s  %s\n", sz.c_str(),
                          elide_middle(path, 110).c_str());
            out += line;
        }
    }

    if (ro.show_tree && ro.depth > 0) {
        out += "\n";
        std::string root_label = escape_control(t.path_of(root));
        if (root_label.size() > 3 && !root_label.empty() && root_label.back() == '\\')
            root_label.pop_back();
        const std::string sz = fmt_bytes(total);
        std::snprintf(line, sizeof(line), "%s  %s  100.0%%\n", root_label.c_str(),
                      pad_left(sz, 12).c_str());
        out += line;

        std::function<void(u32, const std::string&, int)> render;
        render = [&](u32 node, const std::string& prefix, int depth) {
            if (depth >= ro.depth) return;
            std::vector<u32> kids;
            for (const u32* p = t.children_begin(node); p != t.children_end(node); ++p) {
                if (!ro.show_meta && (t.flags(*p) & NF_META)) continue;
                if (t.size(*p) < ro.min_size) continue;
                kids.push_back(*p);
            }
            std::sort(kids.begin(), kids.end(),
                      [&t](u32 a, u32 b) { return t.size(a) > t.size(b); });
            const size_t shown = std::min<size_t>(kids.size(), ro.per_level);
            const bool truncated = kids.size() > ro.per_level;
            for (size_t i = 0; i < shown; ++i) {
                const u32 c = kids[i];
                const bool last = !truncated && (i + 1 == shown);
                const double pct =
                    total ? 100.0 * static_cast<double>(t.size(c)) / static_cast<double>(total)
                          : 0.0;
                const std::string csz = fmt_bytes(t.size(c));
                const std::string label(t.name_ptr(c), t.name_len(c));
                std::snprintf(
                    line, sizeof(line), "%s%s%s %s %5.1f%%\n", prefix.c_str(),
                    last ? "\xE2\x94\x94\xE2\x94\x80 " : "\xE2\x94\x9C\xE2\x94\x80 ",
                    pad_right(label, 44).c_str(), pad_left(csz, 12).c_str(), pct);
                out += line;
                render(c, prefix + (last ? "   " : "\xE2\x94\x82  "), depth + 1);
            }
            if (truncated) {
                std::snprintf(line, sizeof(line),
                              tr("%s\xE2\x94\x94\xE2\x94\x80 ... %s more\n",
                                 "%s\xE2\x94\x94\xE2\x94\x80 … 还有 %s 项\n"),
                              prefix.c_str(), fmt_int(kids.size() - ro.per_level).c_str());
                out += line;
            }
        };
        render(root, "", 0);
    }

    if (ro.duplicates) append_duplicates_text(out, t, *ro.duplicates);
    if (ro.compare) append_compare_text(out, *ro.compare);

    return write_output(out, ro.output);
}

}  // namespace ss
