// SPDX-License-Identifier: MPL-2.0
using System;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text;
using SagaEngine.Scripting;
using SagaEngine.Scripting.RuntimeBridge;

// Run the compiled behavior with synthetic motion through the same Graphics ABI as Play.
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
    var table = new NativeCallbackTable { Version = NativeCallbackTable.CurrentVersion, Graphics = &Input.Graphics };
    fixed (byte* name = "StarterArena.Wave\0"u8)
        Check(create(package, name, 1, 1, &table, error, 2048, &instance));
    Check(tick(instance, 1, 0, error, 2048));
    foreach (int motion in new[] { 0, 5, 6, 80 })
    {
        Input.Motion = motion;
        Check(tick(instance, 2, .02f, error, 2048));
    }
    if (Input.Calls != "enable show mirror left left left hide left hide ")
        throw new Exception(Input.Calls);
    Check(release(package));
}

static unsafe class Input
{
    internal static int Motion;
    internal static string Calls = "";

    [UnmanagedCallersOnly(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static int Graphics(long context, long entity, int op, int volume, float* args,
        float* values, float* weights, int count, float* result)
    {
        if (entity != 0 || volume != 0 || count != 0) return 1;
        *result = 0;
        switch (op)
        {
            case 22: Calls += "enable "; break;
            case 28: Calls += "left "; *result = Motion; break;
            case 30 when args[0] == 75 && args[1] == 5 && args[2] == 20: Calls += "show "; break;
            case 31: Calls += "hide "; break;
            case 32 when args[0] == 1: Calls += "mirror "; break;
            default: return 1;
        }
        return 0;
    }
}
