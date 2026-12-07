// SPDX-License-Identifier: MPL-2.0
using System.Collections.Concurrent;
using System.Linq.Expressions;
using System.Reflection;

namespace SagaEngine.Scripting.RuntimeBridge;

/// <summary>
/// Resolves a behavior's action methods once per type and name, and calls them
/// through compiled delegates. Reflection runs only on the first call; a missing
/// or invalid method is remembered too, so it is reported the same way each time.
/// </summary>
internal static class ActionBindings
{
    private static readonly ConcurrentDictionary<(Type Type, string Method), UiBinding> UiActions = new();
    private static readonly ConcurrentDictionary<(Type Type, string Method, string Action), NamedBinding> NamedActions = new();
    private static readonly ConcurrentDictionary<(Type Type, string Method), Int32BinaryBinding> Int32Binaries = new();

    public static UiBinding ForUiAction(Type type, string method) =>
        UiActions.GetOrAdd((type, method), static key => ResolveUiAction(key.Type, key.Method));

    public static NamedBinding ForNamedAction(Type type, string method, string action) =>
        NamedActions.GetOrAdd((type, method, action),
            static key => ResolveNamedAction(key.Type, key.Method, key.Action));

    public static Int32BinaryBinding ForInt32Binary(Type type, string method) =>
        Int32Binaries.GetOrAdd((type, method), static key => ResolveInt32Binary(key.Type, key.Method));

    private static MethodInfo[] PublicMethodsNamed(Type type, string name) =>
        type.GetMethods(BindingFlags.Instance | BindingFlags.Public)
            .Where(method => string.Equals(method.Name, name, StringComparison.Ordinal))
            .ToArray();

    private static UiBinding ResolveUiAction(Type type, string name)
    {
        var methods = PublicMethodsNamed(type, name);
        if (methods.Length == 0)
        {
            return UiBinding.Failed(BridgeStatus.UiNamedActionMethodMissing,
                "UI named action method was not found.");
        }

        var valid = methods.Where(method =>
        {
            var parameters = method.GetParameters();
            return parameters.Length == 1 &&
                parameters[0].ParameterType == typeof(UiNamedActionContext) &&
                (method.ReturnType == typeof(void) || method.ReturnType == typeof(bool));
        }).ToArray();
        if (valid.Length != 1)
        {
            return UiBinding.Failed(BridgeStatus.UiNamedActionInvalidSignature,
                "UI named action method must be public instance void/bool Method(UiNamedActionContext).");
        }

        var instance = Expression.Parameter(typeof(SagaScript), "instance");
        var context = Expression.Parameter(typeof(UiNamedActionContext), "context");
        Expression call = Expression.Call(Expression.Convert(instance, type), valid[0], context);
        if (valid[0].ReturnType == typeof(void))
        {
            call = Expression.Block(call, Expression.Constant(true));
        }

        return new UiBinding(
            Expression.Lambda<Func<SagaScript, UiNamedActionContext, bool>>(call, instance, context).Compile(),
            BridgeStatus.Ok,
            string.Empty);
    }

    private static NamedBinding ResolveNamedAction(Type type, string name, string actionId)
    {
        var methods = PublicMethodsNamed(type, name);
        if (methods.Length == 0)
        {
            return NamedBinding.Failed(BridgeStatus.NamedActionMethodMissing,
                "Named action method was not found.");
        }

        var valid = methods.Where(method =>
            method.ReturnType == typeof(void) &&
            method.GetParameters().Length == 0 &&
            method.GetCustomAttribute<SagaActionAttribute>() is { } attribute &&
            string.Equals(attribute.ActionId, actionId, StringComparison.Ordinal)).ToArray();
        if (valid.Length != 1)
        {
            return NamedBinding.Failed(BridgeStatus.NamedActionInvalidContract,
                "Named action must be one public instance void method with a matching SagaAction attribute.");
        }

        var instance = Expression.Parameter(typeof(SagaScript), "instance");
        var call = Expression.Call(Expression.Convert(instance, type), valid[0]);
        return new NamedBinding(
            Expression.Lambda<Action<SagaScript>>(call, instance).Compile(),
            BridgeStatus.Ok,
            string.Empty);
    }

    private static Int32BinaryBinding ResolveInt32Binary(Type type, string name)
    {
        var methods = PublicMethodsNamed(type, name);
        if (methods.Length == 0)
        {
            return Int32BinaryBinding.Failed(BridgeStatus.Int32BinaryMethodMissing,
                "Int32 binary method was not found.");
        }

        var valid = methods.Where(method =>
        {
            var parameters = method.GetParameters();
            return parameters.Length == 2 &&
                parameters[0].ParameterType == typeof(int) &&
                parameters[1].ParameterType == typeof(int) &&
                method.ReturnType == typeof(int);
        }).ToArray();
        if (valid.Length != 1)
        {
            return Int32BinaryBinding.Failed(BridgeStatus.Int32BinaryInvalidSignature,
                "Int32 binary method must be public instance int Method(int, int).");
        }

        var instance = Expression.Parameter(typeof(SagaScript), "instance");
        var left = Expression.Parameter(typeof(int), "left");
        var right = Expression.Parameter(typeof(int), "right");
        var call = Expression.Call(Expression.Convert(instance, type), valid[0], left, right);
        return new Int32BinaryBinding(
            Expression.Lambda<Func<SagaScript, int, int, int>>(call, instance, left, right).Compile(),
            BridgeStatus.Ok,
            string.Empty);
    }

    internal sealed record UiBinding(
        Func<SagaScript, UiNamedActionContext, bool>? Handler, int Status, string Error)
    {
        public static UiBinding Failed(int status, string error) => new(null, status, error);
        public bool Invoke(SagaScript instance, UiNamedActionContext context) => Handler!(instance, context);
    }

    internal sealed record NamedBinding(Action<SagaScript>? Handler, int Status, string Error)
    {
        public static NamedBinding Failed(int status, string error) => new(null, status, error);
        public void Invoke(SagaScript instance) => Handler!(instance);
    }

    internal sealed record Int32BinaryBinding(
        Func<SagaScript, int, int, int>? Handler, int Status, string Error)
    {
        public static Int32BinaryBinding Failed(int status, string error) => new(null, status, error);
        public int Invoke(SagaScript instance, int left, int right) => Handler!(instance, left, right);
    }
}
