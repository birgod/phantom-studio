namespace PhEngine.Core;

/// <summary>
/// A native PhObject, seen from C#.
///
/// Members are reached through the engine's reflection rather than mirrored
/// here, so a type registered by any plugin is reachable the moment it exists
/// -- the same bargain the Python binding makes.
///
/// The namespace mirrors the engine's reflection module, so a script names
/// where a type comes from the same way it does in Python:
///
///     using PhEngine.Core;   ==   from PhEngine.Core import PhObject
/// </summary>
public class PhObject
{
    // Named for its reflected name, like every other engine type here. C#
    // resolves a bare `PhObject` against System.PhObject as well, so our own code
    // writes PhEngine.Core.PhObject in full; a script extends Component3d and
    // never meets the ambiguity.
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
