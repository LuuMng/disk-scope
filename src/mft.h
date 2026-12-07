// mft.h - direct NTFS $MFT reader.
#pragma once

#include "common.h"
#include "tree.h"

namespace ss {

// Reads the master file table straight off the volume. Requires administrator
// rights; returns false with a human readable reason otherwise.
bool scan_mft(wchar_t drive, const ScanOptions& opt, ScanResult& out,
              std::string& err, const ProgressFn& progress);

// True when the volume is NTFS (the only file system with a usable $MFT).
bool volume_is_ntfs(wchar_t drive);

// Parses `iters` deliberately corrupted file records through the same code path
// the scanner uses. Returns how many $FILE_NAME links survived. No I/O and no
// side effects: it exists so a sanitizer build can prove the parser never steps
// outside a record.
u64 self_test_mft(unsigned iters, unsigned seed);

}  // namespace ss
