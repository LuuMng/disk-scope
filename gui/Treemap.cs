using System.Windows;

namespace SizeGui;

public readonly record struct Tile(int Node, Rect Rect);

/// <summary>
/// Squarified treemap layout (Bruls, Huizing, van Wijk). Items must be passed in
/// descending weight order; the result fills the bounds and keeps rectangles as
/// square as possible, which is what makes the picture readable.
/// </summary>
public static class Treemap
{
    public static List<Tile> Layout(IReadOnlyList<(int Node, double Weight)> items, Rect bounds)
    {
        var tiles = new List<Tile>(items.Count);
        if (items.Count == 0 || bounds.Width <= 0 || bounds.Height <= 0) return tiles;

        var total = 0.0;
        foreach (var (_, w) in items) total += w;
        if (total <= 0) return tiles;

        var area = bounds.Width * bounds.Height;
        var scaled = new double[items.Count];
        for (var i = 0; i < items.Count; i++) scaled[i] = items[i].Weight / total * area;

        var remaining = bounds;
        var start = 0;
        while (start < scaled.Length)
        {
            if (remaining.Width <= 0.5 || remaining.Height <= 0.5) break;
            var side = Math.Min(remaining.Width, remaining.Height);

            var end = start + 1;
            var best = Worst(scaled, start, end, side);
            while (end < scaled.Length)
            {
                var next = Worst(scaled, start, end + 1, side);
                if (next > best) break;
                best = next;
                end++;
            }

            remaining = LayoutRow(scaled, start, end, remaining, items, tiles);
            start = end;
        }
        return tiles;
    }

    private static double Worst(double[] areas, int start, int end, double side)
    {
        double sum = 0, max = 0, min = double.MaxValue;
        for (var i = start; i < end; i++)
        {
            var a = areas[i];
            sum += a;
            if (a > max) max = a;
            if (a < min) min = a;
        }
        if (sum <= 0) return double.MaxValue;
        var s2 = sum * sum;
        var side2 = side * side;
        return Math.Max(side2 * max / s2, s2 / (side2 * min));
    }

    private static Rect LayoutRow(double[] areas, int start, int end, Rect rect,
                                  IReadOnlyList<(int Node, double Weight)> items, List<Tile> tiles)
    {
        var rowArea = 0.0;
        for (var i = start; i < end; i++) rowArea += areas[i];
        if (rowArea <= 0) return rect;

        if (rect.Width >= rect.Height)
        {
            // Vertical strip on the left; children stack top to bottom.
            var w = rowArea / rect.Height;
            if (w > rect.Width) w = rect.Width;
            var y = rect.Y;
            for (var i = start; i < end; i++)
            {
                var h = areas[i] / w;
                if (i == end - 1) h = rect.Y + rect.Height - y;  // absorb rounding
                tiles.Add(new Tile(items[i].Node, new Rect(rect.X, y, w, h)));
                y += h;
            }
            return new Rect(rect.X + w, rect.Y, Math.Max(0, rect.Width - w), rect.Height);
        }
        else
        {
            // Horizontal strip on top; children stack left to right.
            var h = rowArea / rect.Width;
            if (h > rect.Height) h = rect.Height;
            var x = rect.X;
            for (var i = start; i < end; i++)
            {
                var w = areas[i] / h;
                if (i == end - 1) w = rect.X + rect.Width - x;
                tiles.Add(new Tile(items[i].Node, new Rect(x, rect.Y, w, h)));
                x += w;
            }
            return new Rect(rect.X, rect.Y + h, rect.Width, Math.Max(0, rect.Height - h));
        }
    }
}
