// SPDX-License-Identifier: MPL-2.0
using System.Buffers;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace SagaEngine.Scripting;

/// <summary>Read and write JSON as UTF-8 or one value at a time with .NET JSON readers and writers.</summary>
public sealed class ScriptJsonCodec
{
    private static readonly JsonDocumentOptions Options = new() { AllowDuplicateProperties = false };
    internal ScriptJsonCodec() { }

    /// <summary>The last parse error on this codec, empty after a successful read.</summary>
    public string LastError { get; private set; } = "";

    internal static ScriptJson? ParseText(string text, out string error)
    {
        try
        {
            var value = JsonNode.Parse(text, documentOptions: Options);
            error = "";
            return new ScriptJson(value);
        }
        catch (Exception ex) when (ex is JsonException or ArgumentException)
        {
            error = ex.Message;
            return null;
        }
    }

    /// <summary>Try one complete JSON document and keep a diagnostic if it fails.</summary>
    public bool TryParse(string text, out ScriptJson? value)
    {
        value = ParseText(text, out var error);
        LastError = error;
        return value is not null;
    }

    [SagaBlock("if {text} is valid JSON", Category = "Variables", Level = BlockLevel.Low)]
    public bool IsValid(string text = "{}") => TryParse(text, out _);

    /// <summary>Parse UTF-8 without first converting the bytes to text.</summary>
    public ScriptJson? ReadUtf8(byte[] bytes)
    {
        try
        {
            var value = JsonNode.Parse(bytes.AsSpan(), documentOptions: Options);
            LastError = "";
            return new ScriptJson(value);
        }
        catch (JsonException ex)
        {
            LastError = ex.Message;
            return null;
        }
    }

    /// <summary>Read just one value at the current reader position. Invalid data throws JsonException.</summary>
    public ScriptJson ReadValue(ref Utf8JsonReader reader) => new(JsonNode.Parse(ref reader));

    /// <summary>Write one value into a caller-owned writer, leaving it open for the next token.</summary>
    [SagaBlock(Hidden = true)]
    public void WriteValue(Utf8JsonWriter writer, ScriptJson value) => Write(writer, value.Node);

    private static void Write(Utf8JsonWriter writer, JsonNode? node)
    {
        if (node is null) writer.WriteNullValue();
        else node.WriteTo(writer);
    }

    private static ReadOnlyMemory<byte> Encode(JsonNode? node, bool pretty)
    {
        var output = new ArrayBufferWriter<byte>();
        using (var writer = new Utf8JsonWriter(output, new JsonWriterOptions { Indented = pretty }))
            Write(writer, node);
        return output.WrittenMemory;
    }

    internal static string Text(JsonNode? node, bool pretty) => Encoding.UTF8.GetString(Encode(node, pretty).Span);

    public byte[] WriteUtf8(ScriptJson value, bool pretty = false) => Encode(value.Node, pretty).ToArray();
}
