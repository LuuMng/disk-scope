using System.Collections.ObjectModel;
using System.ComponentModel;
using System.Globalization;
using System.Windows.Media;

namespace SizeGui;

/// <summary>
/// One row of the directory tree. Children are materialised lazily the first
/// time a node is expanded, so opening a volume never builds 700k objects up
/// front - only the branches the user actually opens.
/// </summary>
public sealed class TreeItem : INotifyPropertyChanged
{
    private readonly NodeStore _store;
    private readonly Action<TreeItem> _load;
    private readonly Func<int, Brush> _colorFor;
    private readonly Func<int, bool>? _include;
    private TreeItem? _placeholder;
    private bool _loaded;
    private bool _isExpanded;
    private bool _isSelected;

    public TreeItem(NodeStore store, int node, long parentSize, TreeItem? parent,
                    Action<TreeItem> load, Func<int, Brush> colorFor,
                    Func<int, bool>? include = null)
        : this(store, node, parentSize, parent, load, colorFor, withPlaceholder: true, include)
    {
    }

    private TreeItem(NodeStore store, int node, long parentSize, TreeItem? parent,
                     Action<TreeItem> load, Func<int, Brush> colorFor, bool withPlaceholder,
                     Func<int, bool>? include)
    {
        _store = store;
        _load = load;
        _colorFor = colorFor;
        _include = include;
        Node = node;
        Parent = parent;
        Name = store.Name(node);
        Size = store.Size(node);
        IsDir = store.IsDir(node);

        var hasChildren = store.ChildCount(node) > 0;
        if (hasChildren && include is not null)
        {
            hasChildren = false;
            foreach (var child in store.Children(node))
            {
                if (!include(child)) continue;
                hasChildren = true;
                break;
            }
        }
        HasChildren = hasChildren;
        Fraction = parentSize > 0 ? (double)Size / parentSize : 0;
        Color = colorFor(node);

        // WPF decides "can expand" from Items.Count, so a lazily loaded branch
        // needs one placeholder row. Without it the chevron is missing and the
        // keyboard (Right arrow) and screen readers treat the node as a leaf.
        if (withPlaceholder && HasChildren)
        {
            _placeholder = new TreeItem(store, node, 0, this, load, colorFor,
                                        withPlaceholder: false, include);
            Children.Add(_placeholder);
        }
    }

    public event PropertyChangedEventHandler? PropertyChanged;

    public int Node { get; }
    public TreeItem? Parent { get; }
    public string Name { get; init; }
    public long Size { get; }
    public bool IsDir { get; }
    public bool HasChildren { get; }
    public double Fraction { get; }
    public Brush Color { get; }

    public ObservableCollection<TreeItem> Children { get; } = new();

    public string SizeText => Fmt.Size(Size);

    public string PctText => Fraction <= 0
        ? string.Empty
        : (Fraction * 100).ToString(Fraction >= 0.1 ? "0.0" : "0.00", CultureInfo.InvariantCulture) + "%";

    public bool IsExpanded
    {
        get => _isExpanded;
        set
        {
            if (_isExpanded == value) return;
            _isExpanded = value;
            if (value) _load(this);
            PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(nameof(IsExpanded)));
        }
    }

    public bool IsSelected
    {
        get => _isSelected;
        set
        {
            if (_isSelected == value) return;
            _isSelected = value;
            PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(nameof(IsSelected)));
        }
    }

    /// <summary>Fills <see cref="Children"/> on first expand, largest first.</summary>
    public void Expand()
    {
        if (_loaded) return;
        _loaded = true;

        if (_placeholder is not null)
        {
            Children.Clear();
            _placeholder = null;
        }

        var kids = new List<TreeItem>(_store.ChildCount(Node));
        foreach (var child in _store.Children(Node))
        {
            if (_include is not null && !_include(child)) continue;
            kids.Add(new TreeItem(_store, child, Size, this, _load, _colorFor, _include));
        }

        kids.Sort((a, b) => b.Size.CompareTo(a.Size));
        foreach (var kid in kids) Children.Add(kid);
    }

    /// <summary>True when <paramref name="node"/> sits somewhere under this item.</summary>
    public bool Contains(int node)
    {
        var current = node;
        for (var depth = 0; depth < 512; depth++)
        {
            if (current == Node) return true;
            if (current < 0 || current >= _store.Count || current == _store.Root) return false;
            var parent = _store.ParentOf(current);
            if (parent == current) return false;
            current = parent;
        }
        return false;
    }

    public override string ToString() => Name;
}
