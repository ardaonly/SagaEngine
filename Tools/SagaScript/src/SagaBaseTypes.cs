// SPDX-License-Identifier: MPL-2.0
// SagaBaseTypes.cs
// Recognizes Saga's script base classes by the name written in a base list, for
// passes that only have syntax. Semantic passes walk the real base type chain.

using Microsoft.CodeAnalysis.CSharp.Syntax;

namespace SagaScript;

internal static class SagaBaseTypes
{
    /// <summary>A behavior attached to an object; a system is a behavior that works on many.</summary>
    public static bool DerivesFromBehavior(TypeDeclarationSyntax type) =>
        AnyBase(type, name => name is "SagaBehavior" or "SagaSystem");

    /// <summary>Any class the runtime can load: the script root or one of its behavior bases.</summary>
    public static bool DerivesFromScript(TypeDeclarationSyntax type) =>
        AnyBase(type, name => name is "SagaScript" or "SagaBehavior" or "SagaSystem");

    private static bool AnyBase(TypeDeclarationSyntax type, Func<string, bool> matches) =>
        type.BaseList?.Types.Any(item =>
        {
            var written = item.Type.ToString();
            var dot = written.LastIndexOf('.');
            return matches(dot < 0 ? written : written[(dot + 1)..]);
        }) == true;
}
