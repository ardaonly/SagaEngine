// SPDX-License-Identifier: MPL-2.0
using System.Text.Json;
using System.Text.Json.Nodes;

namespace SagaEngine.Scripting;

public abstract partial class SagaScript
{
    private ScriptJson? json;
    private ScriptJsonCodec? jsonCodec;

    /// <summary>This behavior's working JSON document (com.saga.json high level).</summary>
    protected ScriptJson Json => json ??= new ScriptJson(new JsonObject());

    /// <summary>UTF-8, streaming and parse diagnostics (com.saga.json low level).</summary>
    protected ScriptJsonCodec JsonCodec => jsonCodec ??= new ScriptJsonCodec();

    /// <summary>Copy a number from the working JSON object into the game's shared values.</summary>
    [SagaBlock("restore game number {name} from JSON", Category = "Variables")]
    protected void RestoreJsonNumber(string name = "coins")
    {
        var number = (float)Json.GetNumber(name, double.NaN);
        if (float.IsFinite(number)) Shared.Set(name, number);
    }

    /// <summary>Copy a game number into this behavior's working JSON object.</summary>
    [SagaBlock("put game number {name} in JSON", Category = "Variables")]
    protected void StoreJsonNumber(string name = "coins") => Json.Set(name, Shared.Get(name));
}

/// <summary>
/// A JSON value. Each behavior starts with an empty object called Json.
/// Get and At give views into a document. Set and Add copy a supplied document.
/// </summary>
public sealed class ScriptJson
{
    internal JsonNode? Node { get; private set; }
    internal ScriptJson(JsonNode? node) => Node = node;

    /// <summary>Make a separate empty object.</summary>
    public ScriptJson Create() => new(new JsonObject());

    /// <summary>Make a separate empty array.</summary>
    public ScriptJson Array() => new(new JsonArray());

    /// <summary>Parse one document. Invalid text returns null. The JSON literal null has IsNull set.</summary>
    public ScriptJson? Parse(string text) => ScriptJsonCodec.ParseText(text, out _);

    /// <summary>Start over with an empty object or array.</summary>
    [SagaBlock("start a new JSON {~}", Category = "Variables", Family = "start", Choice = "object")]
    public void NewObject() => Node = new JsonObject();

    /// <summary>Start over with an empty array.</summary>
    [SagaBlock("start a new JSON {~}", Category = "Variables", Family = "start", Choice = "array")]
    public void NewArray() => Node = new JsonArray();

    /// <summary>Replace this working document only if the text is valid JSON.</summary>
    [SagaBlock("read JSON from text {text}", Category = "Variables", Code = "Json.Read({text});")]
    public bool Read(string text = "{}")
    {
        if (Parse(text) is not { } parsed) return false;
        Node = parsed.Node;
        return true;
    }

    /// <summary>Write this value as JSON text, optionally on several lines.</summary>
    public string ToText(bool pretty = false) => ScriptJsonCodec.Text(Node, pretty);

    public bool IsObject => Node is JsonObject;
    public bool IsArray => Node is JsonArray;
    public bool IsNull => Node is null;
    public int Count => Node switch { JsonArray a => a.Count, JsonObject o => o.Count, _ => 0 };

    /// <summary>List this object's keys in document order.</summary>
    public string[] Keys() => Node is JsonObject o ? o.Select(pair => pair.Key).ToArray() : [];

    [SagaBlock("if JSON has {key}", Category = "Variables")]
    public bool Has(string key = "coins") => key is not null && Node is JsonObject o && o.ContainsKey(key);

    /// <summary>Read a member, or null if the key is missing.</summary>
    public ScriptJson? Get(string key) =>
        key is not null && Node is JsonObject o && o.TryGetPropertyValue(key, out var value) ? new(value) : null;

    /// <summary>Read an array element by its zero-based index, or null if out of range.</summary>
    public ScriptJson? At(int index) =>
        Node is JsonArray a && index >= 0 && index < a.Count ? new(a[index]) : null;

    public string AsString(string fallback = "") =>
        Node is JsonValue v && v.TryGetValue<string>(out var s) ? s : fallback;
    public bool AsBool(bool fallback = false) =>
        Node is JsonValue v && v.TryGetValue<bool>(out var b) ? b : fallback;
    public double AsNumber(double fallback = 0) =>
        Node is JsonValue v && v.TryGetValue<double>(out var n) && double.IsFinite(n) ? n : fallback;

    public string GetString(string key, string fallback = "") => Get(key)?.AsString(fallback) ?? fallback;
    public bool GetBool(string key, bool fallback = false) => Get(key)?.AsBool(fallback) ?? fallback;
    public double GetNumber(string key, double fallback = 0) => Get(key)?.AsNumber(fallback) ?? fallback;

    /// <summary>Return the fallback for a missing, fractional or out-of-range number.</summary>
    public int GetInt(string key, int fallback = 0)
    {
        var number = GetNumber(key, double.NaN);
        return number is >= int.MinValue and <= int.MaxValue && number == Math.Truncate(number)
            ? (int)number : fallback;
    }

    private bool Put(string key, JsonNode? value)
    {
        if (key is null || Node is not JsonObject o) return false;
        o[key] = value;
        return true;
    }

    [SagaBlock("set JSON {key} to {~} {value}", Category = "Variables", Family = "set", Choice = "number",
        Code = "Json.Set({key}, {value});")]
    public bool Set(string key = "coins", double value = 0) => double.IsFinite(value) && Put(key, JsonValue.Create(value));

    [SagaBlock("set JSON {key} to {~} {value}", Category = "Variables", Family = "set", Choice = "text",
        Code = "Json.Set({key}, {value});")]
    public bool Set(string key, string value) => Put(key, JsonValue.Create(value));

    [SagaBlock("set JSON {key} to {~} {value}", Category = "Variables", Family = "set", Choice = "yes or no",
        Code = "Json.Set({key}, {value});")]
    public bool Set(string key, bool value) => Put(key, JsonValue.Create(value));

    public bool Set(string key, ScriptJson value) => value is not null && Put(key, value.Node?.DeepClone());
    public bool SetNull(string key) => Put(key, null);

    [SagaBlock("remove {key} from JSON", Category = "Variables", Code = "Json.Remove({key});")]
    public bool Remove(string key = "coins") => key is not null && Node is JsonObject o && o.Remove(key);

    private bool Append(JsonNode? value)
    {
        if (Node is not JsonArray a) return false;
        a.Add(value);
        return true;
    }

    [SagaBlock("add {~} {value} to JSON array", Category = "Variables", Family = "add", Choice = "number",
        Code = "Json.Add({value});")]
    public bool Add(double value) => double.IsFinite(value) && Append(JsonValue.Create(value));

    [SagaBlock("add {~} {value} to JSON array", Category = "Variables", Family = "add", Choice = "text",
        Code = "Json.Add({value});")]
    public bool Add(string value) => Append(JsonValue.Create(value));

    [SagaBlock("add {~} {value} to JSON array", Category = "Variables", Family = "add", Choice = "yes or no",
        Code = "Json.Add({value});")]
    public bool Add(bool value) => Append(JsonValue.Create(value));

    public bool Add(ScriptJson value) => value is not null && Append(value.Node?.DeepClone());
    public bool AddNull() => Append(null);

    /// <summary>Remove an array element by its zero-based index.</summary>
    public bool RemoveAt(int index)
    {
        if (Node is not JsonArray a || index < 0 || index >= a.Count) return false;
        a.RemoveAt(index);
        return true;
    }
}
