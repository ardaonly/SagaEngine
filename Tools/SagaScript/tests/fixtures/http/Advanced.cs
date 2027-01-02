// SPDX-License-Identifier: MPL-2.0
using System;
using System.Threading;
using SagaEngine.Scripting;

namespace StarterArena;

public sealed class AdvancedWeb : SagaBehavior
{
    private const string Root = "http://127.0.0.1:PORT/";

    private static ScriptHttpRequest Wait(ScriptHttpRequest request)
    {
        if (!SpinWait.SpinUntil(() => request.IsDone, 5000)) throw new Exception("no reply");
        return request;
    }

    public override void OnStart()
    {
        var news = Http.Get("news", Root + "slow");
        var scores = Http.Create(Root + "query?existing=1#ignored")
            .Named("scores").Query("page", 2).Query("name", "İpek & +")
            .Header("Accept", "application/json").BearerToken("sample").ApiKey("X-Game-Key", "example").Timeout(3);
        var result = scores.Get();
        scores.BearerToken("changed");
        if (!Wait(result).Ok || !Http.Finished("scores") || Http.Finished("scores") || !Http.Finished() ||
            Http.Response("scores") != result || Http.Finished("news") || !Http.Succeeded("scores") ||
            !Http.LoadJson("scores", Json) || Json.GetInt("rank") != 3 || result.Headers["x-result"] != "ok" ||
            result.Size != 10 || result.Elapsed <= 0 || result.Attempts != 1 || result.Progress != 1)
            throw new Exception("named reply " + result.Error);
        if (Http.Get("news", Root).ErrorCode != "invalid" || Http.Response("news") != news)
            throw new Exception("replaced active name");
        Http.Cancel("news");
        if (!Wait(news).IsCancelled || !Http.Finished("news") || Http.Finished("news"))
            throw new Exception("named cancel");
        Http.Forget("news");
        if (Http.Response("news") != null) throw new Exception("forget");
        if (!Wait(Http.Create(Root + "slow").Timeout(0.1f).Get()).IsTimeout) throw new Exception("timeout");

        var retry = Wait(Http.Create(Root + "retry").Retry(3).RetryDelay(0.01f).Get());
        var post = Wait(Http.Create(Root + "score").Retry(3).Post("450"));
        var missing = Wait(Http.Create(Root + "missing").Retry(3).Get());
        if (!retry.Ok || retry.Attempts != 3 || retry.Text != "3" || post.Attempts != 1 || post.Status != 503 ||
            missing.Attempts != 1 || missing.ErrorCode != "http") throw new Exception("retry policy");
        var timed = Wait(Http.Create(Root + "retry-delay").Retry(1).RetryDelay(2).Timeout(0.5f).Get());
        if (timed.Attempts != 1 || !timed.IsTimeout) throw new Exception("deadline during retry delay");
        var limited = Wait(Http.Create(Root + "later").Retry(2).RetryDelay(0).Timeout(0.5f).Get());
        if (limited.Attempts != 1 || !limited.IsTimeout) throw new Exception("Retry-After");
        if (!Wait(Http.Create(Root).Head()).Ok) throw new Exception("HEAD interpreted content length as body");

        var cache = Http.Create(Root + "cache").Cache(300);
        var first = Wait(cache.Get());
        first.Bytes()[0] = 0;
        var cached = Wait(cache.Get());
        if (first.Text != "1" || first.IsCached || !cached.IsCached || cached.Attempts != 0 ||
            cached.Bytes()[0] != '1') throw new Exception("cache miss or mutable storage");
        if (Wait(Http.Create(Root + "cache").BearerToken("sample").Cache(300).Get()).Text != "2" ||
            Wait(cache.Get()).Text != "1") throw new Exception("cache mixed credentials");
        Http.ClearCache();
        if (Wait(cache.Get()).Text != "3") throw new Exception("cache clear");
        foreach (var path in new[] { "expired", "private" })
        {
            var policy = Http.Create(Root + path).Cache(300);
            if (Wait(policy.Get()).Text != "1" || Wait(policy.Get()).Text != "2")
                throw new Exception("ignored Cache-Control");
        }
        var shortCache = Http.Create(Root + "cache").Cache(0.05f);
        Thread.Sleep(100);
        if (Wait(shortCache.Get()).IsCached) throw new Exception("expired cache");

        var download = Wait(Http.Download(Root + "download", "map.bin"));
        if (!download.Ok || download.Progress != 1 || download.Size != 1280000 || download.Bytes().Length != 0 ||
            Save.ReadBytes("map.bin")?.Length != 1280000) throw new Exception("download " + download.Error);
        var upload = Wait(Http.Upload(Root + "upload", "map.bin"));
        if (upload.Status != 201 || upload.Text != "received" || upload.BytesTransferred != 1280000 ||
            upload.TotalBytes != 1280000 || upload.Progress != 1) throw new Exception("upload " + upload.Error);
        var chunked = Wait(Http.Create(Root + "chunked").Download("map.txt"));
        if (!chunked.Ok || chunked.TotalBytes != -1 || chunked.Size != 6 || Save.ReadText("map.txt") != "abcdef")
            throw new Exception("chunked transfer");
        var partial = Http.Download("map", Root + "partial", "map.txt");
        if (!SpinWait.SpinUntil(() => partial.Progress == 0.5f, 3000)) throw new Exception("progress");
        Http.StoreProgress("map", "progress");
        partial.Cancel();
        if (!Wait(partial).IsCancelled || Shared.Get("progress") != 50 ||
            Wait(Http.Download(Root + "missing", "map.txt")).Status != 404 ||
            Wait(Http.Download(Root + "too-big", "map.txt")).ErrorCode != "size" ||
            Wait(Http.Download(Root + "range", "map.txt")).ErrorCode != "incomplete" ||
            Wait(Http.Download(Root + "incomplete", "map.txt")).Ok || Save.ReadText("map.txt") != "abcdef")
            throw new Exception("lost previous save on failure");
        foreach (var bad in new[] { "../escape", "file/escape", ".hidden" })
        {
            if (Wait(Http.Download(Root, bad)).Attempts != 0 || Wait(Http.Upload(Root, bad)).Attempts != 0)
                throw new Exception("unsafe path");
        }
    }
}
