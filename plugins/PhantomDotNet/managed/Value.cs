namespace PhantomEngine.DotNet;

/// <summary>
/// Narrowing for the generated API.
///
/// The boundary carries long / double / string / object, and the engine is free
/// to answer a float property with a double or an int with a long. The
/// generated code declares the type the engine says the property has, so the
/// two are reconciled in one place rather than in three hundred properties.
///
/// A value that is not there at all reads as the type's zero, which is what a
/// script wants from `node.Position.X` on a node that has no position: nothing,
/// rather than an exception at the point of reading.
/// </summary>
public static class Value
{
    public static bool ToBool(object? value) => value switch
    {
        bool b => b,
        long l => l != 0,
        double d => d != 0,
        _ => false,
    };

    public static long ToLong(object? value) => value switch
    {
        long l => l,
        double d => (long)d,
        bool b => b ? 1 : 0,
        _ => 0,
    };

    public static double ToDouble(object? value) => value switch
    {
        double d => d,
        long l => l,
        bool b => b ? 1 : 0,
        _ => 0,
    };

    public static string ToText(object? value) => value as string ?? string.Empty;

    public static T ToEnum<T>(object? value) where T : struct, Enum =>
        (T)Enum.ToObject(typeof(T), ToLong(value));
}
