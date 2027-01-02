// SPDX-License-Identifier: MPL-2.0
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Runtime.Loader;
using System.Text;

namespace SagaEngine.Scripting.RuntimeBridge;

public static unsafe class NativeBridge
{
    private static readonly object Sync = new();
    private static readonly Dictionary<long, ScriptPackage> Packages = new();
    private static readonly Dictionary<long, SagaScript> Instances = new();
    private static readonly List<string> ProbeDirectories = new();
    private static long NextPackageHandle = 1;
    private static long NextInstanceHandle = 1;

    static NativeBridge()
    {
        AssemblyLoadContext.Default.Resolving += ResolveFromProbeDirectories;
    }

    [UnmanagedCallersOnly(CallConvs = new[] { typeof(CallConvCdecl) }, EntryPoint = "SagaBridge_LoadAssembly")]
    public static int LoadAssembly(byte* assemblyPath, byte* errorBuffer, int errorBufferLength, long* packageHandle)
    {
        if (packageHandle is null)
        {
            WriteError(errorBuffer, errorBufferLength, "Package handle output pointer is null.");
            return BridgeStatus.InvalidArgument;
        }

        *packageHandle = 0;
        var path = ReadUtf8(assemblyPath);
        if (string.IsNullOrWhiteSpace(path))
        {
            WriteError(errorBuffer, errorBufferLength, "Script assembly path is empty.");
            return BridgeStatus.InvalidArgument;
        }

        try
        {
            if (!RuntimeFeature.IsDynamicCodeSupported)
            {
                // A published game compiles its scripts into this native
                // library: the assembly is already here, named like the file.
                var compiled = Assembly.Load(new AssemblyName(Path.GetFileNameWithoutExtension(path)));
                lock (Sync)
                {
                    var compiledHandle = NextPackageHandle++;
                    Packages.Add(compiledHandle, new ScriptPackage(compiled));
                    *packageHandle = compiledHandle;
                }

                return BridgeStatus.Ok;
            }

            var fullPath = Path.GetFullPath(path);
            var directory = Path.GetDirectoryName(fullPath);
            if (!string.IsNullOrWhiteSpace(directory))
            {
                lock (Sync)
                {
                    if (!ProbeDirectories.Contains(directory, StringComparer.Ordinal))
                    {
                        ProbeDirectories.Add(directory);
                    }
                }
            }

            var assembly = AssemblyLoadContext.Default.LoadFromAssemblyPath(fullPath);
            lock (Sync)
            {
                var handle = NextPackageHandle++;
                Packages.Add(handle, new ScriptPackage(assembly));
                *packageHandle = handle;
            }

            return BridgeStatus.Ok;
        }
        catch (Exception ex)
        {
            WriteError(errorBuffer, errorBufferLength, ex.GetType().Name + ": " + ex.Message);
            return BridgeStatus.AssemblyLoadFailed;
        }
    }

    [UnmanagedCallersOnly(CallConvs = new[] { typeof(CallConvCdecl) }, EntryPoint = "SagaBridge_CreateInstance")]
    public static int CreateInstance(
        long packageHandle,
        byte* className,
        long contextHandle,
        long selfEntityHandle,
        NativeCallbackTable* callbacks,
        byte* errorBuffer,
        int errorBufferLength,
        long* instanceHandle)
    {
        if (instanceHandle is null)
        {
            WriteError(errorBuffer, errorBufferLength, "Instance handle output pointer is null.");
            return BridgeStatus.InvalidArgument;
        }

        *instanceHandle = 0;
        var managedClassName = ReadUtf8(className);
        if (string.IsNullOrWhiteSpace(managedClassName))
        {
            WriteError(errorBuffer, errorBufferLength, "Script class name is empty.");
            return BridgeStatus.InvalidArgument;
        }

        ScriptPackage package;
        lock (Sync)
        {
            if (!Packages.TryGetValue(packageHandle, out package!))
            {
                WriteError(errorBuffer, errorBufferLength, "Script package handle is invalid.");
                return BridgeStatus.InvalidArgument;
            }
        }

        try
        {
            if (callbacks is not null && callbacks->Version != NativeCallbackTable.CurrentVersion)
            {
                WriteError(errorBuffer, errorBufferLength, "Native callback table version mismatch.");
                return BridgeStatus.InvalidArgument;
            }
            var type = package.Assembly.GetType(managedClassName, throwOnError: false, ignoreCase: false);
            if (type is null)
            {
                var availableTypes = string.Join(
                    ", ",
                    package.Assembly.GetTypes().Select(t => t.FullName).Order(StringComparer.Ordinal));
                WriteError(errorBuffer, errorBufferLength, "Script class was not found. Available types: " + availableTypes);
                return BridgeStatus.ClassMissing;
            }

            if (!typeof(SagaScript).IsAssignableFrom(type))
            {
                WriteError(errorBuffer, errorBufferLength, "Script class must derive from SagaScript.");
                return BridgeStatus.ClassInvalid;
            }

            if (type.IsAbstract)
            {
                WriteError(errorBuffer, errorBufferLength, "Script class must be concrete.");
                return BridgeStatus.ClassInvalid;
            }

            NetHub.Enter(package.Session);
            var instance = (SagaScript?)Activator.CreateInstance(type);
            if (instance is null)
            {
                WriteError(errorBuffer, errorBufferLength, "Script constructor returned null.");
                return BridgeStatus.InstanceCreationFailed;
            }

            instance.Context = callbacks is null
                ? ScriptContext.CreateUnavailable()
                : new ScriptContext(
                    new NativeScriptHost(contextHandle, *callbacks),
                    selfEntityHandle);
            // Before the behavior joins the game: numbers from a scene outside are there when it starts.
            SubsceneLink.Join(package.Session, instance.Context.Host);
            instance.Session = package.Session;
            instance.BindClone();
            NetHub.Instance.Register(instance);

            lock (Sync)
            {
                var handle = NextInstanceHandle++;
                Instances.Add(handle, instance);
                *instanceHandle = handle;
            }

            return BridgeStatus.Ok;
        }
        catch (TargetInvocationException ex)
        {
            var inner = ex.InnerException ?? ex;
            WriteError(errorBuffer, errorBufferLength, inner.GetType().Name + ": " + inner.Message);
            return BridgeStatus.InstanceCreationFailed;
        }
        catch (Exception ex)
        {
            WriteError(errorBuffer, errorBufferLength, ex.GetType().Name + ": " + ex.Message);
            return BridgeStatus.InstanceCreationFailed;
        }
    }

    [UnmanagedCallersOnly(CallConvs = new[] { typeof(CallConvCdecl) }, EntryPoint = "SagaBridge_InvokeLifecycle")]
    public static int InvokeLifecycle(long instanceHandle, int lifecycleMethod, float deltaTime, byte* errorBuffer, int errorBufferLength)
    {
        SagaScript instance;
        lock (Sync)
        {
            if (!Instances.TryGetValue(instanceHandle, out instance!))
            {
                WriteError(errorBuffer, errorBufferLength, "Script instance handle is invalid.");
                return BridgeStatus.InvalidArgument;
            }
        }

        try
        {
            NetHub.Enter(instance.Session);
            switch (lifecycleMethod)
            {
            case 0:
                instance.ApplySettingsOnce();
                instance.OnCreate();
                break;
            case 1:
                instance.ApplySettingsOnce();
                instance.RunStart();
                break;
            case 2:
                NetHub.BeginBatch();
                instance.Session.Outside?.Deliver();
                instance.RunUpdate(deltaTime);
                break;
            case 3:
                try
                {
                    instance.OnDestroy();
                }
                finally
                {
                    instance.StopTweens();
                    instance.CloseHttp();
                    instance.ReleaseClones();
                    try { instance.ReleaseReplay(); }
                    finally { NetHub.Instance.Unregister(instance); }
                }
                break;
            default:
                WriteError(errorBuffer, errorBufferLength, "Lifecycle method token is invalid.");
                return BridgeStatus.InvalidArgument;
            }

            return BridgeStatus.Ok;
        }
        catch (Exception ex)
        {
            WriteError(errorBuffer, errorBufferLength, ex.GetType().Name + ": " + ex.Message);
            return BridgeStatus.ManagedException;
        }
    }

    /// <summary>
    /// Calls OnUpdate on every instance in one crossing from native code. Stops at
    /// the first instance that throws, or when the native host raises
    /// <paramref name="abortFlag"/> because an engine call failed; the index of
    /// that instance is written to <paramref name="failedIndex"/>.
    /// </summary>
    [UnmanagedCallersOnly(CallConvs = new[] { typeof(CallConvCdecl) }, EntryPoint = "SagaBridge_InvokeUpdateBatch")]
    public static int InvokeUpdateBatch(
        long* instanceHandles,
        int count,
        float deltaTime,
        int* abortFlag,
        int* failedIndex,
        byte* errorBuffer,
        int errorBufferLength)
    {
        if (failedIndex is null || (instanceHandles is null && count > 0) || count < 0)
        {
            WriteError(errorBuffer, errorBufferLength, "Update batch arguments are invalid.");
            return BridgeStatus.InvalidArgument;
        }

        *failedIndex = -1;
        lock (Sync)
        {
            NetHub.BeginBatch();
            for (var index = 0; index < count; ++index)
            {
                if (!Instances.TryGetValue(instanceHandles[index], out var instance))
                {
                    *failedIndex = index;
                    WriteError(errorBuffer, errorBufferLength, "Script instance handle is invalid.");
                    return BridgeStatus.InvalidArgument;
                }

                try
                {
                    NetHub.Enter(instance.Session);
                    instance.Session.Outside?.Deliver();
                    instance.RunUpdate(deltaTime);
                }
                catch (Exception ex)
                {
                    *failedIndex = index;
                    WriteError(errorBuffer, errorBufferLength, ex.GetType().Name + ": " + ex.Message);
                    return BridgeStatus.ManagedException;
                }

                if (abortFlag is not null && *abortFlag != 0)
                {
                    *failedIndex = index;
                    return BridgeStatus.Ok;
                }
            }
        }

        return BridgeStatus.Ok;
    }

    [UnmanagedCallersOnly(CallConvs = new[] { typeof(CallConvCdecl) }, EntryPoint = "SagaBridge_InvokeUiNamedAction")]
    public static int InvokeUiNamedAction(
        long instanceHandle,
        byte* methodName,
        byte* actionId,
        byte* screenId,
        byte* elementId,
        int eventType,
        byte* text,
        byte* errorBuffer,
        int errorBufferLength)
    {
        SagaScript instance;
        lock (Sync)
        {
            if (!Instances.TryGetValue(instanceHandle, out instance!))
            {
                WriteError(errorBuffer, errorBufferLength, "Script instance handle is invalid.");
                return BridgeStatus.InvalidArgument;
            }
        }

        var managedMethodName = ReadUtf8(methodName);
        if (string.IsNullOrWhiteSpace(managedMethodName))
        {
            WriteError(errorBuffer, errorBufferLength, "UI named action method name is empty.");
            return BridgeStatus.InvalidArgument;
        }

        var context = new UiNamedActionContext(
            ReadUtf8(actionId),
            ReadUtf8(screenId),
            ReadUtf8(elementId),
            (UiNamedActionEventType)eventType,
            ReadUtf8(text));

        try
        {
            NetHub.Enter(instance.Session);
            var binding = ActionBindings.ForUiAction(instance.GetType(), managedMethodName);
            if (binding.Status != BridgeStatus.Ok)
            {
                WriteError(errorBuffer, errorBufferLength, binding.Error);
                return binding.Status;
            }

            if (!binding.Invoke(instance, context))
            {
                WriteError(errorBuffer, errorBufferLength, "UI named action method returned false.");
                return BridgeStatus.UiNamedActionReturnedFalse;
            }

            return BridgeStatus.Ok;
        }
        catch (Exception ex)
        {
            WriteError(errorBuffer, errorBufferLength, ex.GetType().Name + ": " + ex.Message);
            return BridgeStatus.ManagedException;
        }
    }

    [UnmanagedCallersOnly(CallConvs = new[] { typeof(CallConvCdecl) }, EntryPoint = "SagaBridge_InvokeNamedAction")]
    public static int InvokeNamedAction(
        long instanceHandle,
        byte* methodName,
        byte* actionId,
        byte* errorBuffer,
        int errorBufferLength)
    {
        SagaScript instance;
        lock (Sync)
        {
            if (!Instances.TryGetValue(instanceHandle, out instance!))
            {
                WriteError(errorBuffer, errorBufferLength, "Script instance handle is invalid.");
                return BridgeStatus.InvalidArgument;
            }
        }

        var managedMethodName = ReadUtf8(methodName);
        var managedActionId = ReadUtf8(actionId);
        if (string.IsNullOrWhiteSpace(managedMethodName) || string.IsNullOrWhiteSpace(managedActionId))
        {
            WriteError(errorBuffer, errorBufferLength, "Named action method and logical action id are required.");
            return BridgeStatus.InvalidArgument;
        }

        try
        {
            NetHub.Enter(instance.Session);
            var binding = ActionBindings.ForNamedAction(
                instance.GetType(), managedMethodName, managedActionId);
            if (binding.Status != BridgeStatus.Ok)
            {
                WriteError(errorBuffer, errorBufferLength, binding.Error);
                return binding.Status;
            }

            // Another machine runs this object's behaviors, so the action is done there.
            if (!NetHub.Instance.ShouldRun(instance)) return BridgeStatus.Ok;
            binding.Invoke(instance);
            return BridgeStatus.Ok;
        }
        catch (Exception ex)
        {
            WriteError(errorBuffer, errorBufferLength, ex.GetType().Name + ": " + ex.Message);
            return BridgeStatus.ManagedException;
        }
    }

    [UnmanagedCallersOnly(CallConvs = new[] { typeof(CallConvCdecl) }, EntryPoint = "SagaBridge_InvokeInt32BinaryMethod")]
    public static int InvokeInt32BinaryMethod(
        long instanceHandle,
        byte* methodName,
        int left,
        int right,
        int* result,
        byte* errorBuffer,
        int errorBufferLength)
    {
        if (result is null)
        {
            WriteError(errorBuffer, errorBufferLength, "Result output pointer is null.");
            return BridgeStatus.InvalidArgument;
        }

        *result = 0;

        SagaScript instance;
        lock (Sync)
        {
            if (!Instances.TryGetValue(instanceHandle, out instance!))
            {
                WriteError(errorBuffer, errorBufferLength, "Script instance handle is invalid.");
                return BridgeStatus.InvalidArgument;
            }
        }

        var managedMethodName = ReadUtf8(methodName);
        if (string.IsNullOrWhiteSpace(managedMethodName))
        {
            WriteError(errorBuffer, errorBufferLength, "Int32 binary method name is empty.");
            return BridgeStatus.InvalidArgument;
        }

        try
        {
            NetHub.Enter(instance.Session);
            var binding = ActionBindings.ForInt32Binary(instance.GetType(), managedMethodName);
            if (binding.Status != BridgeStatus.Ok)
            {
                WriteError(errorBuffer, errorBufferLength, binding.Error);
                return binding.Status;
            }

            *result = binding.Invoke(instance, left, right);
            return BridgeStatus.Ok;
        }
        catch (Exception ex)
        {
            WriteError(errorBuffer, errorBufferLength, ex.GetType().Name + ": " + ex.Message);
            return BridgeStatus.ManagedException;
        }
    }

    [UnmanagedCallersOnly(CallConvs = new[] { typeof(CallConvCdecl) }, EntryPoint = "SagaBridge_ReleasePackage")]
    public static int ReleasePackage(long packageHandle)
    {
        lock (Sync)
        {
            if (Packages.Remove(packageHandle, out var package))
            {
                NetHub.Enter(package.Session);
                package.Session.FinishSaving();
                foreach (var instance in Instances.Values)
                    if (ReferenceEquals(instance.Session, package.Session)) instance.CloseHttp();
                SubsceneLink.Forget(package.Session);
                NetHub.Instance.ForgetSession(package.Session);
            }
        }

        return BridgeStatus.Ok;
    }

    /// <summary>
    /// Called between two scenes, when the behaviors of the last one are
    /// gone. The package and what its behaviors share stay; players are
    /// announced again to the behaviors of the new scene.
    /// </summary>
    [UnmanagedCallersOnly(CallConvs = new[] { typeof(CallConvCdecl) }, EntryPoint = "SagaBridge_BeginScene")]
    public static int BeginScene(long packageHandle)
    {
        lock (Sync)
        {
            if (!Packages.TryGetValue(packageHandle, out var package)) return BridgeStatus.InvalidArgument;
            foreach (var (handle, instance) in Instances
                         .Where(item => ReferenceEquals(item.Value.Session, package.Session)).ToArray())
            {
                instance.CloseHttp();
                Instances.Remove(handle);
            }
            package.Session.Clones = null;
            NetHub.Enter(package.Session);
            NetHub.Instance.ForgetSession(package.Session);
        }

        return BridgeStatus.Ok;
    }

    private static string ReadUtf8(byte* value)
    {
        if (value is null)
        {
            return string.Empty;
        }

        var length = 0;
        while (value[length] != 0)
        {
            ++length;
        }

        return Encoding.UTF8.GetString(value, length);
    }

    private static void WriteError(byte* buffer, int bufferLength, string message)
    {
        if (buffer is null || bufferLength <= 0)
        {
            return;
        }

        var bytes = Encoding.UTF8.GetBytes(message);
        var count = Math.Min(bytes.Length, bufferLength - 1);
        for (var index = 0; index < count; ++index)
        {
            buffer[index] = bytes[index];
        }

        buffer[count] = 0;
    }

    private static Assembly? ResolveFromProbeDirectories(
        AssemblyLoadContext context,
        AssemblyName assemblyName)
    {
        var loadedAssembly = AppDomain.CurrentDomain.GetAssemblies()
            .FirstOrDefault(assembly =>
                string.Equals(
                    assembly.GetName().Name,
                    assemblyName.Name,
                    StringComparison.Ordinal));
        if (loadedAssembly is not null)
        {
            return loadedAssembly;
        }

        List<string> directories;
        lock (Sync)
        {
            directories = ProbeDirectories.ToList();
        }

        foreach (var directory in directories)
        {
            var candidate = Path.Combine(directory, assemblyName.Name + ".dll");
            if (File.Exists(candidate))
            {
                return context.LoadFromAssemblyPath(candidate);
            }
        }

        return null;
    }

    private sealed record ScriptPackage(Assembly Assembly)
    {
        /// <summary>What the behaviors created from this package share while the game runs.</summary>
        public GameSession Session { get; } = new(Assembly.GetName().Name);
    }
}

internal static class BridgeStatus
{
    public const int Ok = 0;
    public const int InvalidArgument = 1;
    public const int AssemblyLoadFailed = 2;
    public const int ClassMissing = 3;
    public const int ClassInvalid = 4;
    public const int InstanceCreationFailed = 5;
    public const int LifecycleMethodMissing = 6;
    public const int LifecycleFailed = 7;
    public const int ManagedException = 8;
    public const int UiNamedActionMethodMissing = 9;
    public const int UiNamedActionInvalidSignature = 10;
    public const int UiNamedActionReturnedFalse = 11;
    public const int Int32BinaryMethodMissing = 12;
    public const int Int32BinaryInvalidSignature = 13;
    public const int NamedActionMethodMissing = 14;
    public const int NamedActionInvalidContract = 15;
}
