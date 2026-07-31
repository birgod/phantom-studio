using System.Runtime.InteropServices;

namespace PhEngine.DotNet;

/// <summary>The C-ABI face of PhVariant.</summary>
public enum ValueType
{
    Null = 0,
    Bool,
    Int,
    Double,
    String,
    Object,
}

[StructLayout(LayoutKind.Sequential)]
public struct NativeValue
{
    public int Type;
    public long Integer;
    public double Number;
    public IntPtr Text;
    public IntPtr Object;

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
    public delegate* unmanaged<IntPtr, IntPtr, NativeValue> GetProperty;
    public delegate* unmanaged<IntPtr, IntPtr, NativeValue, int> SetProperty;
    public delegate* unmanaged<IntPtr, IntPtr, NativeValue*, int, NativeValue> CallMethod;
    public delegate* unmanaged<IntPtr, IntPtr> TypeName;
    public delegate* unmanaged<IntPtr, void> FreeString;
    public delegate* unmanaged<int, IntPtr, void> Log;
    public delegate* unmanaged<int, IntPtr, void> Output;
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

    /// <summary>Reads a reflected property. Null when it does not exist.</summary>
    public static object? GetProperty(IntPtr obj, string name)
    {
        if (!_ready) return null;
        var namePtr = Marshal.StringToCoTaskMemUTF8(name);
        try
        {
            return ToManaged(_api.GetProperty(obj, namePtr));
        }
        finally { Marshal.FreeCoTaskMem(namePtr); }
    }

    public static bool SetProperty(IntPtr obj, string name, object? value)
    {
        if (!_ready) return false;
        var namePtr = Marshal.StringToCoTaskMemUTF8(name);
        var native = ToNative(value, out var owned);
        try
        {
            return _api.SetProperty(obj, namePtr, native) != 0;
        }
        finally
        {
            Marshal.FreeCoTaskMem(namePtr);
            if (owned != IntPtr.Zero) Marshal.FreeCoTaskMem(owned);
        }
    }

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
    /// Reads a value the engine passed in, without freeing it: the argument
    /// belongs to the native caller, which frees it when the call returns.
    /// </summary>
    public static object? ToManagedValue(NativeValue value) => (ValueType)value.Type switch
    {
        ValueType.Bool => value.Integer != 0,
        ValueType.Int => value.Integer,
        ValueType.Double => value.Number,
        ValueType.String => Marshal.PtrToStringUTF8(value.Text),
        ValueType.Object => value.Object,
        _ => null,
    };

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
            case ValueType.Object: return value.Object;
            default: return null;
        }
    }

    private static NativeValue ToNative(object? value, out IntPtr owned)
    {
        owned = IntPtr.Zero;
        switch (value)
        {
            case null: return NativeValue.Null;
            case bool b: return NativeValue.From(b);
            case int i: return NativeValue.From(i);
            case long l: return NativeValue.From(l);
            case float f: return NativeValue.From(f);
            case double d: return NativeValue.From(d);
            case string s:
                owned = Marshal.StringToCoTaskMemUTF8(s);
                return new NativeValue { Type = (int)ValueType.String, Text = owned };
            case IntPtr p:
                return new NativeValue { Type = (int)ValueType.Object, Object = p };
            default:
                // Rather than guess at a conversion, say so where it can be seen.
                Log(2, $"No native conversion for {value.GetType().Name}");
                return NativeValue.Null;
        }
    }
}
