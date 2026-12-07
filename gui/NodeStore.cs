using System.IO;
using System.Text;

namespace SizeGui;

/// <summary>
/// Read-only mirror of the tree that <c>size.exe --export</c> writes. It keeps
/// the same structure-of-arrays layout as the C++ side (one flat array per
/// field, one UTF-8 name pool), so a 700k node volume loads in a few hundred
/// milliseconds and costs ~25 MB instead of hundreds of objects.
/// </summary>
public sealed class NodeStore
{
    public const byte FlagDir = 1 << 0;
    public const byte FlagMeta = 1 << 1;
    public const byte FlagReparse = 1 << 2;
    public const byte FlagAlias = 1 << 3;
    public const byte FlagOrphan = 1 << 4;

    private readonly int[] _parent;
    private readonly long[] _size;
    private readonly byte[] _flags;
    private readonly int[] _nameOff;
    private readonly ushort[] _nameLen;
    private readonly byte[] _namePool;
    private int[] _childStart = [];
    private int[] _children = [];

    public int Count { get; }
    public int Root { get; }
    public bool IsLogical { get; }

    private NodeStore(int[] parent, long[] size, byte[] flags, int[] nameOff, ushort[] nameLen,
                      byte[] namePool, int root, bool logical)
    {
        _parent = parent;
        _size = size;
        _flags = flags;
        _nameOff = nameOff;
        _nameLen = nameLen;
        _namePool = namePool;
        Root = root;
        IsLogical = logical;
        Count = parent.Length;
        BuildChildIndex();
    }

    public static NodeStore Load(string path, bool logical)
    {
        // Follow no links: the export should be a plain file in our own temp
        // directory, and a reparse point here means someone swapped it.
        if ((File.GetAttributes(path) & FileAttributes.ReparsePoint) != 0)
            throw new InvalidDataException(Strings.TreeFileUntrusted);

        using var fs = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read,
                                      1 << 20, FileOptions.SequentialScan);
        if (fs.Length < 16 || fs.Length > int.MaxValue - 16)
            throw new InvalidDataException(Strings.TreeFileSizeInvalid);

        using var br = new BinaryReader(fs, Encoding.UTF8, leaveOpen: true);
        var magic = br.ReadBytes(4);
        if (magic.Length != 4 || magic[0] != (byte)'S' || magic[1] != (byte)'Z' ||
            magic[2] != (byte)'E' || magic[3] != (byte)'X')
            throw new InvalidDataException(Strings.NotTreeFile);

        var version = br.ReadUInt32();
        if (version != 1) throw new InvalidDataException(Strings.UnsupportedVersion((int)version));

        var count = br.ReadInt32();
        var root = br.ReadInt32();
        if (count <= 0 || count > 200_000_000 || root < 0 || root >= count)
            throw new InvalidDataException(Strings.NodeCountInvalid);

        // Each record costs at least 15 bytes; a header claiming more records
        // than the file can hold would only blow up the arrays below (CWE-789).
        if ((long)count * 15 + 16 > fs.Length)
            throw new InvalidDataException(Strings.NodeCountInvalid);

        var parent = new int[count];
        var size = new long[count];
        var flags = new byte[count];
        var nameOff = new int[count];
        var nameLen = new ushort[count];
        // The name pool can never be larger than the whole file.
        var pool = new byte[(int)(fs.Length - 16)];
        var poolLen = 0;

        for (var i = 0; i < count; i++)
        {
            parent[i] = br.ReadInt32();
            size[i] = br.ReadInt64();
            flags[i] = br.ReadByte();
            var len = br.ReadUInt16();
            if ((long)poolLen + len > pool.Length)
                throw new InvalidDataException(Strings.NamePoolOverflow);
            br.ReadExactly(pool.AsSpan(poolLen, len));
            // Component names never contain separators, drive colons or control
            // bytes; allowing them would let a crafted export point outside the
            // scanned folder or smuggle escape sequences into the UI.
            if (i > 0)
            {
                var component = pool.AsSpan(poolLen, len);
                foreach (var b in component)
                {
                    if (b < 0x20 || b == 0x7F || b == (byte)'/' || b == (byte)'\\' ||
                        b == (byte)':')
                        throw new InvalidDataException(Strings.NodeNameInvalid);
                }
                if (component.SequenceEqual(".."u8) || component.SequenceEqual("."u8))
                    throw new InvalidDataException(Strings.NodeNameInvalid);
            }
            nameOff[i] = poolLen;
            nameLen[i] = len;
            poolLen += len;
        }

        return new NodeStore(parent, size, flags, nameOff, nameLen, pool.AsSpan(0, poolLen).ToArray(),
                             root, logical);
    }

    private void BuildChildIndex()
    {
        _childStart = new int[Count + 1];
        for (var i = 1; i < Count; i++)
        {
            var p = _parent[i];
            if (p >= 0 && p < Count) _childStart[p + 1]++;
        }
        for (var i = 0; i < Count; i++) _childStart[i + 1] += _childStart[i];

        _children = new int[_childStart[Count]];
        var fill = (int[])_childStart.Clone();
        for (var i = 1; i < Count; i++)
        {
            var p = _parent[i];
            if (p >= 0 && p < Count) _children[fill[p]++] = i;
        }
    }

    public bool IsDir(int n) => (_flags[n] & FlagDir) != 0;
    public bool IsMeta(int n) => (_flags[n] & FlagMeta) != 0;
    public bool IsAlias(int n) => (_flags[n] & FlagAlias) != 0;
    public byte Flags(int n) => _flags[n];
    public long Size(int n) => _size[n];
    public int ParentOf(int n) => _parent[n];
    public int ChildCount(int n) => _childStart[n + 1] - _childStart[n];
    public ReadOnlySpan<int> Children(int n) => _children.AsSpan(_childStart[n], ChildCount(n));

    public string Name(int n)
    {
        var len = _nameLen[n];
        return len == 0 ? string.Empty : Encoding.UTF8.GetString(_namePool, _nameOff[n], len);
    }

    public bool TryGetChild(int parent, string name, out int child)
    {
        foreach (var c in Children(parent))
        {
            if (string.Equals(Name(c), name, StringComparison.OrdinalIgnoreCase))
            {
                child = c;
                return true;
            }
        }
        child = -1;
        return false;
    }

    /// <summary>Full path, e.g. <c>F:\SteamLibrary\steamapps</c>.</summary>
    public string PathOf(int node)
    {
        // Climb to the real tree root, not <see cref="Root"/>: an $MFT scan of a
        // subdirectory exports the whole volume, so stopping at the reporting
        // root would drop the "F:\Users" prefix and yield relative paths.
        var chain = new List<int>(16);
        var n = node;
        while (n > 0 && n < Count && chain.Count < 512)
        {
            chain.Add(n);
            var p = _parent[n];
            if (p == n || p < 0) break;
            n = p;
        }

        var sb = new StringBuilder(Name(0));
        for (var i = chain.Count - 1; i >= 0; i--)
        {
            if (sb.Length > 0 && sb[^1] != '\\' && sb[^1] != '/') sb.Append('\\');
            sb.Append(Name(chain[i]));
        }
        return sb.ToString();
    }

    /// <summary>Ancestor chain from the root down to <paramref name="node"/>.</summary>
    public List<int> Chain(int node)
    {
        var chain = new List<int>(16) { node };
        var n = node;
        while (n != Root && n >= 0 && n < Count && chain.Count < 512)
        {
            var p = _parent[n];
            if (p == n) break;
            n = p;
            chain.Add(n);
        }
        chain.Reverse();
        return chain;
    }
}
