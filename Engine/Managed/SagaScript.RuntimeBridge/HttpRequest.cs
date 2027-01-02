// SPDX-License-Identifier: MPL-2.0
using System.Collections.ObjectModel;
using System.Diagnostics;
using System.Net.Http.Headers;
using System.Text;

namespace SagaEngine.Scripting;

/// <summary>A single web request. Poll IsDone from the game loop before reading the result.</summary>
public sealed class ScriptHttpRequest
{
    private const int MaxBytes = 1024 * 1024;
    private const int MaxFileBytes = 64 * MaxBytes;

    // Share connections only. Requests never share credentials or a cookie jar.
    private static readonly HttpClient Client = new(new SocketsHttpHandler
    {
        AllowAutoRedirect = false,
        UseCookies = false,
        PooledConnectionLifetime = TimeSpan.FromMinutes(5),
        MaxConnectionsPerServer = 8,
    }) { Timeout = Timeout.InfiniteTimeSpan };

    private readonly Task<HttpReply> completion;
    private readonly object gate = new();
    private readonly Stopwatch clock = new();
    private CancellationTokenSource? cancellation;
    private long transferred;
    private long total = -1;
    private int attempts;
    internal bool ReportedByName { get; set; }

    private static HttpReply Failure(string code, string reason) => new(0, code, reason, "", []);

    internal ScriptHttpRequest(string error, string code = "invalid") =>
        completion = Task.FromResult(Failure(code, error));

    private ScriptHttpRequest(HttpRequestMessage message, HttpPlan plan, HttpResponseCache cache)
    {
        clock.Start();
        cancellation = new CancellationTokenSource();
        var token = cancellation.Token;
        // Network work never invokes a script or calls the native host.
        completion = Task.Run(async () =>
        {
            try { return await Fetch(message, plan, cache, token).ConfigureAwait(false); }
            finally
            {
                clock.Stop();
                message.Dispose();
                lock (gate)
                {
                    cancellation.Dispose();
                    cancellation = null;
                }
            }
        });
    }

    internal static ScriptHttpRequest Start(HttpPlan plan, HttpResponseCache cache)
    {
        if (string.IsNullOrWhiteSpace(plan.Url) || plan.Url.Length > 8192 ||
            !Uri.TryCreate(plan.Url, UriKind.Absolute, out var uri) || uri.Scheme is not ("http" or "https") ||
            uri.Host.Length == 0 || uri.UserInfo.Length != 0)
            return new("Use an HTTP or HTTPS URL without embedded credentials.");
        if (!float.IsFinite(plan.Timeout) || plan.Timeout <= 0 || plan.Timeout > 120)
            return new("Timeout must be greater than 0 and at most 120 seconds.");
        if (plan.Retries is < 0 or > 5 || !float.IsFinite(plan.Delay) || plan.Delay is < 0 or > 120)
            return new("Use 0 to 5 retries and a delay of 0 to 120 seconds.");
        if (!float.IsFinite(plan.CacheSeconds) || plan.CacheSeconds is < 0 or > 86400)
            return new("Cache duration must be between 0 and 86400 seconds.");
        var verb = plan.Method?.ToUpperInvariant();
        if (verb is not ("GET" or "HEAD" or "POST" or "PUT" or "PATCH" or "DELETE"))
            return new("Unsupported HTTP method.");
        if (plan.Body is not null && verb is "GET" or "HEAD") return new("GET and HEAD take no body.");
        if (plan.Body is not null && Encoding.UTF8.GetByteCount(plan.Body) > MaxBytes)
            return new("The request body exceeds 1 MiB.", "size");
        if (plan.File is not null && plan.Files is null) return new("Save files are unavailable.", "file");

        var message = new HttpRequestMessage(new HttpMethod(verb), uri);
        try
        {
            if (plan.Body is not null)
            {
                var type = MediaTypeHeaderValue.Parse(plan.ContentType);
                type.CharSet = "utf-8";
                message.Content = new StringContent(plan.Body, Encoding.UTF8, type);
            }
            if (plan.Headers is not null)
            {
                foreach (var (key, value) in plan.Headers)
                {
                    if (string.IsNullOrWhiteSpace(key) || value is null || value.Contains('\r') || value.Contains('\n') ||
                        key.ToUpperInvariant() is "HOST" or "CONNECTION" or "CONTENT-LENGTH" or "TRANSFER-ENCODING" or
                            "PROXY-AUTHORIZATION" or "UPGRADE" or "TE" or "TRAILER")
                        throw new FormatException();
                    message.Headers.Add(key, value);
                }
            }
            // No references to mutable script dictionaries on the worker.
            return new(message, plan with { Headers = null, Body = null, Method = verb }, cache);
        }
        catch (Exception ex) when (ex is FormatException or ArgumentException or InvalidOperationException)
        {
            message.Dispose();
            return new("Invalid HTTP header or content type.");
        }
    }

    private async Task<HttpReply> Fetch(HttpRequestMessage message, HttpPlan plan, HttpResponseCache cache,
        CancellationToken cancel)
    {
        using var deadline = CancellationTokenSource.CreateLinkedTokenSource(cancel);
        deadline.CancelAfter(TimeSpan.FromSeconds(plan.Timeout));
        var token = deadline.Token;
        try
        {
            token.ThrowIfCancellationRequested();
            var path = plan.File is null ? null : plan.Files!.TransferPath(plan.File);
            using var upload = path is not null && plan.Method == "POST" ?
                new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read, 32768, FileOptions.Asynchronous) : null;
            if (upload is not null)
            {
                if (upload.Length > MaxFileBytes) return Failure("size", "Upload exceeds 64 MiB.");
                Interlocked.Exchange(ref total, upload.Length);
                message.Content = new HttpFileContent(upload, count => Interlocked.Exchange(ref transferred, count));
            }

            int version = 0;
            var key = plan.Method == "GET" && path is null && plan.CacheSeconds > 0 && !message.Headers.Any()
                ? message.RequestUri!.AbsoluteUri : null;
            if (key is not null && cache.Lookup(key, plan.CacheSeconds, out version) is { } cached)
            {
                IsCached = true;
                Interlocked.Exchange(ref total, cached.Size);
                Interlocked.Exchange(ref transferred, cached.Size);
                return cached;
            }

            int retries = plan.Method is "GET" or "HEAD" ? plan.Retries : 0;
            var delay = TimeSpan.FromSeconds(plan.Delay);
            for (int attempt = 0; ; attempt++)
            {
                if (attempt > 0)
                {
                    await Task.Delay(delay, token).ConfigureAwait(false);
                    delay = TimeSpan.FromSeconds(plan.Delay);
                    Interlocked.Exchange(ref transferred, 0);
                    Interlocked.Exchange(ref total, -1);
                }
                token.ThrowIfCancellationRequested();
                using var retry = attempt > 0 ? new HttpRequestMessage(message.Method, message.RequestUri) : null;
                if (retry is not null)
                    foreach (var header in message.Headers) retry.Headers.Add(header.Key, header.Value);
                Interlocked.Increment(ref attempts);
                try
                {
                    using var response = await Client.SendAsync(retry ?? message, HttpCompletionOption.ResponseHeadersRead,
                        token).ConfigureAwait(false);
                    if (attempt < retries && (int)response.StatusCode is 408 or 429 or 500 or 502 or 503 or 504)
                    {
                        // Honor a longer server delay. A delay beyond our deadline cannot start another send.
                        var hint = response.Headers.RetryAfter;
                        var minimum = hint?.Delta ?? (hint?.Date - DateTimeOffset.UtcNow);
                        if (minimum > delay) delay = TimeSpan.FromSeconds(Math.Min(minimum.Value.TotalSeconds, 120));
                        continue;
                    }
                    var result = await ReadReply(response, plan, token).ConfigureAwait(false);
                    if (key is not null) cache.Store(key, plan.CacheSeconds, version, response, result);
                    return result;
                }
                catch (HttpRequestException ex) when (attempt < retries && ex.HttpRequestError is
                    HttpRequestError.ConnectionError or HttpRequestError.NameResolutionError or HttpRequestError.ResponseEnded)
                {
                    // A fresh request is necessary for each attempt.
                }
                catch (HttpIOException ex) when (attempt < retries && ex.HttpRequestError == HttpRequestError.ResponseEnded) { }
            }
        }
        catch (OperationCanceledException)
        {
            return cancel.IsCancellationRequested ? Failure("cancelled", "Request cancelled.") :
                Failure("timeout", "Request timed out.");
        }
        catch (HttpRequestException ex)
        {
            return Failure("network", $"Request failed ({ex.HttpRequestError}).");
        }
        catch (InvalidDataException) { return Failure("size", "HTTP reply exceeds the size limit."); }
        catch (HttpIOException) { return Failure("network", "Could not read the HTTP reply."); }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or ArgumentException or
            NotSupportedException or InvalidOperationException)
        {
            return plan.File is null ? Failure("network", "Could not read the HTTP reply.") :
                Failure("file", "Could not access the Save file.");
        }
    }

    private async Task<HttpReply> ReadReply(HttpResponseMessage response, HttpPlan plan, CancellationToken token)
    {
        var headers = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        foreach (var (name, values) in response.Headers.Concat(response.Content.Headers))
            headers[name] = string.Join(", ", values);
        int status = (int)response.StatusCode;
        bool download = plan.File is not null && plan.Method == "GET" && response.IsSuccessStatusCode;
        if (download && (status == 206 || response.Content.Headers.ContentRange is not null))
            return new(status, "incomplete", "A partial reply cannot replace the file.", "", [],
                Headers: new ReadOnlyDictionary<string, string>(headers));
        bool upload = plan.File is not null && plan.Method == "POST";
        long length = plan.Method == "HEAD" ? 0 : response.Content.Headers.ContentLength ?? -1;
        int limit = download ? MaxFileBytes : MaxBytes;
        if (length > limit) throw new InvalidDataException();
        if (!upload) Interlocked.Exchange(ref total, length);

        using var input = await response.Content.ReadAsStreamAsync(token).ConfigureAwait(false);
        long size = 0;
        async Task Copy(Stream output)
        {
            byte[] buffer = new byte[32768];
            int count;
            while ((count = await input.ReadAsync(buffer, token).ConfigureAwait(false)) > 0)
            {
                size += count;
                if (size > limit) throw new InvalidDataException();
                await output.WriteAsync(buffer.AsMemory(0, count), token).ConfigureAwait(false);
                if (!upload) Interlocked.Exchange(ref transferred, size);
            }
        }
        byte[] bytes = [];
        if (download)
            await plan.Files!.DownloadAsync(plan.File!, Copy, token).ConfigureAwait(false);
        else
        {
            using var output = new MemoryStream();
            await Copy(output).ConfigureAwait(false);
            bytes = output.ToArray();
        }
        int start = bytes.AsSpan().StartsWith(Encoding.UTF8.Preamble) ? Encoding.UTF8.Preamble.Length : 0;
        var text = Encoding.UTF8.GetString(bytes, start, bytes.Length - start);
        return new(status, response.IsSuccessStatusCode ? "" : "http", response.IsSuccessStatusCode ? "" : $"HTTP {status}",
            text, bytes, size, new ReadOnlyDictionary<string, string>(headers));
    }

    private HttpReply? Result => completion.IsCompletedSuccessfully ? completion.Result : null;

    public bool IsDone => completion.IsCompleted;
    public bool Ok => Result is { Status: >= 200 and < 300, ErrorCode: "" };
    public int Status => Result?.Status ?? 0;
    public string Error => completion.IsFaulted ? "Request failed." : Result?.Error ?? "";
    public string ErrorCode => completion.IsFaulted ? "network" : Result?.ErrorCode ?? "";
    public bool IsTimeout => ErrorCode == "timeout";
    public bool IsCancelled => ErrorCode == "cancelled";
    public bool IsCached { get; private set; }
    public string Text => Result?.Text ?? "";
    public IReadOnlyDictionary<string, string> Headers => Result?.Headers ?? ReadOnlyDictionary<string, string>.Empty;
    public int Attempts => Volatile.Read(ref attempts);
    public double Elapsed => clock.Elapsed.TotalSeconds;
    public long Size => Result?.Size ?? 0;
    public long BytesTransferred => Interlocked.Read(ref transferred);
    public long TotalBytes => Interlocked.Read(ref total);
    public float Progress
    {
        get
        {
            if (Ok) return 1;
            long length = TotalBytes;
            return length > 0 ? Math.Min(1, (float)BytesTransferred / length) : 0;
        }
    }

    /// <summary>Copy the raw reply body. Downloaded files are left on disk.</summary>
    public byte[] Bytes() => Result is { } reply ? (byte[])reply.Bytes.Clone() : [];

    /// <summary>Look up a reply header without regard to case.</summary>
    public string Header(string name) => name is not null && Headers.TryGetValue(name, out var value) ? value : "";

    /// <summary>Parse the reply body as a separate document, including error replies. Requires the JSON package.</summary>
    public ScriptJson? ReadJson() => ScriptJsonCodec.ParseText(Text, out _);

    /// <summary>Stop waiting for this reply. The service may already have received the request.</summary>
    public void Cancel()
    {
        lock (gate) cancellation?.Cancel();
    }
}
