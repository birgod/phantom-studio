using System.Reflection;
using PhEngine.Core;

namespace PhEngine.DotNet;

/// <summary>
/// Reflected type name -> the generated C# class for it.
///
/// The engine says what an object is; this decides what a script sees. Without
/// it every reference would arrive as a bare PhObject and the typed API would
/// stop at the first property that returns another object -- `node.Parent`
/// would be untyped, and with it everything reached through it.
///
/// Built by scanning the loaded script assembly rather than by generated
/// registration code, because the scan cannot go stale: whatever classes that
/// assembly turns out to hold are exactly the ones that can be constructed.
/// </summary>
public static class Wrappers
{
    private static readonly Dictionary<string, Type> _byName = new();

    /// <summary>
    /// Indexes the generated classes in a freshly loaded script assembly.
    /// Called on every load, so a reload never leaves types from the assembly
    /// that was just thrown away.
    /// </summary>
    public static void Bind(Assembly? assembly)
    {
        _byName.Clear();
        if (assembly is null)
            return;

        foreach (var type in assembly.GetTypes())
        {
            if (!type.IsClass || type.IsAbstract || !typeof(PhObject).IsAssignableFrom(type))
                continue;
            // Only what can actually be built from a handle. A user's script
            // class has no such constructor and has no business being one.
            if (type.GetConstructor(new[] { typeof(IntPtr) }) is null)
                continue;
            // The reflected name, which is the C# name except where the
            // generator had to avoid a collision (see PhScriptStubGenerator).
            _byName[EngineNameOf(type)] = type;
        }
    }

    /// <summary>
    /// Wraps an object the engine handed over, taking whatever ownership came
    /// with it. Null handle releases the ownership and yields null: an owner
    /// with nothing behind it would otherwise leak.
    /// </summary>
    public static PhObject? Wrap(IntPtr handle, string? typeName, IntPtr owner)
    {
        if (handle == IntPtr.Zero)
        {
            Native.ReleaseObject(owner);
            return null;
        }

        var wrapped = Build(handle, typeName);
        if (owner != IntPtr.Zero)
        {
            wrapped.Owner = owner;
            // The constructor suppressed finalization, which is right for the
            // borrowed case it cannot tell apart from this one.
            GC.ReRegisterForFinalize(wrapped);
        }
        return wrapped;
    }

    /// <summary>
    /// Wraps an object that belongs to the caller across the call, claiming
    /// nothing. What an argument coming in from the engine gets.
    /// </summary>
    public static PhObject? Borrow(IntPtr handle, string? typeName) =>
        handle == IntPtr.Zero ? null : Build(handle, typeName);

    private static PhObject Build(IntPtr handle, string? typeName)
    {
        if (!string.IsNullOrEmpty(typeName) &&
            _byName.TryGetValue(typeName, out var type))
        {
            try
            {
                if (Activator.CreateInstance(type, handle) is PhObject built)
                    return built;
            }
            catch (Exception e)
            {
                Native.Log(2, $"Could not wrap a {typeName}: {e.Message}");
            }
        }
        // A type the generated API does not cover is still reachable by name
        // through the indexer, which is better than nothing at all.
        return new PhObject(handle);
    }

    /// <summary>
    /// The engine's name for a generated class. They are the same except where
    /// the generator had to rename one to keep it usable from C#.
    /// </summary>
    public static string EngineNameOf(Type type) =>
        type.GetCustomAttribute<EngineTypeAttribute>()?.Name ?? type.Name;
}

/// <summary>
/// The reflected name of a generated class, when it could not be used as the
/// C# name -- `Object` and the handful of others that collide with a type C#
/// has in scope by default.
///
/// Not inherited, which is not the default: PhObject carries one, and every
/// generated class derives from it, so an inherited lookup answered "Object"
/// for all three hundred of them.
/// </summary>
[AttributeUsage(AttributeTargets.Class, Inherited = false)]
public sealed class EngineTypeAttribute : Attribute
{
    public string Name { get; }
    public EngineTypeAttribute(string name) => Name = name;
}
