// report.h - console rendering.
#pragma once

#include "common.h"
#include "tree.h"

namespace ss {

enum class ReportFormat { Text, Json, Csv, Html };

struct ReportOptions {
    u32 top = 15;
    int depth = 3;
    u32 per_level = 8;
    u64 min_size = 0;
    ReportFormat format = ReportFormat::Text;
    std::string output;  // empty writes to stdout
    bool show_tree = true;
    bool show_meta = false;
};

bool print_report(const ScanResult& res, u32 root, const ReportOptions& ro,
                  const std::string& target, const ScanOptions& so);

}  // namespace ss
