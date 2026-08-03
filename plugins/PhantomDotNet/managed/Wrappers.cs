using System.Reflection;
using PhantomEngine.Core;

namespace PhantomEngine.DotNet;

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

        // Classes only: an enum carries the same mark, but nothing is ever
        // wrapped as one.
        foreach (var type in assembly.GetTypes())
            if (type.IsClass && IsEngineType(type))
                _byName[EngineNameOf(type)!] = type;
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

    private static PhObject Build(IntPtr handle, string? typeName)
    {
        // Remembered on the object either way: it is what the engine says this
        // is, and the pointer cannot be asked again -- an object with more than
        // one base arrives as the pointer the engine stores, not as its PhObject
        // subobject.
        if (!string.IsNullOrEmpty(typeName) &&
            _byName.TryGetValue(typeName, out var type))
        {
            try
            {
                if (Activator.CreateInstance(type, handle) is PhObject built)
                {
                    built.WrappedType = typeName;
                    return built;
                }
            }
            catch (Exception e)
            {
                Native.Log(2, $"Could not wrap a {typeName}: {e.Message}");
            }
        }
        // A type the generated API does not cover is still reachable by name
        // through the indexer, which is better than nothing at all -- and with
        // the name it reaches that type's members rather than PhObject's.
        return new PhObject(handle) { WrappedType = typeName };
    }

    /// <summary>
    /// Whether this type is part of the generated engine API rather than a
    /// script. The bases a script extends are generated too, so "derives from
    /// Component3d" does not tell the two apart -- only the mark does. Enums
    /// carry it too, so an engine enum is not taken for a script's own.
    /// </summary>
    public static bool IsEngineType(Type type) =>
        EngineNameOf(type) is not null;

    /// <summary>
    /// The engine's name for a generated class or enum, or null for anything
    /// else. Never the C# name: every generated type is Ph-prefixed on this
    /// side and none of them are on the engine's.
    /// </summary>
    public static string? EngineNameOf(Type type) =>
        type.GetCustomAttribute<EngineTypeAttribute>()?.Name;
}

/// <summary>
/// The reflected name of a generated class, which is never its C# name: the
/// generator puts the vendor prefix back on this side, because a `using` line
/// drops a whole module's names into a file's scope and a flat Object, Image or
/// Timer would collide with System's, with another module's, or with the
/// script's own.
///
/// Not inherited, which is not the default: PhObject carries one, and every
/// generated class derives from it, so an inherited lookup answered "Object"
/// for all three hundred of them.
/// </summary>
[AttributeUsage(AttributeTargets.Class | AttributeTargets.Enum, Inherited = false)]
public sealed class EngineTypeAttribute : Attribute
{
    public string Name { get; }
    public EngineTypeAttribute(string name) => Name = name;
}

/// <summary>
/// Names the engine type a constructor should build.
///
/// A type of its own rather than a plain string, so the constructing
/// constructor can never collide with a reflected one that happens to take a
/// string -- PhImage has exactly that shape.
/// </summary>
public readonly struct EngineTypeName
{
    public readonly string Name;
    public EngineTypeName(string name) => Name = name;
}
