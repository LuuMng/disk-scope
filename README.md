# DiskScope

[简体中文](README.zh-CN.md)

A Windows disk space analyzer. The GUI shows folders and files as a treemap of rectangles whose areas reflect their size, while the CLI provides fast scanning, reporting, and export.

The shipped executables are still named `SizeGui.exe` (GUI) and `size.exe` (CLI).

## Features

- Directory tree plus a treemap view: click a rectangle to select it, double-click to enter a folder or open a file
- Name filter for the current directory (`Ctrl+F`), applied to both the tree and the treemap
- Context menu: open, show in File Explorer, copy path, delete to Recycle Bin, properties
- CLI scanning with sorting, depth limits, and text/JSON/CSV/HTML report export
- Standard-permission directory walking; administrator mode reads the NTFS `$MFT` for faster full-disk scans
- Light, dark, and system themes; Mica material on Windows 11 22H2 and later
- Self-contained single-file GUI and statically linked C++ CLI — no installation required

## Download and quick start

Download `Size-1.0.1-win-x64.zip` from [Releases](https://github.com/LuuMng/disk-scope/releases), extract it, and run `SizeGui.exe`. Choose a drive or folder, then click **Scan**.

Requires Windows 10 1809 or later (Windows 11 recommended). No external dependencies and no administrator rights are needed for normal use.

## Screenshot

![DiskScope main window](docs/screenshot.png)

## CLI usage

```text
size.exe                     Scan C:\ (the default path)
size.exe <path>              Scan the specified directory
size.exe F:\ -m mft          Force NTFS $MFT scanning (same as administrator mode)
size.exe <path> -t 20 -d 2   Show only the top 20 entries, depth 2
size.exe <path> -o out.txt   Write the text report to a file
size.exe <path> -o out.csv   Write a CSV report (format inferred from the extension)
size.exe -h                  Show all options
```

Use `--format text|json|csv|html` to override the extension. `-o` writes the report to a file; without it, the report goes to stdout. The GUI passes `--export` internally and does not use `-o`.

```text
size.exe C:\Users -o report.csv
size.exe C:\Users -o report.html --format html
size.exe C:\ -j > report.json
```

## Permissions

By default, DiskScope walks directories with standard user permissions and scans a full disk in about 13 seconds. Clicking **Run as administrator** restarts the app and reads the NTFS `$MFT`, reducing a full-disk scan to about 5 seconds; this is the only action that triggers a UAC prompt. Administrator mode also includes protected locations such as `$Recycle.Bin` and `System Volume Information`.

## Build from source

Prerequisites:

- Windows 10 1809 or later
- Visual Studio 2022 or later with the **Desktop development with C++** workload
- .NET 10 SDK (for the WPF GUI)

From the repository root, run:

```bat
build.bat         :: Build size.exe (Release, static CRT)
build.bat gui     :: Build the WPF GUI
build.bat asan    :: Build an AddressSanitizer version for debugging
pack.bat          :: Build and package Size-1.0.1-win-x64.zip
```

The CLI can also be built with CMake:

```bat
cmake -S . -B out -A x64
cmake --build out --config Release
```

## Reproducible benchmark

`benchmark.ps1` measures the CLI, not the GUI. It runs a warm-up pass by default, then reports wall-clock seconds for each run:

```powershell
.\benchmark.ps1 -Path "C:\" -Runs 3
```

It always measures `-m api`; when the shell is elevated it also measures `-m mft`. Save the raw runs with:

```powershell
.\benchmark.ps1 -Path "C:\" -Runs 3 -OutFile benchmark-results.csv
```

Use `-Warmup 0` for a first-run/cold-cache measurement. Results depend on hardware, cache state, filesystem type, and elevation, so compare numbers from the same machine and conditions.

## Project layout

```text
src/            C++ source for the CLI
gui/            WPF GUI source
benchmark.ps1   Reproducible CLI timing script
build.bat       CLI / GUI / ASan build scripts
pack.bat        Release packaging script
```

## Notes

- On first run, SmartScreen may warn that the app is unsigned. Choose **More info → Run anyway**.
- Deletions go to the Recycle Bin, so accidental removals can be restored.
- GUI settings are stored in `%APPDATA%\SizeGui\settings.json`; delete that file to restore defaults.
- On systems older than Windows 11 22H2, Mica is unavailable and the GUI falls back to a solid background.

## License

[MIT](LICENSE) © 2026 LuuMng
