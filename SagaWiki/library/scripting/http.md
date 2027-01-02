# HTTP

Open **Packages → HTTP → Add to project** to enable `http.highlevel`.
Use it for a daily challenge, a leaderboard or a message from a web service.
The blocks are in **Game**. Add the [JSON package](json.md) if the service
sends or accepts JSON documents. Add [Save](saving-progress.md) to transfer files.

## Read a message

Start a request once. Check for the reply each frame. Replace the example
address with the URL of a service that returns a short text message.

```csharp
using SagaEngine.Scripting;

public sealed class News : SagaBehavior
{
    public override void OnStart()
    {
        Http.Get("https://example.com/news");
    }

    public override void OnUpdate(float dt)
    {
        if (!Http.Finished()) return;
        if (Http.Succeeded()) Say(Http.Text);
        else Log.Warn(Http.Error);
    }
}
```

In Visual Blocks, put **get from URL** under **When the game starts**.
Under **Every frame**, use **if the HTTP request just finished** with
**show the HTTP reply** inside it. This shows up to 512 characters or a
short error message. Starting a new GET every frame would send many requests.

Each behavior tracks its own latest request. `Http.Finished()` returns true
once, even on a failure. `Http.IsBusy()` stays true until the request ends.
`Http.Status` is the HTTP status code. A value of zero means there is no
HTTP status yet or the request failed before a reply was available.
A status from 200 through 299 counts as success. A 404 or a 500 can still
have useful text in `Http.Text`.

## Post a score

With JSON enabled, build the document and call this when a round ends.

```csharp
var score = Json.Create();
score.Set("points", 450);
Http.PostJson("https://example.com/scores", score);
```

The request takes a copy of the data when it starts. If the service sends
back a JSON object like `{"rank":3}`, read it in the update.

```csharp
if (Http.Finished() && Http.LoadJson(Json))
    Say("Rank " + Json.GetInt("rank"));
```

The **post JSON to URL** block sends the behavior's working JSON document.
**If the HTTP reply loads into JSON** runs its blocks only for a successful
reply with valid JSON. On failure the working document stays as it was.

## Follow more than one request

Give each request a name. In Visual Blocks, use **get from URL as** and
**if HTTP request just finished** with the same name.

```csharp
public override void OnStart()
{
    Http.Get("scores", "https://example.com/scores");
    Http.Get("news", "https://example.com/news");
}

public override void OnUpdate(float dt)
{
    if (Http.Finished("scores"))
    {
        var scores = Http.Response("scores");
        if (scores is { Ok: true }) Log.Info(scores.Text);
        else Log.Warn(scores?.Error ?? "");
    }
    if (Http.Finished("news")) Http.ShowReply("news");
}
```

Each name reports completion once, independently of `Http.Finished()` for
the latest request. Use `Http.Succeeded("scores")`, `Http.LoadJson("scores", Json)`
or `Http.Cancel("scores")` to work with that request. An unknown name
returns null from `Http.Response`. You can reuse a name after it finishes.
A second call with a busy name fails and leaves the original request in place.
Each behavior remembers up to 16 names. Use `Http.Forget("scores")` to free a
completed name. Names are case-sensitive and can have up to 128 characters.

## Transfer a game file

Enable `save.highlevel`. Use a single file name in this game's Save folder.
Paths, hidden files and numbered save slots are unavailable. In a session
without access to Save files the request fails before contacting the server.

```csharp
public override void OnStart()
{
    Http.Download("level", "https://example.com/map.json", "map.json");
}

public override void OnUpdate(float dt)
{
    Http.StoreProgress("level", "downloadPercent");
    if (Http.Finished("level") && Http.Succeeded("level"))
        Log.Info(Save.ReadText("map.json"));
}
```

`Http.Download(url, "map.json")` also works without a name. The game keeps the
previous file during the download. Only a complete, successful reply replaces
it. Read the result with Save. The request keeps no second copy in memory.

`Http.Upload(url, "player.json")` sends an existing file in a POST as raw
`application/octet-stream` bytes. The service must accept this format.
For a JSON endpoint, use `Http.PostJson` with a JSON document.
Both file directions support up to 64 MiB per transfer.

## More control

Add `http.lowlevel` under **More control** alongside `http.highlevel`.
In C#, prepare options with `Http.Create`. Each call to a verb sends a
snapshot of those options. The builder can be reused.

```csharp
var request = Http.Create("https://example.com/players")
    .Header("Accept", "application/json")
    .Query("page", 2)
    .Query("limit", 50)
    .Timeout(10)
    .Retry(2)
    .RetryDelay(1);

var response = request.Named("players").Get();
```

`Query` escapes keys and values. The builder also offers `Head()`, `Post(text)`,
`PostJson(document)`, `Put(text)`, `Patch(text)`, `Delete()`, `Download(file)`
and `Upload(file)`. To authenticate, use `request.BearerToken(token)` or
`request.ApiKey("X-API-Key", key)` before sending. Use HTTPS and keep
service secrets on the server. Avoid putting credentials in URLs.

Retries are off by default. `Retry(2)` allows two extra attempts for GET and
HEAD on transient connection failures or status 408, 429, 500, 502, 503 or 504.
The limit is five extra attempts. The delay defaults to one second.
A longer `Retry-After` from the service takes priority. All attempts and
delays share the same timeout. Posting a score never retries automatically.

### Cache a public reply

```csharp
var daily = Http.Create("https://example.com/daily").Cache(300);
daily.Named("challenge").Get();
```

For up to 300 seconds, another cached GET for the same URL can reuse this
reply. Each behavior keeps at most eight replies in memory for up to a day.
Only GET replies with status 200, no custom request headers and no file
transfer qualify. The cache skips cookies, varying replies, private replies
and responses marked `no-cache` or `no-store`. A shorter server lifetime
takes priority. Use `Http.ClearCache()` to empty the cache.

## Inspect a reply

Every send returns a `ScriptHttpRequest`. Keep it in a field or use
`Http.Last` or `Http.Response(name)` to find it later. Check `IsDone` in
the update before using the final result.

| Member | Meaning |
| --- | --- |
| `Ok`, `Status`, `Text`, `Error` | Success, HTTP status, UTF-8 reply and a description of any error. |
| `ErrorCode` | Empty on success or while waiting. Failures use `invalid`, `busy`, `http`, `network`, `size`, `file`, `incomplete`, `timeout` or `cancelled`. |
| `IsTimeout`, `IsCancelled` | Distinguish the deadline from cancellation by the game. |
| `Elapsed`, `Attempts`, `IsCached` | Real seconds, number of attempts and whether a cached reply was used. |
| `Progress` | Fraction from 0 to 1 for the upload or incoming body. With unknown length it stays at zero until success. |
| `BytesTransferred`, `TotalBytes` | Current transfer count and expected size. An unknown size is −1. |
| `Size`, `Bytes()` | Reply size in bytes and a copy of the buffered body. A file download leaves the body on disk. |
| `Headers`, `Header("Content-Type")` | Read-only headers and case-insensitive lookup. Missing headers return empty text. |
| `ReadJson()` | With JSON enabled, parse a separate document or return null. |
| `Cancel()` | Cancel this request. The service may already have received it. |

## Limits and permissions

- `Http.Post(url, text)` and `Http.Put(url, text)` send plain text.
  `Http.Delete(url)` requests deletion. `Http.Send` accepts GET, HEAD,
  POST, PUT, PATCH and DELETE with optional headers and a timeout.
- Each behavior can have four requests in flight. Buffered request and
  reply bodies are limited to 1 MiB each. The timeout defaults to 15
  seconds and can be set above zero and up to 120 seconds.
- Requests continue during a game pause. Destroying the behavior or
  leaving the scene cancels outstanding requests.
- Use an absolute HTTP or HTTPS URL without embedded credentials.
  The client does not follow redirects or keep a cookie jar.
- [Project code packages](code-packages.md) need the `network` permission
  for HTTP. File transfers also require `files`.
