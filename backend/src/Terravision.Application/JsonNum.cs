using System.Text.Json.Nodes;

namespace Terravision.Application;

public static class JsonNum
{
    /// <summary>Numeric value of a JSON node whether it was parsed from text or built in memory from any number type.</summary>
    public static double? Num(this JsonNode? n)
    {
        if (n is not JsonValue v) return null;
        if (v.TryGetValue<double>(out var d)) return d;
        if (v.TryGetValue<int>(out var i)) return i;
        if (v.TryGetValue<long>(out var l)) return l;
        if (v.TryGetValue<float>(out var f)) return f;
        if (v.TryGetValue<decimal>(out var m)) return (double)m;
        return null;
    }

    public static int? Int(this JsonNode? n) => n.Num() is { } d ? (int)Math.Round(d) : null;
}
