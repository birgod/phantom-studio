namespace PhEngine.Core;

/// <summary>
/// A native PhObject, seen from C#.
///
/// The root of the generated engine API: every reflected type becomes a class
/// deriving from this one, with typed properties and methods that forward
/// through the handle. The generated code lives in the project's own script
/// assembly, so a type registered by any plugin appears the moment it exists --
/// the same bargain the Python binding makes. This class is what cannot be
/// generated, because it is the plumbing the generated code stands on.
///
/// The namespace mirrors the engine's reflection module, so a script names
/// where a type comes from the same way it does in Python:
///
///     using PhEngine.Core;   ==   from PhEngine.Core import PhObject
/// </summary>
[DotNet.EngineType("Object")]
public class PhObject
{
    // Keeps the vendor prefix its reflected name (Object) does not, because a
    // bare `Object` in a C# file is System.Object as well and every script
    // would meet the ambiguity. The generated API does the same for the two
    // other reflected names that collide with what C# has in scope by default.
    public IntPtr Handle { get; internal set; }

    // Non-zero when this object is a copy the engine made for one call -- a
    // by-value property such as a Vector3f, which would otherwise be freed the
    // instant that call returned. Released on collection; finalization is
    // suppressed entirely for a borrowed object, which is almost all of them.
    internal IntPtr Owner { get; set; }

    public PhObject() { GC.SuppressFinalize(this); }

    public PhObject(IntPtr handle)
    {
        Handle = handle;
        GC.SuppressFinalize(this);
    }

    /// <summary>
    /// Builds a real engine object of the named type and takes ownership of it.
    ///
    /// What `new Vector2f()` runs. Without it the wrapper would be an empty
    /// shell: writes would go nowhere and reads would come back as the type's
    /// zero, which looks exactly like a value that happens to be zero.
    /// </summary>
    protected PhObject(DotNet.EngineTypeName engineType, params object?[] args)
    {
        DotNet.Native.Create(engineType.Name, args, out var handle,
                             out var owner);
        Handle = handle;
        Owner = owner;
        if (owner == IntPtr.Zero)
            GC.SuppressFinalize(this);
    }

    ~PhObject()
    {
        // Only ever reached for an owned value, and letting go of one touches
        // no engine state -- which is what makes running on the collector's
        // thread safe. A scene object is never handed over this way.
        if (Owner != IntPtr.Zero)
            DotNet.Native.ReleaseObject(Owner);
    }

    public string TypeName => DotNet.Native.TypeName(Handle);

    // What the engine calls this class. Sent with every access, because not
    // everything reachable is a PhObject: a Vector3f is a plain value the
    // engine has to be told the type of, having no vtable to ask.
    // A script class has no mark of its own, and does not need one: the host
    // registers it under exactly this name, so what C# calls it is what the
    // engine calls it.
    internal string EngineType =>
        DotNet.Wrappers.EngineNameOf(GetType()) ?? GetType().Name;

    public string Name
    {
        get => this["name"] as string ?? string.Empty;
        set => this["name"] = value;
    }

    /// <summary>Any reflected property, by name.</summary>
    public object? this[string property]
    {
        get => Get(property);
        set => Set(property, value);
    }

    /// <summary>
    /// Any reflected method, by name. The generated API gives every method a
    /// typed signature; this is what is left for one only known at runtime.
    /// </summary>
    public object? Call(string method, params object?[] args) =>
        Invoke(method, args);

    // What the generated API is written in terms of. Members rather than free
    // calls so each one carries its own type without the generator repeating it
    // three hundred times.
    protected object? Get(string property) =>
        DotNet.Native.GetProperty(Handle, EngineType, property);

    protected void Set(string property, object? value) =>
        DotNet.Native.SetProperty(Handle, EngineType, property, value);

    protected object? Invoke(string method, params object?[] args) =>
        DotNet.Native.CallMethod(Handle, EngineType, method, args);

    protected static void Log(string message) => DotNet.Native.Log(1, message);
}
