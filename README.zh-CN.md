# DiskScope

[English](README.md)

Windows 磁盘空间分析工具。图形界面用矩形面积图展示目录和文件占用，命令行提供快速扫描、报告与导出。

发布包中的程序名仍为 `SizeGui.exe`（图形界面）和 `size.exe`（命令行）。

## 功能

- 目录树 + 面积占用图（treemap），点击色块选中，双击进入目录或打开文件
- 按名称筛选当前目录（`Ctrl+F`），目录树和面积图同步过滤
- 右键菜单：打开、在资源管理器中显示、复制路径、删除到回收站、属性
- 命令行扫描、排序、限制深度，支持文本/JSON/CSV/HTML 报告导出
- 重复文件检测：按 SHA-256 归并内容完全相同的文件（只读取大小相同的文件），给出可回收空间
- 快照对比：保存扫描快照，之后再扫一次即可看出新增、删除、变大、变小
- 中英文界面跟随 Windows 显示语言（可用 `--lang` 覆盖）
- 标准权限遍历磁盘；管理员模式读取 NTFS `$MFT` 以加快全盘扫描
- 日间 / 夜间 / 跟随系统主题；Windows 11 22H2 以上启用 Mica 材质
- 单文件自包含 GUI 与静态链接 C++ 运行库的 CLI，解压即用

## 下载与快速开始

从 [Releases](https://github.com/LuuMng/disk-scope/releases) 下载最新的 `Size-*-win-x64.zip`，解压后双击 `SizeGui.exe`，选择磁盘或文件夹并点击“扫描”。

系统要求：Windows 10 1809 或更高版本（Windows 11 效果最佳）。无需安装依赖，也无需管理员权限。

## 截图

![DiskScope 主界面](docs/screenshot.png)

## 命令行用法

```text
size.exe                     扫描 C:\（默认路径）
size.exe <路径>              扫描指定目录
size.exe F:\ -m mft          强制走 $MFT（等价于管理员模式）
size.exe <路径> -t 20 -d 2   只看前 20 项、深度 2
size.exe <路径> -o out.txt   输出文本报告到文件
size.exe <路径> -o out.csv   输出 CSV（格式按扩展名推断）
size.exe <路径> --dupes      归并内容相同的文件并给出可回收空间
size.exe -h                  查看全部参数
```

用 `--format text|json|csv|html` 可以覆盖扩展名推断。`-o` 写文件，不写则输出到 stdout；GUI 内部使用 `--export`，不依赖 `-o`。

```text
size.exe C:\Users -o report.csv
size.exe C:\Users -o report.html --format html
size.exe C:\ -j > report.json
```

### 重复文件

`--dupes` 只对“大小出现两次以上”的文件计算哈希，所以全盘扫描通常只需要读取很小一部分数据。最小阈值取 `-n`，默认 1 KB。

```text
size.exe D:\photos --dupes -n 1M
size.exe D:\ --dupes -o dupes.json --format json
```

每组只列一次文件清单，可回收总量按每个多余副本累加。

### 快照对比

`--snapshot` 把扫描到的子树写成二进制快照，`--compare` 用之后的扫描与之对比。路径按扫描根目录比较，因此两次要扫描同一个目录。

```text
size.exe D:\projects --snapshot before.snap
size.exe D:\projects --compare before.snap
size.exe D:\projects --compare before.snap -o changes.html --format html
```

文本报告会列出新增、删除、变大、变小最多的文件，JSON/CSV/HTML 携带同样的数据。快照缺失或损坏时退出码为 1。

## 界面语言

命令行和图形界面都跟随 Windows 显示语言：中文系统使用简体中文，其他语言使用英文。需要时可按次覆盖：

```text
size.exe --lang zh
size.exe --lang en --dupes D:\photos
SizeGui.exe --lang en
```

也可以用环境变量 `SIZE_LANG=zh|en`。JSON、CSV、HTML 等机器可读格式固定为英文，避免脚本解析随语言漂移。

## 权限说明

默认使用标准权限，通过目录遍历统计（全盘约 13 秒）。点击“以管理员运行”会重启并读取 NTFS 的 `$MFT`（全盘约 5 秒），只有这一步需要 UAC 确认；管理员模式还能统计 `$Recycle.Bin`、`System Volume Information` 等受保护目录。

## 从源码构建

构建环境：

- Windows 10 1809 或更高版本
- Visual Studio 2022 或更高版本，安装 “使用 C++ 的桌面开发” 工作负载
- .NET 10 SDK（用于 WPF 界面）

在项目根目录执行：

```bat
build.bat         :: 构建命令行 size.exe（Release，静态 CRT）
build.bat gui     :: 构建图形界面
build.bat asan    :: 构建 AddressSanitizer 版本，用于调试
test.bat          :: 构建并运行命令行单元测试
pack.bat          :: 构建并打包为 Size-<version>-win-x64.zip
```

也可以用 CMake 构建命令行部分，并通过 CTest 运行测试：

```bat
cmake -S . -B out -A x64
cmake --build out --config Release
ctest --test-dir out -C Release --output-on-failure
```

GitHub Actions 在 `windows-latest` 上执行同样的步骤，另外还会 `dotnet build` 图形界面，并跑 JSON/CSV/HTML、重复文件、快照对比的冒烟测试，工作流在 `.github/workflows/ci.yml`。

## 可复现基准

`benchmark.ps1` 只测量 CLI，不测 GUI。默认先跑一次预热，再记录每轮的墙钟耗时：

```powershell
.\benchmark.ps1 -Path "C:\" -Runs 3
```

脚本始终测量 `-m api`；如果当前 PowerShell 已提权，也会测量 `-m mft`。保存原始结果：

```powershell
.\benchmark.ps1 -Path "C:\" -Runs 3 -OutFile benchmark-results.csv
```

用 `-Warmup 0` 测量首次/冷缓存。结果受硬件、缓存状态、文件系统和权限影响，请在同一机器和相同条件下比较。

## 项目结构

```text
src/            命令行程序 C++ 源码
gui/            WPF 图形界面源码
tests/          命令行单元测试（不依赖第三方框架）
benchmark.ps1   CLI 耗时基准脚本
build.bat       CLI / GUI / ASan 构建脚本
test.bat        单元测试构建与运行
pack.bat        发布打包脚本
```

## 注意事项

- 发布包尚未代码签名，可能被 SmartScreen 拦截。先运行
  `Get-FileHash .\Size-*-win-x64.zip -Algorithm SHA256`，与发布说明里的校验值比对，再决定是否选择“更多信息 → 仍要运行”
- 报告（text、JSON、CSV、HTML）包含绝对路径与用户名，分享报告或截图前请自行确认
- 删除操作走回收站，误删可从回收站还原；打开文件走系统关联，可执行文件与快捷方式会先弹出确认
- 界面设置保存在 `%APPDATA%\SizeGui\settings.json`，删除即恢复默认
- 低于 Windows 11 22H2 的系统不会启用 Mica 材质，界面自动退回纯色背景

## 许可证

[MIT](LICENSE) © 2026 LuuMng
