namespace Terravision.Surveyor;

public readonly record struct LatLon(double Lat, double Lon);

public static class Geo
{
    private const double EarthR = 6_371_000;
    private const double Rad = Math.PI / 180;

    public static double Distance(LatLon a, LatLon b)
    {
        var dLat = (b.Lat - a.Lat) * Rad;
        var dLon = (b.Lon - a.Lon) * Rad;
        var h = Math.Sin(dLat / 2) * Math.Sin(dLat / 2) +
                Math.Cos(a.Lat * Rad) * Math.Cos(b.Lat * Rad) * Math.Sin(dLon / 2) * Math.Sin(dLon / 2);
        return 2 * EarthR * Math.Asin(Math.Min(1, Math.Sqrt(h)));
    }

    /// <summary>Initial bearing from a to b, degrees clockwise from north.</summary>
    public static double Bearing(LatLon a, LatLon b)
    {
        var y = Math.Sin((b.Lon - a.Lon) * Rad) * Math.Cos(b.Lat * Rad);
        var x = Math.Cos(a.Lat * Rad) * Math.Sin(b.Lat * Rad) -
                Math.Sin(a.Lat * Rad) * Math.Cos(b.Lat * Rad) * Math.Cos((b.Lon - a.Lon) * Rad);
        return (Math.Atan2(y, x) / Rad + 360) % 360;
    }

    public static double AngleDiff(double a, double b)
    {
        var d = Math.Abs(a - b) % 360;
        return d > 180 ? 360 - d : d;
    }

    public static LatLon Lerp(LatLon a, LatLon b, double t) => new(a.Lat + (b.Lat - a.Lat) * t, a.Lon + (b.Lon - a.Lon) * t);

    /// <summary>"NB", "EB", "SB" or "WB" for a bearing.</summary>
    public static string Cardinal(double bearing) => ((int)Math.Round(((bearing % 360) + 360) % 360 / 90) % 4) switch
    {
        0 => "NB",
        1 => "EB",
        2 => "SB",
        _ => "WB",
    };
}

/// <summary>Flat east/north metres around an origin; accurate to well under a metre over tens of km.</summary>
public sealed class LocalFrame(LatLon origin)
{
    private readonly double _mLat = 111_132.954 - 559.822 * Math.Cos(2 * origin.Lat * Math.PI / 180);
    private readonly double _mLon = 111_412.84 * Math.Cos(origin.Lat * Math.PI / 180);

    public (double X, double Y) ToXY(LatLon p) => ((p.Lon - origin.Lon) * _mLon, (p.Lat - origin.Lat) * _mLat);
    public LatLon ToLatLon(double x, double y) => new(origin.Lat + y / _mLat, origin.Lon + x / _mLon);
}
