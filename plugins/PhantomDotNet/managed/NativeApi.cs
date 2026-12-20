using System.Runtime.InteropServices;

namespace PhantomEngine.DotNet;

/// <summary>The C-ABI face of PhVariant.</summary>
public enum ValueType
{
    Null = 0,
    Bool,
    Int,
    Double,
    String,
    Object,
    List,
    Map,
    Instance,
}

[StructLayout(LayoutKind.Sequential)]
public struct NativeValue
{
    public int Type;
    public long Integer;
    public double Number;
    public IntPtr Text;
    public IntPtr Object;
    /// <summary>Object only: the engine's reflected name for what Object points at.</summary>
    public IntPtr TypeName;
    /// <summary>Object only: non-zero when the value came with ownership.</summary>
    public IntPtr Owner;
    /// <summary>List and Map: the elements, flat.</summary>
    public IntPtr Items;
    /// <summary>How many values are in Items -- for a map, two per entry.</summary>
    public int Count;

    public static NativeValue Null => new() { Type = (int)ValueType.Null };
    public static NativeValue From(bool value) =>
        new() { Type = (int)ValueType.Bool, Integer = value ? 1 : 0 };
    public static NativeValue From(long value) =>
        new() { Type = (int)ValueType.Int, Integer = value };
    public static NativeValue From(double value) =>
        new() { Type = (int)ValueType.Double, Number = value };
}

/// <summary>
/// Function pointers the engine hands over at startup.
///
/// A table rather than P/Invoke by name: the plugin is loaded by the engine,
/// not by the runtime, so its exports are not on any path the runtime searches.
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public unsafe struct HostApi
{
    public delegate* unmanaged<IntPtr, IntPtr, IntPtr, NativeValue> GetProperty;
    public delegate* unmanaged<IntPtr, IntPtr, IntPtr, NativeValue, int> SetProperty;
    public delegate* unmanaged<IntPtr, IntPtr, IntPtr, NativeValue*, int, NativeValue> CallMethod;
    public delegate* unmanaged<IntPtr, IntPtr> TypeName;
    public delegate* unmanaged<IntPtr, void> FreeString;
    public delegate* unmanaged<IntPtr, void> FreeList;
    public delegate* unmanaged<IntPtr, void> ReleaseObject;
    public delegate* unmanaged<IntPtr, NativeValue*, int, NativeValue> CreateObject;
    public delegate* unmanaged<int, IntPtr, void> Log;
    public delegate* unmanaged<int, IntPtr, void> Output;
    public delegate* unmanaged<int, IntPtr, int, IntPtr, void> LogAt;
    public delegate* unmanaged<IntPtr, int> IsAlive;
    public delegate* unmanaged<IntPtr, IntPtr, delegate* unmanaged<IntPtr, NativeValue, void>, IntPtr, ulong> ConnectSignal;
    public delegate* unmanaged<IntPtr, IntPtr, ulong, void> DisconnectSignal;
    public delegate* unmanaged<IntPtr, IntPtr, NativeValue, void> EmitSignal;
}

/// <summary>The engine, as seen from managed code.</summary>
public static unsafe class Native
{
    private static HostApi _api;
    private static bool _ready;

    public static bool IsReady => _ready;

    internal static void Install(HostApi api)
    {
        _api = api;
        _ready = true;

        // Console.WriteLine from a script would otherwise land on the process
        // stdout, which for a GUI build is nowhere anybody can see.
        Console.SetOut(new LogWriter(0));
        Console.SetError(new LogWriter(1));
    }

    /// <summary>
    /// Console output on its way to the engine log. Assembling fragments into
    /// lines is the native side's job, so a Write without a newline still ends
    /// up in the right entry.
    /// </summary>
    private sealed class LogWriter : System.IO.TextWriter
    {
        private readonly int _stream;

        public LogWriter(int stream) => _stream = stream;

        public override System.Text.Encoding Encoding =>
            System.Text.Encoding.UTF8;

        public override void Write(char value) => Output(_stream, value.ToString());

        public override void Write(string? value)
        {
            if (!string.IsNullOrEmpty(value))
                Output(_stream, value);
        }

        public override void WriteLine(string? value) =>
            Output(_stream, (value ?? string.Empty) + "\n");
    }

    // Every entry takes what the object is as well as where it is. Not
    // everything a script reaches is a PhObject -- a Vector3f is a plain value
    // with no vtable to dispatch through -- so the name is how the engine knows
    // which type's members to look for.
    /// <summary>Reads a reflected property. Null when it does not exist.</summary>
    public static object? GetProperty(IntPtr obj, string objectType, string name)
    {
        if (!_ready) return null;
        var typePtr = Marshal.StringToCoTaskMemUTF8(objectType);
        var namePtr = Marshal.StringToCoTaskMemUTF8(name);
        try
        {
            return ToManaged(_api.GetProperty(obj, typePtr, namePtr));
        }
        finally
        {
            Marshal.FreeCoTaskMem(typePtr);
            Marshal.FreeCoTaskMem(namePtr);
        }
    }

    public static bool SetProperty(IntPtr obj, string objectType, string name,
                                   object? value)
    {
        if (!_ready) return false;
        var typePtr = Marshal.StringToCoTaskMemUTF8(objectType);
        var namePtr = Marshal.StringToCoTaskMemUTF8(name);
        var native = ToNative(value, out var owned);
        try
        {
            return _api.SetProperty(obj, typePtr, namePtr, native) != 0;
        }
        finally
        {
            Marshal.FreeCoTaskMem(typePtr);
            Marshal.FreeCoTaskMem(namePtr);
            Release(owned);
        }
    }

    // Whatever ToNative allocated for one value.
    private static void Release(IntPtr[]? owned)
    {
        if (owned is null) return;
        foreach (var ptr in owned)
            if (ptr != IntPtr.Zero) Marshal.FreeCoTaskMem(ptr);
    }

    // --- Signals ----------------------------------------------------------
    //
    // What a script connected, so a reload can cut it before the script's
    // assembly goes: a handler left connected would hold the load context open
    // and be called into code that is gone. The object is kept with it -- its
    // handle is what the engine is told to disconnect from, and dropping the
    // wrapper would let that handle go first.
    private sealed record Connection(PhantomEngine.Core.PhObject Target,
                                     string Signal, ulong Id, GCHandle Handler);

    private static readonly object _connectionsLock = new();
    private static readonly List<Connection> _connections = new();

    /// <summary>
    /// Hears a signal of <paramref name="target"/>: <paramref name="handler"/>
    /// gets a copy of each event, on the thread that tells. 0 when there is no
    /// such signal, and for one of the script's own before its constructor is
    /// done: the signal is nobody's yet.
    /// </summary>
    public static ulong ConnectSignal(PhantomEngine.Core.PhObject? target,
                                      string signal, Action<object?> handler)
    {
        if (!_ready || target is null) return 0;
        var context = GCHandle.Alloc(handler);
        var namePtr = Marshal.StringToCoTaskMemUTF8(signal);
        try
        {
            var id = _api.ConnectSignal(target.Handle, namePtr, &OnSignal,
                                        GCHandle.ToIntPtr(context));
            if (id == 0)
            {
                context.Free();
                return 0;
            }
            lock (_connectionsLock)
                _connections.Add(new Connection(target, signal, id, context));
            return id;
        }
        finally
        {
            Marshal.FreeCoTaskMem(namePtr);
        }
    }

    public static void DisconnectSignal(PhantomEngine.Core.PhObject? target,
                                        string signal, ulong id)
    {
        if (target is null) return;
        Connection? found;
        lock (_connectionsLock)
        {
            found = _connections.Find(c =>
                c.Target.Handle == target.Handle && c.Signal == signal && c.Id == id);
            if (found is not null)
                _connections.Remove(found);
        }
        if (found is not null)
            Cut(found);
    }

    /// <summary>Tells a signal the script on <paramref name="target"/>
    /// declares.</summary>
    internal static void EmitSignal(PhantomEngine.Core.PhObject? target,
                                    string signal, object? value)
    {
        if (!_ready || target is null) return;
        var namePtr = Marshal.StringToCoTaskMemUTF8(signal);
        var native = ToNative(value, out var owned);
        try { _api.EmitSignal(target.Handle, namePtr, native); }
        finally
        {
            Marshal.FreeCoTaskMem(namePtr);
            Release(owned);
        }
    }

    /// <summary>Every connection a script made: before its assembly goes.</summary>
    internal static void DisconnectAllSignals()
    {
        Connection[] all;
        lock (_connectionsLock)
        {
            all = _connections.ToArray();
            _connections.Clear();
        }
        foreach (var each in all)
            Cut(each);
    }

    private static void Cut(Connection connection)
    {
        if (_ready)
        {
            var namePtr = Marshal.StringToCoTaskMemUTF8(connection.Signal);
            try { _api.DisconnectSignal(connection.Target.Handle, namePtr, connection.Id); }
            finally { Marshal.FreeCoTaskMem(namePtr); }
        }
        connection.Handler.Free();
    }

    // What every connection is called through. The event's ownership comes with
    // it, so the wrapper can be kept past the call like any other value.
    [UnmanagedCallersOnly]
    private static void OnSignal(IntPtr context, NativeValue value)
    {
        try
        {
            if (GCHandle.FromIntPtr(context).Target is Action<object?> handler)
                handler(ToManagedValue(value));
        }
        catch (Exception e)
        {
            // Nothing can be thrown back to the engine from here: it is told.
            LogException(3, $"A signal handler threw: {e.Message}", e);
        }
    }

    /// <summary>Whether the object behind a handle is still there.</summary>
    public static bool IsAlive(IntPtr obj) =>
        _ready && obj != IntPtr.Zero && _api.IsAlive(obj) != 0;

    public static string TypeName(IntPtr obj)
    {
        if (!_ready) return string.Empty;
        var text = _api.TypeName(obj);
        if (text == IntPtr.Zero) return string.Empty;
        var managed = Marshal.PtrToStringUTF8(text) ?? string.Empty;
        _api.FreeString(text);
        return managed;
    }

    /// <summary>What a script printed. Fragments are assembled into lines on
    /// the native side, so a Write without a newline still reads correctly.</summary>
    public static void Output(int stream, string text)
    {
        if (!_ready) return;
        var ptr = Marshal.StringToCoTaskMemUTF8(text);
        try { _api.Output(stream, ptr); }
        finally { Marshal.FreeCoTaskMem(ptr); }
    }

    public static void Log(int level, string message)
    {
        if (!_ready) return;
        var ptr = Marshal.StringToCoTaskMemUTF8(message);
        try { _api.Log(level, ptr); }
        finally { Marshal.FreeCoTaskMem(ptr); }
    }

    /// <summary>
    /// Logs a script's exception at the line of the script that threw, with the
    /// stack trace below the message. Where no frame is the script's own (the
    /// failure is inside the engine API), it is logged without a place.
    /// </summary>
    public static void LogException(int level, string message, Exception e)
    {
        if (!_ready) return;
        var text = e.StackTrace is { Length: > 0 } trace
            ? $"{message}\n{trace}"
            : message;
        var frame = ScriptLoader.ScriptFrameOf(e);
        if (frame is null)
        {
            Log(level, text);
            return;
        }
        var filePtr = Marshal.StringToCoTaskMemUTF8(frame.GetFileName());
        var textPtr = Marshal.StringToCoTaskMemUTF8(text);
        try { _api.LogAt(level, filePtr, frame.GetFileLineNumber(), textPtr); }
        finally
        {
            Marshal.FreeCoTaskMem(filePtr);
            Marshal.FreeCoTaskMem(textPtr);
        }
    }

    /// <summary>Calls a reflected method. Null when it does not exist.</summary>
    public static object? CallMethod(IntPtr obj, string objectType, string name,
                                     params object?[] args)
    {
        if (!_ready) return null;
        var typePtr = Marshal.StringToCoTaskMemUTF8(objectType);
        var namePtr = Marshal.StringToCoTaskMemUTF8(name);
        var count = args?.Length ?? 0;
        var native = new NativeValue[count == 0 ? 1 : count];
        var owned = new IntPtr[]?[native.Length];
        try
        {
            for (var i = 0; i < count; i++)
                native[i] = ToNative(args![i], out owned[i]);
            fixed (NativeValue* first = native)
                return ToManaged(
                    _api.CallMethod(obj, typePtr, namePtr, first, count));
        }
        finally
        {
            Marshal.FreeCoTaskMem(typePtr);
            Marshal.FreeCoTaskMem(namePtr);
            foreach (var ptrs in owned)
                Release(ptrs);
        }
    }

    /// <summary>
    /// Builds a new instance of a reflected type and hands back what it takes
    /// to hold one: where it is, and the ownership that comes with it.
    ///
    /// Raw rather than wrapped, because this is what a wrapper's own
    /// constructor calls -- returning a wrapper here would mean building one to
    /// build one.
    /// </summary>
    public static void Create(string typeName, object?[] args, out IntPtr handle,
                              out IntPtr owner)
    {
        handle = IntPtr.Zero;
        owner = IntPtr.Zero;
        if (!_ready) return;
        var namePtr = Marshal.StringToCoTaskMemUTF8(typeName);
        var count = args?.Length ?? 0;
        var native = new NativeValue[count == 0 ? 1 : count];
        var owned = new IntPtr[]?[native.Length];
        try
        {
            for (var i = 0; i < count; i++)
                native[i] = ToNative(args![i], out owned[i]);
            NativeValue created;
            fixed (NativeValue* first = native)
                created = _api.CreateObject(namePtr, first, count);
            if ((ValueType)created.Type != ValueType.Object) return;
            if (created.TypeName != IntPtr.Zero) _api.FreeString(created.TypeName);
            handle = created.Object;
            owner = created.Owner;
        }
        finally
        {
            Marshal.FreeCoTaskMem(namePtr);
            foreach (var ptrs in owned)
                Release(ptrs);
        }
    }

    /// <summary>Lets go of a value the engine handed over with ownership.</summary>
    public static void ReleaseObject(IntPtr owner)
    {
        if (_ready && owner != IntPtr.Zero)
            _api.ReleaseObject(owner);
    }

    /// <summary>
    /// Reads a value the engine passed in. The string still belongs to the
    /// native caller, which frees it when the call returns; an object's
    /// ownership does not -- it was handed over so a script can keep the value
    /// in a field, which outlives the call that delivered it.
    /// </summary>
    public static object? ToManagedValue(NativeValue value) => (ValueType)value.Type switch
    {
        ValueType.Bool => value.Integer != 0,
        ValueType.Int => value.Integer,
        ValueType.Double => value.Number,
        ValueType.String => Marshal.PtrToStringUTF8(value.Text),
        ValueType.Object => Wrappers.Wrap(value.Object,
                                          Marshal.PtrToStringUTF8(value.TypeName),
                                          value.Owner),
        ValueType.Instance => ScriptLoader.InstanceOf(value.Integer),
        // Read, not taken: what the engine passes *in* it also frees, unlike a
        // value it returns.
        ValueType.List => ToManagedList(value),
        ValueType.Map => ToManagedMap(ToManagedList(value)),
        _ => null,
    };

    // key, value, key, value -- one block, so everything that walks a list
    // walks a map.
    private static Dictionary<string, object?> ToManagedMap(object?[] flat)
    {
        var entries = new Dictionary<string, object?>();
        for (var i = 0; i + 1 < flat.Length; i += 2)
            entries[flat[i]?.ToString() ?? string.Empty] = flat[i + 1];
        return entries;
    }

    // One flat block of values, owned for the length of the call.
    private static NativeValue Block(List<NativeValue> values, ValueType type,
                                     List<IntPtr> allocated)
    {
        var stride = Marshal.SizeOf<NativeValue>();
        var block = Marshal.AllocCoTaskMem(stride * Math.Max(values.Count, 1));
        allocated.Add(block);
        for (var i = 0; i < values.Count; ++i)
            Marshal.StructureToPtr(values[i], block + i * stride, false);
        return new NativeValue
        {
            Type = (int)type,
            Items = block,
            Count = values.Count,
        };
    }

    private static object?[] ToManagedList(NativeValue value)
    {
        var items = new object?[value.Count];
        var stride = Marshal.SizeOf<NativeValue>();
        for (var i = 0; i < value.Count; ++i)
            items[i] = ToManagedValue(
                Marshal.PtrToStructure<NativeValue>(value.Items + i * stride));
        return items;
    }

    /// <summary>
    /// Converts a value being returned to the engine. Any string is allocated
    /// here and freed by the native side through <see cref="Bridge.FreeString"/>.
    /// </summary>
    public static NativeValue ToNative(object? value) => ToNative(value, out _);

    private static object? ToManaged(NativeValue value)
    {
        switch ((ValueType)value.Type)
        {
            case ValueType.Bool: return value.Integer != 0;
            case ValueType.Int: return value.Integer;
            case ValueType.Double: return value.Number;
            case ValueType.String:
                var text = Marshal.PtrToStringUTF8(value.Text);
                // The engine allocated it, so the engine frees it.
                if (value.Text != IntPtr.Zero) _api.FreeString(value.Text);
                return text;
            case ValueType.Object:
                var typeName = Marshal.PtrToStringUTF8(value.TypeName);
                if (value.TypeName != IntPtr.Zero) _api.FreeString(value.TypeName);
                // Takes the ownership with it, if any came: a value the engine
                // copied for this call is the caller's to release now.
                return Wrappers.Wrap(value.Object, typeName, value.Owner);
            case ValueType.Map:
                var flat = new object?[value.Count];
                for (var i = 0; i < value.Count; ++i)
                    flat[i] = ToManaged(Marshal.PtrToStructure<NativeValue>(
                        value.Items + i * Marshal.SizeOf<NativeValue>()));
                if (value.Items != IntPtr.Zero) _api.FreeList(value.Items);
                return ToManagedMap(flat);
            case ValueType.List:
                var items = new object?[value.Count];
                for (var i = 0; i < value.Count; ++i)
                    items[i] = ToManaged(Marshal.PtrToStructure<NativeValue>(
                        value.Items + i * Marshal.SizeOf<NativeValue>()));
                // Each element freed itself as it was read; the block is the
                // engine's, like the string of a lone value.
                if (value.Items != IntPtr.Zero) _api.FreeList(value.Items);
                return items;
            default: return null;
        }
    }

    private static NativeValue ToNative(object? value, out IntPtr[]? owned)
    {
        var allocated = new List<IntPtr>();
        var native = ToNative(value, allocated);
        owned = allocated.Count == 0 ? null : allocated.ToArray();
        return native;
    }

    // `allocated` collects everything this side owns for the length of the
    // call, in one list rather than per value: a list's elements allocate too,
    // and each of them may be a list again.
    private static NativeValue ToNative(object? value, List<IntPtr> allocated)
    {
        switch (value)
        {
            case null: return NativeValue.Null;
            case bool b: return NativeValue.From(b);
            case int i: return NativeValue.From(i);
            case long l: return NativeValue.From(l);
            case float f: return NativeValue.From(f);
            case double d: return NativeValue.From(d);
            case Enum e: return NativeValue.From(Convert.ToInt64(e));
            case string s:
                var text = Marshal.StringToCoTaskMemUTF8(s);
                allocated.Add(text);
                return new NativeValue { Type = (int)ValueType.String, Text = text };
            case IntPtr p:
                return new NativeValue { Type = (int)ValueType.Object, Object = p };
            case PhantomEngine.Core.PhObject o:
                // The name goes with it: the engine keys its own casts off the
                // type, so a value written back without one could only ever be
                // read as a PhObject.
                var typeName = Marshal.StringToCoTaskMemUTF8(
                    o.EngineType);
                allocated.Add(typeName);
                return new NativeValue
                {
                    Type = (int)ValueType.Object,
                    Object = o.Handle,
                    TypeName = typeName,
                };
            // Before IEnumerable, which a dictionary is as well -- of pairs,
            // which is not what walking it as a sequence would produce.
            case System.Collections.IDictionary map:
                var pairs = new List<NativeValue>();
                foreach (System.Collections.DictionaryEntry entry in map)
                {
                    pairs.Add(ToNative(entry.Key?.ToString(), allocated));
                    pairs.Add(ToNative(entry.Value, allocated));
                }
                return Block(pairs, ValueType.Map, allocated);
            // After string, which is one of these too. An array and a List<T>
            // are the same thing here: what crosses is the elements.
            case System.Collections.IEnumerable sequence:
                var elements = new List<NativeValue>();
                foreach (var element in sequence)
                    elements.Add(ToNative(element, allocated));
                return Block(elements, ValueType.List, allocated);
            default:
                // Rather than guess at a conversion, say so where it can be seen.
                Log(2, $"No native conversion for {value.GetType().Name}");
                return NativeValue.Null;
        }
    }
}
