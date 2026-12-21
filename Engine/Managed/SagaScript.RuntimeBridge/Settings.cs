// SPDX-License-Identifier: MPL-2.0
using System.Collections.Concurrent;
using System.Reflection;

namespace SagaEngine.Scripting;

/// <summary>
/// Makes a public field of a behavior one of its settings. The editor shows it
/// under the behavior with its unit, and each object can keep its own value. The
/// value written in the code is the default; an object's own value is put into the
/// field before the behavior starts. Settings are float, double, int or string.
/// </summary>
/// <example>
/// <code>
/// [SagaSetting("m", Min = 0, Max = 10)]
/// public float OpeningDistance = 3;
/// </code>
/// </example>
[AttributeUsage(AttributeTargets.Field, AllowMultiple = false, Inherited = false)]
public sealed class SagaSettingAttribute : Attribute
{
    public SagaSettingAttribute()
    {
        Unit = "";
    }

    /// <param name="unit">What the number counts, such as "m", "m/s" or "deg/s" (shown as degrees).</param>
    public SagaSettingAttribute(string unit)
    {
        Unit = unit;
    }

    /// <summary>What the number counts, shown after it in the editor.</summary>
    public string Unit { get; }

    /// <summary>The smallest value the editor's slider offers.</summary>
    public double Min { get; init; } = double.NaN;

    /// <summary>The largest value the editor's slider offers.</summary>
    public double Max { get; init; } = double.NaN;
}

/// <summary>Puts each object's own setting values into its behavior's fields.</summary>
internal static class SagaSettings
{
    private static readonly ConcurrentDictionary<Type, FieldInfo[]> FieldsByType = new();

    internal static void Apply(SagaScript instance)
    {
        var fields = FieldsByType.GetOrAdd(instance.GetType(), type => type
            .GetFields(BindingFlags.Instance | BindingFlags.Public)
            .Where(field => !field.IsInitOnly && field.IsDefined(typeof(SagaSettingAttribute), false))
            .ToArray());
        if (fields.Length == 0) return;
        var configuration = instance.Context.Configuration;
        foreach (var field in fields)
        {
            // A missing value keeps the default written in the code.
            if (field.FieldType == typeof(float))
            {
                if (configuration.TryGetDouble(field.Name, out var number)) field.SetValue(instance, (float)number);
            }
            else if (field.FieldType == typeof(double))
            {
                if (configuration.TryGetDouble(field.Name, out var number)) field.SetValue(instance, number);
            }
            else if (field.FieldType == typeof(int))
            {
                if (configuration.TryGetInt32(field.Name, out var whole)) field.SetValue(instance, whole);
            }
            else if (field.FieldType == typeof(string))
            {
                if (configuration.TryGetString(field.Name, out var text)) field.SetValue(instance, text);
            }
        }
    }
}
