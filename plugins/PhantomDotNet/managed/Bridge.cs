using System.Runtime.InteropServices;

namespace Phantom.DotNet;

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
    /// Round-trips a property through the engine's reflection, so the native
    /// side can prove the boundary works end to end.
    /// </summary>
    [UnmanagedCallersOnly]
    public static IntPtr DescribeObject(IntPtr obj)
    {
        var name = Native.GetProperty(obj, "name") as string ?? "<none>";
        return Marshal.StringToCoTaskMemUTF8($"{Native.TypeName(obj)}:{name}");
    }
}
