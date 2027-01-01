// SPDX-License-Identifier: MPL-2.0

using System.Reflection.Metadata;
using System.Reflection.PortableExecutable;

namespace SagaProjectKit.Core;

// A built-in API surface names the class that implements it. The class must
// be a public type of the verified runtime bridge, so a new built-in package
// is a data change and never a switch statement in the tools.
public static class RuntimeBridgeTypes
{
    public const string Namespace = "SagaEngine.Scripting";

    public static bool IsAllowedName(string fullName) =>
        fullName.StartsWith(Namespace + ".", StringComparison.Ordinal) &&
        fullName.Length > Namespace.Length + 1 &&
        fullName[(Namespace.Length + 1)..].All(character =>
            char.IsAsciiLetterOrDigit(character) || character == '_');

    public static bool HasPublicType(byte[] assembly, string fullName)
    {
        if (assembly.Length == 0 || !IsAllowedName(fullName)) return false;
        using var stream = new MemoryStream(assembly, writable: false);
        return HasPublicType(stream, fullName);
    }

    public static bool HasPublicType(string assemblyPath, string fullName)
    {
        if (!IsAllowedName(fullName) || !File.Exists(assemblyPath)) return false;
        using var stream = File.OpenRead(assemblyPath);
        return HasPublicType(stream, fullName);
    }

    private static bool HasPublicType(Stream stream, string fullName)
    {
        try
        {
            using var reader = new PEReader(stream);
            if (!reader.HasMetadata) return false;
            var metadata = reader.GetMetadataReader();
            foreach (var handle in metadata.TypeDefinitions)
            {
                var type = metadata.GetTypeDefinition(handle);
                if (!type.GetDeclaringType().IsNil) continue;
                var visibility = type.Attributes & System.Reflection.TypeAttributes.VisibilityMask;
                if (visibility != System.Reflection.TypeAttributes.Public) continue;
                var name = metadata.GetString(type.Namespace) + "." + metadata.GetString(type.Name);
                if (name == fullName) return true;
            }
            return false;
        }
        catch (BadImageFormatException)
        {
            return false;
        }
    }
}
