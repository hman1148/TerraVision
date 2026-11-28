using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace Terravision.Application.Evidence;

/// <summary>
/// One entry in the evidence ledger. Entries are hash-chained: <see cref="Hash"/> covers this entry's
/// fields and the previous entry's hash, so editing or deleting anything after the fact breaks the
/// chain from that point on. That is what makes the record usable in claims review and litigation:
/// it shows what Terravision predicted, what the dispatcher saw, when, and what they did about it.
/// </summary>
public sealed record EvidenceRecord(
    long Seq,
    string Id,
    DateTimeOffset At,
    string Kind,
    string? CaseId,
    string? VehicleId,
    string Actor,
    string Summary,
    JsonObject Data,
    string PrevHash,
    string Hash);

public static class EvidenceKinds
{
    public const string PreTripAssessment = "pre_trip_assessment";
    public const string PredictionIssued = "prediction_issued";
    public const string NotificationDelivered = "notification_delivered";
    public const string Acknowledged = "dispatcher_acknowledged";
    public const string Action = "dispatcher_action";
    public const string ResidualRisk = "residual_risk_assessed";
    public const string Outcome = "outcome_recorded";
}

public sealed record VerifyResult(bool Ok, long Count, long? BrokenAtSeq, string? Reason, string HeadHash);

public sealed record CaseSummary(
    string CaseId,
    string? VehicleId,
    DateTimeOffset OpenedAt,
    DateTimeOffset LastAt,
    string Title,
    string? Mechanism,
    double? Likelihood,
    double? ExpectedCostUsd,
    string Status,                 // open | acknowledged | actioned | closed
    string? LastAction,
    string? Outcome,
    int Entries);

public interface IEvidenceLedger
{
    EvidenceRecord Append(string kind, string? caseId, string? vehicleId, string actor, string summary, JsonObject? data = null);
    IReadOnlyList<EvidenceRecord> List(string? caseId = null, string? vehicleId = null, string? kind = null, int limit = 500);
    VerifyResult Verify();
    IReadOnlyList<CaseSummary> Cases(string? vehicleId = null, int limit = 200);
    /// <summary>Everything about one case plus a verification of the whole chain, as a self-contained packet.</summary>
    JsonObject? CasePacket(string caseId, DateTimeOffset generatedAt);
}

/// <summary>
/// Append-only ledger kept in memory and, when a path is given, in a JSON-lines file (one entry per
/// line, flushed on every append). On start-up an existing file is loaded and verified.
/// </summary>
public sealed class EvidenceLedger : IEvidenceLedger
{
    public const string Genesis = "0000000000000000000000000000000000000000000000000000000000000000";
    private static readonly JsonSerializerOptions Json = new(JsonSerializerDefaults.Web);

    private readonly List<EvidenceRecord> _records = new();
    private readonly object _gate = new();
    private readonly TimeProvider _clock;
    private readonly string? _path;

    public EvidenceLedger(TimeProvider clock, string? path = null)
    {
        _clock = clock;
        _path = path;
        if (_path is null) return;
        Directory.CreateDirectory(Path.GetDirectoryName(Path.GetFullPath(_path))!);
        if (!File.Exists(_path)) return;
        foreach (var line in File.ReadLines(_path))
        {
            if (string.IsNullOrWhiteSpace(line)) continue;
            var r = JsonSerializer.Deserialize<EvidenceRecord>(line, Json);
            if (r is not null) _records.Add(r);
        }
    }

    public string? LoadWarning => Verify() is { Ok: false } v ? $"evidence ledger chain broken at entry {v.BrokenAtSeq}: {v.Reason}" : null;

    public EvidenceRecord Append(string kind, string? caseId, string? vehicleId, string actor, string summary, JsonObject? data = null)
    {
        lock (_gate)
        {
            var prev = _records.Count > 0 ? _records[^1].Hash : Genesis;
            var seq = _records.Count > 0 ? _records[^1].Seq + 1 : 1;
            var at = _clock.GetUtcNow();
            var id = $"ev-{seq:D6}-{Guid.NewGuid():N}"[..20];
            var d = data is null ? new JsonObject() : (JsonObject)JsonNode.Parse(data.ToJsonString())!;
            var hash = ComputeHash(seq, id, at, kind, caseId, vehicleId, actor, summary, d, prev);
            var r = new EvidenceRecord(seq, id, at, kind, caseId, vehicleId, actor, summary, d, prev, hash);
            _records.Add(r);
            if (_path is not null) File.AppendAllText(_path, JsonSerializer.Serialize(r, Json) + "\n");
            return r;
        }
    }

    public IReadOnlyList<EvidenceRecord> List(string? caseId = null, string? vehicleId = null, string? kind = null, int limit = 500)
    {
        lock (_gate)
            return _records.Where(r => (caseId is null || r.CaseId == caseId) && (vehicleId is null || r.VehicleId == vehicleId) &&
                                       (kind is null || r.Kind == kind))
                .Reverse().Take(limit).Reverse().ToList();
    }

    public VerifyResult Verify()
    {
        lock (_gate)
        {
            var prev = Genesis;
            foreach (var r in _records)
            {
                if (r.PrevHash != prev) return new(false, _records.Count, r.Seq, "previous-hash link does not match", prev);
                var h = ComputeHash(r.Seq, r.Id, r.At, r.Kind, r.CaseId, r.VehicleId, r.Actor, r.Summary, r.Data, r.PrevHash);
                if (h != r.Hash) return new(false, _records.Count, r.Seq, "entry contents do not match its hash", prev);
                prev = r.Hash;
            }
            return new(true, _records.Count, null, null, prev);
        }
    }

    public IReadOnlyList<CaseSummary> Cases(string? vehicleId = null, int limit = 200)
    {
        lock (_gate)
        {
            return _records.Where(r => r.CaseId is not null && (vehicleId is null || r.VehicleId == vehicleId))
                .GroupBy(r => r.CaseId!)
                .Select(g =>
                {
                    var first = g.First();
                    var opening = g.FirstOrDefault(r => r.Kind is EvidenceKinds.PredictionIssued or EvidenceKinds.PreTripAssessment) ?? first;
                    var action = g.LastOrDefault(r => r.Kind == EvidenceKinds.Action);
                    var outcome = g.LastOrDefault(r => r.Kind == EvidenceKinds.Outcome);
                    var acked = g.Any(r => r.Kind == EvidenceKinds.Acknowledged);
                    var status = outcome is not null ? "closed" : action is not null ? "actioned" : acked ? "acknowledged" : "open";
                    return new CaseSummary(g.Key, first.VehicleId, first.At, g.Last().At, opening.Summary,
                        opening.Data["mechanism"]?.GetValue<string>(), opening.Data["likelihood"].Num(),
                        opening.Data["expectedCarrierExposureUsd"].Num(), status,
                        action?.Data["action"]?.GetValue<string>(), outcome?.Data["outcome"]?.GetValue<string>(), g.Count());
                })
                .OrderByDescending(c => c.LastAt).Take(limit).ToList();
        }
    }

    public JsonObject? CasePacket(string caseId, DateTimeOffset generatedAt)
    {
        var entries = List(caseId: caseId, limit: int.MaxValue);
        if (entries.Count == 0) return null;
        var verify = Verify();
        var arr = new JsonArray(entries.Select(e => JsonSerializer.SerializeToNode(e, Json)).ToArray());
        var manifest = Sha256(arr.ToJsonString());
        return new JsonObject
        {
            ["caseId"] = caseId,
            ["generatedAt"] = generatedAt,
            ["vehicleId"] = entries[0].VehicleId,
            ["entries"] = arr,
            ["entriesSha256"] = manifest,
            ["chain"] = new JsonObject
            {
                ["verified"] = verify.Ok,
                ["totalEntries"] = verify.Count,
                ["headHash"] = verify.HeadHash,
                ["brokenAtSeq"] = verify.BrokenAtSeq,
                ["reason"] = verify.Reason,
                ["algorithm"] = "SHA-256 over seq|id|at|kind|caseId|vehicleId|actor|summary|data|prevHash",
            },
            ["howToVerify"] = "Recompute each entry's hash from its fields and the previous entry's hash; the head hash must " +
                              "match GET /api/v1/evidence/verify at the time of export.",
        };
    }

    public static string ComputeHash(long seq, string id, DateTimeOffset at, string kind, string? caseId, string? vehicleId,
                                     string actor, string summary, JsonObject data, string prevHash)
    {
        var canonical = string.Join("|", seq.ToString(System.Globalization.CultureInfo.InvariantCulture), id,
            at.ToUniversalTime().ToString("O", System.Globalization.CultureInfo.InvariantCulture), kind, caseId ?? "",
            vehicleId ?? "", actor, summary, Canonical(data), prevHash);
        return Sha256(canonical);
    }

    /// <summary>JSON with object keys sorted, so the hash doesn't depend on property order.</summary>
    public static string Canonical(JsonNode? n) => n switch
    {
        null => "null",
        JsonObject o => "{" + string.Join(",", o.OrderBy(kv => kv.Key, StringComparer.Ordinal)
            .Select(kv => JsonSerializer.Serialize(kv.Key) + ":" + Canonical(kv.Value))) + "}",
        JsonArray a => "[" + string.Join(",", a.Select(Canonical)) + "]",
        _ => n.ToJsonString(),
    };

    private static string Sha256(string s) => Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(s))).ToLowerInvariant();
}
