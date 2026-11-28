using System.Globalization;
using Terravision.Surveyor;

var builder = WebApplication.CreateBuilder(args);

var options = builder.Configuration.GetSection("Surveyor").Get<SurveyorOptions>() ?? new SurveyorOptions();
builder.Services.AddSingleton(options);
builder.Services.AddSingleton(TimeProvider.System);
builder.Services.AddHttpClient<OverpassOsmSource>(c => c.Timeout = TimeSpan.FromSeconds(90));
builder.Services.AddHttpClient<UsgsElevationSource>(c => c.Timeout = TimeSpan.FromSeconds(30));
builder.Services.AddSingleton<IOsmSource>(sp => sp.GetRequiredService<OverpassOsmSource>());
builder.Services.AddSingleton<IElevationSource>(sp => sp.GetRequiredService<UsgsElevationSource>());
builder.Services.AddSingleton<SurveyService>();

var app = builder.Build();

app.MapGet("/health", () => Results.Ok(new { status = "ok", service = "surveyor" }));

app.MapGet("/survey", async (HttpRequest req, SurveyService survey, CancellationToken ct) =>
{
    static double? Num(HttpRequest r, string name) =>
        double.TryParse(r.Query[name], NumberStyles.Float, CultureInfo.InvariantCulture, out var v) && double.IsFinite(v) ? v : null;

    var lat = Num(req, "lat");
    var lon = Num(req, "lon");
    if (lat is not (>= -90 and <= 90) || lon is not (>= -180 and <= 180))
        return Results.Problem("lat and lon are required decimal degrees.", statusCode: 400);
    var heading = Num(req, "heading");
    if (heading is < 0 or >= 360) return Results.Problem("heading must be degrees clockwise from north, 0-359.", statusCode: 400);
    var ahead = Num(req, "aheadM") ?? options.AheadM;
    var behind = Num(req, "behindM") ?? options.BehindM;
    if (ahead is < 500 || ahead > options.MaxAheadM || behind is < 0 or > 10_000)
        return Results.Problem($"aheadM must be 500-{options.MaxAheadM:0} and behindM 0-10000.", statusCode: 400);

    try
    {
        var route = await survey.SurveyAsync(lat.Value, lon.Value, heading, ahead, behind, ct);
        return route is null
            ? Results.Problem($"No drivable road within {options.MaxSnapM:0} m of this fix that matches its heading.", statusCode: 404)
            : Results.Json(route);
    }
    catch (SurveyException e)
    {
        return Results.Problem(e.Message, statusCode: e.Status);
    }
});

app.Run();

public partial class Program;
