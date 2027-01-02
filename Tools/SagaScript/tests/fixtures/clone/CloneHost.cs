// SPDX-License-Identifier: MPL-2.0
using System;
using System.Runtime.CompilerServices;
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

    var table = new NativeCallbackTable
    {
        Version = NativeCallbackTable.CurrentVersion, CloneBatch = &Scene.Make,
        EntityExists = &Scene.Exists, MatchesEntity = &Scene.Match, DestroyEntity = &Scene.Remove
    };
    float* x = stackalloc float[32];
    new Span<float>(x, 32).Clear();
    if (args.Length > 1)
    {
        var lib = NativeLibrary.Load(args[1]);
        table.SetPosition = (delegate* unmanaged[Cdecl, SuppressGCTransition]<long, long, float, float, float, int>)
            NativeLibrary.GetExport(lib, "set_position");
        table.GetPosition = (delegate* unmanaged[Cdecl, SuppressGCTransition]<long, long, float*, float*, float*, int>)
            NativeLibrary.GetExport(lib, "get_position");
    }
    void Tick(long instance, int method, float dt = 0)
    {
        if (invoke(instance, method, dt, error, 2048) != 0)
            throw new Exception(Marshal.PtrToStringUTF8((nint)error));
    }
    long* ids = stackalloc long[4];
    for (int i = 1; i <= 3; i++)
    {
        fixed (byte* name = "StarterArena.Family\0"u8)
            if (create(package, name, (long)x, i, &table, error, 2048, ids + i) != 0)
                throw new Exception(Marshal.PtrToStringUTF8((nint)error));
        Tick(ids[i], 0);
        Tick(ids[i], 1);
    }
    if (Scene.Top != 6 || Scene.Visuals != 3) throw new Exception("Unexpected clone count.");
    Tick(ids[1], 2, .5f);
    Tick(ids[2], 2, .5f);
    Tick(ids[3], 2, .5f);
    Tick(ids[1], 2, .5f);
    if (args.Length > 1 && (x[4] != 0 || x[5] != 1 || x[6] != 2))
        throw new Exception("Images did not reproduce the drawn path.");
    Tick(ids[2], 3);
    Tick(ids[3], 3);
    Tick(ids[1], 2, 0);
    if (args.Length > 1 && (x[7] != 0 || x[8] != 2)) throw new Exception("Paused tape advanced.");
    Tick(ids[1], 2, .125f);
    if (args.Length > 1 && (x[7] != .5f || x[8] != 1.5f)) throw new Exception("Wrong linear or reversed sample.");
    Tick(ids[1], 2, .25f);
    if (args.Length > 1 && x[9] != 1.5f) throw new Exception("Did not step into the recorded pose.");
    long pilot;
    fixed (byte* name = "StarterArena.Family\0"u8)
        if (create(package, name, (long)x, 9, &table, error, 2048, &pilot) != 0)
            throw new Exception(Marshal.PtrToStringUTF8((nint)error));
    Tick(pilot, 0);
    Tick(pilot, 1);
    Tick(pilot, 2, .125f);
    Tick(ids[1], 2, .125f);
    Tick(pilot, 3);
    Tick(ids[1], 3);
    if (Scene.Live != 1 || release(package) != 0) throw new Exception("Family cleanup.");
}

internal static unsafe class Scene
{
    internal static int Top = 1, Live = 1, Visuals;
    private static readonly bool[] Gone = new bool[32];
    private static bool Valid(long id) => id > 0 && id <= Top && !Gone[id];

    [UnmanagedCallersOnly(CallConvs = new[] { typeof(CallConvCdecl) })]
    public static int Make(long context, long source, int count, int visual, long* first, int* width)
    {
        if (!Valid(source) || count < 1 || Top + count >= Gone.Length) return 1;
        *first = Top + 1;
        *width = 1;
        Top += count;
        Live += count;
        if (visual != 0) Visuals += count;
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = new[] { typeof(CallConvCdecl) })]
    public static int Match(long context, long handle, int mask) => Valid(handle) ? 0 : 1;

    [UnmanagedCallersOnly(CallConvs = new[] { typeof(CallConvCdecl) })]
    public static int Exists(long context, long handle, int* exists)
    {
        *exists = Valid(handle) ? 1 : 0;
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = new[] { typeof(CallConvCdecl) })]
    public static int Remove(long context, long handle)
    {
        if (!Valid(handle)) return 1;
        Gone[handle] = true;
        --Live;
        return 0;
    }
}
