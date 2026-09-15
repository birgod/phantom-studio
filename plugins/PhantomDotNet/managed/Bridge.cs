using System.Reflection;
using System.Runtime.InteropServices;
using System.Text.Json;

namespace PhantomEngine.DotNet;

/// <summary>
/// Entry points the engine calls through native function pointers.
///
/// This is deliberately the only surface the native side resolves by name:
/// everything else -- loading a script assembly, finding its classes, building
/// instances -- happens on this side, where a collectible AssemblyLoadContext
/// can be created and thrown away for hot reload.
/// </summary>
public static class Bridge
{
    /// <summary>
    /// Proof of life for the host: returns the running runtime version so the
    /// native side can report what it actually started, not what it hoped for.
    /// </summary>
    [UnmanagedCallersOnly]
    public static IntPtr RuntimeVersion()
    {
        // The caller frees this with Marshal.FreeCoTaskMem's native twin.
        return Marshal.StringToCoTaskMemUTF8(
            Environment.Version.ToString());
    }

    /// <summary>Frees a string handed out by this class.</summary>
    [UnmanagedCallersOnly]
    public static void FreeString(IntPtr text)
    {
        Marshal.FreeCoTaskMem(text);
    }

    /// <summary>
    /// Receives the engine's function table. Called once, before anything else
    /// managed runs, so the rest of this assembly can assume it is there.
    /// </summary>
    [UnmanagedCallersOnly]
    public static unsafe void Install(HostApi* api)
    {
        if (api is not null)
            Native.Install(*api);
    }

    /// <summary>
    /// Loads the project's compiled scripts and returns a JSON description of
    /// the classes in them. One string rather than a struct-per-member ABI:
    /// the shape changes as the engine's class model does, and JSON absorbs
    /// that without a matching edit on both sides.
    /// </summary>
    [UnmanagedCallersOnly]
    public static IntPtr LoadScripts(IntPtr assemblyPathUtf8)
    {
        try
        {
            var path = Marshal.PtrToStringUTF8(assemblyPathUtf8) ?? string.Empty;
            return Marshal.StringToCoTaskMemUTF8(
                ScriptLoader.LoadAndDescribe(path));
        }
        catch (Exception e)
        {
            // A script that does not load is a message, not a crash.
            return Marshal.StringToCoTaskMemUTF8(
                $"{{\"error\":{JsonSerializer.Serialize(e.Message)}}}");
        }
    }

    // --- Live instances -----------------------------------------------------
    //
    // The mirror of the engine's own table: the native PhScriptInstance forwards
    // every reflected access here, keyed by an opaque handle. Handles rather
    // than object pointers because a collectible load context will not unload
    // while a strong reference into it is held natively, and a reload must be
    // able to drop every instance.

    [UnmanagedCallersOnly]
    public static long CreateInstance(IntPtr classNameUtf8, IntPtr host)
    {
        try
        {
            var name = Marshal.PtrToStringUTF8(classNameUtf8) ?? string.Empty;
            return ScriptLoader.Create(name, host);
        }
        catch (Exception e)
        {
            var inner = e is TargetInvocationException { InnerException: { } t } ? t : e;
            Native.LogException(3, $"Creating a script instance failed: {inner.Message}", inner);
            return 0;
        }
    }

    [UnmanagedCallersOnly]
    public static void DestroyInstance(long handle) => ScriptLoader.Destroy(handle);

    [UnmanagedCallersOnly]
    public static int InstanceHas(long handle, IntPtr nameUtf8)
    {
        var name = Marshal.PtrToStringUTF8(nameUtf8) ?? string.Empty;
        return ScriptLoader.Has(handle, name) ? 1 : 0;
    }

    [UnmanagedCallersOnly]
    public static NativeValue InstanceGet(long handle, IntPtr nameUtf8)
    {
        var name = Marshal.PtrToStringUTF8(nameUtf8) ?? string.Empty;
        return Native.ToNative(ScriptLoader.Get(handle, name));
    }

    [UnmanagedCallersOnly]
    public static int InstanceSet(long handle, IntPtr nameUtf8, NativeValue value)
    {
        var name = Marshal.PtrToStringUTF8(nameUtf8) ?? string.Empty;
        return ScriptLoader.Set(handle, name, Native.ToManagedValue(value)) ? 1 : 0;
    }

    [UnmanagedCallersOnly]
    public static unsafe NativeValue InstanceCall(long handle, IntPtr nameUtf8,
                                                  NativeValue* args, int count)
    {
        var name = Marshal.PtrToStringUTF8(nameUtf8) ?? string.Empty;
        var managed = new object?[count < 0 ? 0 : count];
        for (var i = 0; i < managed.Length; i++)
            managed[i] = Native.ToManagedValue(args[i]);
        return Native.ToNative(ScriptLoader.Call(handle, name, managed));
    }
}
