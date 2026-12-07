using System.Globalization;

namespace SizeGui;

/// <summary>
/// All user facing text. English and Chinese sit next to each other so a new
/// string can never ship in one language only; the active one is picked once
/// at startup from <c>--lang</c>, <c>SIZE_GUI_LANG</c> or the Windows display
/// language.
/// </summary>
public static class Strings
{
    private static bool _zh;

    public static bool IsChinese => _zh;

    /// <summary>Value passed to size.exe so progress lines match the UI.</summary>
    public static string CliLanguage => _zh ? "zh" : "en";

    public static void Initialize(string[] args)
    {
        var requested = Environment.GetEnvironmentVariable("SIZE_GUI_LANG");
        for (var i = 0; i < args.Length; i++)
        {
            if (args[i] == "--lang" && i + 1 < args.Length) requested = args[i + 1];
            else if (args[i].StartsWith("--lang=", StringComparison.Ordinal))
                requested = args[i]["--lang=".Length..];
        }

        if (!string.IsNullOrWhiteSpace(requested) &&
            !requested.Equals("auto", StringComparison.OrdinalIgnoreCase))
        {
            _zh = requested.StartsWith("zh", StringComparison.OrdinalIgnoreCase);
            return;
        }
        _zh = CultureInfo.CurrentUICulture.TwoLetterISOLanguageName == "zh";
    }

    private static string L(string en, string zh) => _zh ? zh : en;

    // ---------------------------------------------------------------- window
    public static string Title => L("Size - disk space analyzer", "Size - 磁盘空间分析");
    public static string PathLabel => L("Path", "路径");
    public static string PathAutomation => L("Scan path", "扫描路径");
    public static string Browse => L("Browse…", "浏览…");
    public static string BrowseAutomation => L("Choose folder", "选择文件夹");
    public static string Scan => L("Scan", "扫描");
    public static string ScanTip => L("Start scanning (F5)", "开始扫描 (F5)");
    public static string ScanAutomation => L("Start scan", "开始扫描");
    public static string Cancel => L("Cancel", "取消");
    public static string CancelTip => L("Cancel the scan", "取消扫描");
    public static string Logical => L("Logical size", "逻辑大小");
    public static string LogicalTip => L("Show the logical file length instead of disk allocation",
                                         "显示文件逻辑长度，而不是磁盘占用");
    public static string AdminRun => L("Run as administrator", "以管理员运行");
    public static string AdminActive => L("Running as administrator", "已以管理员运行");
    public static string AdminTip => L("Read $MFT to cut a full-volume scan from seconds to a moment",
                                       "读取 $MFT，把全盘扫描从十几秒降到几秒");
    public static string AdminAutomation => L("Restart as administrator", "以管理员身份重新启动");
    public static string ThemeLight => L("Light", "日间模式");
    public static string ThemeDark => L("Dark", "夜间模式");
    public static string ThemeSystem => L("System", "跟随系统");
    public static string ThemeSystemAutomation => L("Follow the system theme", "跟随系统主题");
    public static string StatusInitial => L("Pick a drive or folder, then click Scan.",
                                            "选择一个磁盘或文件夹，然后点击“扫描”。");
    public static string HintInitial => L("Double-click to open · Backspace to go up",
                                          "双击进入 · Backspace 返回");
    public static string EmptyTitle => L("No data yet", "还没有数据");
    public static string EmptyHint => L("Choose a folder and press Scan; area shows disk usage",
                                        "选择文件夹后点击“扫描”，面积代表占用大小");
    public static string FilterLabel => L("Filter", "筛选");
    public static string SearchTip => L("Filter the current folder by name (Ctrl+F)",
                                        "按名称筛选当前目录（Ctrl+F）");
    public static string SearchAutomation => L("Filter the current folder by name",
                                               "按名称筛选当前目录");
    public static string SearchPlaceholder => L("Type a name to filter…", "输入名称筛选…");
    public static string ColumnName => L("Name", "名称");
    public static string ColumnSize => L("Size", "大小");
    public static string ColumnShare => L("Share", "占比");
    public static string TreeAutomation => L("Folder tree", "目录树");
    public static string ElevatedHint =>
        L("Standard rights: directory walk (~13 s per volume). Run as administrator to read $MFT (~5 s).",
          "标准权限：走目录遍历（约 13 s/全盘）。以管理员运行可读 $MFT（约 5 s）。");

    // ---------------------------------------------------------------- actions
    public static string CliMissing => L("size.exe not found; put it next to this program or in build.",
                                         "找不到 size.exe，请把它放到本程序同目录或 build 目录下。");
    public static string FolderDialogTitle => L("Choose a folder to analyze", "选择要分析的文件夹");
    public static string ElevationCancelled => L("Elevation was cancelled; staying on the directory walk.",
                                                 "提权被取消，继续使用目录遍历模式。");
    public static string PathMissing(string path) => L($"Path does not exist: {path}",
                                                       $"路径不存在：{path}");
    public static string Scanning(string path) => L($"Scanning {path} …", $"正在扫描 {path} …");
    public static string ScanFailed(string message) => L($"Scan failed: {message}",
                                                         $"扫描失败：{message}");
    public static string ScanCancelled => L("Scan cancelled.", "扫描已取消。");
    public static string ScanDone(double seconds, int count) =>
        L($"Scan finished · {seconds:F2} s · {count:N0} entries",
          $"扫描完成 · {seconds:F2} s · {count:N0} 个条目");
    public static string FoundEntries(string count) =>
        L($"Found {count} entries…", $"已发现 {count} 个条目…");
    public static string DirectoryStatus(string path, string size, int visible, string filter) =>
        filter.Length == 0
            ? L($"{path}    {size}    {visible:N0} items",
                $"{path}    {size}    {visible:N0} 个项目")
            : L($"{path}    {size}    {visible:N0} items   filter \"{filter}\"",
                $"{path}    {size}    {visible:N0} 个项目   筛选“{filter}”");
    public static string OtherTiles(int count) => L($"Other {count:N0} items",
                                                    $"其余 {count:N0} 项");
    public static string OtherTilesTip(int count, string size) =>
        L($"Other {count:N0} items, {size}", $"其余 {count:N0} 项，共 {size}");
    public static string OpenFailed(string message) => L($"Cannot open: {message}",
                                                         $"无法打开：{message}");
    public static string RevealFailed(string message) => L($"Cannot open Explorer: {message}",
                                                            $"无法打开资源管理器：{message}");
    public static string Copied(string text) => L($"Copied: {text}", $"已复制：{text}");
    public static string CopyFailed(string message) => L($"Copy failed: {message}",
                                                         $"复制失败：{message}");
    public static string DeleteFailed(string message) => L($"Delete failed: {message}",
                                                            $"删除失败：{message}");
    public static string NotDeleted(string reason) => L($"Not deleted: {reason}",
                                                        $"未删除：{reason}");
    public static string PropertiesFailed(string message) => L($"Cannot show properties: {message}",
                                                               $"无法显示属性：{message}");

    // ------------------------------------------------------------ context menu
    public static string MenuOpen => L("Open", "打开");
    public static string MenuReveal => L("Show in Explorer", "在资源管理器中显示");
    public static string MenuCopyPath => L("Copy path", "复制路径");
    public static string MenuCopyName => L("Copy name", "复制名称");
    public static string MenuDelete => L("Delete (to Recycle Bin)", "删除（移至回收站）");
    public static string MenuProperties => L("Properties", "属性");

    // --------------------------------------------------------- delete reasons
    public static string NoScanResult => L("No scan result is available.", "没有可用的扫描结果。");
    public static string InvalidPath(string message) => L($"Invalid path: {message}",
                                                          $"路径无效：{message}");
    public static string InvalidPathShort => L("Invalid path.", "路径无效。");
    public static string CannotDeleteRoot => L("The scan root cannot be deleted.",
                                               "不能删除扫描根目录。");
    public static string OutsideRoot => L("The target is outside the scanned folder.",
                                          "目标不在扫描目录内。");
    public static string TargetGone => L("The target is gone; rescanning.",
                                         "目标已不存在，正在重新扫描。");

    // --------------------------------------------------------- confirmations
    public static string LaunchConfirm(string path) =>
        L($"This file can run code on your PC:\n\n{path}\n\nRun it anyway?",
          $"此文件可以在本机执行代码：\n\n{path}\n\n仍要运行吗？");
    public static string DeleteConfirm(string path, string size) =>
        L($"Send this to the Recycle Bin?\n\n{path}\n{size}",
          $"要移到回收站吗？\n\n{path}\n{size}");
    public static string CannotDeleteReparse => L(
        "This is a link or junction; delete it from Explorer instead.",
        "这是链接或联接点；请在资源管理器中删除。");
    public static string ConfirmTitle => L("Please confirm", "请确认");

    // ------------------------------------------------------------ scan driver
    public static string CannotStartCli => L("Cannot start size.exe", "无法启动 size.exe");
    public static string ExitCode(int code) => L($"size.exe exited with code {code}",
                                                  $"size.exe 退出码 {code}");
    public static string UnexpectedError => L("Unexpected error", "出现意外错误");

    // -------------------------------------------------------------- tree file
    public static string TreeFileSizeInvalid => L("Unexpected tree file size", "树文件大小异常");
    public static string NotTreeFile => L("This is not a tree file exported by size",
                                          "不是 size 导出的树文件");
    public static string UnsupportedVersion(int version) =>
        L($"Unsupported tree format version {version}", $"不支持的树格式版本 {version}");
    public static string NodeCountInvalid => L("Unexpected node count", "树节点数量异常");
    public static string NamePoolOverflow => L("Name pool out of range", "名字池越界");
    public static string NodeNameInvalid => L("A file name in the tree file is not valid",
                                              "树文件中的文件名不合法");
    public static string TreeFileUntrusted => L("The tree file is a link to another location",
                                                "树文件是指向其他位置的链接");
    public static string TreeRootMismatch(string reported) => L(
        $"The tree root is not the scanned folder: {reported}",
        $"树根与扫描目录不一致：{reported}");
}
