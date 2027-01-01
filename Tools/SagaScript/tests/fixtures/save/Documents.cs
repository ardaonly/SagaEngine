// SPDX-License-Identifier: MPL-2.0
using System;
using System.Text.Json;
using SagaEngine.Scripting;

namespace StarterArena;

public sealed class WriteDocuments : SagaBehavior
{
    public override void OnStart()
    {
        var player = Json.Create();
        var bag = Json.Array();
        if (!player.Set("name", "Ada 🐚") || !player.Set("level", 7) || !player.Set("active", true) ||
            !player.SetNull("last") || !bag.Add("Sword") || !bag.Add("Shield") || !bag.AddNull() ||
            !bag.RemoveAt(2) || !player.Set("items", bag) || !bag.Add(12) || !player.Get("items")!.Add("Key"))
            throw new Exception("build inventory");
        if (player.Get("items")!.Count != 3 || player.Set("bad", double.NaN) ||
            player.Add(1) || bag.Set("bad", 1) || bag.At(-1) != null || !Json.IsObject || Json.Count != 0)
            throw new Exception("object and array boundaries");
        if (Json.Parse("null")?.IsNull != true || Json.Parse("[") != null ||
            Json.Parse("""{"a":1,"a":2}""") != null ||
            JsonCodec.IsValid("no") || JsonCodec.LastError.Length == 0)
            throw new Exception("malformed or duplicate JSON");
        var bytes = JsonCodec.WriteUtf8(player);
        if (JsonCodec.ReadUtf8(bytes)?.GetInt("level") != 7 || JsonCodec.LastError.Length != 0 ||
            JsonCodec.ReadUtf8(new byte[] { 0xff }) != null)
            throw new Exception("UTF-8");
        var reader = new Utf8JsonReader(bytes);
        if (JsonCodec.ReadValue(ref reader).GetString("name") != "Ada 🐚") throw new Exception("reader");
        if (!Save.WriteJson("player.json", player) || !Save.WriteText("notlar.txt", "İstanbul\n") ||
            !Save.WriteBytes("level.bin", new byte[] { 0, 1, 255 }) || !Save.Copy("player.json", "copy.json") ||
            Save.Copy("notlar.txt", "copy.json") || Save.Rename("copy.json", "player.json") ||
            !Save.Rename("copy.json", "old.json") || !Save.Delete("old.json") || Save.Exists("copy.json"))
            throw new Exception("named files");
        if (!Save.Set("score", 5) || !Save.Commit() || !Save.WriteText("slot-1.json", "separate") ||
            Save.WriteText("../escape", "x") || Save.WriteText("C:\\escape", "x") ||
            Save.WriteText("/escape", "x") || Save.WriteText("sub/file", "x") ||
            Save.Delete("../slot-1.json") || Save.Rename("player.json", "..") ||
            Save.Copy("player.json", "CON.txt") || Save.WriteText(".tmp", "x"))
            throw new Exception("file isolation");
    }
}

public sealed class ReadDocuments : SagaBehavior
{
    public override void OnStart()
    {
        var player = Save.ReadJson("player.json");
        if (player is null || !player.Has("last") || player.Get("last")?.IsNull != true ||
            player.Get("missing") != null || player.GetString("name") != "Ada 🐚" ||
            player.GetInt("level") != 7 || !player.GetBool("active") ||
            player.Get("items")?.At(2)?.AsString() != "Key" || player.GetInt("name", 42) != 42)
            throw new Exception("inventory after restart");
        if (!Save.LoadJson("player.json", Json) || Save.LoadJson("notlar.txt", Json) ||
            Json.GetInt("level") != 7 || Save.ReadJson("missing") != null ||
            Save.ReadText("notlar.txt") != "İstanbul\n" || Save.ReadText("level.bin", "bad") != "bad" ||
            Save.ReadBytes("level.bin")?[2] != 255 || Save.ReadBytes("missing") != null ||
            Save.Get("score", 0) != 5 || Save.ReadText("slot-1.json") != "separate" ||
            string.Join(",", Save.ListFiles()) != "level.bin,notlar.txt,player.json,slot-1.json")
            throw new Exception("files after restart");
        Shared.Set("coins", 17);
        StoreJsonNumber();
        Shared.Set("coins", 0);
        RestoreJsonNumber();
        if (Shared.Get("coins") != 17) throw new Exception("game numbers");
    }
}

public sealed class LinkedFile : SagaBehavior
{
    public override void OnStart()
    {
        if (Save.Exists("link") || Save.ReadBytes("link") != null || Save.Delete("link") ||
            Save.WriteText("link", "changed") || Save.Copy("link", "copy") || Save.Rename("link", "moved"))
            throw new Exception("followed a symbolic link");
    }
}
