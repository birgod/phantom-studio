using System.Collections.Concurrent;
using System.Reflection;
using System.Reflection.Metadata;
using System.Reflection.Metadata.Ecma335;
using System.Reflection.PortableExecutable;
using System.Runtime.Loader;
using System.Text.Json;
using PhantomEngine;
using PhantomEngine.Core;

namespace PhantomEngine.DotNet;

/// <summary>
/// Loads the project's compiled scripts and describes what is in them.
///
/// The assembly goes into a collectible AssemblyLoadContext, which is the whole
/// reason the loading lives on this side: CoreCLR cannot be unloaded from a
/// process, but a context can -- and that is what makes hot reload possible for
/// a compiled language at all.
/// </summary>
internal sealed class ScriptContext : AssemblyLoadContext
{
    // The project's NuGet packages, which the build copies beside the
    // scripts' assembly and lists in its deps.json. Null when it has none.
    private readonly AssemblyDependencyResolver? _resolver;
    private readonly string _nativeCache;

    public ScriptContext(string assemblyPath) : base(isCollectible: true)
    {
        var deps = Path.ChangeExtension(assemblyPath, ".deps.json");
        if (File.Exists(deps))
        {
            try
            {
                _resolver = new AssemblyDependencyResolver(assemblyPath);
            }
            catch (InvalidOperationException e)
            {
                Native.Log(2, $"The scripts' packages cannot be resolved: {e.Message}");
            }
        }
        _nativeCache = Path.Combine(Path.GetDirectoryName(assemblyPath)!, "..", "native");
    }

    // Engine types resolve against the already-loaded PhantomDotNet assembly
    // rather than a second copy, or a script's Component3d would be a
    // different type from the one the host knows.
    //
    // Explicitly, against the context that holds this assembly: the host starts
    // the runtime as a component, which puts PhantomDotNet in an isolated
    // context rather than the default one, so falling through to the default
    // resolution would find nothing.
    protected override Assembly? Load(AssemblyName name)
    {
        var owner = GetLoadContext(typeof(ScriptContext).Assembly);
        if (owner is not null && !ReferenceEquals(owner, this))
        {
            try
            {
                return owner.LoadFromAssemblyName(name);
            }
            catch (FileNotFoundException)
            {
                // Not one of ours: perhaps a package's.
            }
        }
        var path = _resolver?.ResolveAssemblyToPath(name);
        if (path is null)
            return null;
        // Read into memory, like the scripts: a file held open could not be
        // replaced by the next build on Windows.
        return LoadFromStream(new MemoryStream(File.ReadAllBytes(path)));
    }

    // A native library never unloads, so the one the build copied is not the
    // one loaded: the next build overwrites that file, and on Linux writing
    // over a mapped library crashes the process. A copy named by its content
    // is never written again.
    protected override IntPtr LoadUnmanagedDll(string name)
    {
        var path = _resolver?.ResolveUnmanagedDllToPath(name);
        if (path is null)
            return IntPtr.Zero;
        var bytes = File.ReadAllBytes(path);
        var hash = Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(bytes))[..16];
        var copy = Path.Combine(_nativeCache, hash, Path.GetFileName(path));
        if (!File.Exists(copy))
        {
            Directory.CreateDirectory(Path.GetDirectoryName(copy)!);
            var writing = copy + ".writing";
            File.WriteAllBytes(writing, bytes);
            File.Move(writing, copy, overwrite: true);
        }
        return LoadUnmanagedDllFromPath(copy);
    }
}

public static class ScriptLoader
{
    private static ScriptContext? _context;
    private static Assembly? _assembly;

    /// <summary>
    /// The innermost frame of <paramref name="e"/> that is a script's own code
    /// and knows its line, or null. Frames in the engine API or the runtime do
    /// not count: the author cannot edit those. The generated API is compiled
    /// into the same assembly, so it is told apart by living under .phantom,
    /// as do the staged copies of scripts kept inside an asset.
    /// </summary>
    internal static System.Diagnostics.StackFrame? ScriptFrameOf(Exception e)
    {
        if (_assembly is null)
            return null;
        foreach (var frame in new System.Diagnostics.StackTrace(e, true).GetFrames())
        {
            if (frame.GetMethod()?.Module.Assembly == _assembly
                && !string.IsNullOrEmpty(frame.GetFileName())
                && frame.GetFileLineNumber() > 0
                && !frame.GetFileName()!.Replace('\\', '/').Contains("/.phantom/"))
                return frame;
        }
        return null;
    }

    // Live script objects, keyed by the handle the native side holds. A
    // dictionary rather than GCHandle-to-pointer because a collectible context
    // will not unload while a strong GCHandle into it is outstanding, and
    // dropping every instance is exactly what a reload has to do.
    //
    // Each scene's thread creates and destroys its own scripts, at the same
    // time as the others.
    private static readonly ConcurrentDictionary<long, object> _instances = new();
    private static long _nextHandle;

    /// <summary>
    /// Describes every scriptable class in <paramref name="assemblyPath"/> as
    /// JSON. One string across the boundary keeps the ABI small; the shape
    /// mirrors PhScriptClass so the native side maps it straight over.
    /// </summary>
    public static string LoadAndDescribe(string assemblyPath)
    {
        Unload();

        _context = new ScriptContext(assemblyPath);
        // Read into memory: a file the context holds open cannot be rebuilt,
        // which would break the next reload on Windows.
        // With its symbols, or a stack trace names no file and no line.
        var pdbPath = Path.ChangeExtension(assemblyPath, ".pdb");
        _assembly = _context.LoadFromStream(
            new MemoryStream(File.ReadAllBytes(assemblyPath)),
            File.Exists(pdbPath) ? new MemoryStream(File.ReadAllBytes(pdbPath)) : null);

        // The generated engine API is in this same assembly, so what a script
        // reference can be wrapped as is settled here and nowhere else.
        Wrappers.Bind(_assembly);

        // Which file declared which class. The engine's unit of a script is one
        // asset, so the classes have to be handed back grouped that way, and the
        // debug information is the only place that mapping survives compilation.
        var sources = SourceFiles(assemblyPath);

        var classes = new List<object>();
        foreach (var type in _assembly.GetTypes())
        {
            if (type.IsAbstract || !type.IsClass)
                continue;
            // The generated engine API is in this assembly and derives from the
            // same bases a script does, so deriving from Component3d no longer
            // means "written by the user". Only the mark tells them apart.
            if (Wrappers.IsEngineType(type))
                continue;

            var baseName = EngineBaseOf(type);
            if (baseName is null)
                continue;

            // The throwaway object the declared defaults are read from, kept
            // reachable by handle. A value default (a Vector2f) cannot travel
            // as JSON, so the native side reads those the same way it reads any
            // other member -- and drops the handle when it is done.
            var defaults = DefaultsOf(type);
            long defaultsHandle = 0;
            if (defaults is not null)
            {
                defaultsHandle = Interlocked.Increment(ref _nextHandle);
                _instances[defaultsHandle] = defaults;
            }

            classes.Add(new
            {
                name = type.Name,
                baseTypeName = baseName,
                description = DescriptionOf(type),
                sourceFile = sources.GetValueOrDefault(type.MetadataToken, ""),
                properties = ExportedMembers(type, defaults),
                methods = Methods(type),
                signals = DeclaredSignals(type).Select(signal => new
                {
                    name = signal.Field.Name,
                    description = DescriptionOf(signal.Field),
                    type = signal.Event is null ? "void" : TypeName(signal.Event),
                }).ToList(),
                ports = Pins(type, defaults),
                defaults = defaultsHandle,
            });
        }

        return JsonSerializer.Serialize(new { classes, enums = DeclaredEnums() });
    }

    /// <summary>
    /// The enums the scripts declare, so a member typed as one gets a dropdown
    /// rather than a number to guess at.
    ///
    /// Not grouped by file the way classes are: the debug information records
    /// where *methods* are and an enum has none, so there is no location to
    /// read. It costs nothing here -- an assembly is what the compiler
    /// produced, and these are described together with everything else in it.
    /// </summary>
    private static List<object> DeclaredEnums()
    {
        var enums = new List<object>();
        foreach (var type in _assembly?.GetTypes() ?? Array.Empty<Type>())
        {
            if (!type.IsEnum || Wrappers.IsEngineType(type))
                continue;
            try
            {
                var values = new List<object>();
                foreach (var name in Enum.GetNames(type))
                    values.Add(new
                    {
                        name,
                        value = Convert.ToInt64(Enum.Parse(type, name)),
                    });
                enums.Add(new { name = type.Name, values });
            }
            catch (OverflowException)
            {
                // A ulong enum with a member past long. The engine stores an
                // enum as a signed integer, and offering choices it could not
                // hold would be worse than offering none.
                Native.Log(2, $"{type.Name}: values are out of range");
            }
        }
        return enums;
    }

    public static void Unload()
    {
        // First: a connected handler is a reference into the assembly.
        Native.DisconnectAllSignals();
        _instances.Clear();
        Wrappers.Bind(null);
        _assembly = null;
        _context?.Unload();
        _context = null;
    }

    // --- Live instances -----------------------------------------------------

    /// <summary>
    /// Creates an instance bound to a native host object. Returns 0 when the
    /// class is unknown, which the native side reports rather than throwing.
    /// </summary>
    public static long Create(string className, IntPtr host)
    {
        var type = _assembly?.GetTypes().FirstOrDefault(t => t.Name == className);
        if (type is null)
            return 0;

        var instance = Activator.CreateInstance(type);
        if (instance is null)
            return 0;
        BindSignals(instance);
        // The host comes as a handle of its own, which the instance keeps --
        // `this` can be kept by the script past its host.
        if (instance is PhObject phantom)
        {
            phantom.Handle = host;
            phantom.Owner = host;
            GC.ReRegisterForFinalize(phantom);
        }
        else
        {
            Native.ReleaseObject(host);
        }

        var handle = Interlocked.Increment(ref _nextHandle);
        _instances[handle] = instance;
        return handle;
    }

    /// <summary>The live script object behind a handle, or null.</summary>
    internal static object? InstanceOf(long handle) =>
        _instances.TryGetValue(handle, out var instance) ? instance : null;

    public static void Destroy(long handle) => _instances.TryRemove(handle, out _);

    public static bool Has(long handle, string name) =>
        _instances.TryGetValue(handle, out var instance) &&
        (MemberField(instance.GetType(), name) is not null ||
         MemberProperty(instance.GetType(), name) is not null ||
         MemberMethod(instance.GetType(), name) is not null);

    public static object? Get(long handle, string name)
    {
        if (!_instances.TryGetValue(handle, out var instance))
            return null;
        var type = instance.GetType();
        if (MemberField(type, name) is { } field)
            return field.GetValue(instance);
        if (MemberProperty(type, name) is { } property && property.CanRead)
            return property.GetValue(instance);
        return null;
    }

    public static bool Set(long handle, string name, object? value)
    {
        if (!_instances.TryGetValue(handle, out var instance))
            return false;
        var type = instance.GetType();
        try
        {
            if (MemberField(type, name) is { } field)
            {
                field.SetValue(instance, Coerce(value, field.FieldType));
                return true;
            }
            if (MemberProperty(type, name) is { } property && property.CanWrite)
            {
                property.SetValue(instance, Coerce(value, property.PropertyType));
                return true;
            }
        }
        catch (Exception e)
        {
            var inner = e is TargetInvocationException { InnerException: { } t } ? t : e;
            Native.LogException(3, $"Setting {type.Name}.{name} failed: {inner.Message}", inner);
        }
        return false;
    }

    // What a parameter is given. Its own default when nothing was passed -- which
    // is also what a null for a double or a struct means: the engine was told of
    // the default, and JSON could not carry the value (JsonDefault).
    private static object? Argument(ParameterInfo parameter, object? value,
                                    bool passed)
    {
        var type = parameter.ParameterType;
        var holdsNull = !type.IsValueType || Nullable.GetUnderlyingType(type) != null;
        if (parameter.HasDefaultValue && value is null && !(passed && holdsNull))
            return parameter.DefaultValue;
        return passed ? Coerce(value, type) : null;
    }

    /// <summary>
    /// Calls a method by name. A missing method is not an error: the lifecycle
    /// hooks are all optional and the host asks for each one every time.
    /// </summary>
    public static object? Call(long handle, string name, object?[] args)
    {
        if (!_instances.TryGetValue(handle, out var instance))
            return null;
        var method = MemberMethod(instance.GetType(), name);
        if (method is null)
            return null;

        try
        {
            var parameters = method.GetParameters();
            var call = new object?[parameters.Length];
            for (var i = 0; i < parameters.Length; i++)
                call[i] = Argument(parameters[i], i < args.Length ? args[i] : null,
                                   i < args.Length);
            return method.Invoke(instance, call);
        }
        catch (Exception e)
        {
            // A script that throws must not take the frame down with it.
            var inner = e is TargetInvocationException { InnerException: { } t } ? t : e;
            Native.LogException(3, $"{instance.GetType().Name}.{name}: {inner.Message}", inner);
            return null;
        }
    }

    // --- Description --------------------------------------------------------

    private const BindingFlags Members =
        BindingFlags.Public | BindingFlags.Instance | BindingFlags.FlattenHierarchy;

    // Hooks are protected, mirroring the C++ virtuals they stand for: a script
    // implements one for the engine to call, not for another script to call on
    // it. Data stays public-only -- an exported member is one the author wrote
    // out, not one reflection went looking for.
    private const BindingFlags Hooks = Members | BindingFlags.NonPublic;

    private static FieldInfo? MemberField(Type type, string name) =>
        type.GetField(name, Members);

    private static PropertyInfo? MemberProperty(Type type, string name) =>
        type.GetProperty(name, Members);

    private static MethodInfo? MemberMethod(Type type, string name) =>
        type.GetMethod(name, Hooks) ?? type.GetMethod(Pascal(name), Hooks);

    // The engine names its lifecycle hooks on_start / on_update, which is what
    // its first language happened to call them. C# writes OnStart, and a script
    // that spelled it the engine's way would look wrong to every C# reader, so
    // the translation lives here rather than in anybody's source.
    private static string Pascal(string name)
    {
        if (name.Length == 0)
            return name;
        // camelCase is the engine's own spelling for everything it reflects,
        // and snake is what its hooks were named before that was settled. Both
        // have to arrive at the same C# member.
        if (!name.Contains('_'))
            return char.ToUpperInvariant(name[0]) + name[1..];
        var parts = name.Split('_', StringSplitOptions.RemoveEmptyEntries);
        return string.Concat(parts.Select(part =>
            char.ToUpperInvariant(part[0]) + part[1..]));
    }

    // The way back, for describing a class rather than calling into one.
    //
    // What the engine receives is "described in engine terms", and a hook it
    // asks for as onLoad has to come back under that name or it reads as
    // absent -- which is how a class would be told it had not implemented
    // something it plainly had. The engine names its members in camelCase, so
    // that is what an override is reported as.
    private static string Camel(string name) =>
        name.Length == 0 ? name : char.ToLowerInvariant(name[0]) + name[1..];

    // The nearest engine type this class derives from, under the engine's own
    // name: the generated class is PhComponent3d, the type the host registers
    // under is Component3d.
    //
    // Which of those the engine is willing to run is not decided here. This
    // side used to keep its own set of "script bases", which is a copy of a
    // fact the engine owns -- and a copy that had never heard of GraphNode, so
    // a script extending one was not reported as a class at all and simply went
    // missing. Reporting what the class says and letting the engine judge it
    // turns that silence into the engine's own diagnostic.
    //
    // Null when nothing in the chain is an engine type, which is a plain helper
    // class and not a script class.
    private static string? EngineBaseOf(Type type)
    {
        for (var current = type.BaseType; current is not null;
             current = current.BaseType)
            if (Wrappers.EngineNameOf(current) is { } engineName)
                return engineName;
        return null;
    }

    private static List<object> ExportedMembers(Type type, object? defaults)
    {
        var members = new List<object>();
        foreach (var field in type.GetFields(BindingFlags.Public |
                                             BindingFlags.Instance |
                                             BindingFlags.DeclaredOnly))
        {
            if (field.GetCustomAttribute<ExportAttribute>() is null)
                continue;
            members.Add(new
            {
                name = field.Name,
                type = TypeName(field.FieldType),
                description = DescriptionOf(field),
                @default = JsonDefault(defaults is null
                    ? null
                    : field.GetValue(defaults)),
                meta = MetaOf(field.GetCustomAttribute<ExportAttribute>(),
                              field.FieldType),
            });
        }
        foreach (var property in type.GetProperties(BindingFlags.Public |
                                                    BindingFlags.Instance |
                                                    BindingFlags.DeclaredOnly))
        {
            if (property.GetCustomAttribute<ExportAttribute>() is null)
                continue;
            members.Add(new
            {
                name = property.Name,
                type = TypeName(property.PropertyType),
                description = DescriptionOf(property),
                @default = JsonDefault(defaults is null || !property.CanRead
                    ? null
                    : property.GetValue(defaults)),
                meta = MetaOf(property.GetCustomAttribute<ExportAttribute>(),
                              property.PropertyType),
            });
        }
        return members;
    }

    // The signals a class declares, and what each carries: null for a plain
    // Signal, which carries nothing.
    private static IEnumerable<(FieldInfo Field, Type? Event)> DeclaredSignals(Type type)
    {
        foreach (var field in type.GetFields(Members))
        {
            if (Wrappers.IsEngineType(field.DeclaringType!))
                continue;
            if (field.FieldType == typeof(Signal))
                yield return (field, null);
            else if (field.FieldType.IsGenericType &&
                     field.FieldType.GetGenericTypeDefinition() == typeof(Signal<>))
                yield return (field, field.FieldType.GetGenericArguments()[0]);
        }
    }

    // A signal is its object and its name, and the declaration says neither.
    private static void BindSignals(object instance)
    {
        if (instance is not PhObject owner)
            return;
        foreach (var (field, _) in DeclaredSignals(instance.GetType()))
            field.SetValue(instance, Activator.CreateInstance(
                field.FieldType, owner, field.Name));
    }

    // The pins of a class the graph evaluates, in declaration order.
    //
    // Fields and properties both, like an export: which one a member is is the
    // author's business, and a pin behaves the same either way.
    private static List<object> Pins(Type type, object? defaults)
    {
        var pins = new List<object>();
        foreach (var member in type.GetMembers(BindingFlags.Public |
                                               BindingFlags.Instance |
                                               BindingFlags.DeclaredOnly))
        {
            var input = member.GetCustomAttribute<InputAttribute>();
            var output = member.GetCustomAttribute<OutputAttribute>();
            if (input is null && output is null)
                continue;

            Type? declared = member switch
            {
                FieldInfo field => field.FieldType,
                PropertyInfo property => property.PropertyType,
                _ => null,
            };
            if (declared is null)
                continue;

            object? value = member switch
            {
                FieldInfo field when defaults is not null => field.GetValue(defaults),
                PropertyInfo property when defaults is not null && property.CanRead
                    => property.GetValue(defaults),
                _ => null,
            };

            pins.Add(new
            {
                name = member.Name,
                output = output is not null,
                exec = declared == typeof(Graph.PhExec),
                type = TypeName(declared),
                @default = JsonDefault(value),
                dataType = (input?.Type ?? output?.Type) ?? "",
            });
        }
        return pins;
    }

    // A declared default, as JSON can carry it. An engine value cannot: it is a
    // handle to something the engine owns, and a number written down here would
    // be meaningless. Those are read back through the defaults object instead,
    // by the side that knows what to do with a handle.
    private static object? JsonDefault(object? value) => value switch
    {
        PhObject => null,
        // JSON has no spelling for these, and refuses the whole document.
        double.NaN or double.PositiveInfinity or double.NegativeInfinity => null,
        float.NaN or float.PositiveInfinity or float.NegativeInfinity => null,
        System.Collections.IEnumerable and not string => null,
        // Said outright rather than left to how the serializer happens to write
        // an enum: the engine stores the number behind the member.
        Enum e => Convert.ToInt64(e),
        _ => value,
    };

    /// <summary>
    /// One throwaway object, purely to read what the class declares its
    /// exported members start as.
    ///
    /// C# keeps a field initializer inside the constructor, so there is no way
    /// to learn "= 1.0" from metadata -- an object has to exist for the value
    /// to be anywhere. This is the only user code that describing a script
    /// runs, and it is the declaration itself; unlike Python there is no module
    /// body that could do something on the way past. A constructor that throws
    /// simply leaves the defaults unknown.
    /// </summary>
    private static object? DefaultsOf(Type type)
    {
        try
        {
            return Activator.CreateInstance(type);
        }
        catch (Exception e)
        {
            Native.Log(2, $"{type.Name}: no default values ({e.Message})");
            return null;
        }
    }

    // What a member says it is for: .NET's own [Description], which is where a
    // C# author would look for the word.
    private static string DescriptionOf(MemberInfo member) =>
        member.GetCustomAttribute<System.ComponentModel.DescriptionAttribute>()
            ?.Description ?? "";

    // The editor hints an [Export] carries. Only what was actually set is sent:
    // an unset Min is not "no minimum expressed as a number", it is nothing to
    // say, and the panel's own default should stand.
    private static Dictionary<string, object> MetaOf(ExportAttribute? export,
                                                    Type declared)
    {
        var meta = new Dictionary<string, object>();
        // What a list holds. The engine's list type is type-erased -- there is
        // no vector<T> it can instantiate from a name it learns at runtime --
        // so the element type travels beside the value, and it is what decides
        // the row the panel draws for each element.
        if (ElementTypeOf(declared) is { } element)
            meta["elementType"] = TypeName(element);
        if (DictionaryTypesOf(declared) is { } pair)
            meta["keyType"] = TypeName(pair.Key);
        if (export is null)
            return meta;
        if (!double.IsNaN(export.Min)) meta["min"] = export.Min;
        if (!double.IsNaN(export.Max)) meta["max"] = export.Max;
        if (!double.IsNaN(export.Step)) meta["step"] = export.Step;
        if (export.Decimals >= 0) meta["decimals"] = export.Decimals;
        if (!string.IsNullOrEmpty(export.Widget)) meta["widget"] = export.Widget;
        return meta;
    }

    private static List<object> Methods(Type type)
    {
        var methods = new List<object>();
        foreach (var method in type.GetMethods(BindingFlags.Public |
                                               BindingFlags.NonPublic |
                                               BindingFlags.Instance |
                                               BindingFlags.DeclaredOnly))
        {
            if (method.IsSpecialName)
                continue; // property accessors
            // A non-public method is only the engine's business when it
            // overrides something the engine declared -- that is a lifecycle
            // hook, and the engine has to see it to know the class implements
            // it. Anything else private is the script's own affair.
            if (!method.IsPublic && method.GetBaseDefinition() == method)
                continue;
            // An override implements something the engine declared, so it is
            // reported under the engine's name. A method of the script's own is
            // reported as written -- there is no engine name for it.
            var isOverride = method.GetBaseDefinition() != method;
            methods.Add(new
            {
                name = isOverride ? Camel(method.Name) : method.Name,
                description = DescriptionOf(method),
                parameters = method.GetParameters().Select(Parameter).ToList(),
                returns = method.ReturnType == typeof(void)
                    ? "void"
                    : TypeName(method.ReturnType),
            });
        }
        return methods;
    }

    private static Dictionary<string, object?> Parameter(ParameterInfo parameter)
    {
        var described = new Dictionary<string, object?>
        {
            ["name"] = parameter.Name ?? "",
            ["type"] = TypeName(parameter.ParameterType),
        };
        if (ElementTypeOf(parameter.ParameterType) is { } element)
            described["elementType"] = TypeName(element);
        // Said by its presence: null is a default too. A struct's `default` is
        // reported as null, which is not a value of its type.
        if (parameter.HasDefaultValue)
            described["default"] = JsonDefault(parameter.DefaultValue);
        return described;
    }

    /// <summary>
    /// Maps each type's metadata token to the file that declared it, read from
    /// the portable PDB the build emits beside the assembly. Without this a
    /// class could only be tied to a file by naming convention, which would
    /// forbid two script classes in one file for no good reason.
    /// </summary>
    private static Dictionary<int, string> SourceFiles(string assemblyPath)
    {
        var sources = new Dictionary<int, string>();
        var pdbPath = Path.ChangeExtension(assemblyPath, ".pdb");
        if (!File.Exists(pdbPath))
            return sources;

        try
        {
            using var stream = File.OpenRead(pdbPath);
            using var provider = MetadataReaderProvider.FromPortablePdbStream(stream);
            var pdb = provider.GetMetadataReader();

            using var peStream = File.OpenRead(assemblyPath);
            using var pe = new PEReader(peStream);
            var metadata = pe.GetMetadataReader();

            foreach (var typeHandle in metadata.TypeDefinitions)
            {
                var type = metadata.GetTypeDefinition(typeHandle);
                foreach (var methodHandle in type.GetMethods())
                {
                    var debug = pdb.GetMethodDebugInformation(methodHandle);
                    if (debug.Document.IsNil)
                        continue;
                    var name = pdb.GetString(
                        pdb.GetDocument(debug.Document).Name);
                    if (string.IsNullOrEmpty(name))
                        continue;
                    // The first method with a location settles it; every method
                    // of a non-partial class comes from the same file.
                    sources[MetadataTokens.GetToken(typeHandle)] = name;
                    break;
                }
            }
        }
        catch (Exception e)
        {
            // Falling back to no mapping is survivable: the native side then
            // treats the classes as belonging to whichever module it asked for.
            Native.Log(2, $"Could not read script debug information: {e.Message}");
        }
        return sources;
    }

    // What a sequence holds, or null when the type is not one. An array and a
    // List<T> are the same thing to the engine: an ordered run of values.
    private static Type? ElementTypeOf(Type type)
    {
        if (type == typeof(string))
            return null;
        if (type.IsArray)
            return type.GetElementType();
        if (type.IsGenericType &&
            type.GetGenericTypeDefinition() == typeof(List<>))
            return type.GetGenericArguments()[0];
        // A dictionary's element type is what it maps *to*: the keys travel as
        // text, so the value is the only part the panel has to draw a row for.
        return DictionaryTypesOf(type)?.Value;
    }

    // (key, value) for a Dictionary<,>, null for anything else.
    private static KeyValuePair<Type, Type>? DictionaryTypesOf(Type type)
    {
        if (!type.IsGenericType ||
            type.GetGenericTypeDefinition() != typeof(Dictionary<,>))
            return null;
        var arguments = type.GetGenericArguments();
        return new KeyValuePair<Type, Type>(arguments[0], arguments[1]);
    }

    // Engine-side names, so the native side does not have to know C#'s. A
    // generated wrapper answers with the engine type it stands for, which is
    // what lets an exported Vector2f be shown and saved like a native one.
    private static string TypeName(Type type) => type switch
    {
        _ when DictionaryTypesOf(type) is not null => "dict",
        _ when ElementTypeOf(type) is not null => "list",
        // By its name: the engine's for one of the engine's, a script's own for
        // one of its own.
        _ when type.IsEnum => Wrappers.EngineNameOf(type) ?? type.Name,
        // `float?` is the type it may hold, or nothing.
        _ when Nullable.GetUnderlyingType(type) is { } held => TypeName(held),
        _ when type == typeof(bool) => "bool",
        _ when type == typeof(int) || type == typeof(long) => "int",
        _ when type == typeof(float) || type == typeof(double) => "double",
        _ when type == typeof(string) => "string",
        // A script's class is registered under its own name.
        _ when typeof(PhObject).IsAssignableFrom(type) =>
            Wrappers.EngineNameOf(type) ?? type.Name,
        _ => "",
    };

    // The boundary carries long/double/string/IntPtr; the script declared
    // something more specific. Narrowing here keeps every script from having to
    // cast at each hook.
    internal static object? Coerce(object? value, Type target)
    {
        if (value is null)
            return target.IsValueType ? Activator.CreateInstance(target) : null;
        // Before the instance check: a list arrives as object?[] and the member
        // may be one too, but an element still has to be narrowed.
        if (value is System.Collections.IDictionary entries &&
            DictionaryTypesOf(target) is { } types)
        {
            var built = Activator.CreateInstance(target)
                        as System.Collections.IDictionary;
            foreach (System.Collections.DictionaryEntry entry in entries)
                // A key is never null, and coercing one does not make it so.
                built?.Add(Coerce(entry.Key, types.Key)!,
                           Coerce(entry.Value, types.Value));
            return built;
        }
        if (value is object?[] items && ElementTypeOf(target) is { } element)
        {
            var built = Array.CreateInstance(element, items.Length);
            for (var i = 0; i < items.Length; ++i)
                built.SetValue(Coerce(items[i], element), i);
            if (target.IsArray)
                return built;
            var list = Activator.CreateInstance(target) as System.Collections.IList;
            foreach (var item in built)
                list?.Add(item);
            return list;
        }
        if (target.IsInstanceOfType(value))
            return value;
        // The engine holds an enum as a number, so this is where it becomes the
        // member again -- the script never sees the integer.
        if (target.IsEnum)
            return Enum.ToObject(target, Convert.ToInt64(value));
        try
        {
            return Convert.ChangeType(value, target);
        }
        catch
        {
            return target.IsValueType ? Activator.CreateInstance(target) : null;
        }
    }
}
