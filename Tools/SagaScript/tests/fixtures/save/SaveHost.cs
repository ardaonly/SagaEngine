// SPDX-License-Identifier: MPL-2.0
// Run the worker's actual script assembly through the runtime bridge, without a window.
using System;
using System.Runtime.InteropServices;
using System.Text;
using SagaEngine.Scripting;
using SagaEngine.Scripting.RuntimeBridge;

unsafe
{
    delegate* unmanaged[Cdecl]<byte*, byte*, int, long*, int> load = &NativeBridge.LoadAssembly;
    delegate* unmanaged[Cdecl]<long, byte*, long, long, NativeCallbackTable*, byte*, int, long*, int> create =
        &NativeBridge.CreateInstance;
    delegate* unmanaged[Cdecl]<long, int, float, byte*, int, int> invoke = &NativeBridge.InvokeLifecycle;
    delegate* unmanaged[Cdecl]<long, int> release = &NativeBridge.ReleasePackage;
    byte* error = stackalloc byte[2048];
    long package;
    fixed (byte* path = Encoding.UTF8.GetBytes(args[0] + "\0"))
        if (load(path, error, 2048, &package) != 0) throw new Exception(Marshal.PtrToStringUTF8((nint)error));
    long instance = 0;
    foreach (var name in args[1..])
    {
        if (name == "--destroy")
        {
            if (invoke(instance, 3, 0, error, 2048) != 0)
                throw new Exception(Marshal.PtrToStringUTF8((nint)error));
            continue;
        }
        if (name == "--tick")
        {
            System.Threading.Thread.Sleep(1100);
            if (invoke(instance, 2, 0.016f, error, 2048) != 0)
                throw new Exception(Marshal.PtrToStringUTF8((nint)error));
            continue;
        }
        fixed (byte* type = Encoding.UTF8.GetBytes("StarterArena." + name + "\0"))
            if (create(package, type, 0, 0, null, error, 2048, &instance) != 0 ||
                invoke(instance, 1, 0, error, 2048) != 0)
                throw new Exception(name + ": " + Marshal.PtrToStringUTF8((nint)error));
    }
    if (release(package) != 0) throw new Exception("release failed");
}
