// SPDX-License-Identifier: MPL-2.0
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

    void Tick(long instance, int method, float dt)
    {
        if (invoke(instance, method, dt, error, 2048) != 0)
            throw new Exception(Marshal.PtrToStringUTF8((nint)error));
    }

    long numbers;
    fixed (byte* name = "StarterArena.Numbers\0"u8)
        if (create(package, name, 0, 0, null, error, 2048, &numbers) != 0)
            throw new Exception(Marshal.PtrToStringUTF8((nint)error));
    Tick(numbers, 1, 0);
    foreach (float dt in new[] { 0.5f, 0.5f, 4.5f, 0.5f, 7.75f }) Tick(numbers, 2, dt);
    Tick(numbers, 3, 0);

    if (args.Length > 1)
    {
        var native = NativeLibrary.Load(args[1]);
        var table = new NativeCallbackTable { Version = NativeCallbackTable.CurrentVersion };
        table.SetPosition = (delegate* unmanaged[Cdecl, SuppressGCTransition]<long, long, float, float, float, int>)
            NativeLibrary.GetExport(native, "set_position");
        table.GetPosition = (delegate* unmanaged[Cdecl, SuppressGCTransition]<long, long, float*, float*, float*, int>)
            NativeLibrary.GetExport(native, "get_position");
        table.SetEntityVector = (delegate* unmanaged[Cdecl, SuppressGCTransition]<long, long, int, float, float, float, float, int>)
            NativeLibrary.GetExport(native, "set_vector");
        table.GetEntityVector = (delegate* unmanaged[Cdecl, SuppressGCTransition]<long, long, int, float*, int>)
            NativeLibrary.GetExport(native, "get_vector");
        float* pose = stackalloc float[16] { 0,0,0,0, 0,0,0,1, 1,1,1,0, 1,1,1,1 };
        long moving;
        fixed (byte* name = "StarterArena.Moving\0"u8)
            if (create(package, name, (long)pose, 1, &table, error, 2048, &moving) != 0)
                throw new Exception(Marshal.PtrToStringUTF8((nint)error));
        Tick(moving, 1, 0);
        void Check(float x, float y, float angle, float scale, float opacity)
        {
            float half = angle * MathF.PI / 360;
            if (pose[0] != x || pose[1] != y || pose[8] != scale || pose[15] != opacity ||
                MathF.Abs(pose[5] - MathF.Sin(half)) > 0.0001f || MathF.Abs(pose[7] - MathF.Cos(half)) > 0.0001f)
                throw new Exception($"unexpected pose at y={pose[1]}, angle={angle}, opacity={pose[15]}");
        }

        // The Time package's menu-only pass must not sample or advance gameplay.
        Tick(moving, 2, 0);
        Check(0, 0, 0, 1, 1);
        Tick(moving, 2, 0.25f);
        Check(0, 1.25f, 22.5f, 1.5f, 0.75f);
        Tick(moving, 2, 1);
        Check(0, 1.25f, 22.5f, 1.5f, 0.75f);
        pose[12] = 0.25f;
        Tick(moving, 2, 0.25f);
        Check(0, 4, 45, 2, 0.5f);
        if (pose[12] != 0.25f) throw new Exception("fade overwrote color");
        Tick(moving, 2, 0.25f);
        Check(1, 4, 67.5f, 2.5f, 1);
        Tick(moving, 2, 0.25f);
        Check(2, 4, 90, 3, 1);
        Tick(moving, 2, 2.25f);
        Check(2, 4, 180, 3, 1);
        Tick(moving, 3, 0);
    }
    if (release(package) != 0) throw new Exception("release failed");
}
