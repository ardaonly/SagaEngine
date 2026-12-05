// SPDX-License-Identifier: MPL-2.0
// GenerationPaths.cs
// On-disk directory names for published generations.

namespace SagaPackager;

/// <summary>
/// A generation's identity is its full content hash, recorded and verified in
/// the manifests. Its directory uses only a prefix of that hash: full 64-digit
/// names nested several levels deep push generated paths past Windows'
/// 260-character MAX_PATH limit. 16 hex digits (64 bits) cannot collide among
/// the handful of generations one project keeps.
/// The native editor applies the same rule (SagaEditor::GenerationDirectoryName).
/// </summary>
internal static class GenerationPaths
{
    public const int DirectoryNameLength = 16;

    public static string DirectoryName(string generationId) =>
        generationId.Length > DirectoryNameLength
            ? generationId[..DirectoryNameLength]
            : generationId;
}
