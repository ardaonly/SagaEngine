// SPDX-License-Identifier: MPL-2.0
using System.Diagnostics;

namespace SagaEngine.Scripting;

internal sealed record HttpReply(int Status, string ErrorCode, string Error, string Text, byte[] Bytes,
    long Size = 0, IReadOnlyDictionary<string, string>? Headers = null);

/// <summary>Per-behavior memory cache for explicitly opted-in anonymous GETs.</summary>
internal sealed class HttpResponseCache
{
    private sealed record Entry(HttpReply Reply, long Created, TimeSpan Lifetime);
    private readonly Dictionary<string, Entry> entries = new(StringComparer.Ordinal);
    private int generation;

    internal void Clear()
    {
        lock (entries)
        {
            entries.Clear();
            generation++;
        }
    }

    internal HttpReply? Lookup(string key, float seconds, out int version)
    {
        lock (entries)
        {
            version = generation;
            if (!entries.TryGetValue(key, out var entry)) return null;
            var elapsed = Stopwatch.GetElapsedTime(entry.Created);
            if (elapsed < entry.Lifetime && elapsed.TotalSeconds < seconds) return entry.Reply;
            entries.Remove(key);
            return null;
        }
    }

    internal void Store(string key, float seconds, int version, HttpResponseMessage response, HttpReply reply)
    {
        var headers = response.Headers;
        var policy = headers.CacheControl;
        if (reply.Status != 200 || policy is { NoStore: true } or { NoCache: true } or { Private: true } ||
            headers.Contains("Set-Cookie") || headers.Contains("Vary") || headers.Contains("Pragma") ||
            (headers.Contains("Cache-Control") && policy is null)) return;

        var lifetime = TimeSpan.FromSeconds(seconds);
        var maxAge = policy?.MaxAge;
        if (maxAge is null && response.Content.Headers.Expires is { } expires)
            maxAge = expires - (headers.Date ?? DateTimeOffset.UtcNow);
        if (maxAge.HasValue)
        {
            var remaining = maxAge.Value - (headers.Age ?? TimeSpan.Zero);
            if (remaining <= TimeSpan.Zero) return;
            if (remaining < lifetime) lifetime = remaining;
        }
        lock (entries)
        {
            if (version != generation) return;
            if (entries.Count >= 8 && !entries.ContainsKey(key))
                entries.Remove(entries.MinBy(pair => pair.Value.Created).Key);
            entries[key] = new(reply, Stopwatch.GetTimestamp(), lifetime);
        }
    }
}
