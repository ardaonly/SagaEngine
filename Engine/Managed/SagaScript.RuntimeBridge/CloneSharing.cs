// SPDX-License-Identifier: MPL-2.0
namespace SagaEngine.Scripting;

public sealed partial class ScriptClone
{
    /// <summary>The most recent total gathered from a group.</summary>
    public float Collected { get; private set; }

    [SagaBlock("split {total} units of {key} among {count} new clones in {group}", Category = "Variables",
        Description = "Use an empty group. Extra units go to the earliest members. 9 between two gives 5 and 4.")]
    public void Split(string group = "parts", int count = 2, string key = "health", int total = 9)
    {
        if (!Valid(key) || total is < 0 or > 16777216 || !IsEmpty(group) ||
            (seeds.Count == 32 && !seeds.ContainsKey(key)))
        { Refuse("Split needs an empty group, a free number and a non-negative whole amount."); return; }
        if (!Make(Body, count, group, CloneKind.Body)) return;
        for (int i = 0; i < count; ++i)
            owned[owned.Count - count + i].Values[key] = total / count + (i < total % count ? 1 : 0);
    }

    public float Sum(string group, string key)
    {
        if (!Valid(key)) return 0;
        double sum = 0;
        foreach (var item in owned)
            if (item.Group == group && item.Kind == CloneKind.Body && Alive(item))
                sum += item.Values.GetValueOrDefault(key);
        return (float)sum;
    }

    [SagaBlock("gather {key} from {group} and remove its bodies", Category = "Variables",
        Description = "Stores the sum in Clone.Collected and leaves images and echoes alone.")]
    public void Gather(string group = "parts", string key = "health")
    {
        if (!Valid(group) || !Valid(key)) return;
        float total = Sum(group, key);
        if (!float.IsFinite(total)) { Refuse("The group sum is outside the number range."); return; }
        Collected = total;
        foreach (var item in owned)
            if (item.Group == group && item.Kind == CloneKind.Body) Remove(item);
    }

    [SagaBlock("if I gathered at least {amount}", Category = "Control")]
    public bool GatheredAtLeast(float amount = 9) => Collected >= amount;
}
