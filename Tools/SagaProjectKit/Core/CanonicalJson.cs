// SPDX-License-Identifier: MPL-2.0

using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace SagaProjectKit.Core;

public static class CanonicalJson
{
    public static byte[] Serialize(object value)
    {
        var node = JsonSerializer.SerializeToNode(value, SerializerOptions)
            ?? throw new InvalidOperationException("Cannot serialize a null canonical document.");
        return Serialize(node);
    }

    /// Canonical bytes: ordinal key order, two-space indentation, one trailing
    /// line feed, and minimal JSON string escaping. Native consumers re-hash
    /// these documents with their own JSON writer, so the escaping is part of
    /// the contract: only the quote, the backslash, and control characters are
    /// escaped, and every other character is written as UTF-8.
    public static byte[] Serialize(JsonNode node)
    {
        var builder = new StringBuilder();
        WriteNode(builder, node, 0);
        builder.Append('\n');
        return Encoding.UTF8.GetBytes(builder.ToString());
    }

    public static string Hash(byte[] bytes) =>
        "sha256:" + Convert.ToHexString(SHA256.HashData(bytes)).ToLowerInvariant();

    public static string HashFile(string path) => Hash(File.ReadAllBytes(path));

    public static void Write(string path, object value)
    {
        var parent = Path.GetDirectoryName(Path.GetFullPath(path));
        if (!string.IsNullOrEmpty(parent))
        {
            Directory.CreateDirectory(parent);
        }
        File.WriteAllBytes(path, Serialize(value));
    }

    public static readonly JsonSerializerOptions SerializerOptions = new()
    {
        PropertyNameCaseInsensitive = false,
        PropertyNamingPolicy = JsonNamingPolicy.CamelCase,
        WriteIndented = true,
    };

    private static void WriteNode(StringBuilder builder, JsonNode? node, int depth)
    {
        if (node is JsonObject obj)
        {
            if (obj.Count == 0)
            {
                builder.Append("{}");
                return;
            }
            builder.Append('{');
            var first = true;
            foreach (var property in obj.OrderBy(item => item.Key, StringComparer.Ordinal))
            {
                builder.Append(first ? "\n" : ",\n");
                first = false;
                builder.Append(' ', (depth + 1) * 2);
                WriteString(builder, property.Key);
                builder.Append(": ");
                WriteNode(builder, property.Value, depth + 1);
            }
            builder.Append('\n').Append(' ', depth * 2).Append('}');
            return;
        }
        if (node is JsonArray array)
        {
            if (array.Count == 0)
            {
                builder.Append("[]");
                return;
            }
            builder.Append('[');
            for (var index = 0; index < array.Count; ++index)
            {
                builder.Append(index == 0 ? "\n" : ",\n");
                builder.Append(' ', (depth + 1) * 2);
                WriteNode(builder, array[index], depth + 1);
            }
            builder.Append('\n').Append(' ', depth * 2).Append(']');
            return;
        }
        if (node is null)
        {
            builder.Append("null");
            return;
        }
        if (node.GetValueKind() == JsonValueKind.String)
        {
            WriteString(builder, node.GetValue<string>());
            return;
        }
        // Numbers and booleans contain no escapable characters.
        builder.Append(node.ToJsonString());
    }

    private static void WriteString(StringBuilder builder, string value)
    {
        builder.Append('"');
        foreach (var character in value)
        {
            switch (character)
            {
            case '"': builder.Append("\\\""); break;
            case '\\': builder.Append("\\\\"); break;
            case '\b': builder.Append("\\b"); break;
            case '\f': builder.Append("\\f"); break;
            case '\n': builder.Append("\\n"); break;
            case '\r': builder.Append("\\r"); break;
            case '\t': builder.Append("\\t"); break;
            default:
                if (character < ' ')
                    builder.Append("\\u").Append(((int)character).ToString("x4"));
                else
                    builder.Append(character);
                break;
            }
        }
        builder.Append('"');
    }
}
