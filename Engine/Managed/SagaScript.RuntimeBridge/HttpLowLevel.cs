// SPDX-License-Identifier: MPL-2.0
using System.Globalization;

namespace SagaEngine.Scripting;

public sealed partial class ScriptHttp
{
    /// <summary>Prepare a reusable request. Nothing is sent until you choose an HTTP method.</summary>
    public ScriptHttpBuilder Create(string url) => new(this, url);

    [SagaBlock(Hidden = true)]
    public void ClearCache() => cache.Clear();
}

internal sealed record HttpPlan(string Method, string Url, string? Body = null, string ContentType = "text/plain",
    IReadOnlyDictionary<string, string>? Headers = null, float Timeout = 15, string? Name = null,
    int Retries = 0, float Delay = 1, float CacheSeconds = 0, string? File = null, SaveFiles? Files = null);

/// <summary>Options apply to subsequent sends. Each send captures its own settings.</summary>
public sealed class ScriptHttpBuilder
{
    private readonly ScriptHttp owner;
    private readonly Dictionary<string, string> headers = new(StringComparer.OrdinalIgnoreCase);
    private HttpPlan plan;

    internal ScriptHttpBuilder(ScriptHttp owner, string url)
    {
        this.owner = owner;
        plan = new("GET", url ?? "", Headers: headers);
    }

    public ScriptHttpBuilder Named(string name) { plan = plan with { Name = name ?? "" }; return this; }
    public ScriptHttpBuilder Timeout(float seconds) { plan = plan with { Timeout = seconds }; return this; }
    public ScriptHttpBuilder Retry(int count) { plan = plan with { Retries = count }; return this; }
    public ScriptHttpBuilder RetryDelay(float seconds) { plan = plan with { Delay = seconds }; return this; }
    public ScriptHttpBuilder Cache(float seconds) { plan = plan with { CacheSeconds = seconds }; return this; }

    public ScriptHttpBuilder Header(string key, string value)
    {
        headers[key ?? ""] = value;
        return this;
    }

    public ScriptHttpBuilder BearerToken(string token) => Header("Authorization", "Bearer " + token);
    public ScriptHttpBuilder ApiKey(string header, string key) => Header(header, key);

    /// <summary>Append one escaped key/value pair, preserving existing query fields and the fragment.</summary>
    public ScriptHttpBuilder Query(string key, string value)
    {
        var url = plan.Url;
        int index = url.IndexOf('#');
        var prefix = index < 0 ? url : url[..index];
        var suffix = index < 0 ? "" : url[index..];
        string separator = !prefix.Contains('?') ? "?" : prefix.EndsWith('?') || prefix.EndsWith('&') ? "" : "&";
        plan = plan with { Url = prefix + separator + Uri.EscapeDataString(key ?? "") + "=" +
            Uri.EscapeDataString(value ?? "") + suffix };
        return this;
    }

    public ScriptHttpBuilder Query(string key, int value) => Query(key, value.ToString(CultureInfo.InvariantCulture));
    public ScriptHttpBuilder Query(string key, double value) => Query(key, value.ToString(CultureInfo.InvariantCulture));

    public ScriptHttpRequest Get() => owner.Start(plan);
    public ScriptHttpRequest Head() => owner.Start(plan with { Method = "HEAD" });
    public ScriptHttpRequest Delete() => owner.Start(plan with { Method = "DELETE" });
    public ScriptHttpRequest Post(string text) => owner.Start(plan with { Method = "POST", Body = text });
    public ScriptHttpRequest Put(string text) => owner.Start(plan with { Method = "PUT", Body = text });
    public ScriptHttpRequest Patch(string text) => owner.Start(plan with { Method = "PATCH", Body = text });
    public ScriptHttpRequest PostJson(ScriptJson value) => owner.Start(plan with
        { Method = "POST", Body = value?.ToText(), ContentType = "application/json" }, invalidJson: value is null);
    public ScriptHttpRequest Download(string file, ScriptSave? storage = null) => owner.Transfer(plan, file, storage);
    public ScriptHttpRequest Upload(string file, ScriptSave? storage = null) =>
        owner.Transfer(plan with { Method = "POST" }, file, storage);
}
