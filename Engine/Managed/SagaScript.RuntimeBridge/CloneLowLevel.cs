// SPDX-License-Identifier: MPL-2.0
namespace SagaEngine.Scripting;

public abstract partial class SagaScript
{
    private ScriptCloneData? cloneData;
    protected ScriptCloneData CloneData => cloneData ??= new ScriptCloneData(Clone);
}

/// <summary>Exact member selection, time samples and per-member numbers.</summary>
public sealed class ScriptCloneData
{
    private readonly ScriptClone clones;
    internal ScriptCloneData(ScriptClone clones) => this.clones = clones;

    /// <summary>Slots start at one. A missing member gives an invalid object.</summary>
    public GameObject At(string group, int slot) => clones.At(group, slot);

    /// <summary>Sample local motion, holding the first pose for missing history.</summary>
    public Vector3 PositionAgo(float seconds) => clones.PositionAgo(seconds);

    public float Read(string group, int slot, string key) => clones.MemberValue(group, slot, key);

    [SagaBlock("in {group} set member {slot} value {key} to {value}", Category = "Variables",
        Level = BlockLevel.Low)]
    public void Write(string group = "clones", int slot = 1, string key = "health", float value = 1) =>
        clones.WriteMember(group, slot, key, value);

    [SagaBlock("remove member {slot} of {group}", Category = "Control", Level = BlockLevel.Low)]
    public void Remove(string group = "clones", int slot = 1) => clones.RemoveMember(group, slot);

    [SagaBlock("give control to member {slot} of {group}", Category = "Control", Level = BlockLevel.Low)]
    public void Select(string group = "clones", int slot = 1) => clones.SelectMember(group, slot);
}

public sealed partial class ScriptClone
{
    private CloneMember? Member(string group, int slot)
    {
        foreach (var item in owned)
            if (item.Group == group && item.Slot == slot && Alive(item)) return item;
        return null;
    }

    internal float MemberValue(string group, int slot, string key) =>
        Valid(key) ? Member(group, slot)?.Values.GetValueOrDefault(key) ?? 0 : 0;

    internal void WriteMember(string group, int slot, string key, float value)
    {
        if (Member(group, slot) is not { } item || !Valid(key) || !float.IsFinite(value)) return;
        if (item.Values.Count < 32 || item.Values.ContainsKey(key)) item.Values[key] = value;
    }

    internal void RemoveMember(string group, int slot)
    {
        if (Member(group, slot) is { } item) Remove(item);
    }

    internal void SelectMember(string group, int slot)
    {
        if (!IsClone && Member(group, slot) is { Kind: CloneKind.Body } item) family.Control = item.Root;
    }
}
