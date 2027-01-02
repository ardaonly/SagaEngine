// SPDX-License-Identifier: MPL-2.0
using System;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text;
using SagaEngine.Scripting;
using SagaEngine.Scripting.RuntimeBridge;

// Run the compiled behavior with a synthetic level through the same Mix ABI as Play.
unsafe
{
    delegate* unmanaged[Cdecl]<byte*, byte*, int, long*, int> load = &NativeBridge.LoadAssembly;
    delegate* unmanaged[Cdecl]<long, byte*, long, long, NativeCallbackTable*, byte*, int, long*, int> create =
        &NativeBridge.CreateInstance;
    delegate* unmanaged[Cdecl]<long, int, float, byte*, int, int> tick = &NativeBridge.InvokeLifecycle;
    delegate* unmanaged[Cdecl]<long, int> release = &NativeBridge.ReleasePackage;
    byte* error = stackalloc byte[2048];
    long package, instance;
    void Check(int code)
    {
        if (code != 0) throw new Exception(Marshal.PtrToStringUTF8((nint)error));
    }
    fixed (byte* path = Encoding.UTF8.GetBytes(args[0] + "\0"))
        Check(load(path, error, 2048, &package));
    var table = new NativeCallbackTable { Version = NativeCallbackTable.CurrentVersion, Mix = &Input.Mix };
    fixed (byte* name = "StarterArena.Echo\0"u8)
        Check(create(package, name, 1, 1, &table, error, 2048, &instance));
    Check(tick(instance, 1, 0, error, 2048));
    foreach (int level in new[] { 0, 70, 71, 91, 60, 90 })
    {
        Input.Level = level;
        Check(tick(instance, 2, .02f, error, 2048));
    }
    if (Input.Enabled != 1 || Input.Kept != 2 || Input.Played != 2)
        throw new Exception($"Unexpected microphone calls: {Input.Enabled}, {Input.Kept}, {Input.Played}");
    Check(release(package));
}

static unsafe class Input
{
    internal static int Level, Enabled, Kept, Played;

    [UnmanagedCallersOnly(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static int Mix(long context, long entity, int operation, int play, byte* name, float* args, double* result)
    {
        *result = 1;
        switch (operation)
        {
            case 14: ++Enabled; break;
            case 18: *result = Level; break;
            case 19 when args[0] == 5: ++Kept; break;
            case 21 when entity == 0 && args[0] == .75f: ++Played; break;
            default: return 1;
        }
        return 0;
    }
}
