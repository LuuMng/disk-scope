// test_main.cpp - dependency free unit tests for the pieces the CLI relies on.
//
// Built by CMake (target "size_tests") and by test.bat. No test framework on
// purpose: the CI machine builds offline, and a few hundred lines of plain
// C++ keep the signal to noise ratio good.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <windows.h>

#include "common.h"
#include "dupes.h"
#include "snapshot.h"
#include "tree.h"

namespace {

int g_checks = 0;
int g_failures = 0;
const char* g_case = "";

void check_impl(bool ok, const char* expr, int line) {
    ++g_checks;
    if (ok) return;
    ++g_failures;
    std::fprintf(stderr, "FAIL [%s] line %d: %s\n", g_case, line, expr);
}

#define CHECK(expr) check_impl((expr), #expr, __LINE__)

// ------------------------------------------------------------------ helpers

std::wstring temp_dir() {
    wchar_t buf[MAX_PATH + 1];
    const DWORD n = GetTempPathW(MAX_PATH, buf);
    std::wstring dir(buf, n);
    dir += L"size-tests-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
           std::to_wstring(GetTickCount64());
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

void write_file(const std::wstring& path, const std::string& bytes) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(h, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr);
    CloseHandle(h);
}

void quiet_remove(const std::wstring& path) {
    SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL);
    DeleteFileW(path.c_str());
}

// --------------------------------------------------------------------- tests

void test_parse_size() {
    ss::u64 v = 0;
    CHECK(ss::parse_size("1024", v) && v == 1024);
    CHECK(ss::parse_size("100M", v) && v == 100ull * 1024 * 1024);
    CHECK(ss::parse_size("2g", v) && v == 2ull * 1024 * 1024 * 1024);
    CHECK(ss::parse_size("1.5K", v) && v == 1536);
    CHECK(ss::parse_size("12B", v) && v == 12);
    CHECK(ss::parse_size(" 7", v) && v == 7);

    CHECK(!ss::parse_size("", v));
    CHECK(!ss::parse_size("abc", v));
    CHECK(!ss::parse_size("12X", v));
    CHECK(!ss::parse_size("-5", v));
    CHECK(!ss::parse_size("10 MBB", v));
    // One space between the number and the unit is tolerated on purpose.
    CHECK(ss::parse_size("10 MB", v) && v == 10ull * 1024 * 1024);
    // Out of u64 range: reject instead of an undefined double->u64 conversion.
    CHECK(!ss::parse_size("1e30", v));
    CHECK(!ss::parse_size("99999999999999999999", v));
}

void test_escape_control() {
    CHECK(ss::escape_control("plain") == "plain");
    CHECK(ss::escape_control("C:\\Users\\Bob") == "C:\\Users\\Bob");
    CHECK(ss::escape_control("tab\there") == "tab\\x09here");
    CHECK(ss::escape_control(std::string("a\x1b[2J", 5)) == "a\\x1B[2J");
    CHECK(ss::escape_control(std::string(1, '\x7f')) == "\\x7F");
    CHECK(ss::escape_control(std::string("a\0b", 3)) == "a\\x00b");
}

void test_tree_structure() {
    ss::Tree t;
    t.init_root("C:\\");

    const ss::u32 windows = t.add_utf8(0, "Windows", 7, ss::NF_DIR, 0);
    const ss::u32 system32 = t.add_utf8(windows, "System32", 8, ss::NF_DIR, 0);
    const ss::u32 kernel = t.add_utf8(system32, "kernel32.dll", 12, 0, 1000);
    const ss::u32 notes = t.add_utf8(0, "notes.txt", 9, 0, 40);
    t.build_index();

    CHECK(t.count() == 5);
    CHECK(t.is_dir(0) && t.is_dir(windows) && t.is_dir(system32));
    CHECK(!t.is_dir(kernel) && !t.is_dir(notes));
    CHECK(t.child_count(0) == 2);
    CHECK(t.child_count(windows) == 1);
    CHECK(t.child_count(kernel) == 0);

    CHECK(t.path_of(0) == "C:\\");
    CHECK(t.path_of(windows) == "C:\\Windows");
    CHECK(t.path_of(kernel) == "C:\\Windows\\System32\\kernel32.dll");
    CHECK(t.path_of(notes) == "C:\\notes.txt");

    bool found = false;
    CHECK(t.resolve("Windows\\System32", &found) == system32 && found);
    CHECK(t.resolve("windows/system32/kernel32.dll", &found) == kernel && found);
    CHECK(t.resolve("Windows\\Nothing", &found) == 0 && !found);
    CHECK(t.resolve("", &found) == 0 && found);

    t.totalize();
    CHECK(t.size(windows) == 1000);
    CHECK(t.size(system32) == 1000);
    CHECK(t.size(0) == 1040);
    CHECK(t.count_dir() == 3);
    CHECK(t.count_file() == 2);

    const std::vector<ss::u32> dirs = t.top_nodes(2, true);
    CHECK(dirs.size() == 2);
    CHECK(t.size(dirs[0]) == 1000);  // both directories carry the same payload
    const std::vector<ss::u32> files = t.top_nodes(1, false);
    CHECK(files.size() == 1 && files[0] == kernel);

    CHECK(t.find_child(0, "Windows", 7) == windows);
    CHECK(t.find_child(0, "windows", 7) == windows);  // case insensitive
    CHECK(t.find_child(0, "missing", 7) == UINT32_MAX);
}

void test_tree_sanitize() {
    ss::Tree t;
    t.init_root("D:\\");
    const ss::u32 a = t.add_utf8(0, "a", 1, ss::NF_DIR, 0);
    const ss::u32 b = t.add_utf8(a, "b", 1, ss::NF_DIR, 0);
    // b -> a is fine; now point a at b to create a cycle, then cut it.
    t.set_parent(a, b);
    CHECK(t.sanitize());
    CHECK(t.parent(a) == 0 || t.parent(b) == 0);
    CHECK((t.flags(a) & ss::NF_ORPHAN) || (t.flags(b) & ss::NF_ORPHAN));

    ss::Tree clean;
    clean.init_root("D:\\");
    clean.add_utf8(0, "x", 1, 0, 1);
    CHECK(!clean.sanitize());
}

void test_snapshot_roundtrip() {
    ss::Tree t;
    t.init_root("E:\\");
    const ss::u32 dir = t.add_utf8(0, "资料", 6, ss::NF_DIR, 0);
    t.add_utf8(dir, "报告.txt", 10, 0, 4096);
    t.add_utf8(0, "plain.bin", 9, ss::NF_META, 512);
    t.build_index();

    const std::wstring dir_path = temp_dir();
    const std::wstring file = dir_path + L"\\tree.snap";
    const std::string utf8_file = ss::to_utf8(file);

    std::string err;
    CHECK(ss::save_snapshot(t, 0, utf8_file, err));

    ss::Tree loaded;
    ss::u32 root = 12345;
    CHECK(ss::load_snapshot(utf8_file, loaded, root, err));
    CHECK(root == 0);
    CHECK(loaded.count() == t.count());
    CHECK(loaded.path_of(0) == "E:\\");
    // Saving renumbers the subtree breadth-first, so look nodes up by path
    // instead of assuming the original indices survive.
    bool found = false;
    const ss::u32 loaded_dir = loaded.resolve("资料", &found);
    CHECK(found && loaded.is_dir(loaded_dir));
    CHECK(loaded.path_of(loaded_dir) == "E:\\资料");
    const ss::u32 loaded_report = loaded.resolve("资料/报告.txt", &found);
    CHECK(found && loaded.size(loaded_report) == 4096 && !loaded.is_dir(loaded_report));
    const ss::u32 loaded_meta = loaded.resolve("plain.bin", &found);
    CHECK(found && loaded.size(loaded_meta) == 512 && (loaded.flags(loaded_meta) & ss::NF_META));
    CHECK(loaded.size(0) == t.size(0));
    loaded.build_index();
    CHECK(loaded.child_count(0) == 2);
    CHECK(loaded.count_dir() == t.count_dir() && loaded.count_file() == t.count_file());

    quiet_remove(file);
    RemoveDirectoryW(dir_path.c_str());
}

void test_snapshot_subtree() {
    ss::Tree t;
    t.init_root("F:\\");
    const ss::u32 keep = t.add_utf8(0, "keep", 4, ss::NF_DIR, 0);
    t.add_utf8(keep, "one.txt", 7, 0, 10);
    const ss::u32 drop = t.add_utf8(0, "drop", 4, ss::NF_DIR, 0);
    t.add_utf8(drop, "two.txt", 7, 0, 20);
    t.build_index();

    const std::wstring dir_path = temp_dir();
    const std::wstring file = dir_path + L"\\sub.snap";
    const std::string utf8_file = ss::to_utf8(file);

    std::string err;
    CHECK(ss::save_snapshot(t, keep, utf8_file, err));

    ss::Tree loaded;
    ss::u32 root = 0;
    CHECK(ss::load_snapshot(utf8_file, loaded, root, err));
    CHECK(loaded.count() == 2);  // keep + one.txt, no drop branch
    CHECK(loaded.path_of(0) == "keep\\");
    CHECK(loaded.path_of(1) == "keep\\one.txt");

    quiet_remove(file);
    RemoveDirectoryW(dir_path.c_str());
}

void test_snapshot_rejects_garbage() {
    const std::wstring dir_path = temp_dir();
    const std::wstring bad_magic = dir_path + L"\\bad1.snap";
    const std::wstring bad_version = dir_path + L"\\bad2.snap";
    const std::wstring bad_count = dir_path + L"\\bad3.snap";
    const std::wstring truncated = dir_path + L"\\bad4.snap";

    write_file(bad_magic, "NOPE\0\0\0\0");
    write_file(bad_version, std::string("SZEX") + "\x02\x00\x00\x00" + "\x01\x00\x00\x00" +
                                "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00");
    write_file(bad_count, std::string("SZEX") + "\x01\x00\x00\x00" + "\xFF\xFF\xFF\xFF" +
                              "\x00\x00\x00\x00\x00");
    write_file(truncated, std::string("SZEX") + "\x01\x00\x00\x00" + "\x02\x00\x00\x00" +
                             "\x00\x00\x00\x00" + "\x00\x00");

    ss::Tree tree;
    ss::u32 root = 0;
    std::string err;
    CHECK(!ss::load_snapshot(ss::to_utf8(bad_magic), tree, root, err));
    CHECK(!ss::load_snapshot(ss::to_utf8(bad_version), tree, root, err));
    CHECK(!ss::load_snapshot(ss::to_utf8(bad_count), tree, root, err));
    CHECK(!ss::load_snapshot(ss::to_utf8(truncated), tree, root, err));
    CHECK(!err.empty());

    for (const std::wstring& p : {bad_magic, bad_version, bad_count, truncated}) quiet_remove(p);
    RemoveDirectoryW(dir_path.c_str());
}

void test_compare() {
    ss::Tree baseline;
    baseline.init_root("G:\\");
    const ss::u32 b_dir = baseline.add_utf8(0, "data", 4, ss::NF_DIR, 0);
    baseline.add_utf8(b_dir, "a.txt", 5, 0, 10);
    baseline.add_utf8(b_dir, "b.txt", 5, 0, 20);
    baseline.add_utf8(0, "gone.txt", 8, 0, 5);
    baseline.build_index();

    ss::Tree current;
    current.init_root("G:\\");
    const ss::u32 c_dir = current.add_utf8(0, "data", 4, ss::NF_DIR, 0);
    current.add_utf8(c_dir, "a.txt", 5, 0, 10);
    current.add_utf8(c_dir, "b.txt", 5, 0, 30);
    current.add_utf8(c_dir, "new.txt", 7, 0, 7);
    current.build_index();

    const ss::CompareResult r = ss::compare_snapshots(current, 0, baseline, 0, "base.snap", false);
    CHECK(r.compared_files == 3);
    CHECK(r.added.size() == 1 && r.added[0].path == "data\\new.txt" && r.added_bytes == 7);
    CHECK(r.removed.size() == 1 && r.removed[0].path == "gone.txt" && r.removed_bytes == 5);
    CHECK(r.grown.size() == 1 && r.grown[0].path == "data\\b.txt");
    CHECK(r.grown_bytes == 10);
    CHECK(r.shrank.empty());
    CHECK(r.baseline == "base.snap");

    const ss::CompareResult same = ss::compare_snapshots(current, 0, current, 0, "self", false);
    CHECK(same.added.empty() && same.removed.empty() && same.grown.empty() && same.shrank.empty());
}

void test_duplicates() {
    const std::wstring dir = temp_dir();
    const std::string payload = std::string(9000, 'x');       // two identical copies
    const std::string payload2 = std::string(9000, 'x');
    std::string other = payload2;
    other[other.size() - 1] = 'y';                            // same size, different bytes
    const std::string tiny = "tiny";

    write_file(dir + L"\\a.bin", payload);
    write_file(dir + L"\\b.bin", payload2);
    write_file(dir + L"\\c.bin", other);
    write_file(dir + L"\\d.bin", tiny);

    ss::Tree t;
    t.init_root(ss::to_utf8(dir));
    t.add_utf8(0, "a.bin", 5, 0, 9000);
    t.add_utf8(0, "b.bin", 5, 0, 9000);
    t.add_utf8(0, "c.bin", 5, 0, 9000);
    t.add_utf8(0, "d.bin", 5, 0, 4);
    t.build_index();

    ss::DuplicateOptions opt;
    opt.min_size = 1;
    ss::DuplicateResult r;
    std::string err;
    CHECK(ss::find_duplicates(t, 0, opt, r, err));
    CHECK(r.groups.size() == 1);
    CHECK(r.groups[0].nodes.size() == 2);
    CHECK(r.groups[0].size == 9000);
    CHECK(r.wasted_bytes == 9000);
    CHECK(r.hashed_files == 3);  // d.bin is unique in size, so it is never hashed
    CHECK(r.errors == 0);

    // The minimum size filter must exclude everything here.
    opt.min_size = 100000;
    CHECK(ss::find_duplicates(t, 0, opt, r, err));
    CHECK(r.groups.empty() && r.hashed_files == 0 && r.wasted_bytes == 0);

    quiet_remove(dir + L"\\a.bin");
    quiet_remove(dir + L"\\b.bin");
    quiet_remove(dir + L"\\c.bin");
    quiet_remove(dir + L"\\d.bin");
    RemoveDirectoryW(dir.c_str());
}

struct Case {
    const char* name;
    void (*fn)();
};

}  // namespace

int main() {
    const Case cases[] = {
        {"parse_size", test_parse_size},
        {"escape_control", test_escape_control},
        {"tree", test_tree_structure},
        {"sanitize", test_tree_sanitize},
        {"snapshot", test_snapshot_roundtrip},
        {"snapshot_subtree", test_snapshot_subtree},
        {"snapshot_rejects_garbage", test_snapshot_rejects_garbage},
        {"compare", test_compare},
        {"duplicates", test_duplicates},
    };

    for (const Case& c : cases) {
        g_case = c.name;
        const int before = g_failures;
        c.fn();
        std::printf("%-26s %s\n", c.name, g_failures == before ? "ok" : "FAILED");
    }

    std::printf("\n%d checks, %d failure(s)\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
