namespace Phantom;

/// <summary>
/// Marks a field or property the editor should show and serialize, the way
/// Godot's [Export] and Unity's [SerializeField] do.
///
/// Opt-in rather than "every public field": a script has plenty of state that
/// is nobody's business but its own.
/// </summary>
[AttributeUsage(AttributeTargets.Field | AttributeTargets.Property)]
public sealed class ExportAttribute : Attribute
{
}

/// <summary>
/// A native PhObject, seen from C#.
///
/// Members are reached through the engine's reflection rather than mirrored
/// here, so a type registered by any plugin is reachable the moment it exists
/// -- the same bargain the Python binding makes.
/// </summary>
public class PhObject
{
    public IntPtr Handle { get; internal set; }

    public PhObject() { }
    public PhObject(IntPtr handle) { Handle = handle; }

    public string TypeName => DotNet.Native.TypeName(Handle);

    public string Name
    {
        get => this["name"] as string ?? string.Empty;
        set => this["name"] = value;
    }

    /// <summary>Any reflected property, by name.</summary>
    public object? this[string property]
    {
        get => DotNet.Native.GetProperty(Handle, property);
        set => DotNet.Native.SetProperty(Handle, property, value);
    }

    protected static void Log(string message) => DotNet.Native.Log(1, message);
}

/// <summary>Base for a script that becomes a 3D component.</summary>
public class PhComponent3d : PhObject
{
    /// <summary>The node this component is attached to.</summary>
    public PhObject? Node =>
        this["node"] is IntPtr handle && handle != IntPtr.Zero
            ? new PhObject(handle)
            : null;

    // Lifecycle. Overriding is optional -- the host only calls what exists.
    public virtual void OnStart() { }
    public virtual void OnUpdate(double deltaTime) { }
    public virtual void OnLoad() { }
    public virtual void OnUnload() { }
}

/// <summary>Base for a script that becomes a 2D component.</summary>
public class PhComponent2d : PhObject
{
    public PhObject? Node =>
        this["node"] is IntPtr handle && handle != IntPtr.Zero
            ? new PhObject(handle)
            : null;

    public virtual void OnStart() { }
    public virtual void OnUpdate(double deltaTime) { }
    public virtual void OnLoad() { }
    public virtual void OnUnload() { }
}
