// SPDX-License-Identifier: MPL-2.0
using System;
using SagaEngine.Scripting;

namespace StarterArena;

public sealed class WriteProgress : SagaBehavior
{
    public override void OnStart()
    {
        if (Save.Exists() || Save.Get("coins", 9) != 9 || Save.Load(-1) || Save.Set("", 1) ||
            Save.Set("bad", double.NaN) || SaveData.SetJson("bad", "{"))
            throw new Exception("invalid input or nonempty slot");
        Shared.Set("coins", 42);
        if (!Save.StoreNumber() || !Save.Set("key", true) || !Save.Set("name", "Deniz 🐚") ||
            !Save.Set("time", 2.5f) || !SaveData.SetVersion(3) ||
            !SaveData.SetJson("bag", "[1,2]") || !Save.Commit())
            throw new Exception("first commit");
        if (!Save.Set("coins", 90)) throw new Exception("stage");
        var writing = SaveData.CommitAsync();
        Save.Set("coins", 100);
        if (!writing.GetAwaiter().GetResult()) throw new Exception("second commit");
    }
}

public sealed class SameSession : SagaBehavior
{
    public override void OnStart()
    {
        if (Save.Get("coins", 0) != 100 || !Save.Commit(2) || Save.Slot != 2 || !Save.Load(3) ||
            Save.Has("coins") || Save.Exists(3)) throw new Exception("slot isolation");
        Save.AutoSave(1);
        Save.Set("level", 3);
    }
}

public sealed class AfterTick : SagaBehavior
{
    public override void OnStart()
    {
        if (!Save.Exists(3) || !Save.Load(3) || Save.Get("level", 0) != 3)
            throw new Exception("periodic autosave");
        Save.Set("level", 4);
    }
}

public sealed class ReadProgress : SagaBehavior
{
    public override void OnStart()
    {
        if (!Save.Exists() || !Save.RestoreNumber() || Shared.Get("coins") != 90 ||
            Save.Get("time", 0f) != 2.5f || Save.Get("time", -1) != -1 ||
            Save.Get("name", "") != "Deniz 🐚" || !Save.Get("key", false) ||
            Save.Get("key", 17) != 17 || SaveData.Version != 3 || SaveData.GetJson("bag") != "[1,2]")
            throw new Exception("restart");
        if (!Save.Load(2) || Save.Get("coins", 0) != 100 || !Save.Remove("key") || Save.Has("key") ||
            !Save.Load(3) || Save.Get("level", 0) != 4) throw new Exception("autosave");
    }
}

public sealed class RecoverProgress : SagaBehavior
{
    public override void OnStart()
    {
        if (!SaveData.WasRecovered() || Save.Get("coins", 0) != 42 || !Save.Commit())
            throw new Exception("backup recovery");
        if (!Save.Delete() || Save.Exists() || Save.Has("coins") || SaveData.Version != 0)
            throw new Exception("delete");
    }
}

public sealed class KeepProgress : SagaBehavior
{
    public override void OnStart()
    {
        if (!Save.Load(3) || Save.Load(2) || Save.Slot != 3 || Save.Get("level", 0) != 4)
            throw new Exception("a failed load discarded progress");
        if (Save.Load(4) || Save.Commit(4)) throw new Exception("overwrote a newer format");
        var chunk = new string('x', 65536);
        for (int i = 0; i < 16; i++) Save.Set("chunk" + i, chunk);
        if (Save.Commit() || !Save.Load(3) || Save.Has("chunk0") || Save.Get("level", 0) != 4)
            throw new Exception("a failed write damaged the previous save");
    }
}
