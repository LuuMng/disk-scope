using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Runtime.InteropServices;
using System.Text.RegularExpressions;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Media.Animation;
using System.Windows.Media.Effects;

namespace SizeGui;

public partial class MainWindow : Window
{
    private readonly string _cli;
    private readonly Style _crumbStyle;
    private readonly Dictionary<int, Brush> _brushes = new();

    private static readonly Regex WalkRx = new(@"([\d,]+)\s+(?:entries|个条目)",
                                               RegexOptions.Compiled);
    private static readonly Regex MftRx = new(@"([\d.]+)%", RegexOptions.Compiled);

    // Palette dependent; reloaded from the active theme dictionary.
    private Brush _dirBrush = Brushes.SteelBlue;
    private Brush _otherBrush = Brushes.Gray;
    private Brush _tileText = Brushes.White;
    private Brush _innerEdge = Brushes.Transparent;
    private Brush _faintBrush = Brushes.Gray;
    private Brush _selectionBrush = Brushes.White;
    private Brush[] _fileBrushes = [Brushes.SteelBlue];

    private sealed class TileVisual
    {
        public required Border Border { get; init; }
        public required bool Inner { get; init; }

        /// <summary>Background to put back when the tile loses the selection.</summary>
        public Brush? RestoreBackground { get; set; }
    }

    // Every tile currently on the canvas, so a click can repaint one selection
    // instead of rebuilding the whole treemap.
    private readonly Dictionary<int, TileVisual> _tileVisuals = new();

    private static readonly Effect SelectionGlow = CreateSelectionGlow();

    private NodeStore? _store;
    private TreeItem? _treeRoot;
    private readonly Dictionary<int, TreeItem> _treeIndex = new();

    // Normalized path the user asked to scan. Delete checks use it as the
    // boundary instead of trusting the tree's root label, which for an $MFT
    // subdirectory scan is a relative path somewhere under the volume root.
    private string _scanRoot = string.Empty;

    private int _current = -1;
    private int _selected = -1;
    private bool _busy;
    private bool _syncingThemeUi;
    private bool _syncingSelection;
    private CancellationTokenSource? _scanCts;
    private string _filter = string.Empty;

    private static Effect CreateSelectionGlow()
    {
        var glow = new DropShadowEffect
        {
            Color = Colors.Black,
            BlurRadius = 16,
            ShadowDepth = 0,
            Opacity = 0.65,
        };
        glow.Freeze();
        return glow;
    }

    public MainWindow()
    {
        InitializeComponent();
        ApplyLanguage();
        FitToWorkArea();
        _cli = ScanRunner.FindCli();
        _crumbStyle = (Style)FindResource("CrumbButton");

        LoadThemeBrushes();
        SyncThemeUi();
        ThemeService.Changed += OnThemeChanged;

        Loaded += OnLoaded;
        Closed += (_, _) =>
        {
            ThemeService.Changed -= OnThemeChanged;
            _scanCts?.Cancel();
        };
        TreemapCanvas.SizeChanged += (_, _) => RenderTreemap();
        TreemapCanvas.MouseLeftButtonDown += (_, e) =>
        {
            // Clicking the empty area clears the selection.
            if (ReferenceEquals(e.OriginalSource, TreemapCanvas)) Select(-1);
        };
        ItemTree.MouseDoubleClick += ItemTree_MouseDoubleClick;
        ItemTree.SelectedItemChanged += (_, e) =>
        {
            if (_syncingSelection || e.NewValue is not TreeItem item) return;
            Select(item.Node);
        };
        ItemTree.PreviewMouseRightButtonDown += ItemTree_PreviewMouseRightButtonDown;
        ItemTree.MouseRightButtonUp += ItemTree_MouseRightButtonUp;
        TreemapCanvas.MouseRightButtonUp += TreemapCanvas_MouseRightButtonUp;
        PreviewKeyDown += OnPreviewKeyDown;
    }

    /// <summary>Pushes the active language into every static surface once.</summary>
    private void ApplyLanguage()
    {
        Title = Strings.Title;
        AutomationProperties.SetName(this, Strings.Title);

        PathLabel.Text = Strings.PathLabel;
        AutomationProperties.SetName(PathBox, Strings.PathAutomation);

        BrowseButton.Content = Strings.Browse;
        AutomationProperties.SetName(BrowseButton, Strings.BrowseAutomation);

        ScanButton.Content = Strings.Scan;
        ScanButton.ToolTip = Strings.ScanTip;
        AutomationProperties.SetName(ScanButton, Strings.ScanAutomation);

        LogicalCheck.Content = Strings.Logical;
        LogicalCheck.ToolTip = Strings.LogicalTip;

        AdminButton.Content = Strings.AdminRun;
        AdminButton.ToolTip = Strings.AdminTip;
        AutomationProperties.SetName(AdminButton, Strings.AdminAutomation);

        ThemeLightButton.ToolTip = Strings.ThemeLight;
        AutomationProperties.SetName(ThemeLightButton, Strings.ThemeLight);
        ThemeDarkButton.ToolTip = Strings.ThemeDark;
        AutomationProperties.SetName(ThemeDarkButton, Strings.ThemeDark);
        ThemeSystemButton.ToolTip = Strings.ThemeSystem;
        AutomationProperties.SetName(ThemeSystemButton, Strings.ThemeSystemAutomation);

        StatusText.Text = Strings.StatusInitial;
        HintText.Text = Strings.HintInitial;

        EmptyTitle.Text = Strings.EmptyTitle;
        EmptySubtitle.Text = Strings.EmptyHint;

        FilterLabel.Text = Strings.FilterLabel;
        SearchBox.ToolTip = Strings.SearchTip;
        AutomationProperties.SetName(SearchBox, Strings.SearchAutomation);
        SearchPlaceholder.Text = Strings.SearchPlaceholder;

        NameHeader.Text = Strings.ColumnName;
        SizeHeader.Text = Strings.ColumnSize;
        ShareHeader.Text = Strings.ColumnShare;
        AutomationProperties.SetName(ItemTree, Strings.TreeAutomation);
        ItemTree.InvalidateVisual();
    }

    /// <summary>Keeps the window inside the work area on smaller displays.</summary>
    private void FitToWorkArea()
    {
        var work = SystemParameters.WorkArea;
        Width = Math.Max(MinWidth, Math.Min(Width, work.Width - 80));
        Height = Math.Max(MinHeight, Math.Min(Height, work.Height - 80));
        Left = work.Left + (work.Width - Width) / 2;
        Top = work.Top + (work.Height - Height) / 2;
    }

    private void LoadThemeBrushes()
    {
        _dirBrush = (Brush)FindResource("TileDir");
        _otherBrush = (Brush)FindResource("TileOther");
        _tileText = (Brush)FindResource("TileText");
        _selectionBrush = (Brush)FindResource("TileText");
        _innerEdge = (Brush)FindResource("TileEdge");
        _faintBrush = (Brush)FindResource("FaintBrush");
        _fileBrushes =
        [
            (Brush)FindResource("File1"),
            (Brush)FindResource("File2"),
            (Brush)FindResource("File3"),
            (Brush)FindResource("File4"),
            (Brush)FindResource("File5"),
            (Brush)FindResource("File6"),
            (Brush)FindResource("File7"),
            (Brush)FindResource("File8"),
        ];
        _brushes.Clear();
    }

    private void OnThemeChanged()
    {
        LoadThemeBrushes();
        SyncThemeUi();
        ApplyWindowChrome();
        if (_store is not null) RenderAll();
        FadeContent();
    }

    [DllImport("dwmapi.dll")]
    private static extern int DwmSetWindowAttribute(IntPtr hwnd, int attribute, ref int value, int size);

    [StructLayout(LayoutKind.Sequential)]
    private struct Margins
    {
        public int Left;
        public int Right;
        public int Top;
        public int Bottom;
    }

    [DllImport("dwmapi.dll")]
    private static extern int DwmExtendFrameIntoClientArea(IntPtr hwnd, ref Margins margins);

    /// <summary>
    /// Applies the Windows 11 window treatments: dark title bar, rounded frame
    /// corners and the Mica backdrop that the translucent chrome sits on.
    /// </summary>
    private void ApplyWindowChrome()
    {
        var handle = new WindowInteropHelper(this).Handle;
        if (handle == IntPtr.Zero) return;

        var dark = ThemeService.IsDark ? 1 : 0;
        // 20 is DWMWA_USE_IMMERSIVE_DARK_MODE on Win10 2004+; 19 on older builds.
        if (DwmSetWindowAttribute(handle, 20, ref dark, sizeof(int)) != 0)
            DwmSetWindowAttribute(handle, 19, ref dark, sizeof(int));

        // DWMWA_WINDOW_CORNER_PREFERENCE, DWMWCP_ROUND (Windows 11 only).
        var corner = 2;
        DwmSetWindowAttribute(handle, 33, ref corner, sizeof(int));

        // DWMWA_SYSTEMBACKDROP_TYPE, DWMSBT_MAINWINDOW == Mica (22H2 and later).
        if (Environment.OSVersion.Version.Build >= 22621)
        {
            var backdrop = 2;
            if (DwmSetWindowAttribute(handle, 38, ref backdrop, sizeof(int)) == 0)
            {
                // A plain Win32 window only gets Mica behind its frame; extending
                // the frame to the whole client area is what puts it under the UI.
                var margins = new Margins { Left = -1, Right = -1, Top = -1, Bottom = -1 };
                DwmExtendFrameIntoClientArea(handle, ref margins);

                Background = Brushes.Transparent;
                if (PresentationSource.FromVisual(this) is HwndSource source)
                    source.CompositionTarget.BackgroundColor = Colors.Transparent;
            }
        }
    }

    /// <summary>
    /// Short opacity dip so a palette swap reads as a transition instead of a
    /// flash, the way Fluent theme changes animate.
    /// </summary>
    private void FadeContent()
    {
        var animation = new DoubleAnimation(0.45, 1.0, TimeSpan.FromMilliseconds(260))
        {
            EasingFunction = new CubicEase { EasingMode = EasingMode.EaseOut },
        };
        RootPanel.BeginAnimation(OpacityProperty, animation);
    }

    private void SyncThemeUi()
    {
        _syncingThemeUi = true;
        ThemeLightButton.IsChecked = ThemeService.Mode == AppTheme.Light;
        ThemeDarkButton.IsChecked = ThemeService.Mode == AppTheme.Dark;
        ThemeSystemButton.IsChecked = ThemeService.Mode == AppTheme.System;
        _syncingThemeUi = false;
    }

    private void Theme_Checked(object sender, RoutedEventArgs e)
    {
        if (_syncingThemeUi) return;
        if (sender is RadioButton button && button.Tag is string tag &&
            Enum.TryParse<AppTheme>(tag, ignoreCase: true, out var mode))
        {
            ThemeService.SetMode(mode);
        }
    }

    private static Brush Frozen(Color c)
    {
        var brush = new SolidColorBrush(c);
        brush.Freeze();
        return brush;
    }

    protected override void OnSourceInitialized(EventArgs e)
    {
        base.OnSourceInitialized(e);
        if (PresentationSource.FromVisual(this) is HwndSource source) source.AddHook(WndProc);
    }

    private IntPtr WndProc(IntPtr hwnd, int msg, IntPtr wParam, IntPtr lParam, ref bool handled)
    {
        const int WM_SETTINGCHANGE = 0x001A;
        if (msg == WM_SETTINGCHANGE && ThemeService.Mode == AppTheme.System)
        {
            // Explorer broadcasts "ImmersiveColorSet" when light/dark flips.
            var area = lParam == IntPtr.Zero ? null : Marshal.PtrToStringUni(lParam);
            if (area is "ImmersiveColorSet")
                Dispatcher.BeginInvoke(ThemeService.RefreshSystemTheme);
        }
        return IntPtr.Zero;
    }

    private void OnLoaded(object sender, RoutedEventArgs e)
    {
        ApplyWindowChrome();

        if (!File.Exists(_cli))
            StatusText.Text = Strings.CliMissing;

        if (ScanRunner.IsElevated())
        {
            AdminButton.Content = Strings.AdminActive;
            AdminButton.IsEnabled = false;
        }
        else
        {
            HintText.Text = Strings.ElevatedHint;
        }
    }

    // ------------------------------------------------------------------ actions

    private void Browse_Click(object sender, RoutedEventArgs e)
    {
        var dialog = new Microsoft.Win32.OpenFolderDialog { Title = Strings.FolderDialogTitle };
        var current = PathBox.Text.Trim().Trim('"');
        if (Directory.Exists(current)) dialog.InitialDirectory = current;
        if (dialog.ShowDialog(this) != true) return;
        PathBox.Text = dialog.FolderName;
        _ = ScanAsync();
    }

    private void Scan_Click(object sender, RoutedEventArgs e)
    {
        if (_busy)
        {
            _scanCts?.Cancel();
            return;
        }
        _ = ScanAsync();
    }

    private void PathBox_KeyDown(object sender, KeyEventArgs e)
    {
        if (e.Key == Key.Enter) _ = ScanAsync();
    }

    private void Admin_Click(object sender, RoutedEventArgs e)
    {
        if (!ScanRunner.RelaunchElevated())
        {
            StatusText.Text = Strings.ElevationCancelled;
            return;
        }
        Application.Current.Shutdown();
    }

    private async Task ScanAsync()
    {
        if (_busy) return;

        var path = PathBox.Text.Trim().Trim('"');
        if (path.Length == 0) return;
        if (!Directory.Exists(path))
        {
            StatusText.Text = Strings.PathMissing(path);
            return;
        }
        string scanRoot;
        try
        {
            scanRoot = Path.TrimEndingDirectorySeparator(Path.GetFullPath(path));
        }
        catch (Exception ex)
        {
            StatusText.Text = Strings.InvalidPath(ex.Message);
            return;
        }

        _busy = true;
        _scanCts = new CancellationTokenSource();
        var ct = _scanCts.Token;
        ScanButton.Content = Strings.Cancel;
        ScanButton.ToolTip = Strings.CancelTip;
        BrowseButton.IsEnabled = false;
        SearchBox.IsEnabled = false;
        ScanProgress.Visibility = Visibility.Visible;
        ScanProgress.IsIndeterminate = true;
        StatusText.Text = Strings.Scanning(path);

        var treeFile = string.Empty;
        try
        {
            var logical = LogicalCheck.IsChecked == true;
            var outcome = await ScanRunner.RunAsync(_cli, path, logical,
                line => Dispatcher.BeginInvoke(() => ApplyProgress(line)), ct);
            treeFile = outcome.TreeFile;

            if (!outcome.Ok)
            {
                StatusText.Text = Strings.ScanFailed(outcome.Message);
                return;
            }

            var store = NodeStore.Load(outcome.TreeFile, logical);
            // Tie the tree to the path the user typed: a replaced export could
            // otherwise claim a different root for path-based actions.
            var reportedRoot = store.PathOf(store.Root);
            if (!Path.IsPathFullyQualified(reportedRoot) ||
                !string.Equals(Path.TrimEndingDirectorySeparator(reportedRoot), scanRoot,
                               StringComparison.OrdinalIgnoreCase))
            {
                StatusText.Text = Strings.ScanFailed(Strings.TreeRootMismatch(reportedRoot));
                return;
            }
            _store = store;
            _scanRoot = scanRoot;
            _current = store.Root;
            _selected = -1;
            _brushes.Clear();
            RenderAll();
            FadeContent();
            HintText.Text = Strings.ScanDone(outcome.Seconds, store.Count);
        }
        catch (OperationCanceledException)
        {
            StatusText.Text = Strings.ScanCancelled;
        }
        catch (Exception ex)
        {
            StatusText.Text = Strings.ScanFailed(ex.Message);
        }
        finally
        {
            if (treeFile.Length > 0) ScanRunner.TryDelete(treeFile);
            _scanCts?.Dispose();
            _scanCts = null;
            _busy = false;
            ScanButton.Content = Strings.Scan;
            ScanButton.ToolTip = Strings.ScanTip;
            ScanButton.IsEnabled = true;
            BrowseButton.IsEnabled = true;
            SearchBox.IsEnabled = true;
            ScanProgress.Visibility = Visibility.Collapsed;
            ScanProgress.IsIndeterminate = true;
        }
    }

    private void ApplyProgress(string line)
    {
        if (line.Contains("$MFT", StringComparison.Ordinal))
        {
            var match = MftRx.Match(line);
            if (match.Success && double.TryParse(match.Groups[1].Value, NumberStyles.Float,
                                                 CultureInfo.InvariantCulture, out var pct))
            {
                ScanProgress.IsIndeterminate = false;
                ScanProgress.Value = Math.Clamp(pct, 0, 100);
            }
            StatusText.Text = line.Trim();
            return;
        }

        var walk = WalkRx.Match(line);
        if (walk.Success)
        {
            StatusText.Text = Strings.FoundEntries(walk.Groups[1].Value);
            return;
        }

        if (line.StartsWith("size:", StringComparison.Ordinal) ||
            line.StartsWith("mft:", StringComparison.Ordinal))
            StatusText.Text = line.Trim();
    }

    private void SearchBox_TextChanged(object sender, TextChangedEventArgs e)
    {
        _filter = SearchBox.Text.Trim();
        SearchPlaceholder.Visibility = SearchBox.Text.Length == 0
            ? Visibility.Visible
            : Visibility.Collapsed;
        if (_store is null) return;
        BuildTree();
        RenderTreemap();
        ShowDirectoryStatus();
    }

    private bool MatchesFilter(int node)
    {
        if (_filter.Length == 0) return true;
        return _store is not null &&
               _store.Name(node).Contains(_filter, StringComparison.OrdinalIgnoreCase);
    }

    // --------------------------------------------------------------- rendering

    private void RenderAll()
    {
        if (_store is null) return;
        EmptyHint.Visibility = Visibility.Collapsed;
        RenderBreadcrumb();
        BuildTree();
        RenderTreemap();
        ShowDirectoryStatus();
    }

    private void ShowDirectoryStatus()
    {
        if (_store is null) return;
        var pathText = _store.PathOf(_current);
        if (pathText.Length > 3) pathText = pathText.TrimEnd('\\');

        var visible = 0;
        foreach (var child in _store.Children(_current))
        {
            if (_filter.Length == 0 || MatchesFilter(child)) visible++;
        }
        StatusText.Text = Strings.DirectoryStatus(pathText, Fmt.Size(_store.Size(_current)),
                                                  visible, _filter);
    }

    private void ShowSelectionStatus()
    {
        if (_store is null) return;
        if (_selected < 0 || _selected >= _store.Count)
        {
            ShowDirectoryStatus();
            return;
        }
        StatusText.Text = $"{_store.PathOf(_selected)}    {Fmt.Size(_store.Size(_selected))}";
    }

    private void RenderBreadcrumb()
    {
        CrumbPanel.Children.Clear();
        if (_store is null) return;

        var chain = _store.Chain(_current);
        for (var i = 0; i < chain.Count; i++)
        {
            if (i > 0)
            {
                CrumbPanel.Children.Add(new TextBlock
                {
                    Text = "›",
                    Foreground = _faintBrush,
                    Margin = new Thickness(3, 0, 3, 0),
                    VerticalAlignment = VerticalAlignment.Center,
                    FontSize = 13,
                });
            }

            var node = chain[i];
            var text = _store.Name(node).TrimEnd('\\');
            if (text.Length == 0) text = _store.Name(node);

            var button = new Button
            {
                Content = text,
                Style = _crumbStyle,
                Tag = node,
            };
            button.Click += (s, _) =>
            {
                if (s is Button b && b.Tag is int target) NavigateTo(target);
            };
            CrumbPanel.Children.Add(button);
        }
    }

    /// <summary>
    /// Rebuilds the right hand tree with the current directory at its root.
    /// Children load on demand, so this stays cheap even on a full volume.
    /// </summary>
    private void BuildTree()
    {
        _treeIndex.Clear();
        _treeRoot = null;
        if (_store is null || _current < 0)
        {
            ItemTree.ItemsSource = null;
            return;
        }

        var rootLabel = _store.Name(_current);
        if (rootLabel.Length > 3) rootLabel = rootLabel.TrimEnd('\\');

        Func<int, bool>? include = _filter.Length > 0 ? (Func<int, bool>)MatchesFilter : null;
        _treeRoot = new TreeItem(_store, _current, _store.Size(_current), null, ExpandTreeItem,
                                 BrushFor, include)
        {
            Name = rootLabel,
        };
        _treeIndex[_current] = _treeRoot;
        ItemTree.ItemsSource = new[] { _treeRoot };
        _treeRoot.IsExpanded = true;  // opening the root populates the first level
    }

    private void ExpandTreeItem(TreeItem item)
    {
        item.Expand();
        foreach (var child in item.Children) _treeIndex[child.Node] = child;
    }

    /// <summary>
    /// Expands the ancestors of <paramref name="node"/> and marks it selected,
    /// so picking a tile in the treemap is mirrored in the tree.
    /// </summary>
    private void RevealInTree(int node)
    {
        if (_store is null || _treeRoot is null || node < 0) return;
        if (!_treeRoot.Contains(node)) return;

        var chain = new List<int>();
        var cursor = node;
        while (cursor != _current && cursor >= 0 && cursor < _store.Count && chain.Count < 512)
        {
            chain.Add(cursor);
            var parent = _store.ParentOf(cursor);
            if (parent == cursor) break;
            cursor = parent;
        }
        chain.Reverse();

        var item = _treeRoot;
        foreach (var id in chain)
        {
            if (item is null) return;
            if (!_treeIndex.TryGetValue(id, out var next))
            {
                item.IsExpanded = true;  // materialise this level, then retry
                if (!_treeIndex.TryGetValue(id, out next)) return;
            }
            item = next;
        }
        if (item is not null) item.IsSelected = true;
    }

    private void RenderTreemap()
    {
        TreemapCanvas.Children.Clear();
        _tileVisuals.Clear();
        if (_store is null || _current < 0) return;

        var width = TreemapCanvas.ActualWidth;
        var height = TreemapCanvas.ActualHeight;
        if (width < 60 || height < 60) return;

        var kids = new List<(int Node, long Size)>();
        foreach (var child in _store.Children(_current))
        {
            if (_filter.Length > 0 && !MatchesFilter(child)) continue;
            var size = _store.Size(child);
            if (size > 0) kids.Add((child, size));
        }
        if (kids.Count == 0) return;
        kids.Sort((a, b) => b.Size.CompareTo(a.Size));

        long total = 0;
        foreach (var kid in kids) total += kid.Size;
        if (total <= 0) return;

        // Only blocks a human can actually see; the rest collapses into one tile.
        var minArea = total / 2200;
        var items = new List<(int Node, double Weight)>();
        long shown = 0;
        foreach (var kid in kids)
        {
            if (items.Count >= 80) break;
            if (items.Count > 0 && kid.Size < minArea) break;
            items.Add((kid.Node, kid.Size));
            shown += kid.Size;
        }
        if (shown < total) items.Add((-1, total - shown));

        var tiles = Treemap.Layout(items, new Rect(2, 2, width - 4, height - 4));
        var otherCount = kids.Count - (items.Count - (shown < total ? 1 : 0));

        foreach (var tile in tiles)
        {
            var r = tile.Rect;
            if (r.Width < 1 || r.Height < 1) continue;

            var isOther = tile.Node < 0;
            var box = new Border
            {
                Width = Math.Max(1, r.Width - 1.5),
                Height = Math.Max(1, r.Height - 1.5),
                Background = isOther ? _otherBrush : BrushFor(tile.Node),
                CornerRadius = new CornerRadius(3),
                ClipToBounds = true,
                SnapsToDevicePixels = true,
                Tag = tile.Node,
            };
            Canvas.SetLeft(box, r.X);
            Canvas.SetTop(box, r.Y);

            if (r.Width > 56 && r.Height > 18)
            {
                var name = isOther ? Strings.OtherTiles(otherCount) : _store.Name(tile.Node);
                var size = Fmt.Size(isOther ? total - shown : _store.Size(tile.Node));
                box.Child = new TextBlock
                {
                    Text = r.Width > 160 ? $"{name}   {size}" : name,
                    FontSize = 11.5,
                    FontWeight = FontWeights.SemiBold,
                    Foreground = _tileText,
                    TextTrimming = TextTrimming.CharacterEllipsis,
                    Margin = new Thickness(7, 3, 7, 0),
                    VerticalAlignment = VerticalAlignment.Top,
                };
            }

            box.ToolTip = isOther
                ? Strings.OtherTilesTip(otherCount, Fmt.Size(total - shown))
                : $"{_store.PathOf(tile.Node)}\n{Fmt.Size(_store.Size(tile.Node))}";

            box.MouseLeftButtonDown += (s, e) =>
            {
                if (s is not Border b || b.Tag is not int node || node < 0) return;
                if (e.ClickCount == 2) OpenOrEnter(node);
                else Select(node);
            };

            box.MouseRightButtonUp += (s, e) =>
            {
                if (s is not Border b || b.Tag is not int node || node < 0) return;
                Select(node);
                ShowMenu(BuildItemMenu(node), b);
                e.Handled = true;
            };

            TreemapCanvas.Children.Add(box);
            if (!isOther) _tileVisuals[tile.Node] = new TileVisual { Border = box, Inner = false };

            // Second level goes on top of the tile; drawing it before the tile
            // would just hide it behind the tile background.
            if (!isOther && _store.IsDir(tile.Node) && r.Width > 90 && r.Height > 72)
                DrawChildren(tile.Node, r);
        }

        ApplySelection();
    }

    /// <summary>
    /// Repaints only the selection chrome. Cheap enough to run on every click,
    /// and it keeps both levels of tiles consistent (the old code only rebuilt
    /// the outer tiles, so clicks on an inner tile gave no feedback at all).
    /// </summary>
    private void ApplySelection()
    {
        foreach (var (node, visual) in _tileVisuals)
        {
            var border = visual.Border;
            if (node == _selected)
            {
                // Three cues at once: a bright ring, a soft glow and a lighter
                // fill, so the pick stands out on light and dark tiles alike.
                visual.RestoreBackground ??= border.Background;
                border.Background = Lighten(visual.RestoreBackground);
                border.BorderBrush = _selectionBrush;
                border.BorderThickness = new Thickness(visual.Inner ? 1.6 : 2.2);
                border.Effect = SelectionGlow;
                Panel.SetZIndex(border, 10);
            }
            else
            {
                if (visual.RestoreBackground is not null)
                {
                    border.Background = visual.RestoreBackground;
                    visual.RestoreBackground = null;
                }
                border.BorderBrush = visual.Inner ? _innerEdge : null;
                border.BorderThickness = new Thickness(visual.Inner ? 0.6 : 0);
                border.Effect = null;
                Panel.SetZIndex(border, 0);
            }
        }
    }

    private static Brush Lighten(Brush? source)
    {
        if (source is not SolidColorBrush solid) return source ?? Brushes.Transparent;
        var c = solid.Color;
        var lifted = Color.FromRgb(
            (byte)Math.Min(255, c.R + (255 - c.R) * 0.24),
            (byte)Math.Min(255, c.G + (255 - c.G) * 0.24),
            (byte)Math.Min(255, c.B + (255 - c.B) * 0.24));
        var brush = new SolidColorBrush(lifted);
        brush.Freeze();
        return brush;
    }

    /// <summary>Draws the direct children of <paramref name="node"/> inside its tile.</summary>
    private void DrawChildren(int node, Rect outer)
    {
        if (_store is null) return;

        var inner = new Rect(outer.X + 2.5, outer.Y + 19, outer.Width - 5, outer.Height - 22);
        if (inner.Width < 18 || inner.Height < 14) return;

        var kids = SubItems(node);
        if (kids.Count == 0) return;

        long total = 0;
        foreach (var kid in kids) total += kid.Size;
        if (total <= 0) return;

        var items = new List<(int Node, double Weight)>();
        long shown = 0;
        foreach (var kid in kids)
        {
            if (items.Count >= 20) break;
            if (items.Count > 0 && kid.Size < total / 800) break;
            items.Add((kid.Node, kid.Size));
            shown += kid.Size;
        }
        if (shown < total) items.Add((-1, total - shown));

        foreach (var tile in Treemap.Layout(items, inner))
        {
            var sub = tile.Rect;
            if (sub.Width < 1.5 || sub.Height < 1.5) continue;

            var isOther = tile.Node < 0;
            var border = new Border
            {
                // A 2 px gap keeps sibling blocks readable at 100% scaling, where
                // a hairline stroke disappears into anti-aliasing.
                Width = Math.Max(1, sub.Width - 2),
                Height = Math.Max(1, sub.Height - 2),
                Background = isOther ? _otherBrush : InnerBrushFor(tile.Node),
                CornerRadius = new CornerRadius(2),
                BorderBrush = _innerEdge,
                BorderThickness = new Thickness(0.8),
                Opacity = 0.96,
                Tag = tile.Node,
            };
            Canvas.SetLeft(border, sub.X);
            Canvas.SetTop(border, sub.Y);

            if (!isOther)
            {
                border.ToolTip = $"{_store.PathOf(tile.Node)}\n{Fmt.Size(_store.Size(tile.Node))}";
                border.MouseLeftButtonDown += (s, e) =>
                {
                    if (s is not Border b || b.Tag is not int target || target < 0) return;
                    if (e.ClickCount == 2) OpenOrEnter(target);
                    else Select(target);
                    // Keep the click here: the parent card would also select itself.
                    e.Handled = true;
                };
                border.MouseRightButtonUp += (s, e) =>
                {
                    if (s is not Border b || b.Tag is not int target || target < 0) return;
                    Select(target);
                    ShowMenu(BuildItemMenu(target), b);
                    e.Handled = true;
                };
            }

            TreemapCanvas.Children.Add(border);
            if (!isOther) _tileVisuals[tile.Node] = new TileVisual { Border = border, Inner = true };
        }
    }

    /// <summary>
    /// Children of <paramref name="node"/> for the inside of a tile, skipping
    /// chains of single-child directories so "tests\piyingxi" shows its real
    /// contents instead of one blank rectangle.
    /// </summary>
    private List<(int Node, long Size)> SubItems(int node, int depth = 0)
    {
        if (_store is null) return [];

        var kids = new List<(int Node, long Size)>();
        foreach (var child in _store.Children(node))
        {
            var size = _store.Size(child);
            if (size > 0) kids.Add((child, size));
        }
        if (kids.Count == 0) return kids;
        kids.Sort((a, b) => b.Size.CompareTo(a.Size));

        // A folder dominated by one child would paint a single flat rectangle:
        // descend into that child so the inside of a tile shows real structure
        // instead of one colour. Deep chains and 90%+ shares both qualify.
        long total = 0;
        foreach (var kid in kids) total += kid.Size;

        var dominated = kids.Count == 1 || kids[0].Size >= total * 0.9;
        if (dominated && _store.IsDir(kids[0].Node) && depth < 4)
            return SubItems(kids[0].Node, depth + 1);

        return kids;
    }

    private void Select(int node)
    {
        if (_store is null) return;
        if (node >= _store.Count) return;

        _selected = node;
        ApplySelection();
        ShowSelectionStatus();

        if (node < 0) return;

        _syncingSelection = true;
        RevealInTree(node);
        _syncingSelection = false;
    }

    private void NavigateTo(int node)
    {
        if (_store is null || node < 0 || node >= _store.Count) return;
        _current = node;
        _selected = -1;
        RenderAll();
    }

    private void OpenOrEnter(int node)
    {
        if (_store is null) return;
        if (_store.IsDir(node))
        {
            NavigateTo(node);
            return;
        }
        try
        {
            var path = _store.PathOf(node);
            Process.Start(new ProcessStartInfo("explorer.exe", $"/select,\"{path}\"")
            {
                UseShellExecute = true,
            });
        }
        catch (Exception ex)
        {
            StatusText.Text = Strings.RevealFailed(ex.Message);
        }
    }

    private void ItemTree_MouseDoubleClick(object sender, MouseButtonEventArgs e)
    {
        if (ItemTree.SelectedItem is TreeItem item) OpenOrEnter(item.Node);
    }

    // ------------------------------------------------------------ context menu

    private static T? FindAncestor<T>(DependencyObject? current) where T : DependencyObject
    {
        while (current is not null)
        {
            if (current is T match) return match;
            current = VisualTreeHelper.GetParent(current);
        }
        return null;
    }

    private void ItemTree_PreviewMouseRightButtonDown(object sender, MouseButtonEventArgs e)
    {
        // Right click acts on the row under the cursor, not on the previous one.
        if (FindAncestor<TreeViewItem>(e.OriginalSource as DependencyObject) is
            { DataContext: TreeItem item })
        {
            item.IsSelected = true;
        }
    }

    private void ItemTree_MouseRightButtonUp(object sender, MouseButtonEventArgs e)
    {
        if (ItemTree.SelectedItem is not TreeItem item) return;
        ShowMenu(BuildItemMenu(item.Node), ItemTree);
        e.Handled = true;
    }

    private void TreemapCanvas_MouseRightButtonUp(object sender, MouseButtonEventArgs e)
    {
        if (!ReferenceEquals(e.OriginalSource, TreemapCanvas) || _store is null) return;
        ShowMenu(BuildItemMenu(_current), TreemapCanvas);
        e.Handled = true;
    }

    private void ShowMenu(ContextMenu menu, UIElement target)
    {
        menu.PlacementTarget = target;
        menu.Placement = PlacementMode.MousePoint;
        menu.IsOpen = true;
    }

    private static MenuItem MenuItemFor(string header, string glyph, Action action,
                                        string gesture = "")
    {
        var item = new MenuItem { Header = header, Tag = glyph, InputGestureText = gesture };
        item.Click += (_, _) => action();
        return item;
    }

    private ContextMenu BuildItemMenu(int node)
    {
        var menu = new ContextMenu();
        if (_store is null) return menu;

        var path = _store.PathOf(node);
        var name = _store.Name(node).TrimEnd('\\');

        menu.Items.Add(MenuItemFor(Strings.MenuOpen, "\uE8E5", () => OpenItem(node), "Enter"));
        menu.Items.Add(MenuItemFor(Strings.MenuReveal, "\uE838", () => RevealPath(path)));
        menu.Items.Add(MenuItemFor(Strings.MenuCopyPath, "\uE8C8", () => CopyText(path), "Ctrl+C"));
        menu.Items.Add(MenuItemFor(Strings.MenuCopyName, "\uE8C8", () => CopyText(name)));
        menu.Items.Add(new Separator());

        var delete = MenuItemFor(Strings.MenuDelete, "\uE74D", () => DeletePath(node));
        delete.IsEnabled = node != _current && node != _store.Root;
        menu.Items.Add(delete);

        menu.Items.Add(MenuItemFor(Strings.MenuProperties, "\uE946", () => ShowProperties(path)));
        return menu;
    }

    private static readonly string[] RunnableExtensions =
    [
        ".exe", ".com", ".bat", ".cmd", ".msi", ".msp", ".lnk", ".url", ".ps1", ".vbs",
        ".vbe", ".js", ".jse", ".wsf", ".wsh", ".scr", ".hta", ".reg", ".msc", ".cpl",
        ".jar", ".application",
    ];

    /// <summary>
    /// Opening a file goes through the shell, so a hostile shortcut in a scanned
    /// folder would run code on a single click. Ask before doing that.
    /// </summary>
    private bool ConfirmLaunch(string path)
    {
        var ext = Path.GetExtension(path);
        if (!RunnableExtensions.Contains(ext, StringComparer.OrdinalIgnoreCase)) return true;
        return MessageBox.Show(this, Strings.LaunchConfirm(path), Strings.ConfirmTitle,
                               MessageBoxButton.OKCancel, MessageBoxImage.Warning) ==
               MessageBoxResult.OK;
    }

    private void OpenItem(int node)
    {
        if (_store is null) return;
        if (_store.IsDir(node))
        {
            NavigateTo(node);
            return;
        }

        var path = _store.PathOf(node);
        if (!ConfirmLaunch(path)) return;
        try
        {
            Process.Start(new ProcessStartInfo(path) { UseShellExecute = true });
        }
        catch (Exception ex)
        {
            StatusText.Text = Strings.OpenFailed(ex.Message);
        }
    }

    private void RevealPath(string path)
    {
        try
        {
            Process.Start(new ProcessStartInfo("explorer.exe", $"/select,\"{path}\"")
            {
                UseShellExecute = true,
            });
        }
        catch (Exception ex)
        {
            StatusText.Text = Strings.RevealFailed(ex.Message);
        }
    }

    private void CopyText(string text)
    {
        try
        {
            Clipboard.SetText(text);
            StatusText.Text = Strings.Copied(text);
        }
        catch (Exception ex)
        {
            StatusText.Text = Strings.CopyFailed(ex.Message);
        }
    }

    private bool TryValidateDeleteTarget(string path, out string reason)
    {
        reason = string.Empty;
        if (_store is null)
        {
            reason = Strings.NoScanResult;
            return false;
        }

        string full;
        string root;
        try
        {
            full = Path.TrimEndingDirectorySeparator(Path.GetFullPath(path));
            root = _scanRoot;
        }
        catch (Exception ex)
        {
            reason = Strings.InvalidPath(ex.Message);
            return false;
        }

        if (full.Length == 0 || root.Length == 0)
        {
            reason = Strings.InvalidPathShort;
            return false;
        }
        if (string.Equals(full, root, StringComparison.OrdinalIgnoreCase))
        {
            reason = Strings.CannotDeleteRoot;
            return false;
        }

        var prefix = root.EndsWith(Path.DirectorySeparatorChar) ? root : root + Path.DirectorySeparatorChar;
        if (!full.StartsWith(prefix, StringComparison.OrdinalIgnoreCase))
        {
            reason = Strings.OutsideRoot;
            return false;
        }

        if (!Directory.Exists(full) && !File.Exists(full))
        {
            reason = Strings.TargetGone;
            _ = ScanAsync();
            return false;
        }
        return true;
    }

    private void DeletePath(int node)
    {
        if (_store is null) return;

        // Deleting a junction or symlink could act on its target; leave those to
        // Explorer where the shell shows exactly what will be removed.
        if ((_store.Flags(node) & NodeStore.FlagReparse) != 0)
        {
            StatusText.Text = Strings.NotDeleted(Strings.CannotDeleteReparse);
            return;
        }

        var path = _store.PathOf(node);
        if (!TryValidateDeleteTarget(path, out var reason))
        {
            StatusText.Text = Strings.NotDeleted(reason);
            return;
        }

        var answer = MessageBox.Show(this, Strings.DeleteConfirm(path, Fmt.Size(_store.Size(node))),
                                     Strings.ConfirmTitle, MessageBoxButton.OKCancel,
                                     MessageBoxImage.Warning);
        if (answer != MessageBoxResult.OK) return;

        try
        {
            if (Directory.Exists(path))
            {
                Microsoft.VisualBasic.FileIO.FileSystem.DeleteDirectory(path,
                    Microsoft.VisualBasic.FileIO.UIOption.AllDialogs,
                    Microsoft.VisualBasic.FileIO.RecycleOption.SendToRecycleBin);
            }
            else if (File.Exists(path))
            {
                Microsoft.VisualBasic.FileIO.FileSystem.DeleteFile(path,
                    Microsoft.VisualBasic.FileIO.UIOption.AllDialogs,
                    Microsoft.VisualBasic.FileIO.RecycleOption.SendToRecycleBin);
            }
            _ = ScanAsync();  // the tree just changed underneath us
        }
        catch (Exception ex)
        {
            StatusText.Text = Strings.DeleteFailed(ex.Message);
        }
    }

    private void ShowProperties(string path)
    {
        try
        {
            Process.Start(new ProcessStartInfo(path)
            {
                Verb = "properties",
                UseShellExecute = true,
            });
        }
        catch (Exception ex)
        {
            StatusText.Text = Strings.PropertiesFailed(ex.Message);
        }
    }

    private void OnPreviewKeyDown(object sender, KeyEventArgs e)
    {
        if (e.Key == Key.F && (Keyboard.Modifiers & ModifierKeys.Control) != 0)
        {
            SearchBox.Focus();
            SearchBox.SelectAll();
            e.Handled = true;
            return;
        }
        if (_store is null) return;

        if (e.Key == Key.Back && _current != _store.Root)
        {
            NavigateTo(_store.ParentOf(_current));
            e.Handled = true;
        }
        else if (e.Key == Key.F5)
        {
            _ = ScanAsync();
            e.Handled = true;
        }
    }

    // ------------------------------------------------------------------ colours

    private Brush BrushFor(int node)
    {
        if (node < 0) return _otherBrush;
        if (_brushes.TryGetValue(node, out var cached)) return cached;

        Brush brush;
        if (_store is not null && _store.IsDir(node))
        {
            brush = _dirBrush;
        }
        else
        {
            // Group files by extension into a muted palette, so colour carries
            // meaning without turning the canvas into confetti.
            var name = _store?.Name(node) ?? string.Empty;
            var dot = name.LastIndexOf('.');
            var ext = dot >= 0 && dot < name.Length - 1 ? name[(dot + 1)..].ToLowerInvariant() : string.Empty;
            var hash = 0;
            foreach (var ch in ext) hash = unchecked(hash * 31 + ch);
            brush = _fileBrushes[Math.Abs(hash) % _fileBrushes.Length];
        }

        _brushes[node] = brush;
        return brush;
    }

    /// <summary>Same hue as the tile, lifted so the inner layer reads as "inside".</summary>
    private Brush InnerBrushFor(int node)
    {
        var source = BrushFor(node) as SolidColorBrush;
        if (source is null) return _otherBrush;

        // Every directory shares one blue, so a card full of folders used to read
        // as a single flat block. Drift the hue per node; files keep their
        // extension colour and are only lifted.
        if (_store?.IsDir(node) == true)
        {
            var hue = 200 + StableHash(node) % 28;  // stays inside the blue family
            // Lighter than the parent tile, so "inside" reads as lifted, not sunken.
            return Frozen(Hsl(hue, 0.46, ThemeService.IsDark ? 0.56 : 0.76));
        }

        // On dark surfaces a strong lift turns the colours muddy; on the light
        // theme the tiles are already bright, so they need a smaller nudge.
        var lift = ThemeService.IsDark ? 0.12 : 0.16;
        var c = source.Color;
        return Frozen(Color.FromRgb(
            (byte)Math.Min(255, c.R + (255 - c.R) * lift),
            (byte)Math.Min(255, c.G + (255 - c.G) * lift),
            (byte)Math.Min(255, c.B + (255 - c.B) * lift)));
    }

    /// <summary>Small deterministic spread so sibling folders never get the same hue.</summary>
    private static int StableHash(int value)
    {
        var hash = unchecked((uint)value * 2654435761u);
        return (int)(hash >> 16) & 0x7FFF;
    }

    private static Color Hsl(double hue, double saturation, double lightness)
    {
        var c = (1 - Math.Abs(2 * lightness - 1)) * saturation;
        var x = c * (1 - Math.Abs(hue / 60.0 % 2 - 1));
        var m = lightness - c / 2;
        (double r, double g, double b) = hue switch
        {
            < 60 => (c, x, 0.0),
            < 120 => (x, c, 0.0),
            < 180 => (0.0, c, x),
            < 240 => (0.0, x, c),
            < 300 => (x, 0.0, c),
            _ => (c, 0.0, x),
        };
        return Color.FromRgb((byte)((r + m) * 255), (byte)((g + m) * 255), (byte)((b + m) * 255));
    }
}

public static class Fmt
{
    private static readonly string[] Units = ["B", "KB", "MB", "GB", "TB", "PB"];

    public static string Size(long bytes)
    {
        if (bytes < 1024) return bytes + " B";
        double value = bytes;
        var unit = 0;
        while (value >= 1024 && unit < Units.Length - 1)
        {
            value /= 1024;
            unit++;
        }
        var format = value >= 100 ? "0" : value >= 10 ? "0.0" : "0.00";
        return value.ToString(format, CultureInfo.InvariantCulture) + " " + Units[unit];
    }
}
