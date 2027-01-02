// SPDX-License-Identifier: MPL-2.0
using System;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text;
using SagaEngine.Scripting;
using SagaEngine.Scripting.RuntimeBridge;

// Run the compiled behavior with two synthetic views through the same Graphics ABI as Play.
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
    var table = new NativeCallbackTable { Version = NativeCallbackTable.CurrentVersion, Graphics = &Input.Graphics, FindEntity = &Input.Find };
    fixed (byte* name = "StarterArena.Views\0"u8)
        Check(create(package, name, 1, 1, &table, error, 2048, &instance));
    Check(tick(instance, 1, 0, error, 2048));
    Check(tick(instance, 2, .02f, error, 2048));
    if (Input.Calls != "open camera move opacity borderless ready width main close ")
        throw new Exception(Input.Calls);
    Check(release(package));
}

static unsafe class Input
{
    internal static string Calls = "";

    [UnmanagedCallersOnly(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static int Find(long context, byte* name, long* id)
    {
        *id = Marshal.PtrToStringUTF8((nint)name) == "main-camera" ? 17 : 0;
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = new[] { typeof(CallConvCdecl) })]
    internal static int Graphics(long context, long entity, int op, int slot, float* args,
        float* values, float* weights, int count, float* result)
    {
        if (slot != 1 || count != 0 || (op != 37 && entity != 0)) return 1;
        *result = 0;
        switch (op)
        {
            case 33 when args[0] == 480 && args[1] == 320: Calls += "open "; break;
            case 37 when entity == 17: Calls += "camera "; break;
            case 38 when args[0] == -100 && args[1] == 40: Calls += "move "; break;
            case 41 when args[0] == .5f: Calls += "opacity "; break;
            case 40 when args[0] == 1: Calls += "borderless "; break;
            case 36: Calls += "ready "; *result = 1; break;
            case 44: Calls += "width "; *result = 480; break;
            case 37 when entity == 0: Calls += "main "; break;
            case 34: Calls += "close "; break;
            default: return 1;
        }
        return 0;
    }
}
