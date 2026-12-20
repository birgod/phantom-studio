namespace PhantomEngine.Core;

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
///     using PhantomEngine.Core;   ==   from PhantomEngine.Core import PhObject
/// </summary>
[DotNet.EngineType("Object")]
public class PhObject
{
    // Keeps the vendor prefix its reflected name (Object) does not, which is
    // the same rule the generated API follows for every type it emits: a name
    // brought in by a `using` line shares a file's scope with System's and with
    // the script's own, and there Ph is what keeps them apart.
    public IntPtr Handle { get; internal set; }

    // The handle again, when this wrapper holds it: every object the engine
    // hands a script comes in one, and letting go of it on collection lets go
    // of the handle only. An engine object is watched, not held (dropping the
    // last reference to one here would destroy it on the collector's thread);
    // a by-value property such as a Vector3f is owned by its handle.
    internal IntPtr Owner { get; set; }

    /// <summary>
    /// False once the engine object is gone. A script keeps what it is handed
    /// -- in a field, past the frame -- while the scene may delete the object
    /// at any time; reading a gone one logs what was there and gives null,
    /// so a script that keeps one asks this first.
    /// </summary>
    public bool IsAlive => DotNet.Native.IsAlive(Handle);

    // Protected, like every generated engine object's: `new PhObject()` would
    // compile to a wrapper around nothing -- every read a null, every write
    // dropped -- and nothing about it would say so. A script refers to an
    // object; it does not make one.
    protected PhObject() { GC.SuppressFinalize(this); }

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
        // Lets go of the handle, which touches no engine state -- which is what
        // makes running on the collector's thread safe: an engine object is
        // only watched by it.
        if (Owner != IntPtr.Zero)
            DotNet.Native.ReleaseObject(Owner);
    }

    // What the engine said this was when it handed it over. Null for an object
    // the script built itself, which knows what it is from its own class.
    //
    // Kept because the pointer alone cannot answer: an engine object with more
    // than one base (a subsystem is a PhSubsystem *and* a PhObject) arrives as
    // the pointer the engine stores, and reading a PhObject out of that lands
    // on the wrong subobject. The name travelled beside it for exactly this
    // reason -- it is also what decides which class wraps it.
    internal string? WrappedType { get; set; }

    public string TypeName => WrappedType ?? DotNet.Native.TypeName(Handle);

    // What the engine calls this class. Sent with every access, because not
    // everything reachable is a PhObject: a Vector3f is a plain value the
    // engine has to be told the type of, having no vtable to ask.
    // A script class has no mark of its own, and does not need one: the host
    // registers it under exactly this name, so what C# calls it is what the
    // engine calls it.
    internal string EngineType =>
        WrappedType ?? DotNet.Wrappers.EngineNameOf(GetType()) ?? GetType().Name;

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

    /// <summary>
    /// Any reflected signal, by name: <paramref name="handler"/> gets a copy
    /// of each event, on the thread that tells. The generated API gives every
    /// signal a typed member (scenes.Opened); this is what is left for one
    /// only known at runtime. 0 when there is no such signal.
    /// </summary>
    public ulong Connect(string signal, Action<object?> handler) =>
        DotNet.Native.ConnectSignal(this, signal, handler);

    public void Disconnect(string signal, ulong id) =>
        DotNet.Native.DisconnectSignal(this, signal, id);
}

/// <summary>
/// A reflected signal of an engine object, as the generated API offers it:
/// <c>var id = scenes.Opened.Connect(e => ...); scenes.Opened.Disconnect(id);</c>.
///
/// A script declares one of its own as a public field, and tells it:
/// <c>public Signal&lt;double&gt; Landed;</c> ... <c>Landed.Emit(speed);</c>.
/// Anything can then connect to it, as to the engine's.
///
/// The handler runs on the thread that tells (a scene's, the engine's); what
/// it is given is a copy of the event. A reload of the scripts cuts every
/// connection they made.
/// </summary>
public readonly struct Signal<TEvent>
{
    private readonly PhObject _owner;
    private readonly string _name;

    public Signal(PhObject owner, string name)
    {
        _owner = owner;
        _name = name;
    }

    public ulong Connect(Action<TEvent> handler) =>
        DotNet.Native.ConnectSignal(
            _owner, _name,
            e => handler((TEvent)DotNet.ScriptLoader.Coerce(e, typeof(TEvent))!));

    public void Disconnect(ulong id) =>
        DotNet.Native.DisconnectSignal(_owner, _name, id);

    /// <summary>
    /// Tells everyone connected, on this thread. Only a signal the object's own
    /// script declares: the engine tells the engine's.
    /// </summary>
    public void Emit(TEvent value) =>
        DotNet.Native.EmitSignal(_owner, _name, value);
}

/// <summary>A signal that carries nothing (see <see cref="Signal{TEvent}"/>):
/// <c>public Signal Bumped;</c> ... <c>Bumped.Emit();</c>.</summary>
public readonly struct Signal
{
    private readonly PhObject _owner;
    private readonly string _name;

    public Signal(PhObject owner, string name)
    {
        _owner = owner;
        _name = name;
    }

    public ulong Connect(Action handler) =>
        DotNet.Native.ConnectSignal(_owner, _name, _ => handler());

    public void Disconnect(ulong id) =>
        DotNet.Native.DisconnectSignal(_owner, _name, id);

    public void Emit() => DotNet.Native.EmitSignal(_owner, _name, null);
}
