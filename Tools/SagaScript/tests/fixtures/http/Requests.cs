// SPDX-License-Identifier: MPL-2.0
using System;
using System.Collections.Generic;
using System.Threading;
using SagaEngine.Scripting;

namespace StarterArena;

public sealed class WebProbe : SagaBehavior
{
    private const string Root = "http://127.0.0.1:PORT/";
    internal static ScriptHttpRequest? Outstanding;

    // The test host runs one update after OnStart, with no rendered frames.
    private static void Wait(ScriptHttpRequest request)
    {
        if (!SpinWait.SpinUntil(() => request.IsDone, 5000)) throw new Exception("no reply");
    }

    public override void OnStart()
    {
        if (Http.IsBusy() || Http.Finished() || Http.Succeeded()) throw new Exception("initial state");
        var invalid = Http.Get("file:///invalid");
        if (!invalid.IsDone || invalid.Ok || invalid.Status != 0 || invalid.Error == "" ||
            !Http.Finished() || Http.Finished()) throw new Exception("invalid URL");
        if (!Http.Send("GET", Root, headers: new Dictionary<string, string> { ["Host"] = "invalid" }).IsDone ||
            !Http.Send("GET", Root, timeoutSeconds: float.NaN).IsDone ||
            !Http.Post(Root, new string('a', 1048577)).IsDone) throw new Exception("input limits");

        var slow = Http.Get(Root + "slow");
        if (!Http.IsBusy() || slow.IsDone || Http.Finished()) throw new Exception("GET blocked the game");
        var json = Json.Create();
        json.Set("name", "İpek");
        var sent = Http.PostJson(Root + "echo", json);
        json.Set("name", "Changed");
        Wait(sent);
        if (!sent.Ok || !Http.Finished() || Http.Finished() || !Http.StatusIs(201) || !Http.Succeeded() ||
            !Http.LoadJson(Json) || Json.GetString("name") != "İpek" ||
            sent.ReadJson()?.GetString("name") != "İpek" || sent.Header("X-Reply") != "echo")
            throw new Exception("JSON reply " + sent.Status + " " + sent.Error);
        slow.Cancel();
        Wait(slow);
        if (slow.Ok || !slow.Error.Contains("cancelled") || Http.Last != sent) throw new Exception("cancel");

        var plain = Http.Post(Root + "text", "Türkçe 🐚");
        Wait(plain);
        if (!plain.Ok || plain.Text != "Türkçe 🐚" || Http.LoadJson(Json) || Json.GetString("name") != "İpek")
            throw new Exception("text or invalid document");
        var patch = Http.Send("PATCH", Root + "patch", "data", "text/plain",
            new Dictionary<string, string> { ["X-Game"] = "test" });
        Wait(patch);
        if (patch.Status != 200 || patch.Text != "PATCH test data") throw new Exception("header");
        var put = Http.Put(Root + "put", "hi");
        Wait(put);
        if (!put.Ok || put.Text != "PUT hi") throw new Exception("put");
        var deleted = Http.Delete(Root + "delete");
        Wait(deleted);
        if (!deleted.Ok || deleted.Status != 204 || deleted.Text != "") throw new Exception("delete");

        var error = Http.Get(Root + "missing");
        Wait(error);
        if (error.Ok || error.Status != 404 || error.Error == "" || error.Text != "missing" ||
            !Http.Finished() || Http.Succeeded()) throw new Exception("error response");
        var redirect = Http.Get(Root + "redirect");
        Wait(redirect);
        if (redirect.Status != 302 || redirect.Ok) throw new Exception("followed redirect");
        var large = Http.Get(Root + "large");
        Wait(large);
        if (large.Ok || large.Error == "" || large.Bytes().Length != 0) throw new Exception("response limit");
        var timeout = Http.Send("GET", Root + "slow", timeoutSeconds: 0.1f);
        Wait(timeout);
        if (timeout.Ok || !timeout.Error.Contains("timed out")) throw new Exception("timeout " + timeout.Error);
        Http.Get(Root + "bytes");
    }

    public override void OnUpdate(float dt)
    {
        if (!Http.Finished() || Http.Finished() || !Http.Succeeded() || Http.Status != 200 ||
            Http.Last!.Bytes() is not [0, 255, 1]) throw new Exception("frame completion");
        Outstanding = Http.Get(Root + "slow");
        for (int i = 0; i < 3; i++) Http.Get(Root + "slow");
        var overflow = Http.Get(Root + "slow");
        if (!overflow.IsDone || overflow.Ok || overflow.Error == "") throw new Exception("in-flight limit");
    }
}

public sealed class CheckClosed : SagaBehavior
{
    public override void OnStart()
    {
        var request = WebProbe.Outstanding!;
        if (!SpinWait.SpinUntil(() => request.IsDone, 3000) || !request.Error.Contains("cancelled"))
            throw new Exception("destroy did not cancel pending request");
    }
}
