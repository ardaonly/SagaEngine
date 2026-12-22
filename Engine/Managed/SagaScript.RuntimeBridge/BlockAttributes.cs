// SPDX-License-Identifier: MPL-2.0
namespace SagaEngine.Scripting;

/// <summary>Which block library a method belongs to.</summary>
public enum BlockLevel
{
    /// <summary>Everyday blocks that read like plain sentences.</summary>
    High = 0,

    /// <summary>Blocks that expose the exact engine call, for people who want control.</summary>
    Low = 1,
}

/// <summary>
/// Changes how a method shows as a block in the behavior editor. It is optional:
/// a public method that returns nothing and that a behavior can call is a block
/// already, with words taken from its name and parameters. The block is only a
/// view of the call: it writes and reads ordinary C#, and the method stays the
/// source of truth.
/// </summary>
/// <remarks>
/// Use it to choose the words, category, level or description, to offer a method
/// that is not found on its own (one that returns a value), or to keep a method
/// out of the palette with <see cref="Hidden"/>. The label names each parameter
/// in braces, for example <c>"warn {message}"</c>, in any order. <see cref="Code"/>
/// is needed only when the call cannot be written from the behavior's own
/// members, for example <c>"Context.Runtime.RequestExit();"</c>, and uses the
/// same braces for its arguments.
/// </remarks>
[AttributeUsage(AttributeTargets.Method, AllowMultiple = false, Inherited = false)]
public sealed class SagaBlockAttribute : Attribute
{
    /// <summary>Keeps the words the method's name gives.</summary>
    public SagaBlockAttribute()
    {
        Label = "";
    }

    public SagaBlockAttribute(string label)
    {
        Label = label;
    }

    /// <summary>The sentence shown on the block, with a <c>{name}</c> slot per parameter.</summary>
    public string Label { get; }

    /// <summary>Palette category: Control, Motion, Looks, Game or Variables.</summary>
    public string Category { get; init; } = "";

    /// <summary>Which library the block belongs to.</summary>
    public BlockLevel Level { get; init; } = BlockLevel.High;

    /// <summary>The C# statement the block writes, when it is not a plain call.</summary>
    public string Code { get; init; } = "";

    /// <summary>One line shown when someone hovers the block in the palette.</summary>
    public string Description { get; init; } = "";

    /// <summary>
    /// For an everyday block, the low-level call that does the same work for
    /// many objects in one go, such as <c>"Bodies.SetVelocity"</c>. The editor
    /// names it in Balanced and Full Control, where people look for speed;
    /// Quick keeps the palette simple.
    /// </summary>
    public string Faster { get; init; } = "";

    /// <summary>Keeps the method out of the palette; calls of it still show as their C#.</summary>
    public bool Hidden { get; init; }

    /// <summary>
    /// One block for one job: methods of one class that share a family, such as
    /// <c>"freeze"</c> for Freeze and Unfreeze, show as one block, and the word
    /// <see cref="Choice"/> on it picks which one runs. The label marks where
    /// that word goes with <c>{~}</c>, for example <c>"{~} me"</c>. The palette
    /// shows the first method of the family.
    /// </summary>
    public string Family { get; init; } = "";

    /// <summary>The word that picks this method in its <see cref="Family"/>, such as <c>"unfreeze"</c>.</summary>
    public string Choice { get; init; } = "";
}
