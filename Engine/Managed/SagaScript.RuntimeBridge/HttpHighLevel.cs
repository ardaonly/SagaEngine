// SPDX-License-Identifier: MPL-2.0
namespace SagaEngine.Scripting;

public abstract partial class SagaScript
{
    private ScriptHttp? http;

    /// <summary>Send web requests without waiting on the game thread (com.saga.http).</summary>
    protected ScriptHttp Http => http ??= new ScriptHttp(this);

    internal void CloseHttp() => http?.Close();
}

/// <summary>
/// Each behavior tracks its latest request and any requests given a name.
/// Keep the returned handles in C# to track several requests independently.
/// </summary>
public sealed partial class ScriptHttp
{
    private readonly SagaScript script;
    private readonly List<ScriptHttpRequest> pending = [];
    private readonly Dictionary<string, ScriptHttpRequest> named = new(StringComparer.Ordinal);
    private readonly HttpResponseCache cache = new();
    private bool reported;
    private bool closed;

    internal ScriptHttp(SagaScript script) => this.script = script;

    /// <summary>The latest request, or null before the first request.</summary>
    public ScriptHttpRequest? Last { get; private set; }

    /// <summary>The latest HTTP status, or zero while waiting or if the service could not be reached.</summary>
    public int Status => Last?.Status ?? 0;

    /// <summary>The latest reply as UTF-8 text. An HTTP error can also have a body.</summary>
    public string Text => Last?.Text ?? "";

    /// <summary>A description of the last failure, empty while waiting or on success.</summary>
    public string Error => Last?.Error ?? "";

    /// <summary>Start one GET. Check for the reply in Every frame.</summary>
    [SagaBlock("get from URL {url}", Category = "Game")]
    public ScriptHttpRequest Get(string url = "https://example.com/") => Send("GET", url);

    [SagaBlock("get from URL {url} as {name}", Category = "Game")]
    public ScriptHttpRequest Get(string name, string url) => Start(new("GET", url, Name: name));

    /// <summary>Post plain UTF-8 text.</summary>
    [SagaBlock("post text {text} to URL {url}", Category = "Game")]
    public ScriptHttpRequest Post(string url, string text) => Send("POST", url, text);

    [SagaBlock("post text {text} to URL {url} as {name}", Category = "Game")]
    public ScriptHttpRequest Post(string name, string url, string text) => Start(new("POST", url, text, Name: name));

    /// <summary>Send a snapshot of a JSON document. Requires the JSON package.</summary>
    [SagaBlock("post JSON {value} to URL {url}", Category = "Game")]
    public ScriptHttpRequest PostJson(string url, ScriptJson value) =>
        Start(new("POST", url, value?.ToText(), "application/json"), invalidJson: value is null);

    [SagaBlock("post JSON {value} to URL {url} as {name}", Category = "Game")]
    public ScriptHttpRequest PostJson(string name, string url, ScriptJson value) =>
        Start(new("POST", url, value?.ToText(), "application/json", Name: name), invalidJson: value is null);

    /// <summary>Download to a named Save file. Replace its contents only after a successful transfer.</summary>
    [SagaBlock("download URL {url} to file {file}", Category = "Game")]
    public ScriptHttpRequest Download(string url, string file, ScriptSave? storage = null) =>
        Transfer(new("GET", url), file, storage);

    [SagaBlock("download URL {url} to file {file} as {name}", Category = "Game")]
    public ScriptHttpRequest Download(string name, string url, string file, ScriptSave? storage = null) =>
        Transfer(new("GET", url, Name: name), file, storage);

    /// <summary>POST the raw bytes of a named Save file.</summary>
    [SagaBlock("upload file {file} to URL {url}", Category = "Game")]
    public ScriptHttpRequest Upload(string url, string file, ScriptSave? storage = null) =>
        Transfer(new("POST", url), file, storage);

    [SagaBlock("upload file {file} to URL {url} as {name}", Category = "Game")]
    public ScriptHttpRequest Upload(string name, string url, string file, ScriptSave? storage = null) =>
        Transfer(new("POST", url, Name: name), file, storage);

    internal ScriptHttpRequest Transfer(HttpPlan plan, string file, ScriptSave? storage) =>
        Start(plan with { File = file ?? "", Files = (storage ?? script.Session.Save).TransferFiles });

    /// <summary>Replace a resource with plain text.</summary>
    public ScriptHttpRequest Put(string url, string text) => Send("PUT", url, text);

    /// <summary>Ask the service to delete a resource.</summary>
    public ScriptHttpRequest Delete(string url) => Send("DELETE", url);

    /// <summary>Send GET, HEAD, POST, PUT, PATCH or DELETE with optional headers and a UTF-8 body.</summary>
    public ScriptHttpRequest Send(string method, string url, string? body = null, string contentType = "text/plain",
        IReadOnlyDictionary<string, string>? headers = null, float timeoutSeconds = 15) =>
        Start(new(method, url, body, contentType, headers, timeoutSeconds));

    internal ScriptHttpRequest Start(HttpPlan plan, bool invalidJson = false)
    {
        pending.RemoveAll(static request => request.IsDone);
        if (closed) return Reject("This behavior has ended.");
        if (plan.Name is { } name)
        {
            if (string.IsNullOrWhiteSpace(name) || name.Length > 128)
                return Reject("Use a request name of 1 to 128 characters.");
            if (named.TryGetValue(name, out var previous))
            {
                if (!previous.IsDone) return Reject("This request name is already in use.");
            }
            else if (named.Count >= 16) return Reject("Forget a completed request before using another name.");
        }
        var request = invalidJson ? new ScriptHttpRequest("Missing JSON document.") :
            pending.Count >= 4 ? new ScriptHttpRequest("Four requests are already in progress.", "busy") :
            ScriptHttpRequest.Start(plan, cache);
        if (!request.IsDone) pending.Add(request);
        if (plan.Name is not null) named[plan.Name] = request;
        reported = false;
        return Last = request;
    }

    private ScriptHttpRequest Reject(string reason)
    {
        reported = false;
        return Last = new ScriptHttpRequest(reason);
    }

    public ScriptHttpRequest? Response(string name) => name is null ? null : named.GetValueOrDefault(name);

    [SagaBlock("if HTTP request {name} just finished", Category = "Game")]
    public bool Finished(string name)
    {
        if (Response(name) is not { IsDone: true, ReportedByName: false } request) return false;
        request.ReportedByName = true;
        return true;
    }

    [SagaBlock("if HTTP request {name} succeeded", Category = "Game")]
    public bool Succeeded(string name) => Response(name)?.Ok == true;

    [SagaBlock("if HTTP reply {name} loads into JSON {target}", Category = "Game")]
    public bool LoadJson(string name, ScriptJson target) =>
        target is not null && Response(name) is { Ok: true } request && target.Read(request.Text);

    [SagaBlock("show HTTP reply {name}", Category = "Game")]
    public void ShowReply(string name) => Show(Response(name));

    [SagaBlock("cancel HTTP request {name}", Category = "Game")]
    public void Cancel(string name) => Response(name)?.Cancel();

    [SagaBlock("forget completed HTTP request {name}", Category = "Game")]
    public void Forget(string name)
    {
        if (Response(name) is { IsDone: true }) named.Remove(name);
    }

    [SagaBlock("store HTTP progress in percent in {key}", Category = "Game")]
    public void StoreProgress(string key) => script.Session.Values.Set(key, (Last?.Progress ?? 0) * 100);

    [SagaBlock("store progress of HTTP request {name} in percent in {key}", Category = "Game")]
    public void StoreProgress(string name, string key) =>
        script.Session.Values.Set(key, (Response(name)?.Progress ?? 0) * 100);

    /// <summary>True once for the latest reply, including errors and cancellation.</summary>
    [SagaBlock("if the HTTP request just finished", Category = "Game")]
    public bool Finished()
    {
        if (reported || Last is not { IsDone: true }) return false;
        reported = true;
        return true;
    }

    [SagaBlock("if the HTTP request is running", Category = "Game")]
    public bool IsBusy() => Last is { IsDone: false };

    [SagaBlock("if the HTTP request succeeded", Category = "Game")]
    public bool Succeeded() => Last?.Ok == true;

    [SagaBlock("if the HTTP status is {code}", Category = "Game")]
    public bool StatusIs(int code = 200) => Last is { IsDone: true } && Status == code;

    /// <summary>Read a successful reply into the working JSON document. Invalid input leaves it unchanged.</summary>
    [SagaBlock("if the HTTP reply loads into JSON {target}", Category = "Game")]
    public bool LoadJson(ScriptJson target) => target is not null && Succeeded() && target.Read(Text);

    /// <summary>Show the latest reply or its error for three seconds.</summary>
    [SagaBlock("show the HTTP reply", Category = "Game")]
    public void ShowReply() => Show(Last);

    private void Show(ScriptHttpRequest? request)
    {
        if (request is not { IsDone: true }) return;
        var message = request.Ok ? request.Text : request.Error;
        script.Session.Say(message.Length > 512 ? message[..512] : message, 3);
    }

    [SagaBlock("cancel the HTTP request", Category = "Game")]
    public void Cancel() => Last?.Cancel();

    internal void Close()
    {
        closed = true;
        foreach (var request in pending) request.Cancel();
        pending.Clear();
        named.Clear();
        cache.Clear();
        Last = null;
    }
}
