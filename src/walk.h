// walk.h - directory enumeration fallback that works on any Windows volume.
#pragma once

#include "common.h"
#include "tree.h"

namespace ss {

// Multi threaded NtQueryDirectoryFile walk. root_label is the UTF-8 path the
// tree root is created with (also the enumeration start point).
bool scan_api(const std::string& root_label, const ScanOptions& opt, ScanResult& out,
              std::string& err, const ProgressFn& progress);

}  // namespace ss
